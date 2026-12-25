// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// ICU.Live para OBS: fuente «ICU.Live» que dibuja una placa armada por elementos (rectángulos y textos) con los datos
// en vivo de la API de ICU.Live (https://cdn.icu.live/v1/<parte>?format=vmix, con la clave en la cabecera X-API-Key).
//
// Cada texto se escribe con marcadores {parte.campo}, por ejemplo «{channel.viewers:n} espectadores» o
// «{chat.messages_1_author}: {chat.messages_1_text}»: un mismo elemento puede mezclar partes distintas. El plugin
// consulta solo las partes que usa la placa. «:n» separa los miles con punto. Si todos los marcadores de un texto
// vienen vacíos, el texto no se muestra (así no queda « %» suelto). «show_if» (en la placa o en un elemento) lo
// muestra solo cuando ese campo trae algo distinto de vacío, 0 o false.
//
// Los textos se dibujan con DirectWrite (en Mac, Core Text; en Linux, Pango), con emojis de color y fuentes de
// reemplazo, en el hilo de consulta y se suben como textura al dibujar. Lo propio de Mac y Linux está en posix.h.
//
// La placa es un JSON (propiedad «Diseño»); las plantillas de data/templates son el punto de partida.
#include <obs-module.h>
#include "gt-import.h"
#include <util/platform.h>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <wincrypt.h>
#include <dpapi.h>
#include <shlwapi.h>
#include <shellapi.h>
#include <shlobj.h>
#include <sddl.h>
#include <appmodel.h>
#else
#include "posix.h"
#include <strings.h>
#endif

#include <algorithm>
#include <atomic>
#include <charconv>
#include <chrono>
#include <condition_variable>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <array>
#include <map>
#include <random>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

OBS_DECLARE_MODULE()

// Versión del plugin: igual que la de la app ICU.Live para OBS (app/IcuLiveObs.csproj), que lo trae adentro
#define ICU_PLUGIN_VERSION "1.7.1"

MODULE_EXPORT const char *obs_module_name(void)
{
	return "ICU.Live";
}

MODULE_EXPORT const char *obs_module_description(void)
{
	return "Placas con los datos en vivo de ICU.Live";
}

static const char *TEMPLATES[][2] = {
	{"canal", "Canal"},
	{"chat", "Chat"},
	{"chat_lista", "Chat con foto (cantidad, columnas y sentido)"},
	{"encuesta", "Encuesta"},
	{"encuesta_barras", "Encuesta con barras"},
	{"meta", "Meta"},
	{"meta_barra", "Meta con barra"},
	{"chat_columnas", "Chat en 3 columnas (foto, autor y mensaje)"},
	{"animo", "Ánimo del chat"},
	{"destacado", "Destacado"},
	{"destacado_foto", "Destacado con foto"},
	{"sorteo", "Sorteo (ganador)"},
	{"likes_ronda", "Ronda de likes"},
	{"superchat", "Alerta de Super Chat"},
	{"segmento", "Zócalo del segmento"},
	{"medidor_chat", "Medidor del chat"},
	{"encuesta_resultado", "Resultado de la encuesta"},
	{"ranking", "Ranking en vivo"},
};

// ---------------------------------------------------------------------------------------------------------------
// Datos

using DataMap = std::map<std::string, std::string>; // "channel.viewers" -> "27647"

#ifdef _WIN32
static std::wstring to_wide(const std::string &s)
{
	if (s.empty())
		return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
	return w;
}

static std::string from_wide(const wchar_t *w)
{
	if (!w || !*w)
		return std::string();
	int n = WideCharToMultiByte(CP_UTF8, 0, w, -1, nullptr, 0, nullptr, nullptr);
	std::string s(n > 0 ? n - 1 : 0, '\0');
	if (n > 1)
		WideCharToMultiByte(CP_UTF8, 0, w, -1, &s[0], n, nullptr, nullptr);
	return s;
}

static void net_close(HINTERNET h)
{
	WinHttpCloseHandle(h);
}

// GET https://… con WinHTTP; devuelve el cuerpo o vacío si falla
// cancel: lugar donde queda la sesión mientras dura el pedido; cerrarla desde otro hilo lo corta (al cerrar OBS)
// location: a dónde manda una redirección (nunca se sigue sola)
static std::string http_get_once(const std::string &url, const std::string &api_key, int &status, int &retry_after,
				 std::atomic<HINTERNET> *cancel, std::string &location)
{
	status = 0;
	retry_after = 0;
	std::wstring wurl = to_wide(url);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256] = {}, path[2048] = {};
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.lpszUrlPath = path;
	uc.dwUrlPathLength = 2048;
	wchar_t extra[2048] = {};
	uc.lpszExtraInfo = extra;
	uc.dwExtraInfoLength = 2048;
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
		return std::string();
	std::wstring full = std::wstring(path) + extra;

	std::string body;
	HINTERNET ses = WinHttpOpen(L"ICU.Live OBS/1.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
				    WINHTTP_NO_PROXY_BYPASS, 0);
	if (!ses)
		return body;
	if (cancel)
		cancel->store(ses);
	WinHttpSetTimeouts(ses, 3000, 3000, 3000, 5000);
	HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
	HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", full.c_str(), nullptr, WINHTTP_NO_REFERER,
						 WINHTTP_DEFAULT_ACCEPT_TYPES,
						 uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
			    : nullptr;
	// Las redirecciones las decide http_get: WinHTTP reenviaría la clave o iría a la red local
	if (req) {
		DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
		WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof(pol));
	}
	// La clave va en una cabecera, no en la URL: así no queda en los registros del servidor ni de proxies
	std::wstring headers = api_key.empty() ? L"" : to_wide("X-API-Key: " + api_key + "\r\n");
	if (req &&
	    WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
			       headers.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
	    WinHttpReceiveResponse(req, nullptr)) {
		DWORD code = 0, len = sizeof(code);
		WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
				    &code, &len, WINHTTP_NO_HEADER_INDEX);
		status = (int)code;
		DWORD ra = 0;
		len = sizeof(ra);
		if (WinHttpQueryHeaders(req, WINHTTP_QUERY_RETRY_AFTER | WINHTTP_QUERY_FLAG_NUMBER,
					WINHTTP_HEADER_NAME_BY_INDEX, &ra, &len, WINHTTP_NO_HEADER_INDEX))
			retry_after = (int)ra;
		wchar_t loc[2048] = {};
		len = sizeof(loc) - sizeof(wchar_t);
		if (code >= 300 && code < 400 &&
		    WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc, &len,
					WINHTTP_NO_HEADER_INDEX)) {
			wchar_t abs[2048] = {};
			DWORD n = 2048;
			if (SUCCEEDED(UrlCombineW(wurl.c_str(), loc, abs, &n, 0)))
				for (DWORD i = 0; i < n && abs[i]; i++)
					location += abs[i] < 128 ? (char)abs[i] : '?';
		}
		DWORD avail = 0;
		while (WinHttpQueryDataAvailable(req, &avail) && avail) {
			std::string chunk(avail, '\0');
			DWORD got = 0;
			if (!WinHttpReadData(req, &chunk[0], avail, &got) || !got)
				break;
			body.append(chunk.data(), got);
			if (body.size() > 4 * 1024 * 1024)
				break;
		}
	}
	if (req)
		WinHttpCloseHandle(req);
	if (con)
		WinHttpCloseHandle(con);
	// Si la sesión ya la cerró otro hilo (cancelación), no se vuelve a cerrar
	HINTERNET mine = cancel ? cancel->exchange(nullptr) : ses;
	if (mine)
		WinHttpCloseHandle(mine);
	return body;
}
#else
// En Mac y Linux el dibujo recibe el texto en UTF-8, como viene
static const std::string &to_wide(const std::string &s)
{
	return s;
}
#endif

static bool public_image_host(const std::string &url);

// Con la clave no se siguen redirecciones: iría a otro servidor. Sin ella (imágenes, vistas), hasta 5, solo por https y
// revisando cada salto: un servidor público no puede mandar el pedido a la red local.
static std::string http_get(const std::string &url, const std::string &api_key, int &status, int &retry_after,
			    std::atomic<HINTERNET> *cancel)
{
	std::string at = url;
	for (int hop = 0;; hop++) {
		std::string location;
		std::string body = http_get_once(at, api_key, status, retry_after, cancel, location);
		if (location.empty() || !api_key.empty())
			return body;
		if (hop == 5 || location.size() > 2000 || location.compare(0, 8, "https://") != 0 || !public_image_host(location))
			return "";
		at = location;
	}
}

static void row_to_map(const std::string &endpoint, obs_data_t *row, DataMap &out);

// format=vmix devuelve [ { "columna": valor, … } ]: una sola fila plana
// Devuelve false si la respuesta no es la esperada; «[]» (sin fila) es válida y no trae campos.
static bool parse_row(const std::string &endpoint, const std::string &body, DataMap &out)
{
	size_t first = body.find_first_not_of(" \t\r\n");
	if (first == std::string::npos || body[first] != '[')
		return false;
	size_t a = body.find('{'), b = body.rfind('}');
	if (a == std::string::npos || b == std::string::npos || b < a)
		return body.find(']', first) != std::string::npos;
	obs_data_t *row = obs_data_create_from_json(body.substr(a, b - a + 1).c_str());
	if (!row)
		return false;
	row_to_map(endpoint, row, out);
	obs_data_release(row);
	return true;
}

// Una fila (objeto plano) a «parte.campo» → valor
static void row_to_map(const std::string &endpoint, obs_data_t *row, DataMap &out)
{
	for (obs_data_item_t *it = obs_data_first(row); it; obs_data_item_next(&it)) {
		std::string key = endpoint + "." + obs_data_item_get_name(it);
		switch (obs_data_item_gettype(it)) {
		case OBS_DATA_STRING:
			out[key] = obs_data_item_get_string(it);
			break;
		case OBS_DATA_BOOLEAN:
			out[key] = obs_data_item_get_bool(it) ? "true" : "false";
			break;
		case OBS_DATA_NUMBER:
			if (obs_data_item_numtype(it) == OBS_DATA_NUM_INT)
				out[key] = std::to_string(obs_data_item_get_int(it));
			else {
				char buf[64];
				snprintf(buf, sizeof(buf), "%.15g", obs_data_item_get_double(it));
				// En Linux OBS usa el idioma del sistema: en castellano el decimal saldría con coma
				if (char *comma = strchr(buf, ','))
					*comma = '.';
				out[key] = buf;
			}
			break;
		default:
			out[key] = "";
		}
	}
}

// ---------------------------------------------------------------------------------------------------------------
// Claves de antes de la app (hasta la 1.4.0 se pegaban en la fuente): cifradas con DPAPI en la configuración del plugin
// (plugin_config/icu-live/keys.json), con una referencia («key_ref») en la fuente. Solo se leen, para que esas fuentes
// sigan andando; las nuevas se eligen de la app (ver «Claves de la app ICU.Live para OBS»).

#ifdef _WIN32
static std::mutex keys_lock;

static std::string keys_file()
{
	char *p = obs_module_config_path("keys.json");
	std::string out = p ? p : "";
	bfree(p);
	return out;
}

static std::vector<BYTE> unb64(const std::string &s)
{
	DWORD len = 0;
	CryptStringToBinaryA(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr);
	std::vector<BYTE> out(len);
	if (!len || !CryptStringToBinaryA(s.c_str(), (DWORD)s.size(), CRYPT_STRING_BASE64, out.data(), &len, nullptr,
					  nullptr))
		return {};
	out.resize(len);
	return out;
}

static std::string decrypt_b64(const std::string &enc)
{
	std::vector<BYTE> raw = unb64(enc);
	if (raw.empty())
		return "";
	DATA_BLOB in = {(DWORD)raw.size(), raw.data()}, out = {};
	if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out))
		return ""; // cifrada por otro usuario u otra PC
	std::string key((const char *)out.pbData, out.cbData);
	SecureZeroMemory(out.pbData, out.cbData);
	LocalFree(out.pbData);
	return key;
}

static std::string load_key(const std::string &ref)
{
	if (ref.empty())
		return "";
	std::string enc;
	{
		std::lock_guard<std::mutex> g(keys_lock);
		obs_data_t *all = obs_data_create_from_json_file_safe(keys_file().c_str(), "bak");
		if (!all)
			return "";
		enc = obs_data_get_string(all, ref.c_str());
		obs_data_release(all);
	}
	return decrypt_b64(enc);
}
#else
static std::string decrypt_b64(const std::string &enc)
{
	return key_read(enc);
}

static std::string load_key(const std::string &)
{
	return ""; // esas fuentes son solo de Windows
}
#endif

// ---------------------------------------------------------------------------------------------------------------
// Claves de la app ICU.Live para OBS (21/12/2026): el plugin ya no pide la clave. La app de la Microsoft Store la valida
// contra la API y la guarda cifrada (DPAPI, usuario de Windows) en C:\ProgramData\ICU.Live\obs\keys-<SID>.json, fuera de
// AppData porque lo que una app MSIX escribe ahí queda en su carpeta virtual. Cada fuente elige una (key_id); las fuentes
// de antes siguen con la suya (key_ref) hasta que se elija otra.
// En Mac y Linux no hay app: la clave se pega en las propiedades de la fuente y la guarda posix.cpp.

struct AppKey {
	std::string id, name, channel, hint, enc;
};

#ifdef _WIN32
static std::string programdata_dir()
{
	PWSTR w = nullptr;
	std::string out;
	if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &w)))
		out = from_wide(w);
	CoTaskMemFree(w);
	return out.empty() ? "C:\\ProgramData" : out;
}

static std::string user_sid()
{
	HANDLE tok = nullptr;
	std::string out;
	if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &tok))
		return out;
	DWORD len = 0;
	GetTokenInformation(tok, TokenUser, nullptr, 0, &len);
	std::vector<BYTE> buf(len);
	LPSTR str = nullptr;
	if (len && GetTokenInformation(tok, TokenUser, buf.data(), len, &len) &&
	    ConvertSidToStringSidA(((TOKEN_USER *)buf.data())->User.Sid, &str)) {
		out = str;
		LocalFree(str);
	}
	CloseHandle(tok);
	return out;
}

static std::string app_keys_path()
{
	return programdata_dir() + "\\ICU.Live\\obs\\keys-" + user_sid() + ".json";
}
#else
static std::string app_keys_path()
{
	return keys_path();
}
#endif

static std::vector<AppKey> app_keys()
{
	std::vector<AppKey> out;
	std::string path = app_keys_path();
	obs_data_t *root = obs_data_create_from_json_file(path.c_str());
	if (!root)
		return out;
	obs_data_array_t *arr = obs_data_get_array(root, "keys");
	size_t n = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < n; i++) {
		obs_data_t *o = obs_data_array_item(arr, i);
		AppKey k{obs_data_get_string(o, "id"), obs_data_get_string(o, "name"), obs_data_get_string(o, "channel"),
			 obs_data_get_string(o, "hint"), obs_data_get_string(o, "enc")};
		if (!k.id.empty() && !k.enc.empty())
			out.push_back(k);
		obs_data_release(o);
	}
	obs_data_array_release(arr);
	obs_data_release(root);
	return out;
}

// Huella del archivo de claves: cambia cuando la app agrega, cambia o quita una
static size_t app_keys_stamp()
{
	std::string path = app_keys_path();
	char *txt = os_quick_read_utf8_file(path.c_str());
	size_t h = std::hash<std::string>()(txt ? txt : "");
	bfree(txt);
	return h;
}

// Claves que la API contestó que no existen (401): la consulta se borró o se le generó otra clave. Valen por un minuto,
// así un error pasajero del servidor no deja la placa sin datos hasta reabrir OBS.
static std::mutex rejected_lock;
static std::map<std::string, uint64_t> rejected_keys;

static void reject_key(const std::string &key)
{
	std::lock_guard<std::mutex> g(rejected_lock);
	rejected_keys[key] = os_gettime_ns();
}

static bool key_rejected(const std::string &key)
{
	std::lock_guard<std::mutex> g(rejected_lock);
	auto it = rejected_keys.find(key);
	return it != rejected_keys.end() && os_gettime_ns() - it->second < 60000000000ULL;
}

static std::string app_key(const std::string &id)
{
	for (auto &k : app_keys())
		if (k.id == id)
			return decrypt_b64(k.enc);
	return "";
}

#ifdef _WIN32
// Abre la app (protocolo icu-live-obs:, lo registra el paquete); sin la app, la página de ICU.Live
static void open_companion_app()
{
	AllowSetForegroundWindow(ASFW_ANY); // si la app ya está abierta, que pueda venir al frente
	if ((INT_PTR)ShellExecuteW(nullptr, L"open", L"icu-live-obs:", nullptr, nullptr, SW_SHOWNORMAL) <= 32)
		ShellExecuteW(nullptr, L"open", L"https://icu.live/", nullptr, nullptr, SW_SHOWNORMAL);
}
#endif

// Solo https://cdn.icu.live (puerto 443, sin usuario, consulta ni fragmento): la clave no sale hacia otro lado.
// Se analiza con WinHttpCrackUrl, el mismo que usa la consulta, para que no haya diferencias de interpretación.
static bool base_allowed(const std::string &base)
{
	if (base.compare(0, 8, "https://") != 0 || base.size() > 500 ||
	    base.find_first_of("?#@\\ \t\r\n") != std::string::npos)
		return false;
#ifdef _WIN32
	std::wstring w = to_wide(base);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256];
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	uc.dwUserNameLength = (DWORD)-1;
	uc.dwPasswordLength = (DWORD)-1;
	uc.dwUrlPathLength = (DWORD)-1;
	uc.dwExtraInfoLength = (DWORD)-1;
	if (!WinHttpCrackUrl(w.c_str(), 0, 0, &uc))
		return false;
	if (uc.nScheme != INTERNET_SCHEME_HTTPS || uc.nPort != 443 || uc.dwUserNameLength || uc.dwPasswordLength ||
	    uc.dwExtraInfoLength)
		return false;
	return _wcsicmp(host, L"cdn.icu.live") == 0;
#else
	std::string host = base.substr(8, base.find('/', 8) == std::string::npos ? std::string::npos : base.find('/', 8) - 8);
	return strcasecmp(host.c_str(), "cdn.icu.live") == 0;
#endif
}

// ---------------------------------------------------------------------------------------------------------------
// Caché compartida: varias fuentes con la misma clave y la misma parte hacen una sola consulta por ciclo, y ante
// errores (429, 5xx, sin conexión) se espera cada vez más (5 s, 10 s… hasta 60 s, o lo que diga Retry-After).

struct CacheEntry {
	std::timed_mutex fetch; // una fuente consulta; las demás esperan y usan el resultado
	std::mutex m;
	DataMap fields;
	bool has = false;
	uint64_t ok_at = 0, tried_at = 0, blocked_until = 0; // os_gettime_ns
	int backoff_s = 0;
	std::string err;
	bool live = false;   // la parte llega por WebSocket: no se consulta por HTTP ni vence
	bool denied = false; // por WebSocket: la clave no tiene permiso para esta parte
};

static std::mutex cache_lock;
static std::map<std::string, std::shared_ptr<CacheEntry>> cache; // base \n clave \n parte

static std::shared_ptr<CacheEntry> cache_entry(const std::string &base, const std::string &key, const std::string &ep)
{
	std::lock_guard<std::mutex> g(cache_lock);
	auto &e = cache[base + "\n" + key + "\n" + ep];
	if (!e)
		e = std::make_shared<CacheEntry>();
	return e;
}

static void fetch_shared(const std::string &base, const std::string &key, const std::string &ep, int interval_s,
			 std::atomic<HINTERNET> *cancel, const std::atomic<bool> &stop)
{
	auto e = cache_entry(base, key, ep);
	{
		std::lock_guard<std::mutex> g(e->m);
		if (e->live)
			return; // llega por WebSocket
	}
	while (!e->fetch.try_lock_for(std::chrono::milliseconds(100)))
		if (stop)
			return;
	std::lock_guard<std::timed_mutex> f(e->fetch, std::adopt_lock);
	uint64_t now = os_gettime_ns();
	{
		std::lock_guard<std::mutex> g(e->m);
		if (e->tried_at && now - e->tried_at < (uint64_t)interval_s * 900000000ULL)
			return; // otra fuente ya consultó en este ciclo
		if (now < e->blocked_until)
			return;
	}
	int code = 0, retry_after = 0;
	bool is_view = key.compare(0, 5, "view:") == 0;
	std::string body = is_view ? http_get(base + "view/" + key.substr(5) + "?plugin=1&rows=" + ep, "", code, retry_after, cancel)
				   : http_get(base + ep + "?format=vmix", key, code, retry_after, cancel);
	if (stop)
		return; // cancelado al cerrar: no cuenta como error
	DataMap fresh;
	std::lock_guard<std::mutex> g(e->m);
	e->tried_at = now;
	if (code == 200 && parse_row(ep, body, fresh)) {
		e->fields.swap(fresh); // reemplaza todos los campos de la parte: lo que no vino ya no está
		e->has = true;
		e->ok_at = now;
		e->backoff_s = 0;
		e->err.clear();
		return;
	}
	if (code == 200)
		e->err = ep + ": respuesta no válida";
	else if (code == 401) {
		e->err = "La clave no es válida";
		if (!is_view)
			reject_key(key);
	}
	else if (code == 404 && is_view)
		e->err = "La vista no existe o está deshabilitada";
	else if (code == 403)
		e->err = ep + (is_view ? ": la vista no usa esta parte" : ": la clave no tiene permiso para esta parte");
	else if (code == 429)
		e->err = "Demasiadas consultas con esta clave: se espera y se reintenta";
	else
		e->err = ep + ": " + (code ? "error " + std::to_string(code) : "sin conexión");
	int wait = 0;
	if (code == 0 || code == 200 || code == 429 || code >= 500) {
		e->backoff_s = e->backoff_s ? (e->backoff_s * 2 > 60 ? 60 : e->backoff_s * 2) : 5;
		wait = e->backoff_s;
		if (retry_after > wait)
			wait = retry_after > 300 ? 300 : retry_after;
	} else if (code == 401 || code == 403 || code == 404) {
		wait = 30; // no tiene sentido insistir cada pocos segundos
	}
	e->blocked_until = now + (uint64_t)wait * 1000000000ULL;
}

// ---------------------------------------------------------------------------------------------------------------
// Tiempo real por WebSocket (18/12/2026): una conexión por dirección y clave a wss://<host>/ws/live?part=rows&eps=…,
// con la clave en la cabecera X-API-Key. El servidor arma una vez por clave las partes que usan las fuentes que se ven
// y manda cada una solo cuando cambia ({"type":"rows","data":{"channel":{…},"chat":{…}}}): las mismas filas que
// /v1/<parte>?format=vmix. Mientras está conectada, esas partes no se piden por HTTP; si se corta, vuelve el HTTP
// cada pocos segundos hasta que se reconecta.

struct WsConn {
	std::string base, key, id;
	std::set<std::string> eps;
	std::thread th;
	std::atomic<bool> stop{false}, done{false};
	std::atomic<HINTERNET> ses{nullptr}, sock{nullptr};
	std::atomic<uint64_t> last_msg{0};
};

struct WsWant {
	std::string base, key;
	std::set<std::string> eps;
	bool operator==(const WsWant &o) const { return base == o.base && key == o.key && eps == o.eps; }
};

static std::mutex ws_lock;
static std::map<void *, WsWant> ws_wants;                       // fuente que se ve → lo que usa
static std::map<std::string, std::shared_ptr<WsConn>> ws_conns; // base \n clave → conexión
static std::vector<std::shared_ptr<WsConn>> ws_all;             // todas (para esperarlas al cerrar OBS)
static std::atomic<bool> ws_unloading{false};

static void source_poke(void *src); // avisa a una fuente que llegaron datos (definida más abajo)
static void source_view_refresh(void *src); // la vista de la web cambió: hay que pedir su diseño de nuevo

static void ws_close_handles(WsConn &c)
{
	if (HINTERNET h = c.sock.exchange(nullptr))
		net_close(h);
	if (HINTERNET h = c.ses.exchange(nullptr))
		net_close(h);
}

// Conexión cortada: sus partes vuelven al HTTP, salvo las que ya trae la conexión que la reemplazó
static void ws_mark_off(WsConn &c)
{
	std::set<std::string> covered;
	{
		std::lock_guard<std::mutex> g(ws_lock);
		auto it = ws_conns.find(c.id);
		if (it != ws_conns.end() && it->second.get() != &c)
			covered = it->second->eps;
	}
	for (const auto &ep : c.eps) {
		if (covered.count(ep))
			continue;
		auto e = cache_entry(c.base, c.key, ep);
		std::lock_guard<std::mutex> g(e->m);
		e->live = false;
		e->denied = false;
		e->tried_at = 0; // el HTTP toma la posta enseguida
	}
}

static void ws_poke(const WsConn &c)
{
	std::lock_guard<std::mutex> g(ws_lock);
	for (auto &w : ws_wants)
		if (w.second.base == c.base && w.second.key == c.key)
			source_poke(w.first);
}

static void ws_message(WsConn &c, const std::string &msg)
{
	obs_data_t *root = obs_data_create_from_json(msg.c_str());
	if (!root)
		return;
	std::string type = obs_data_get_string(root, "type");
	uint64_t now = os_gettime_ns();
	bool changed = false;
	if (type == "rows") {
		obs_data_t *d = obs_data_get_obj(root, "data");
		for (obs_data_item_t *it = d ? obs_data_first(d) : nullptr; it; obs_data_item_next(&it)) {
			std::string ep = obs_data_item_get_name(it);
			if (!c.eps.count(ep) || obs_data_item_gettype(it) != OBS_DATA_OBJECT)
				continue;
			obs_data_t *row = obs_data_item_get_obj(it);
			DataMap fresh;
			row_to_map(ep, row, fresh);
			obs_data_release(row);
			auto e = cache_entry(c.base, c.key, ep);
			std::lock_guard<std::mutex> g(e->m);
			e->fields.swap(fresh);
			e->has = true;
			e->ok_at = now;
			e->live = true;
			e->denied = false;
			e->backoff_s = 0;
			e->err.clear();
			changed = true;
		}
		obs_data_release(d);
	} else if (type == "layout") {
		// La vista cambió en la web: las fuentes que la muestran vuelven a pedir su diseño
		std::lock_guard<std::mutex> g(ws_lock);
		for (auto &w : ws_wants)
			if (w.second.base == c.base && w.second.key == c.key)
				source_view_refresh(w.first);
	} else if (type == "rows_denied") {
		// La lista de partes son textos sueltos (obs_data no los lee): se buscan en el JSON
		size_t p = msg.find("\"eps\"");
		for (const auto &ep : c.eps)
			if (p != std::string::npos && msg.find("\"" + ep + "\"", p) != std::string::npos) {
				auto e = cache_entry(c.base, c.key, ep);
				std::lock_guard<std::mutex> g(e->m);
				e->denied = true;
				e->live = true; // tampoco se pide por HTTP: daría 403
				e->has = false;
				e->err = ep + ": la clave no tiene permiso para esta parte";
				changed = true;
			}
	}
	obs_data_release(root);
	if (changed)
		ws_poke(c);
}

// Conecta y lee hasta que se corta; devuelve el código de cierre (0 si no llegó a conectarse o se cortó la red)
#ifdef _WIN32
static int ws_session(WsConn &c)
{
	std::wstring wurl = to_wide(c.base);
	URL_COMPONENTS uc = {};
	uc.dwStructSize = sizeof(uc);
	wchar_t host[256] = {};
	uc.lpszHostName = host;
	uc.dwHostNameLength = 256;
	if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &uc))
		return 0;
	std::string list;
	for (const auto &ep : c.eps)
		list += (list.empty() ? "" : ",") + ep;
	// Vista guardada (clave «view:<UUID>»): va en la dirección, sin cabecera de clave
	bool is_view = c.key.compare(0, 5, "view:") == 0;
	std::wstring path = to_wide("/ws/live?part=rows&eps=" + list + (is_view ? "&view=" + c.key.substr(5) : ""));
	HINTERNET ses = WinHttpOpen(L"ICU.Live OBS/1.1", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
				    WINHTTP_NO_PROXY_BYPASS, 0);
	if (!ses)
		return 0;
	c.ses.store(ses);
	if (c.stop) {
		ws_close_handles(c);
		return 0;
	}
	WinHttpSetTimeouts(ses, 5000, 5000, 5000, 0);
	HINTERNET con = WinHttpConnect(ses, host, uc.nPort, 0);
	HINTERNET req = con ? WinHttpOpenRequest(con, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
						 WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
			    : nullptr;
	int code = 0;
	HINTERNET sock = nullptr;
	if (req) {
		DWORD pol = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
		WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &pol, sizeof(pol));
		WinHttpSetOption(req, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
		std::wstring headers = is_view ? L"" : to_wide("X-API-Key: " + c.key + "\r\n");
		if (WinHttpSendRequest(req, headers.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : headers.c_str(),
				       headers.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
		    WinHttpReceiveResponse(req, nullptr)) {
			DWORD st = 0, len = sizeof(st);
			WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
					    WINHTTP_HEADER_NAME_BY_INDEX, &st, &len, WINHTTP_NO_HEADER_INDEX);
			if (st == 101)
				sock = WinHttpWebSocketCompleteUpgrade(req, 0);
		}
		WinHttpCloseHandle(req);
	}
	if (con)
		WinHttpCloseHandle(con);
	if (!sock) {
		ws_close_handles(c);
		return 0;
	}
	c.sock.store(sock);
	if (c.stop) {
		ws_close_handles(c);
		return 0;
	}
	c.last_msg = os_gettime_ns();
	// Ping cada 25 s; sin nada del servidor en 75 s la conexión se da por muerta (una red que se cae sin avisar)
	std::atomic<bool> reading{true};
	std::thread pinger([&] {
		int ticks = 0;
		while (reading && !c.stop) {
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
			if (++ticks % 125 == 0) {
				static const char ping[] = "{\"type\":\"ping\"}";
				HINTERNET s = c.sock.load();
				if (s)
					WinHttpWebSocketSend(s, WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE, (PVOID)ping,
							     (DWORD)strlen(ping));
			}
			if (os_gettime_ns() - c.last_msg > 75ULL * 1000000000ULL) {
				ws_close_handles(c);
				break;
			}
		}
	});
	std::string msg;
	std::vector<char> buf(64 * 1024);
	bool first = true;
	while (!c.stop) {
		DWORD got = 0;
		WINHTTP_WEB_SOCKET_BUFFER_TYPE type;
		HINTERNET s = c.sock.load();
		if (!s || WinHttpWebSocketReceive(s, buf.data(), (DWORD)buf.size(), &got, &type) != NO_ERROR)
			break;
		if (type == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
			USHORT st = 0;
			DWORD rl = 0;
			BYTE reason[128];
			if (WinHttpWebSocketQueryCloseStatus(s, &st, reason, sizeof(reason), &rl) == NO_ERROR)
				code = st;
			break;
		}
		c.last_msg = os_gettime_ns();
		msg.append(buf.data(), got);
		if (msg.size() > 4 * 1024 * 1024)
			break;
		if (type == WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE || type == WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE)
			continue;
		if (first) {
			first = false;
			blog(LOG_INFO, "[ICU.Live] conectado en tiempo real");
		}
		ws_message(c, msg);
		msg.clear();
	}
	reading = false;
	if (pinger.joinable())
		pinger.join();
	ws_close_handles(c);
	return code;
}

#else
static int ws_session(WsConn &c)
{
	std::string host = c.base.substr(8), list;
	host = host.substr(0, host.find('/'));
	for (const auto &ep : c.eps)
		list += (list.empty() ? "" : ",") + ep;
	// Vista guardada (clave «view:<UUID>»): va en la dirección, sin cabecera de clave
	bool is_view = c.key.compare(0, 5, "view:") == 0, first = true;
	HINTERNET h = new NetHandle(); // una referencia de esta función y otra de la conexión, para cortarla desde afuera
	c.ses.store(h);
	int code = 0;
	if (!c.stop)
		code = ws_run_session(host, "/ws/live?part=rows&eps=" + list + (is_view ? "&view=" + c.key.substr(5) : ""),
				      is_view ? "" : c.key, *h, c.stop, [&](const std::string &msg) {
					      if (first)
						      blog(LOG_INFO, "[ICU.Live] conectado en tiempo real");
					      first = false;
					      ws_message(c, msg);
				      });
	ws_close_handles(c);
	net_close(h);
	return code;
}
#endif

static void ws_run(std::shared_ptr<WsConn> c)
{
	int backoff = 0;
	while (!c->stop) {
		int code = ws_session(*c);
		ws_mark_off(*c);
		ws_poke(*c);
		if (c->stop)
			break;
		// 4403: la clave no existe o no tiene JSON habilitado; 4400: pedido inválido. No tiene sentido insistir seguido
		int wait = code == 4403 || code == 4400 ? 300 : (backoff = backoff ? (backoff * 2 > 60 ? 60 : backoff * 2) : 3);
		if (code == 4403)
			blog(LOG_WARNING, "[ICU.Live] el servidor rechazó la clave para tiempo real (¿JSON habilitado?): se sigue por HTTP");
		for (int i = 0; i < wait * 5 && !c->stop; i++)
			std::this_thread::sleep_for(std::chrono::milliseconds(200));
	}
	c->done = true;
}

// Rearma las conexiones según lo que usan las fuentes que se ven: una por dirección y clave, con la unión de sus partes
static void ws_sync()
{
	std::lock_guard<std::mutex> g(ws_lock);
	if (ws_unloading)
		return;
	std::map<std::string, WsWant> want;
	for (auto &w : ws_wants) {
		auto &x = want[w.second.base + "\n" + w.second.key];
		x.base = w.second.base;
		x.key = w.second.key;
		x.eps.insert(w.second.eps.begin(), w.second.eps.end());
	}
	for (auto it = ws_conns.begin(); it != ws_conns.end();) {
		auto f = want.find(it->first);
		if (f == want.end() || f->second.eps != it->second->eps) {
			it->second->stop = true;
			ws_close_handles(*it->second);
			it = ws_conns.erase(it);
		} else
			++it;
	}
	for (auto &w : want) {
		if (ws_conns.count(w.first))
			continue;
		auto c = std::make_shared<WsConn>();
		c->base = w.second.base;
		c->key = w.second.key;
		c->id = w.first;
		c->eps = w.second.eps;
		c->th = std::thread(ws_run, c);
		ws_conns[w.first] = c;
		ws_all.push_back(c);
	}
	// Las que ya terminaron se esperan acá (terminan solas al cortarlas)
	for (auto it = ws_all.begin(); it != ws_all.end();) {
		if ((*it)->done) {
			if ((*it)->th.joinable())
				(*it)->th.join();
			it = ws_all.erase(it);
		} else
			++it;
	}
}

static void ws_want(void *src, const WsWant *w)
{
	{
		std::lock_guard<std::mutex> g(ws_lock);
		auto it = ws_wants.find(src);
		if (!w) {
			if (it == ws_wants.end())
				return;
			ws_wants.erase(it);
		} else {
			if (it != ws_wants.end() && it->second == *w)
				return;
			ws_wants[src] = *w;
		}
	}
	ws_sync();
}

// ---------------------------------------------------------------------------------------------------------------
// Placa

struct Element {
	bool is_text = false, is_image = false, is_shape = false;
	std::string sig; // el elemento tal como vino en el diseño: si no cambia, se conserva lo dibujado
	// Forma (importada de un GT): rect, ellipse o triangle, con degradado y borde opcionales
	std::string kind = "rect";
	std::vector<std::pair<float, uint32_t>> gradient;
	float gx0 = 0.5f, gy0 = 0, gx1 = 0.5f, gy1 = 1;
	uint32_t stroke = 0;
	float stroke_w = 0;
	float crop_l = 0, crop_t = 0, crop_r = 1, crop_b = 1; // parte visible de la forma, en fracciones
	std::string valign = "center", fit = "cover";
	// Imagen: dirección (con marcadores) y si se recorta en círculo
	std::string src;
	bool round = false;
	// Barra: el ancho (o alto) sigue un campo; fill_max es el 100 %
	std::string fill, fill_dir = "x";
	double fill_max = 100;
	float fill_now = -1; // lo que se ve, va llegando de a poco al valor nuevo
	float x = 0, y = 0, w = 0, h = 0;
	uint32_t argb = 0xFFFFFFFF;
	std::string text, font = "Segoe UI", align = "left", show_if;
	std::string group; // atajos: los elementos con el mismo «group» se muestran u ocultan juntos
	// Entrada animada cuando cambia lo que muestra (como en las vistas para superponer): fade, slide, drop, left, right,
	// pop o bounce. En un repetidor solo se anima la primera copia (el mensaje nuevo; los demás solo corren)
	std::string anim;
	uint64_t anim_start = 0;
	int size = 32;
	bool bold = false, wrap = false;
	// Listado del chat: «text» lleva todos los mensajes (campos separados por \x1f y mensajes por \x1e)
	bool is_chat = false, photos = true, newest_top = false;
	uint32_t author_argb = 0xFF3FF29A;
	bool shadow = false; // sombra negra detrás del texto (como el text-shadow de las vistas de la web)
	// Solo textos: lo que se ve, los píxeles dibujados (BGRA) y su textura
	std::string shown;
	bool rendered = false;
	std::vector<uint8_t> pixels;
	bool dirty = false;
	gs_texture_t *tex = nullptr;
	float alpha = -1; // opacidad que se ve (fundido); -1 = todavía no se dibujó
};

static uint32_t parse_color(const char *s, uint32_t def)
{
	if (!s || *s != '#')
		return def;
	std::string h(s + 1);
	if (h.size() == 6)
		h = "FF" + h;
	if (h.size() != 8)
		return def;
	uint32_t v = 0; // from_chars y no strtoul: la de glibc 2.38 no existe en Linux anteriores
	std::from_chars(h.data(), h.data() + h.size(), v, 16);
	return v;
}

static std::string thousands(const std::string &v)
{
	size_t i = 0;
	std::string sign;
	if (!v.empty() && v[0] == '-') {
		sign = "-";
		i = 1;
	}
	std::string digits = v.substr(i);
	if (digits.empty() || digits.find_first_not_of("0123456789") != std::string::npos)
		return v;
	std::string out;
	int n = 0;
	for (size_t k = digits.size(); k-- > 0;) {
		out.insert(out.begin(), digits[k]);
		if (++n % 3 == 0 && k > 0)
			out.insert(out.begin(), '.');
	}
	return sign + out;
}

static bool truthy(const std::string &v)
{
	return !v.empty() && v != "false" && v != "0";
}

// Reemplaza los {parte.campo[:n]}; any_value dice si algún marcador trajo algo
static std::string fill(const std::string &tpl, const DataMap &data, bool &has_marker, bool &any_value)
{
	std::string out;
	has_marker = any_value = false;
	for (size_t i = 0; i < tpl.size();) {
		if (tpl[i] == '{') {
			size_t j = tpl.find('}', i);
			if (j != std::string::npos) {
				std::string key = tpl.substr(i + 1, j - i - 1);
				bool num = false;
				if (key.size() > 2 && key.compare(key.size() - 2, 2, ":n") == 0) {
					num = true;
					key.resize(key.size() - 2);
				}
				if (key.find('.') != std::string::npos) {
					has_marker = true;
					auto it = data.find(key);
					std::string v = it == data.end() ? "" : it->second;
					if (!v.empty())
						any_value = true;
					out += num ? thousands(v) : v;
					i = j + 1;
					continue;
				}
			}
		}
		out += tpl[i++];
	}
	return out;
}

static void collect_endpoints(const std::string &s, std::set<std::string> &eps)
{
	for (size_t i = 0; (i = s.find('{', i)) != std::string::npos; i++) {
		size_t dot = s.find('.', i), end = s.find('}', i);
		if (dot == std::string::npos || end == std::string::npos || dot > end)
			continue;
		size_t from = i + 1;
		if (from < dot && s[from] == '!') // «!parte.campo»: show_if negado
			from++;
		std::string ep = s.substr(from, dot - from);
		// Solo las partes que tiene la API: un diseño ajeno no puede hacer consultas a otras rutas con la clave
		static const std::set<std::string> known = {"channel", "chat", "polls", "tools", "schedule", "participation", "ranking"};
		if (known.count(ep))
			eps.insert(ep);
	}
}

// Datos frecuentes para el elemento suelto: {parte.campo}, nombre que se ve
static const char *SINGLE_FIELDS[][2] = {
	// Los que no llevan llaves no son un texto: cambian el elemento (ver chat_list_layout y block_layout)
	{"chat_list", "Chat: Listado"},
	{"block_top_chatters", "Chat: Los que más comentan (listado)"},
	{"block_chat_watch", "Chat: Búsqueda (listado)"},
	{"block_chat_meter", "Chat: Medidor (barra)"},
	{"block_mood", "Chat: Ánimo (barras)"},
	{"block_poll", "Encuesta: En curso (barras)"},
	{"block_poll_last", "Encuesta: Última, con ganador (barras)"},
	{"block_goal", "Meta: Barra de avance"},
	{"block_featured", "Destacado: Mensaje con foto"},
	{"block_super_chat", "Super Chat: Último (cartel)"},
	{"block_raffle", "Sorteo: Participantes y ganadores"},
	{"block_likes", "Ronda de likes: Contador"},
	{"block_moment", "Segmento: Zócalo"},
	{"block_schedule", "Programación: Ahora y después"},
	{"block_ranking", "Ranking: Listado"},
	{"{channel.channel}", "Canal: nombre"},
	{"{channel.viewers:n}", "Canal: espectadores"},
	{"{channel.likes:n}", "Canal: me gusta"},
	{"{channel.likes_per_hour:n}", "Canal: me gusta por hora"},
	{"{channel.subscribers:n}", "Canal: suscriptores"},
	{"{channel.chat_per_min:n}", "Canal: mensajes por minuto"},
	{"{channel.program}", "Canal: programa"},
	{"{channel.title}", "Canal: título de la transmisión"},
	{"{channel.status_text}", "Canal: estado (En vivo…)"},
	{"{channel.program_peak:n}", "Canal: pico del programa"},
	{"{channel.program_avg:n}", "Canal: promedio del programa"},
	{"{channel.day_peak:n}", "Canal: pico del día"},
	{"{channel.day_avg:n}", "Canal: promedio del día"},
	{"{channel.trend_delta_5m:n}", "Canal: diferencia con hace 5 minutos"},
	{"{channel.trend_delta_10m:n}", "Canal: diferencia con hace 10 minutos"},
	{"{channel.rank_position}", "Canal: puesto"},
	{"{channel.rank_channels}", "Canal: canales en el ranking"},
	{"{channel.rank_share} %", "Canal: share"},
	{"{chat.messages_1_author}", "Chat: autor del último mensaje"},
	{"{chat.messages_1_text}", "Chat: último mensaje"},
	{"{chat.messages_1_time}", "Chat: hora del último mensaje"},
	{"{tools.chat_meter_msgs_min:n}", "Chat: mensajes por minuto (medidor)"},
	{"{tools.chat_meter_msgs_10min_avg:n}", "Chat: promedio de 10 minutos (medidor)"},
	{"{tools.chat_watch_leader_text}", "Búsqueda en el chat: la que va primera"},
	{"{tools.chat_watch_leader_votes:n}", "Búsqueda en el chat: votos de la primera"},
	{"{tools.chat_watch_users:n}", "Búsqueda en el chat: participantes"},
	{"{polls.poll_question}", "Encuesta: pregunta"},
	{"{polls.poll_votes:n}", "Encuesta: votos"},
	{"{polls.poll_status_text}", "Encuesta: estado (Abierta…)"},
	{"{polls.poll_last_question}", "Última encuesta: pregunta"},
	{"{polls.poll_last_winner_text}", "Última encuesta: opción ganadora"},
	{"{polls.poll_last_winner_pct} %", "Última encuesta: porcentaje de la ganadora"},
	{"{polls.poll_last_votes:n}", "Última encuesta: votos"},
	{"{tools.goal_label}", "Meta: nombre"},
	{"{tools.goal_metric_text}", "Meta: qué se mide"},
	{"{tools.goal_current:n}", "Meta: valor actual"},
	{"{tools.goal_target:n}", "Meta: objetivo"},
	{"{tools.goal_remaining:n}", "Meta: cuánto falta"},
	{"{tools.goal_pct} %", "Meta: porcentaje"},
	{"{tools.featured_author}", "Destacado: autor"},
	{"{tools.featured_text}", "Destacado: mensaje"},
	{"{tools.featured_amount}", "Destacado: monto"},
	{"{tools.super_chats_last_author}", "Super Chat: autor del último"},
	{"{tools.super_chats_last_amount:n} {tools.super_chats_last_currency}", "Super Chat: monto del último"},
	{"{tools.super_chats_last_text}", "Super Chat: mensaje del último"},
	{"{tools.super_chats_count_today:n}", "Super Chat: cantidad de hoy"},
	{"{tools.raffle_term}", "Sorteo: palabra"},
	{"{tools.raffle_participants:n}", "Sorteo: participantes"},
	{"{tools.raffle_winners_1_name}", "Sorteo: ganador"},
	{"{tools.raffle_winners_2_name}", "Sorteo: segundo ganador"},
	{"{tools.raffle_winners_3_name}", "Sorteo: tercer ganador"},
	{"{tools.likes_counter_question}", "Ronda de likes: pregunta"},
	{"+{tools.likes_counter_plus:n}", "Ronda de likes: likes sumados"},
	{"{tools.likes_counter_status_text}", "Ronda de likes: estado"},
	{"{tools.moment_label}", "Segmento: nombre"},
	{"{tools.moment_since}", "Segmento: desde qué hora"},
	{"{tools.moment_avg:n}", "Segmento: promedio de espectadores"},
	{"{tools.moment_peak:n}", "Segmento: pico de espectadores"},
	{"{tools.alerts_last_type_text}", "Alerta: la última"},
	{"{schedule.current_program}", "Programación: programa actual"},
	{"{schedule.current_start}", "Programación: inicio del actual"},
	{"{schedule.current_end}", "Programación: fin del actual"},
	{"{schedule.current_minutes_left}", "Programación: minutos que le quedan"},
	{"{schedule.next_program}", "Programación: próximo programa"},
	{"{schedule.next_start}", "Programación: inicio del próximo"},
	{"{participation.unique_chatters:n}", "Participación: usuarios que comentan"},
	{"{participation.messages_per_min}", "Participación: mensajes por minuto"},
	{"{participation.messages_per_1000_viewers}", "Participación: mensajes cada 1.000 espectadores"},
	{"{participation.messages_today:n}", "Participación: mensajes de hoy"},
	{"{participation.top_chatters_1_author}", "Participación: el que más comenta"},
	{"{participation.top_super_chatters_1_author}", "Participación: el que más Super Chats mandó"},
	{"{participation.new_members_today:n}", "Participación: miembros nuevos de hoy"},
	{"{participation.gifted_memberships_today:n}", "Participación: membresías regaladas hoy"},
	{"{participation.mood_positive_pct} %", "Ánimo del chat: positivo"},
	{"{participation.mood_negative_pct} %", "Ánimo del chat: negativo"},
	{"{participation.mood_neutral_pct} %", "Ánimo del chat: neutro"},
	{"{participation.mood_undefined_pct} %", "Ánimo del chat: indefinido"},
	{"{ranking.mine_position}", "Ranking: nuestro puesto"},
	{"{ranking.mine_share} %", "Ranking: nuestro share"},
	{"{ranking.channels_1_channel}", "Ranking: el primero"},
	{"{ranking.mine_above_channel}", "Ranking: el de arriba"},
	{"{ranking.mine_above_difference:n}", "Ranking: diferencia con el de arriba"},
	{"{ranking.mine_below_channel}", "Ranking: el de abajo"},
	{"{ranking.mine_below_difference:n}", "Ranking: diferencia con el de abajo"},
	{"{ranking.live_channels:n}", "Ranking: canales en vivo"},
	{"{ranking.live_viewers:n}", "Ranking: espectadores de todos"},
};

static std::string hex_argb(uint32_t abgr)
{
	// Los colores de OBS vienen como 0xAABBGGRR; el diseño usa #AARRGGBB
	char buf[16];
	snprintf(buf, sizeof(buf), "#%02X%02X%02X%02X", (abgr >> 24) & 0xFF, abgr & 0xFF, (abgr >> 8) & 0xFF,
		 (abgr >> 16) & 0xFF);
	return buf;
}

static bool is_chat_list(obs_data_t *settings)
{
	return strcmp(obs_data_get_string(settings, "mode"), "single") == 0 &&
	       strcmp(obs_data_get_string(settings, "single_field"), "chat_list") == 0;
}

// Elemento suelto gráfico: el listado del chat o uno de los bloques (encuesta, meta, ranking…)
static bool is_block(obs_data_t *settings)
{
	return is_chat_list(settings) || (strcmp(obs_data_get_string(settings, "mode"), "single") == 0 &&
					  strncmp(obs_data_get_string(settings, "single_field"), "block_", 6) == 0);
}

// Elemento suelto «Chat: Listado»: los últimos mensajes que entren en el ancho y el alto elegidos,
// con fondo transparente o de un color con su opacidad
static std::string chat_list_layout(obs_data_t *settings)
{
	int w = (int)obs_data_get_int(settings, "single_w"), h = (int)obs_data_get_int(settings, "single_h");
	w = w < 1 ? 1 : (w > 7680 ? 7680 : w);
	h = h < 1 ? 1 : (h > 4320 ? 4320 : h);
	int pad = (int)obs_data_get_int(settings, "single_pad");
	if (pad * 2 >= w || pad * 2 >= h)
		pad = 0;
	obs_data_t *font = obs_data_get_obj(settings, "single_font");
	std::string face = font ? obs_data_get_string(font, "face") : "";
	int size = font ? (int)obs_data_get_int(font, "size") : 0;
	bool bold = font && (obs_data_get_int(font, "flags") & 1);
	obs_data_release(font);
	int opacity = (int)obs_data_get_int(settings, "chat_bg_opacity");
	opacity = opacity < 0 ? 0 : (opacity > 100 ? 100 : opacity);

	obs_data_t *root = obs_data_create();
	obs_data_set_int(root, "width", w);
	obs_data_set_int(root, "height", h);
	obs_data_array_t *arr = obs_data_array_create();
	if (opacity > 0) {
		uint32_t c = (uint32_t)obs_data_get_int(settings, "chat_bg_color") & 0x00FFFFFF;
		obs_data_t *bg = obs_data_create();
		obs_data_set_string(bg, "type", "rect");
		obs_data_set_int(bg, "w", w);
		obs_data_set_int(bg, "h", h);
		obs_data_set_string(bg, "color", hex_argb(c | ((uint32_t)(opacity * 255 / 100) << 24)).c_str());
		obs_data_array_push_back(arr, bg);
		obs_data_release(bg);
	}
	obs_data_t *l = obs_data_create();
	obs_data_set_string(l, "type", "chat");
	obs_data_set_int(l, "x", pad);
	// El margen va a los costados y del lado del mensaje nuevo; del otro, la lista llega hasta el borde
	bool newest_top = strcmp(obs_data_get_string(settings, "chat_newest"), "top") == 0;
	obs_data_set_int(l, "y", newest_top ? pad : 0);
	obs_data_set_int(l, "w", w - pad * 2);
	obs_data_set_int(l, "h", h - pad);
	obs_data_set_string(l, "font", face.empty() ? "Segoe UI" : face.c_str());
	obs_data_set_int(l, "size", size > 0 ? size : 28);
	obs_data_set_bool(l, "bold", bold);
	obs_data_set_string(l, "color", hex_argb((uint32_t)obs_data_get_int(settings, "single_color")).c_str());
	obs_data_set_string(l, "author_color", hex_argb((uint32_t)obs_data_get_int(settings, "chat_author_color")).c_str());
	obs_data_set_bool(l, "photos", obs_data_get_bool(settings, "chat_photos"));
	obs_data_set_string(l, "newest", obs_data_get_string(settings, "chat_newest"));
	obs_data_set_bool(l, "shadow", opacity == 0); // sin fondo, la sombra lo hace legible sobre el video
	obs_data_array_push_back(arr, l);
	obs_data_release(l);
	obs_data_set_array(root, "elements", arr);
	obs_data_array_release(arr);
	std::string json = obs_data_get_json(root);
	obs_data_release(root);
	return json;
}

// Bloques del elemento suelto: los mismos que las vistas
// de la web, estirables como el listado del chat. La letra es siempre la elegida; con más alto entran más renglones.
struct BlockBuilder {
	obs_data_array_t *arr = obs_data_array_create();
	std::string face, color, accent;
	int size = 28;
	bool bold = false, shadow = false;

	obs_data_t *add(const char *type, int x, int y, int w, int h, const std::string &argb, const std::string &sif)
	{
		obs_data_t *o = obs_data_create();
		obs_data_set_string(o, "type", type);
		obs_data_set_int(o, "x", x);
		obs_data_set_int(o, "y", y);
		obs_data_set_int(o, "w", w < 1 ? 1 : w);
		obs_data_set_int(o, "h", h < 1 ? 1 : h);
		obs_data_set_string(o, "color", argb.c_str());
		obs_data_set_string(o, "show_if", sif.c_str());
		obs_data_array_push_back(arr, o);
		obs_data_release(o); // queda en la lista
		return o;
	}
	void rect(int x, int y, int w, int h, const std::string &argb, const std::string &fill = "", const std::string &sif = "")
	{
		obs_data_t *o = add("rect", x, y, w, h, argb, sif);
		if (!fill.empty())
			obs_data_set_string(o, "fill", fill.c_str());
	}
	void text(int x, int y, int w, int h, const std::string &txt, float scale = 1, const char *align = "left",
		  bool strong = false, bool use_accent = false, const std::string &sif = "", bool wrap = false)
	{
		obs_data_t *o = add("text", x, y, w, h, use_accent ? accent : color, sif);
		obs_data_set_string(o, "text", txt.c_str());
		obs_data_set_string(o, "font", face.c_str());
		obs_data_set_int(o, "size", (int)(size * scale + 0.5f));
		obs_data_set_bool(o, "bold", bold || strong);
		obs_data_set_bool(o, "shadow", shadow);
		obs_data_set_bool(o, "wrap", wrap);
		obs_data_set_string(o, "align", align);
		obs_data_set_string(o, "valign", wrap ? "top" : "center");
	}
	// Renglón con barra detrás: rótulo a la izquierda y valor a la derecha
	void bar(int x, int y, int w, int h, const std::string &label, const std::string &value, const std::string &fill,
		 const std::string &sif)
	{
		int in = size * 2 / 5;
		rect(x, y, w, h, "#33FFFFFF", "", sif);
		rect(x, y, w, h, "#80" + accent.substr(3), fill, sif);
		text(x + in, y, w * 7 / 10 - in, h, label, 1, "left", false, false, sif);
		text(x + w * 7 / 10, y, w * 3 / 10 - in, h, value, 1, "right", true, false, sif);
	}
};

static std::string block_layout(obs_data_t *settings)
{
	std::string kind = obs_data_get_string(settings, "single_field") + 6;
	int w = (int)obs_data_get_int(settings, "single_w"), h = (int)obs_data_get_int(settings, "single_h");
	w = w < 1 ? 1 : (w > 7680 ? 7680 : w);
	h = h < 1 ? 1 : (h > 4320 ? 4320 : h);
	int pad = (int)obs_data_get_int(settings, "single_pad");
	if (pad * 2 >= w || pad * 2 >= h)
		pad = 0;
	BlockBuilder b;
	obs_data_t *font = obs_data_get_obj(settings, "single_font");
	b.face = font ? obs_data_get_string(font, "face") : "";
	if (b.face.empty())
		b.face = "Segoe UI";
	int size = font ? (int)obs_data_get_int(font, "size") : 0;
	b.size = size > 0 ? size : 28;
	b.bold = font && (obs_data_get_int(font, "flags") & 1);
	obs_data_release(font);
	b.color = hex_argb((uint32_t)obs_data_get_int(settings, "single_color"));
	b.accent = hex_argb((uint32_t)obs_data_get_int(settings, "chat_author_color") | 0xFF000000);
	int opacity = (int)obs_data_get_int(settings, "chat_bg_opacity");
	opacity = opacity < 0 ? 0 : (opacity > 100 ? 100 : opacity);
	b.shadow = opacity == 0;
	if (opacity > 0) {
		uint32_t c = (uint32_t)obs_data_get_int(settings, "chat_bg_color") & 0x00FFFFFF;
		b.rect(0, 0, w, h, hex_argb(c | ((uint32_t)(opacity * 255 / 100) << 24)));
	}
	const int x = pad, iw = w - pad * 2, bottom = h - pad;
	const int line = b.size * 14 / 10, row = b.size * 16 / 10, gap = b.size * 3 / 10 < 1 ? 1 : b.size * 3 / 10;
	int y = pad;
	std::string sif;
	// Cuántos renglones enteros entran en lo que queda de alto
	auto rows = [&](int step, int most) {
		int n = (bottom - y + gap) / step;
		return n < 1 ? 1 : (n > most ? most : n);
	};
	if (kind == "poll" || kind == "poll_last") {
		std::string p = kind == "poll" ? "polls.poll_" : "polls.poll_last_";
		sif = p + "active";
		b.text(x, y, iw, line * 2, "{" + p + "question}", 1, "left", true, false, "", true);
		y += line * 2 + gap;
		int foot = kind == "poll" ? line : line + gap;
		int n = (bottom - foot - y) / (row + gap);
		n = n < 1 ? 1 : (n > 4 ? 4 : n);
		for (int i = 1; i <= n; i++, y += row + gap) {
			std::string o = p + "options_" + std::to_string(i) + "_";
			b.bar(x, y, iw, row, "{" + o + "text}", "{" + o + "pct} %", o + "pct", o + "active");
		}
		if (kind == "poll")
			b.text(x, y, iw, line, "{polls.poll_votes:n} votos", 0.8f);
		else
			b.text(x, y, iw, line, "Ganó: {polls.poll_last_winner_text} ({polls.poll_last_winner_pct} %)", 1, "left",
			       true, true);
	} else if (kind == "goal") {
		sif = "tools.goal_active";
		b.text(x, y, iw, line, "{tools.goal_label}", 1, "left", true, false, "tools.goal_label");
		b.text(x, y, iw, line, "{tools.goal_metric_text}", 1, "left", true, false, "!tools.goal_label");
		y += line + gap;
		int bh = bottom - y - line - gap;
		if (bh < row)
			bh = row;
		b.rect(x, y, iw, bh, "#33FFFFFF");
		b.rect(x, y, iw, bh, b.accent, "tools.goal_pct");
		y += bh + gap;
		b.text(x, y, iw * 7 / 10, line, "{tools.goal_current:n} de {tools.goal_target:n}");
		b.text(x + iw * 7 / 10, y, iw * 3 / 10, line, "{tools.goal_pct} %", 1, "right", true);
	} else if (kind == "featured") {
		sif = "tools.featured_active";
		int side = b.size * 5 / 2;
		if (side > iw / 3)
			side = iw / 3;
		obs_data_t *im = b.add("image", x, y, side, side, "#FFFFFFFF", "tools.featured_photo");
		obs_data_set_string(im, "src", "{tools.featured_photo}");
		obs_data_set_bool(im, "round", true);
		int tx = x + side + gap * 2, tw = iw - side - gap * 2;
		b.text(tx, y, tw * 7 / 10, line, "{tools.featured_author}", 1, "left", true, true);
		b.text(tx + tw * 7 / 10, y, tw * 3 / 10, line, "{tools.featured_amount}", 1, "right", true);
		y += line;
		b.text(tx, y, tw, bottom - y, "{tools.featured_text}", 1, "left", false, false, "", true);
	} else if (kind == "super_chat") {
		sif = "tools.super_chats_last_active";
		b.text(x, y, iw * 6 / 10, line, "{tools.super_chats_last_author}", 1, "left", true, true);
		b.text(x + iw * 6 / 10, y, iw * 4 / 10, line, "{tools.super_chats_last_amount:n} {tools.super_chats_last_currency}", 1,
		       "right", true);
		y += line;
		b.text(x, y, iw, bottom - y, "{tools.super_chats_last_text}", 1, "left", false, false, "", true);
	} else if (kind == "raffle") {
		sif = "tools.raffle_active";
		b.text(x, y, iw, line, "Sorteo «{tools.raffle_term}»", 1, "left", true, true);
		y += line;
		b.text(x, y, iw, line, "{tools.raffle_participants:n} participantes", 0.8f);
		y += line + gap;
		for (int i = 1, n = rows(row, 5); i <= n; i++, y += row) {
			std::string g = "tools.raffle_winners_" + std::to_string(i) + "_";
			b.text(x, y, iw, row, "🏆 {" + g + "name}", 1.1f, "left", true, false, g + "active");
		}
	} else if (kind == "likes") {
		sif = "tools.likes_counter_active";
		b.text(x, y, iw, line, "{tools.likes_counter_question}", 1, "left", false, false, "tools.likes_counter_question");
		y += line;
		b.text(x, y, iw, bottom - y - line, "+{tools.likes_counter_plus:n} likes", 2, "left", true, true);
		b.text(x, bottom - line, iw, line, "{tools.likes_counter_status_text}", 0.8f);
	} else if (kind == "moment") {
		sif = "tools.moment_active";
		int side = b.size / 4 < 3 ? 3 : b.size / 4;
		b.rect(0, 0, side, h, b.accent);
		b.text(x + side, y, iw - side, bottom - y - line, "{tools.moment_label}", 1.3f, "left", true);
		b.text(x + side, bottom - line, iw - side, line, "Desde las {tools.moment_since}", 0.8f);
	} else if (kind == "chat_meter") {
		sif = "tools.chat_meter_active";
		b.text(x, y, iw, line, "{tools.chat_meter_msgs_min:n} mensajes por minuto", 1, "left", true);
		y += line + gap;
		int bh = bottom - y - line - gap;
		if (bh < row)
			bh = row;
		b.rect(x, y, iw, bh, "#33FFFFFF");
		b.rect(x, y, iw, bh, b.accent, "tools.chat_meter_level");
		b.rect(x + iw / 2 - 1, y, 2, bh, "#CCFFFFFF"); // el promedio de 10 minutos
		y += bh + gap;
		b.text(x, y, iw, line, "Promedio de 10 minutos: {tools.chat_meter_msgs_10min_avg:n}", 0.8f);
	} else if (kind == "mood") {
		sif = "participation.mood_messages";
		b.text(x, y, iw, line, "Ánimo del chat", 1, "left", true, true);
		y += line + gap;
		static const char *moods[][2] = {
			{"positive", "Positivo"}, {"negative", "Negativo"}, {"neutral", "Neutro"}, {"undefined", "Indefinido"}};
		for (int i = 0, n = rows(row + gap, 4); i < n; i++, y += row + gap) {
			std::string f = std::string("participation.mood_") + moods[i][0] + "_pct";
			b.bar(x, y, iw, row, moods[i][1], "{" + f + "} %", f, "");
		}
	} else if (kind == "ranking") {
		sif = "ranking.live_channels";
		for (int i = 1, n = rows(row + gap, 10); i <= n; i++, y += row + gap) {
			std::string c = "ranking.channels_" + std::to_string(i) + "_";
			int num = b.size * 9 / 5;
			b.rect(x, y, iw, row, "#80" + b.accent.substr(3), "", c + "mine"); // el canal propio
			b.text(x, y, num, row, "{" + c + "position}", 1, "center", true, true, c + "channel");
			b.text(x + num, y, iw * 7 / 10 - num, row, "{" + c + "channel}", 1, "left", false, false, c + "channel");
			b.text(x + iw * 7 / 10, y, iw * 3 / 10 - gap, row, "{" + c + "viewers:n}", 1, "right", true, false, c + "viewers");
		}
	} else if (kind == "top_chatters") {
		sif = "participation.top_chatters_1_active";
		b.text(x, y, iw, line, "Los que más comentan", 1, "left", true, true);
		y += line + gap;
		for (int i = 1, n = rows(row, 5); i <= n; i++, y += row) {
			std::string c = "participation.top_chatters_" + std::to_string(i) + "_";
			b.text(x, y, iw * 3 / 4, row, std::to_string(i) + ". {" + c + "author}", 1, "left", false, false, c + "active");
			b.text(x + iw * 3 / 4, y, iw / 4, row, "{" + c + "messages:n}", 1, "right", true, false, c + "active");
		}
	} else if (kind == "chat_watch") {
		sif = "tools.chat_watch_active";
		for (int i = 1, n = rows(row, 10); i <= n; i++, y += row) {
			std::string c = "tools.chat_watch_terms_" + std::to_string(i) + "_";
			b.text(x, y, iw * 7 / 10, row, "{" + c + "text}", 1, "left", false, false, c + "active");
			b.text(x + iw * 7 / 10, y, iw * 3 / 10, row, "{" + c + "votes:n}", 1, "right", true, true, c + "active");
		}
	} else if (kind == "schedule") {
		int half = (bottom - y) / 2;
		b.text(x, y, iw, line, "Ahora · hasta las {schedule.current_end}", 0.7f, "left", false, true, "schedule.current_end");
		b.text(x, y, iw, line, "Ahora", 0.7f, "left", false, true, "!schedule.current_end");
		b.text(x, y + line, iw, half - line, "{schedule.current_program}", 1, "left", true);
		y += half;
		b.text(x, y, iw, line, "Después · {schedule.next_start}", 0.7f, "left", false, true);
		b.text(x, y + line, iw, half - line, "{schedule.next_program}", 1, "left", true);
	}
	obs_data_t *root = obs_data_create();
	obs_data_set_int(root, "width", w);
	obs_data_set_int(root, "height", h);
	obs_data_set_string(root, "show_if", sif.c_str());
	obs_data_set_array(root, "elements", b.arr);
	obs_data_array_release(b.arr);
	std::string json = obs_data_get_json(root);
	obs_data_release(root);
	return json;
}

// Tamaño con el que arranca cada bloque: ancho, alto y letra
static void block_size(const std::string &field, int &w, int &h, int &size)
{
	static const std::map<std::string, std::array<int, 3>> sizes = {
		{"chat_list", {600, 800, 28}},         {"block_poll", {800, 420, 32}},      {"block_poll_last", {800, 430, 32}},
		{"block_goal", {800, 190, 32}},        {"block_featured", {900, 200, 32}},  {"block_super_chat", {800, 200, 32}},
		{"block_raffle", {600, 380, 32}},      {"block_likes", {600, 210, 32}},     {"block_moment", {800, 140, 36}},
		{"block_chat_meter", {700, 190, 32}},  {"block_mood", {600, 330, 32}},      {"block_ranking", {700, 640, 30}},
		{"block_top_chatters", {600, 330, 30}}, {"block_chat_watch", {600, 300, 32}}, {"block_schedule", {800, 230, 34}}};
	auto it = sizes.find(field);
	if (it == sizes.end())
		return;
	w = it->second[0];
	h = it->second[1];
	size = it->second[2];
}

// Arma el diseño de un elemento suelto: un texto (y un fondo si tiene color) del tamaño elegido
static std::string single_layout(obs_data_t *settings)
{
	if (is_chat_list(settings))
		return chat_list_layout(settings);
	if (is_block(settings))
		return block_layout(settings);
	int w = (int)obs_data_get_int(settings, "single_w"), h = (int)obs_data_get_int(settings, "single_h");
	w = w < 1 ? 1 : (w > 7680 ? 7680 : w);
	h = h < 1 ? 1 : (h > 4320 ? 4320 : h);
	obs_data_t *font = obs_data_get_obj(settings, "single_font");
	std::string face = font ? obs_data_get_string(font, "face") : "";
	int size = font ? (int)obs_data_get_int(font, "size") : 0;
	bool bold = font && (obs_data_get_int(font, "flags") & 1);
	obs_data_release(font);

	obs_data_t *root = obs_data_create();
	obs_data_set_int(root, "width", w);
	obs_data_set_int(root, "height", h);
	obs_data_set_string(root, "show_if", obs_data_get_string(settings, "single_show_if"));
	obs_data_array_t *arr = obs_data_array_create();
	uint32_t bg = (uint32_t)obs_data_get_int(settings, "single_bg");
	if (bg >> 24) {
		obs_data_t *r = obs_data_create();
		obs_data_set_string(r, "type", "rect");
		obs_data_set_int(r, "w", w);
		obs_data_set_int(r, "h", h);
		obs_data_set_string(r, "color", hex_argb(bg).c_str());
		obs_data_array_push_back(arr, r);
		obs_data_release(r);
	}
	int pad = (int)obs_data_get_int(settings, "single_pad");
	if (pad * 2 >= w)
		pad = 0;
	// Título encima del dato, como en las vistas: más chico y un poco transparente
	std::string title = obs_data_get_string(settings, "single_title");
	int fsize = size > 0 ? size : 48, top = 0;
	if (!title.empty()) {
		int ts = fsize * 45 / 100 < 8 ? 8 : fsize * 45 / 100;
		top = ts * 3 / 2;
		if (top >= h)
			top = 0;
		obs_data_t *lt = obs_data_create();
		obs_data_set_string(lt, "type", "text");
		obs_data_set_int(lt, "x", pad);
		obs_data_set_int(lt, "w", w - pad * 2);
		obs_data_set_int(lt, "h", top ? top : h);
		obs_data_set_string(lt, "text", title.c_str());
		obs_data_set_string(lt, "font", face.empty() ? "Segoe UI" : face.c_str());
		obs_data_set_int(lt, "size", ts);
		obs_data_set_string(lt, "align", obs_data_get_string(settings, "single_align"));
		uint32_t tc = (uint32_t)obs_data_get_int(settings, "single_color");
		obs_data_set_string(lt, "color", hex_argb((tc & 0x00FFFFFF) | ((uint32_t)(((tc >> 24) & 0xFF) * 0.7f) << 24)).c_str());
		obs_data_array_push_back(arr, lt);
		obs_data_release(lt);
	}
	obs_data_t *t = obs_data_create();
	obs_data_set_string(t, "type", "text");
	obs_data_set_int(t, "x", pad);
	obs_data_set_int(t, "y", top);
	obs_data_set_int(t, "w", w - pad * 2);
	obs_data_set_int(t, "h", h - top);
	obs_data_set_string(t, "anim", obs_data_get_string(settings, "single_anim"));
	obs_data_set_string(t, "text", obs_data_get_string(settings, "single_text"));
	obs_data_set_string(t, "font", face.empty() ? "Segoe UI" : face.c_str());
	obs_data_set_int(t, "size", size > 0 ? size : 48);
	obs_data_set_bool(t, "bold", bold);
	obs_data_set_bool(t, "wrap", obs_data_get_bool(settings, "single_wrap"));
	obs_data_set_string(t, "align", obs_data_get_string(settings, "single_align"));
	obs_data_set_string(t, "color", hex_argb((uint32_t)obs_data_get_int(settings, "single_color")).c_str());
	obs_data_array_push_back(arr, t);
	obs_data_release(t);
	obs_data_set_array(root, "elements", arr);
	obs_data_array_release(arr);
	std::string json = obs_data_get_json(root);
	obs_data_release(root);
	return json;
}

#ifdef _WIN32
// Dibuja un texto con DirectWrite en un mapa de bits BGRA (alfa sin premultiplicar), del tamaño del elemento
// Emoji propio de YouTube dentro de un texto («:face-green-smiling:»): se dibuja su imagen en el renglón
struct EmojiImg {
	std::wstring code;
	std::vector<BYTE> bytes;
};

// Objeto en línea de DirectWrite: ocupa un cuadrado del alto de la letra y dibuja la imagen en el mismo destino
class EmojiInline : public IDWriteInlineObject {
	LONG refs = 1;
	ID2D1RenderTarget *rt;
	Microsoft::WRL::ComPtr<ID2D1Bitmap> bmp;
	float side;

public:
	EmojiInline(ID2D1RenderTarget *target, ID2D1Bitmap *bitmap, float size) : rt(target), bmp(bitmap), side(size) {}
	virtual ~EmojiInline() = default;
	HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void **out) override
	{
		if (id == __uuidof(IUnknown) || id == __uuidof(IDWriteInlineObject)) {
			*out = static_cast<IDWriteInlineObject *>(this);
			AddRef();
			return S_OK;
		}
		*out = nullptr;
		return E_NOINTERFACE;
	}
	ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&refs); }
	ULONG STDMETHODCALLTYPE Release() override
	{
		LONG n = InterlockedDecrement(&refs);
		if (!n)
			delete this;
		return (ULONG)n;
	}
	HRESULT STDMETHODCALLTYPE Draw(void *, IDWriteTextRenderer *, FLOAT x, FLOAT y, BOOL, BOOL, IUnknown *) override
	{
		rt->DrawBitmap(bmp.Get(), D2D1::RectF(x, y, x + side, y + side), 1.0f,
			       D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetMetrics(DWRITE_INLINE_OBJECT_METRICS *m) override
	{
		m->width = side;
		m->height = side;
		m->baseline = side * 0.82f;
		m->supportsSideways = FALSE;
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetOverhangMetrics(DWRITE_OVERHANG_METRICS *m) override
	{
		*m = {0, 0, 0, 0};
		return S_OK;
	}
	HRESULT STDMETHODCALLTYPE GetBreakConditions(DWRITE_BREAK_CONDITION *before, DWRITE_BREAK_CONDITION *after) override
	{
		*before = *after = DWRITE_BREAK_CONDITION_NEUTRAL;
		return S_OK;
	}
};

struct TextRenderer {
	Microsoft::WRL::ComPtr<ID2D1Factory> d2d;
	Microsoft::WRL::ComPtr<IDWriteFactory> dwrite;
	Microsoft::WRL::ComPtr<IWICImagingFactory> wic;
	bool ok = false;

	TextRenderer()
	{
		ok = SUCCEEDED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d.GetAddressOf())) &&
		     SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
						   reinterpret_cast<IUnknown **>(dwrite.GetAddressOf()))) &&
		     SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
						IID_PPV_ARGS(wic.GetAddressOf())));
	}

	// Imagen de un emoji como mapa de bits de Direct2D para ese destino
	Microsoft::WRL::ComPtr<ID2D1Bitmap> emoji_bitmap(ID2D1RenderTarget *rt, const std::vector<BYTE> &bytes)
	{
		Microsoft::WRL::ComPtr<ID2D1Bitmap> out;
		if (bytes.empty())
			return out;
		Microsoft::WRL::ComPtr<IStream> st;
		st.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
		Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
		Microsoft::WRL::ComPtr<IWICFormatConverter> cc;
		if (!st ||
		    FAILED(wic->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
							dec.GetAddressOf())) ||
		    FAILED(dec->GetFrame(0, frame.GetAddressOf())) || FAILED(wic->CreateFormatConverter(cc.GetAddressOf())) ||
		    FAILED(cc->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
					  WICBitmapPaletteTypeCustom)))
			return out;
		UINT iw = 0, ih = 0;
		cc->GetSize(&iw, &ih);
		if (!iw || !ih || iw > 1024 || ih > 1024)
			return out;
		rt->CreateBitmapFromWicBitmap(cc.Get(), nullptr, out.GetAddressOf());
		return out;
	}

	bool draw(const Element &e, const std::string &text, std::vector<uint8_t> &out,
		  const std::vector<EmojiImg> *emojis = nullptr)
	{
		UINT w = (UINT)e.w, h = (UINT)e.h;
		if (!ok || !w || !h)
			return false;
		Microsoft::WRL::ComPtr<IWICBitmap> bmp;
		if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.GetAddressOf())))
			return false;
		D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
			D2D1_RENDER_TARGET_TYPE_SOFTWARE,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
		Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
		if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, rt.GetAddressOf())))
			return false;
		std::wstring wtext = to_wide(text);
		// Dónde va cada emoji y su imagen (los que no cargan quedan como texto)
		struct EmojiAt {
			UINT32 pos, len;
			ID2D1Bitmap *bmp;
		};
		std::vector<Microsoft::WRL::ComPtr<ID2D1Bitmap>> bitmaps;
		std::vector<EmojiAt> spots;
		if (emojis) {
			for (auto &em : *emojis) {
				if (em.code.empty() || wtext.find(em.code) == std::wstring::npos)
					continue;
				auto b = emoji_bitmap(rt.Get(), em.bytes);
				if (!b)
					continue;
				bitmaps.push_back(b);
				for (size_t at = wtext.find(em.code); at != std::wstring::npos && spots.size() < 200;
				     at = wtext.find(em.code, at + em.code.size()))
					spots.push_back({(UINT32)at, (UINT32)em.code.size(), b.Get()});
			}
		}
		// Si el texto no entra en la caja, se achica la letra hasta que entre (nunca se corta)
		Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
		float size = (float)e.size;
		for (int tries = 0; tries < 6; tries++) {
			Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
			std::wstring face = to_wide(e.font);
			if (FAILED(dwrite->CreateTextFormat(face.c_str(), nullptr,
							    e.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
							    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"es-ar",
							    fmt.GetAddressOf())))
				return false;
			fmt->SetTextAlignment(e.align == "right"    ? DWRITE_TEXT_ALIGNMENT_TRAILING
					      : e.align == "center" ? DWRITE_TEXT_ALIGNMENT_CENTER
								    : DWRITE_TEXT_ALIGNMENT_LEADING);
			fmt->SetParagraphAlignment(e.valign == "top"      ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR
						   : e.valign == "bottom" ? DWRITE_PARAGRAPH_ALIGNMENT_FAR
									  : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
			fmt->SetWordWrapping(e.wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
			layout.Reset();
			if (FAILED(dwrite->CreateTextLayout(wtext.c_str(), (UINT32)wtext.size(), fmt.Get(), (float)w,
							    (float)h, layout.GetAddressOf())))
				return false;
			for (auto &sp : spots) {
				IDWriteInlineObject *io = new EmojiInline(rt.Get(), sp.bmp, size * 1.15f);
				layout->SetInlineObject(io, {sp.pos, sp.len});
				io->Release();
			}
			DWRITE_TEXT_METRICS m;
			if (FAILED(layout->GetMetrics(&m)))
				break;
			float fx = m.widthIncludingTrailingWhitespace > w ? w / m.widthIncludingTrailingWhitespace : 1.0f;
			float fy = m.height > h ? h / m.height : 1.0f;
			float f = fx < fy ? fx : fy;
			if (f >= 1.0f || size <= 8.0f)
				break;
			size = size * f * 0.98f;
			if (size < 8.0f)
				size = 8.0f;
		}
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush;
		D2D1_COLOR_F c = {((e.argb >> 16) & 0xFF) / 255.0f, ((e.argb >> 8) & 0xFF) / 255.0f, (e.argb & 0xFF) / 255.0f,
				  ((e.argb >> 24) & 0xFF) / 255.0f};
		rt->CreateSolidColorBrush(c, brush.GetAddressOf());
		rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
		rt->BeginDraw();
		rt->Clear(D2D1::ColorF(0, 0, 0, 0));
		if (e.shadow) {
			// Sombra: el mismo texto en negro, corrido hacia abajo (los emojis como imagen no llevan sombra)
			Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> sb;
			rt->CreateSolidColorBrush(D2D1::ColorF(0, 0, 0, 0.75f * c.a), sb.GetAddressOf());
			float off = size / 20.0f < 1.0f ? 1.0f : size / 20.0f;
			if (spots.empty())
				rt->DrawTextLayout(D2D1::Point2F(off * 0.5f, off), layout.Get(), sb.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
		}
		// ENABLE_COLOR_FONT: emojis de color; DirectWrite busca solo otra fuente para lo que no tenga la elegida
		rt->DrawTextLayout(D2D1::Point2F(0, 0), layout.Get(), brush.Get(),
				   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
		if (FAILED(rt->EndDraw()))
			return false;
		WICRect r = {0, 0, (INT)w, (INT)h};
		out.assign((size_t)w * h * 4, 0);
		if (FAILED(bmp->CopyPixels(&r, w * 4, (UINT)out.size(), out.data())))
			return false;
		// Queda con alfa premultiplicado: se dibuja con ONE / INVSRCALPHA
		return true;
	}

	struct ChatRow {
		std::wstring author, text, amount;
		std::vector<BYTE> photo;
	};

	// Listado del chat: desde el mensaje más nuevo hasta llenar el alto; cada uno ocupa los renglones
	// que necesite en el ancho disponible
	bool draw_chat(const Element &e, const std::vector<ChatRow> &rows, std::vector<uint8_t> &out,
		       const std::vector<EmojiImg> &emojis)
	{
		UINT w = (UINT)e.w, h = (UINT)e.h;
		if (!ok || !w || !h)
			return false;
		Microsoft::WRL::ComPtr<IWICBitmap> bmp;
		if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.GetAddressOf())))
			return false;
		Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
		if (FAILED(d2d->CreateWicBitmapRenderTarget(
			    bmp.Get(),
			    D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
							 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
									   D2D1_ALPHA_MODE_PREMULTIPLIED),
							 96.0f, 96.0f),
			    rt.GetAddressOf())))
			return false;
		float size = (float)e.size, gap = size * 0.45f, side = e.photos ? size * 1.5f : 0;
		float left = e.photos ? side + size * 0.45f : 0;
		if (left > w * 0.5f) // caja muy angosta: sin fotos
			left = side = 0;
		Microsoft::WRL::ComPtr<IDWriteTextFormat> fmt;
		if (FAILED(dwrite->CreateTextFormat(to_wide(e.font).c_str(), nullptr,
						    e.bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
						    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size, L"es-ar",
						    fmt.GetAddressOf())))
			return false;
		// Una palabra más larga que el renglón (un enlace) también se parte: nada queda afuera de la caja
		fmt->SetWordWrapping(DWRITE_WORD_WRAPPING_EMERGENCY_BREAK);
		auto brush = [&](uint32_t argb) {
			Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> b;
			rt->CreateSolidColorBrush(D2D1::ColorF(((argb >> 16) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f,
							       (argb & 0xFF) / 255.0f, ((argb >> 24) & 0xFF) / 255.0f),
						  b.GetAddressOf());
			return b;
		};
		auto text_b = brush(e.argb), author_b = brush(e.author_argb), shadow_b = brush(0xBF000000);
		std::vector<std::pair<std::wstring, Microsoft::WRL::ComPtr<ID2D1Bitmap>>> pics;
		for (auto &em : emojis)
			if (auto b = emoji_bitmap(rt.Get(), em.bytes))
				pics.push_back({em.code, b});
		rt->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
		rt->BeginDraw();
		rt->Clear(D2D1::ColorF(0, 0, 0, 0));
		float used = 0;
		bool first = true;
		for (auto &row : rows) {
			std::wstring head = row.author + (row.amount.empty() ? L"" : L" · " + row.amount);
			std::wstring all = head + (row.text.empty() ? L"" : L"  " + row.text);
			auto make = [&](bool plain) {
				Microsoft::WRL::ComPtr<IDWriteTextLayout> l;
				if (FAILED(dwrite->CreateTextLayout(all.c_str(), (UINT32)all.size(), fmt.Get(), (float)w - left,
								    100000.0f, l.GetAddressOf())))
					return l;
				l->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {0, (UINT32)head.size()});
				if (!plain)
					l->SetDrawingEffect(author_b.Get(), {0, (UINT32)head.size()});
				for (auto &pic : pics)
					for (size_t at = all.find(pic.first, head.size()); at != std::wstring::npos;
					     at = all.find(pic.first, at + pic.first.size())) {
						IDWriteInlineObject *io = new EmojiInline(rt.Get(), pic.second.Get(), size * 1.15f);
						l->SetInlineObject(io, {(UINT32)at, (UINT32)pic.first.size()});
						io->Release();
					}
				return l;
			};
			auto lay = make(false);
			DWRITE_TEXT_METRICS m;
			if (!lay || FAILED(lay->GetMetrics(&m)))
				continue;
			float rh = m.height > side ? m.height : side;
			// Se llena hasta el borde: el mensaje más viejo queda cortado ahí, sin dejar un hueco
			if (!first && used + gap >= h)
				break;
			float y0 = used + (first ? 0 : gap);
			float y = e.newest_top ? y0 : (float)h - y0 - rh;
			if (first && rh > h)
				y = 0;
			used = y0 + rh;
			first = false;
			float ty = y + (rh > m.height ? (rh - m.height) / 2 : 0);
			if (side > 0) {
				D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F(side / 2, y + side / 2), side / 2, side / 2);
				auto ph = emoji_bitmap(rt.Get(), row.photo);
				Microsoft::WRL::ComPtr<ID2D1BitmapBrush> pb;
				if (ph && SUCCEEDED(rt->CreateBitmapBrush(ph.Get(), pb.GetAddressOf()))) {
					D2D1_SIZE_F ps = ph->GetSize();
					float k = side / (ps.width < ps.height ? ps.width : ps.height);
					pb->SetInterpolationMode(D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
					pb->SetTransform(D2D1::Matrix3x2F::Scale(k, k) *
							 D2D1::Matrix3x2F::Translation((side - ps.width * k) / 2,
										       y + (side - ps.height * k) / 2));
					rt->FillEllipse(el, pb.Get());
				} else if (!row.author.empty()) {
					// Sin foto: un círculo con el color del autor
					author_b->SetOpacity(0.35f);
					rt->FillEllipse(el, author_b.Get());
					author_b->SetOpacity(1.0f);
				}
			}
			if (e.shadow && pics.empty()) {
				float off = size / 20.0f < 1.0f ? 1.0f : size / 20.0f;
				if (auto sh = make(true))
					rt->DrawTextLayout(D2D1::Point2F(left + off * 0.5f, ty + off), sh.Get(), shadow_b.Get());
			}
			rt->DrawTextLayout(D2D1::Point2F(left, ty), lay.Get(), text_b.Get(),
					   D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
		}
		if (FAILED(rt->EndDraw()))
			return false;
		WICRect r = {0, 0, (INT)w, (INT)h};
		out.assign((size_t)w * h * 4, 0);
		return SUCCEEDED(bmp->CopyPixels(&r, w * 4, (UINT)out.size(), out.data()));
	}

	// Forma con Direct2D: rectángulo, elipse o triángulo, color liso o degradado, con borde
	bool draw_shape(const Element &e, std::vector<uint8_t> &out)
	{
		UINT w = (UINT)e.w, h = (UINT)e.h;
		if (!ok || !w || !h)
			return false;
		Microsoft::WRL::ComPtr<IWICBitmap> bmp;
		if (FAILED(wic->CreateBitmap(w, h, GUID_WICPixelFormat32bppPBGRA, WICBitmapCacheOnLoad, bmp.GetAddressOf())))
			return false;
		D2D1_RENDER_TARGET_PROPERTIES props = D2D1::RenderTargetProperties(
			D2D1_RENDER_TARGET_TYPE_SOFTWARE,
			D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
		Microsoft::WRL::ComPtr<ID2D1RenderTarget> rt;
		if (FAILED(d2d->CreateWicBitmapRenderTarget(bmp.Get(), props, rt.GetAddressOf())))
			return false;
		auto col = [](uint32_t argb) {
			return D2D1_COLOR_F{((argb >> 16) & 0xFF) / 255.0f, ((argb >> 8) & 0xFF) / 255.0f, (argb & 0xFF) / 255.0f,
					    ((argb >> 24) & 0xFF) / 255.0f};
		};
		Microsoft::WRL::ComPtr<ID2D1Brush> fillb;
		if (e.gradient.size() >= 2) {
			std::vector<D2D1_GRADIENT_STOP> stops;
			for (auto &g : e.gradient)
				stops.push_back({g.first, col(g.second)});
			Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> coll;
			Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> lg;
			if (SUCCEEDED(rt->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), coll.GetAddressOf())) &&
			    SUCCEEDED(rt->CreateLinearGradientBrush(
				    D2D1::LinearGradientBrushProperties(D2D1::Point2F(e.gx0 * w, e.gy0 * h),
									D2D1::Point2F(e.gx1 * w, e.gy1 * h)),
				    coll.Get(), lg.GetAddressOf())))
				fillb = lg;
		}
		if (!fillb) {
			Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> sb;
			rt->CreateSolidColorBrush(e.gradient.size() == 1 ? col(e.gradient[0].second) : col(e.argb),
						  sb.GetAddressOf());
			fillb = sb;
		}
		Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> strokeb;
		if (e.stroke_w > 0 && (e.stroke >> 24))
			rt->CreateSolidColorBrush(col(e.stroke), strokeb.GetAddressOf());
		float sw = strokeb ? e.stroke_w : 0, in = sw / 2;
		rt->BeginDraw();
		rt->Clear(D2D1::ColorF(0, 0, 0, 0));
		if (e.kind == "ellipse") {
			D2D1_ELLIPSE el = D2D1::Ellipse(D2D1::Point2F(w / 2.0f, h / 2.0f), w / 2.0f - in, h / 2.0f - in);
			rt->FillEllipse(el, fillb.Get());
			if (strokeb)
				rt->DrawEllipse(el, strokeb.Get(), sw);
		} else if (e.kind == "triangle") {
			Microsoft::WRL::ComPtr<ID2D1PathGeometry> geo;
			Microsoft::WRL::ComPtr<ID2D1GeometrySink> sink;
			if (SUCCEEDED(d2d->CreatePathGeometry(geo.GetAddressOf())) && SUCCEEDED(geo->Open(sink.GetAddressOf()))) {
				sink->BeginFigure(D2D1::Point2F(w / 2.0f, in), D2D1_FIGURE_BEGIN_FILLED);
				sink->AddLine(D2D1::Point2F(w - in, h - in));
				sink->AddLine(D2D1::Point2F(in, h - in));
				sink->EndFigure(D2D1_FIGURE_END_CLOSED);
				sink->Close();
				rt->FillGeometry(geo.Get(), fillb.Get());
				if (strokeb)
					rt->DrawGeometry(geo.Get(), strokeb.Get(), sw);
			}
		} else {
			D2D1_RECT_F r = D2D1::RectF(in, in, w - in, h - in);
			rt->FillRectangle(r, fillb.Get());
			if (strokeb)
				rt->DrawRectangle(r, strokeb.Get(), sw);
		}
		if (FAILED(rt->EndDraw()))
			return false;
		WICRect wr = {0, 0, (INT)w, (INT)h};
		out.assign((size_t)w * h * 4, 0);
		if (FAILED(bmp->CopyPixels(&wr, w * 4, (UINT)out.size(), out.data())))
			return false;
		if (e.crop_l > 0 || e.crop_t > 0 || e.crop_r < 1 || e.crop_b < 1) {
			UINT x0 = (UINT)(e.crop_l * w), x1 = (UINT)(e.crop_r * w), y0 = (UINT)(e.crop_t * h), y1 = (UINT)(e.crop_b * h);
			for (UINT y = 0; y < h; y++)
				for (UINT x = 0; x < w; x++)
					if (x < x0 || x >= x1 || y < y0 || y >= y1)
						memset(&out[((size_t)y * w + x) * 4], 0, 4);
		}
		return true;
	}

	// Decodifica la imagen (WIC), la recorta para llenar la caja sin deformarla y, si se pide, en círculo
	bool draw_image(const Element &e, const std::vector<BYTE> &bytes, std::vector<uint8_t> &out)
	{
		UINT w = (UINT)e.w, h = (UINT)e.h;
		if (!ok || !w || !h || bytes.empty())
			return false;
		Microsoft::WRL::ComPtr<IStream> st;
		st.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
		if (!st)
			return false;
		Microsoft::WRL::ComPtr<IWICBitmapDecoder> dec;
		Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
		if (FAILED(wic->CreateDecoderFromStream(st.Get(), nullptr, WICDecodeMetadataCacheOnDemand,
							dec.GetAddressOf())) ||
		    FAILED(dec->GetFrame(0, frame.GetAddressOf())))
			return false;
		UINT iw = 0, ih = 0;
		frame->GetSize(&iw, &ih);
		if (!iw || !ih || iw > 8192 || ih > 8192)
			return false;
		bool contain = e.fit == "contain";
		double sc = ((double)w / iw > (double)h / ih) != contain ? (double)w / iw : (double)h / ih;
		UINT sw = (UINT)ceil(iw * sc), sh = (UINT)ceil(ih * sc);
		if (contain) {
			// Entera dentro de la caja, centrada, con el resto transparente
			if (sw > w)
				sw = w;
			if (sh > h)
				sh = h;
			if (!sw || !sh)
				return false;
			Microsoft::WRL::ComPtr<IWICFormatConverter> cc;
			Microsoft::WRL::ComPtr<IWICBitmapScaler> ss;
			if (FAILED(wic->CreateFormatConverter(cc.GetAddressOf())) ||
			    FAILED(cc->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
						  0, WICBitmapPaletteTypeCustom)) ||
			    FAILED(wic->CreateBitmapScaler(ss.GetAddressOf())) ||
			    FAILED(ss->Initialize(cc.Get(), sw, sh, WICBitmapInterpolationModeHighQualityCubic)))
				return false;
			std::vector<uint8_t> tmp((size_t)sw * sh * 4);
			if (FAILED(ss->CopyPixels(nullptr, sw * 4, (UINT)tmp.size(), tmp.data())))
				return false;
			out.assign((size_t)w * h * 4, 0);
			UINT ox = (w - sw) / 2, oy = (h - sh) / 2;
			for (UINT y = 0; y < sh; y++)
				memcpy(&out[((size_t)(y + oy) * w + ox) * 4], &tmp[(size_t)y * sw * 4], (size_t)sw * 4);
			return true;
		}
		if (sw < w)
			sw = w;
		if (sh < h)
			sh = h;
		Microsoft::WRL::ComPtr<IWICFormatConverter> conv;
		Microsoft::WRL::ComPtr<IWICBitmapScaler> scaler;
		Microsoft::WRL::ComPtr<IWICBitmapClipper> clip;
		if (FAILED(wic->CreateFormatConverter(conv.GetAddressOf())) ||
		    FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0,
					    WICBitmapPaletteTypeCustom)) ||
		    FAILED(wic->CreateBitmapScaler(scaler.GetAddressOf())) ||
		    FAILED(scaler->Initialize(conv.Get(), sw, sh, WICBitmapInterpolationModeHighQualityCubic)) ||
		    FAILED(wic->CreateBitmapClipper(clip.GetAddressOf())))
			return false;
		WICRect r = {(INT)(sw - w) / 2, (INT)(sh - h) / 2, (INT)w, (INT)h};
		if (FAILED(clip->Initialize(scaler.Get(), &r)))
			return false;
		out.assign((size_t)w * h * 4, 0);
		if (FAILED(clip->CopyPixels(nullptr, w * 4, (UINT)out.size(), out.data())))
			return false;
		if (e.round) {
			// Círculo con borde suave: como está premultiplicado, se escalan los 4 canales
			double cx = w / 2.0, cy = h / 2.0, rad = (w < h ? w : h) / 2.0;
			for (UINT y = 0; y < h; y++)
				for (UINT x = 0; x < w; x++) {
					double d = sqrt((x + 0.5 - cx) * (x + 0.5 - cx) + (y + 0.5 - cy) * (y + 0.5 - cy));
					double cov = rad - d + 0.5;
					if (cov >= 1)
						continue;
					uint8_t *px = &out[((size_t)y * w + x) * 4];
					for (int k = 0; k < 4; k++)
						px[k] = cov <= 0 ? 0 : (uint8_t)(px[k] * cov);
				}
		}
		return true;
	}
};

#else
#include "renderer-posix.inl"
#endif

// Descargas de imágenes (fotos del chat, del destacado): se guardan por dirección; una que falla se reintenta al
// minuto. Sin la clave de la consulta y solo https.
// Imágenes de internet: nada de direcciones IP escritas a mano ni nombres locales (la red de la casa o del estudio)
static bool public_image_host(const std::string &url)
{
	size_t a = 8, b = url.find_first_of("/?#", a);
	std::string host = url.substr(a, b == std::string::npos ? std::string::npos : b - a);
	for (auto &c : host)
		c = (char)tolower((unsigned char)c);
	if (host.empty() || host.find_first_of("@:[]\\") != std::string::npos)
		return false;
	if (host.find('.') == std::string::npos || host == "localhost" || host.size() > 253)
		return false;
	const char *bad[] = {".localhost", ".local", ".lan", ".home", ".internal", ".corp", ".intranet"};
	for (auto *s : bad) {
		size_t n = strlen(s);
		if (host.size() >= n && host.compare(host.size() - n, n, s) == 0)
			return false;
	}
	// Una IP escrita a mano (solo números y puntos) no se acepta
	return host.find_first_not_of("0123456789.") != std::string::npos;
}

struct ImageBytes {
	std::vector<BYTE> bytes;
	bool ok = false;
	uint64_t at = 0;
};
static std::mutex images_lock;
static std::map<std::string, ImageBytes> images;

// Emotes y fotos del chat guardados en la PC (%LOCALAPPDATA%\\ICU.Live\\chat-images; en Mac y Linux, cache_dir), para no volver a bajarlos cada vez
// que se abre OBS. Las imágenes de la placa no se guardan: el usuario puede cambiarlas sin cambiar la dirección.
static const uintmax_t DISK_IMAGES_MAX = 100ull * 1024 * 1024;

// La primera vez crea la carpeta y, si pasa del tope, borra lo más viejo hasta dejar la mitad
static const std::filesystem::path &disk_images_folder()
{
	static const std::filesystem::path folder = [] {
		namespace fs = std::filesystem;
		fs::path f;
#ifdef _WIN32
		PWSTR w = nullptr;
		if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &w)))
			f = fs::path(w) / L"ICU.Live" / L"chat-images";
		CoTaskMemFree(w);
#else
		f = cache_dir();
#endif
		if (f.empty())
			return f;
		std::error_code ec;
		fs::create_directories(f, ec);
		std::vector<std::pair<fs::file_time_type, fs::path>> files;
		uintmax_t total = 0;
		for (fs::directory_iterator it(f, ec), end; !ec && it != end; it.increment(ec)) {
			std::error_code fe;
			if (!it->is_regular_file(fe))
				continue;
			uintmax_t n = it->file_size(fe);
			auto at = it->last_write_time(fe);
			if (fe)
				continue;
			total += n;
			files.emplace_back(at, it->path());
		}
		if (total > DISK_IMAGES_MAX) {
			std::sort(files.begin(), files.end());
			for (auto &file : files) {
				if (total <= DISK_IMAGES_MAX / 2)
					break;
				std::error_code fe;
				uintmax_t n = fs::file_size(file.second, fe);
				if (!fe && fs::remove(file.second, fe))
					total -= n < total ? n : total;
			}
		}
		return f;
	}();
	return folder;
}

// Nombre del archivo: dos hashes distintos de la dirección, para que dos direcciones no caigan en el mismo
static std::filesystem::path disk_image_file(const std::string &url)
{
	uint64_t a = 14695981039346656037ull, b = 5381;
	for (unsigned char c : url) {
		a = (a ^ c) * 1099511628211ull;
		b = b * 33 + c;
	}
	char name[48];
	snprintf(name, sizeof(name), "%016llx%016llx.img", (unsigned long long)a, (unsigned long long)b);
	return disk_images_folder() / name;
}

static bool disk_image_read(const std::string &url, std::vector<BYTE> &out)
{
	if (disk_images_folder().empty())
		return false;
	std::ifstream f(disk_image_file(url), std::ios::binary);
	if (!f)
		return false;
	out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	return !out.empty();
}

static void disk_image_write(const std::string &url, const std::vector<BYTE> &bytes)
{
	if (disk_images_folder().empty())
		return;
	// Primero a un temporal: un corte a mitad no deja una imagen rota
	std::filesystem::path to = disk_image_file(url), tmp = to;
	tmp += "." + std::to_string(std::hash<std::thread::id>()(std::this_thread::get_id())) + ".tmp";
	std::error_code ec;
	{
		std::ofstream f(tmp, std::ios::binary);
		f.write((const char *)bytes.data(), (std::streamsize)bytes.size());
		f.close();
		if (!f) {
			std::filesystem::remove(tmp, ec);
			return;
		}
	}
	std::filesystem::rename(tmp, to, ec);
	if (ec)
		std::filesystem::remove(tmp, ec);
}

// Que empiece como PNG, GIF, JPEG o WebP: otro formato (o una página de error con código 200) no se decodifica
static bool looks_like_image(const std::vector<BYTE> &b)
{
	return b.size() > 12 && (memcmp(b.data(), "\x89PNG", 4) == 0 || memcmp(b.data(), "GIF8", 4) == 0 ||
				 memcmp(b.data(), "\xFF\xD8\xFF", 3) == 0 || memcmp(b.data() + 8, "WEBP", 4) == 0);
}

// on_disk: emotes y fotos del chat, que además se guardan en la PC
static bool image_bytes(const std::string &url, std::vector<BYTE> &out, std::atomic<HINTERNET> *cancel, bool on_disk = false)
{
	if (url.compare(0, 6, "local:") == 0)
		return gt_read_local_image(url.substr(6), out);
	if (url.compare(0, 8, "https://") != 0 || url.size() > 2000 || !public_image_host(url))
		return false;
	uint64_t now = os_gettime_ns();
	{
		std::lock_guard<std::mutex> g(images_lock);
		auto it = images.find(url);
		if (it != images.end() && (it->second.ok || now - it->second.at < 60000000000ULL)) {
			out = it->second.bytes;
			return it->second.ok;
		}
	}
	ImageBytes ib;
	ib.ok = on_disk && disk_image_read(url, ib.bytes);
	if (!ib.ok) {
		int code = 0, ra = 0;
		std::string body = http_get(url, "", code, ra, cancel);
		ib.bytes.assign(body.begin(), body.end());
		ib.ok = code == 200 && body.size() < 4 * 1024 * 1024 && looks_like_image(ib.bytes);
		if (!ib.ok)
			ib.bytes.clear();
		if (ib.ok && on_disk)
			disk_image_write(url, ib.bytes);
	}
	ib.at = now;
	std::lock_guard<std::mutex> g(images_lock);
	if (images.size() > 300)
		images.clear();
	images[url] = ib;
	out = ib.bytes;
	return ib.ok;
}

struct IcuSource {
	obs_source_t *source = nullptr;

	std::mutex lock; // placa, datos y píxeles
	std::vector<Element> elements;
	std::vector<gs_texture_t *> graveyard; // texturas de una placa anterior: se borran al dibujar
	uint64_t layout_gen = 0;
	std::string show_if;
	std::atomic<uint32_t> width{1920}, height{1080};
	uint64_t last_render = 0; // para animar las barras y los fundidos
	float plate_alpha = 0;    // opacidad de toda la placa (fundido al aparecer y desaparecer)
	float fade_s = 0.3f;      // duración del fundido; 0 = sin fundido
	DataMap data;
	bool has_data = false;  // alguna parte trajo datos recientes
	bool uses_api = false;  // la placa usa datos de la API
	std::string status = "Sin datos todavía", layout_error;

	// Consulta y dibujo de textos en segundo plano
	std::thread worker;
	std::mutex wlock;
	std::condition_variable wake;
	std::atomic<bool> stop{false}, showing{false};
	std::atomic<HINTERNET> cancel{nullptr};
	std::string base, key;
	std::set<std::string> endpoints;
	// Sin clave usable: cada 3 s se mira si la app ya cargó una, para que la placa arranque sola
	std::atomic<bool> needs_key{false};
	std::atomic<size_t> keys_seen{0};
	uint64_t remove_asked = 0;  // Mac y Linux: primer clic en «Quitar la clave»
	bool key_not_saved = false; // Mac y Linux: la clave pegada no se pudo guardar
	std::mutex typed_lock;
	std::string typed_key; // Mac y Linux: clave escrita sin aceptar todavía, sacada de lo que OBS guarda (icu_save)
	float key_wait = 0, key_retry = 0;
	std::atomic<bool> chat_list{false}; // elemento suelto gráfico (listado del chat o bloque): se puede estirar con el mouse
	float stretch_wait = 0;
	int interval_s = 3, hide_after_s = 60;
	uint64_t config_version = 0;
	uint64_t data_gen = 0; // sube cuando llega algo por WebSocket
	// Vista de la web (modo «view»): su diseño lo traduce el servidor; se pide al empezar, cuando avisa que cambió y
	// cada 5 minutos
	std::string view_id, view_rev;
	std::atomic<bool> view_refresh{false};
	uint64_t view_next = 0;
	void fetch_view(const std::string &b);

	// Atajos (Configuración > Atajos de OBS, o una tecla del Stream Deck): la placa entera, congelar los datos y cada
	// grupo de elementos («group» en el diseño)
	std::atomic<bool> manual_off{false}, frozen{false};
	obs_hotkey_id hk_toggle = OBS_INVALID_HOTKEY_ID, hk_freeze = OBS_INVALID_HOTKEY_ID;
	struct GroupKey {
		IcuSource *src;
		std::string name;
		obs_hotkey_id id;
	};
	std::map<std::string, std::unique_ptr<GroupKey>> hk_groups;
	std::set<std::string> groups_off; // con «lock»

	void fetch_loop();
	void collect(const std::string &b, const std::string &k, const std::set<std::string> &eps, int hide_after);
	void render_texts(TextRenderer &tr);
	void apply(obs_data_t *settings);
};

static void sync_group_hotkeys(IcuSource *s, const std::set<std::string> &groups);

// Junta en «data» lo que hay en la caché para las partes de la placa (sin consultar)
void IcuSource::collect(const std::string &b, const std::string &k, const std::set<std::string> &eps, int hide_after)
{
	DataMap fresh;
	std::string err;
	bool any = false, all_live = !eps.empty();
	uint64_t now = os_gettime_ns();
	for (const auto &ep : eps) {
		auto e = cache_entry(b, k, ep);
		std::lock_guard<std::mutex> g(e->m);
		bool recent = e->has && (e->live || hide_after <= 0 || now - e->ok_at <= (uint64_t)hide_after * 1000000000ULL);
		if (!e->live)
			all_live = false;
		if (recent) {
			fresh.insert(e->fields.begin(), e->fields.end());
			any = true;
		}
		if (!e->err.empty())
			err = e->err;
	}
	std::lock_guard<std::mutex> g(lock);
	data.swap(fresh);
	has_data = any;
	uses_api = !eps.empty();
	if (k.empty())
		status = "Falta la clave de la consulta";
	else if (eps.empty())
		status = "La placa no usa datos de la API";
	else if (!err.empty())
		status = err;
	else
		status = !any ? "Sin datos todavía" : all_live ? "Conectado en tiempo real" : "Conectado";
}

// Arma cada texto con los datos y redibuja los que cambiaron
void IcuSource::render_texts(TextRenderer &tr)
{
	struct Job {
		size_t index;
		Element el;
		std::string text;
	};
	std::vector<Job> jobs;
	uint64_t gen;
	std::map<std::string, std::string> emoji_urls; // «:código:» → imagen, de los campos «…_emojis» del chat
	{
		std::lock_guard<std::mutex> g(lock);
		gen = layout_gen;
		for (const auto &kv : data) {
			size_t n = kv.first.size();
			if (n < 7 || kv.first.compare(n - 7, 7, "_emojis") != 0 || kv.second.empty())
				continue;
			size_t a = 0;
			while (a < kv.second.size() && emoji_urls.size() < 300) {
				size_t b = kv.second.find(' ', a);
				std::string pair = kv.second.substr(a, b == std::string::npos ? std::string::npos : b - a);
				size_t eq = pair.find(":=https://");
				if (eq != std::string::npos && pair[0] == ':')
					emoji_urls[pair.substr(0, eq + 1)] = pair.substr(eq + 2);
				if (b == std::string::npos)
					break;
				a = b + 1;
			}
		}
		for (size_t i = 0; i < elements.size(); i++) {
			const Element &e = elements[i];
			if (!e.is_text && !e.is_image && !e.is_shape)
				continue;
			bool has_marker = false, any = false;
			std::string t = e.is_shape ? std::string("forma") : fill(e.is_image ? e.src : e.text, data, has_marker, any);
			if (has_marker && !any)
				t.clear();
			if (!e.rendered || t != e.shown)
				jobs.push_back({i, e, t});
		}
	}
	for (auto &j : jobs) {
		std::vector<uint8_t> px;
		if (j.el.is_shape) {
			if (!tr.draw_shape(j.el, px))
				px.clear();
		} else if (j.el.is_image) {
			std::vector<BYTE> bytes;
			if (j.text.empty() || !image_bytes(j.text, bytes, &cancel) || !tr.draw_image(j.el, bytes, px))
				px.clear();
		} else if (!j.text.empty()) {
			// Los emojis de YouTube del texto, con su imagen (queda en caché: se baja una vez)
			std::vector<EmojiImg> ems;
			if (j.text.find(':') != std::string::npos)
				for (const auto &kv : emoji_urls) {
					if (j.text.find(kv.first) == std::string::npos)
						continue;
					EmojiImg em;
					em.code = to_wide(kv.first);
					if (image_bytes(kv.second, em.bytes, &cancel, true))
						ems.push_back(std::move(em));
					if (stop)
						return;
				}
			if (j.el.is_chat) {
				std::vector<TextRenderer::ChatRow> rows;
				// Más filas que renglones no entran: no hace falta bajar esas fotos
				size_t top = (size_t)(j.el.h / (j.el.size > 0 ? j.el.size : 1)) + 1;
				for (size_t a = 0, b; rows.size() < top && (b = j.text.find('\x1e', a)) != std::string::npos; a = b + 1) {
					std::string line = j.text.substr(a, b - a), cell[4];
					int c = 0;
					for (char ch : line) {
						if (ch == '\x1f')
							c = c < 3 ? c + 1 : 3;
						else
							cell[c] += ch == '\n' || ch == '\r' ? ' ' : ch;
					}
					if (cell[0].empty() && cell[1].empty())
						continue;
					TextRenderer::ChatRow row;
					row.author = to_wide(cell[0]);
					row.text = to_wide(cell[1]);
					row.amount = to_wide(cell[2]);
					if (j.el.photos && !cell[3].empty())
						image_bytes(cell[3], row.photo, &cancel, true);
					if (stop)
						return;
					rows.push_back(std::move(row));
				}
				if (!tr.draw_chat(j.el, rows, px, ems))
					px.clear();
			} else if (!tr.draw(j.el, j.text, px, ems.empty() ? nullptr : &ems))
				px.clear();
		}
		if (stop)
			return;
		std::lock_guard<std::mutex> g(lock);
		if (layout_gen != gen)
			return; // cambió la placa mientras se dibujaba: la próxima vuelta la toma
		Element &e = elements[j.index];
		if (!e.anim.empty() && e.rendered && !j.text.empty() && j.text != e.shown)
			e.anim_start = os_gettime_ns();
		e.shown = j.text;
		e.rendered = true;
		e.pixels.swap(px);
		e.dirty = true;
	}
}

// Pide el diseño de la vista; si cambió, lo guarda en la fuente y lo aplica
void IcuSource::fetch_view(const std::string &b)
{
	std::string vid;
	{
		std::lock_guard<std::mutex> g(wlock);
		vid = view_id;
		view_next = os_gettime_ns() + 300ULL * 1000000000ULL;
	}
	view_refresh = false;
	if (vid.empty())
		return;
	int code = 0, retry = 0;
	std::string body = http_get(b + "view/" + vid + "?plugin=1", "", code, retry, &cancel);
	std::string err;
	obs_data_t *root = code == 200 ? obs_data_create_from_json(body.c_str()) : nullptr;
	if (code == 404)
		err = "La vista no existe o está deshabilitada";
	else if (code == 409)
		err = "La pantalla del conductor no se puede usar en OBS: elegí una vista para superponer";
	else if (code != 200 || !root)
		err = code ? "No se pudo traer el diseño de la vista (" + std::to_string(code) + ")" : "Sin conexión con la API";
	if (!err.empty()) {
		if (root)
			obs_data_release(root);
		std::lock_guard<std::mutex> g(lock);
		status = err;
		if (code == 404 || code == 409)
			layout_error = err;
		if (code != 404 && code != 409) {
			std::lock_guard<std::mutex> g2(wlock);
			view_next = os_gettime_ns() + 30ULL * 1000000000ULL; // reintento más pronto
		}
		return;
	}
	std::string rev = obs_data_get_string(root, "rev");
	obs_data_t *lay = obs_data_get_obj(root, "layout");
	std::string json = lay ? obs_data_get_json(lay) : "";
	if (lay)
		obs_data_release(lay);
	obs_data_release(root);
	bool same;
	{
		std::lock_guard<std::mutex> g(wlock);
		same = rev == view_rev && !rev.empty();
		view_rev = rev;
	}
	if (same || json.empty() || !source)
		return;
	obs_data_t *st = obs_source_get_settings(source);
	if (json != obs_data_get_string(st, "view_layout")) {
		obs_data_set_string(st, "view_layout", json.c_str());
		obs_source_update(source, st);
	}
	obs_data_release(st);
}

#ifndef _WIN32
// Averigua de qué canal es una clave, para mostrarlo en la lista (en Windows lo hace la app)
// Devuelve false si no se pudo consultar (se reintenta)
static bool name_key(const std::string &base, const std::string &key, std::atomic<HINTERNET> *cancel)
{
	for (auto &k : app_keys())
		if (!k.channel.empty() && decrypt_b64(k.enc) == key)
			return true;
	int code = 0, retry = 0;
	DataMap row;
	std::string body = http_get(base + "channel?format=vmix", key, code, retry, cancel);
	if (code != 200 || !parse_row("channel", body, row))
		return false;
	// «channel» es el canal; «name», el nombre que se le puso a la consulta
	std::string name = row["channel.channel"].empty() ? row["channel.name"] : row["channel.channel"];
	if (!name.empty())
		key_set_channel(key, name);
	return true;
}
#endif

void IcuSource::fetch_loop()
{
#ifdef _WIN32
	HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
#endif
	{
		TextRenderer tr;
		uint64_t last_cv = UINT64_MAX;
#ifndef _WIN32
		std::string named; // clave cuyo canal ya se averiguó
		uint64_t name_next = 0;
#endif
		while (!stop) {
			std::string b, k;
			std::set<std::string> eps;
			int every, hide_after;
			uint64_t cv, dg;
			{
				std::lock_guard<std::mutex> g(wlock);
				b = base;
				k = key;
				eps = endpoints;
				every = interval_s < 1 ? 1 : interval_s;
				hide_after = hide_after_s;
				cv = config_version;
				dg = data_gen;
			}
#ifndef _WIN32
			if (!k.empty() && k != named && k.compare(0, 5, "view:") != 0 && showing && os_gettime_ns() >= name_next) {
				if (name_key(b, k, &cancel))
					named = k;
				else
					name_next = os_gettime_ns() + 60000000000ULL;
			}
#endif
			// Vista de la web: su diseño al empezar, cuando el servidor avisa que cambió y cada 5 minutos
			bool want_view;
			{
				std::lock_guard<std::mutex> g(wlock);
				want_view = !view_id.empty() && showing && (view_refresh || os_gettime_ns() >= view_next);
			}
			if (want_view && !stop)
				fetch_view(b);
			// Tiempo real: mientras la fuente se ve, su dirección, clave y partes entran en la conexión compartida
			if (!k.empty() && !eps.empty() && showing && !stop) {
				WsWant w{b, k, eps};
				ws_want(this, &w);
			} else
				ws_want(this, nullptr);
			try {
				if (cv != last_cv) {
					// Diseño o clave nueva: los textos se dibujan ya con lo que haya, sin esperar la consulta
					collect(b, k, eps, hide_after);
					render_texts(tr);
					last_cv = cv;
				}
				// Solo consulta mientras la fuente se ve en algún lado (programa, vista previa o Propiedades)
				if (!k.empty() && showing) {
					for (const auto &ep : eps) {
						if (stop)
							break;
						fetch_shared(b, k, ep, every, &cancel, stop);
					}
				}
				if (stop)
					break;
				// Congelada por atajo: queda lo último que se ve, sin datos nuevos
				if (!frozen) {
					collect(b, k, eps, hide_after);
					render_texts(tr);
				}
			} catch (...) {
				std::lock_guard<std::mutex> g(lock);
				status = "Error interno al armar la placa";
			}
			std::unique_lock<std::mutex> g(wlock);
			wake.wait_for(g, std::chrono::seconds(every),
				      [&] { return stop.load() || config_version != cv || data_gen != dg || view_refresh.load(); });
		}
	}
#ifdef _WIN32
	if (SUCCEEDED(co))
		CoUninitialize();
#endif
}

static float clampf(double v, double lo, double hi)
{
	return (float)(v < lo ? lo : (v > hi ? hi : v));
}

// Un elemento que no cambió conserva lo ya dibujado
static bool same_drawing(const Element &a, const Element &b)
{
	return a.sig == b.sig && a.x == b.x && a.y == b.y;
}

// «{#}» en un elemento de un repetidor se cambia por el número de vuelta (1, 2, 3…)
static std::string with_index(const char *s, const std::string &idx)
{
	std::string out = s ? s : "";
	if (idx.empty())
		return out;
	for (size_t i; (i = out.find("{#}")) != std::string::npos;)
		out.replace(i, 3, idx);
	return out;
}

static void parse_elements(obs_data_array_t *arr, float ox, float oy, const std::string &idx, std::vector<Element> &out,
			   std::set<std::string> &eps, int depth)
{
	size_t n = arr ? obs_data_array_count(arr) : 0;
	for (size_t i = 0; i < n && out.size() < 2000; i++) {
		obs_data_t *o = obs_data_array_item(arr, i);
		std::string type = obs_data_get_string(o, "type");
		if (type == "repeat" && depth < 2) {
			// Repetidor: los elementos de adentro se copian «count» veces, corridos dx/dy cada vez
			int count = (int)clampf((double)obs_data_get_int(o, "count"), 0, 50);
			float dx = clampf(obs_data_get_double(o, "dx"), -4096, 4096);
			float dy = clampf(obs_data_get_double(o, "dy"), -4096, 4096);
			float bx = ox + clampf(obs_data_get_double(o, "x"), -8192, 8192);
			float by = oy + clampf(obs_data_get_double(o, "y"), -8192, 8192);
			obs_data_array_t *inner = obs_data_get_array(o, "elements");
			for (int k = 0; k < count; k++)
				parse_elements(inner, bx + dx * k, by + dy * k, std::to_string(k + 1), out, eps, depth + 1);
			obs_data_array_release(inner);
			obs_data_release(o);
			continue;
		}
		Element e;
		e.sig = std::string(obs_data_get_json(o)) + "|" + idx;
		e.is_chat = type == "chat";
		e.is_text = type == "text" || e.is_chat;
		e.is_image = type == "image";
		e.is_shape = type == "shape";
		e.x = ox + clampf(obs_data_get_double(o, "x"), -8192, 8192);
		e.y = oy + clampf(obs_data_get_double(o, "y"), -8192, 8192);
		e.w = (float)(int)clampf(obs_data_get_double(o, "w"), 0, 8192);
		e.h = (float)(int)clampf(obs_data_get_double(o, "h"), 0, 8192);
		e.argb = parse_color(obs_data_get_string(o, "color"), 0xFFFFFFFF);
		e.show_if = with_index(obs_data_get_string(o, "show_if"), idx);
		e.group = obs_data_get_string(o, "group");
		if (idx.empty() || idx == "1")
			e.anim = obs_data_get_string(o, "anim");
		if (!e.show_if.empty())
			collect_endpoints("{" + e.show_if + "}", eps);
		if (e.is_text) {
			if (e.is_chat) {
				// La API manda hasta 50 mensajes (los que diga la consulta), el más nuevo primero
				for (int k = 1; k <= 50; k++) {
					std::string m = "{chat.messages_" + std::to_string(k) + "_";
					e.text += m + "author}\x1f" + m + "text}\x1f" + m + "amount_text}\x1f" + m + "photo}\x1e";
				}
				e.author_argb = parse_color(obs_data_get_string(o, "author_color"), 0xFF3FF29A);
				if (obs_data_has_user_value(o, "photos"))
					e.photos = obs_data_get_bool(o, "photos");
				e.newest_top = strcmp(obs_data_get_string(o, "newest"), "top") == 0;
			} else
				e.text = with_index(obs_data_get_string(o, "text"), idx);
			if (*obs_data_get_string(o, "font"))
				e.font = obs_data_get_string(o, "font");
			if (obs_data_has_user_value(o, "size"))
				e.size = (int)clampf((double)obs_data_get_int(o, "size"), 4, 1000);
			e.bold = obs_data_get_bool(o, "bold");
			e.wrap = obs_data_get_bool(o, "wrap");
			e.shadow = obs_data_get_bool(o, "shadow");
			if (*obs_data_get_string(o, "align"))
				e.align = obs_data_get_string(o, "align");
			if (*obs_data_get_string(o, "valign"))
				e.valign = obs_data_get_string(o, "valign");
			collect_endpoints(e.text, eps);
		} else if (e.is_image) {
			e.src = with_index(obs_data_get_string(o, "src"), idx);
			e.round = obs_data_get_bool(o, "round");
			if (strcmp(obs_data_get_string(o, "fit"), "contain") == 0)
				e.fit = "contain";
			collect_endpoints(e.src, eps);
		} else if (e.is_shape) {
			if (*obs_data_get_string(o, "kind"))
				e.kind = obs_data_get_string(o, "kind");
			obs_data_array_t *g = obs_data_get_array(o, "gradient");
			for (size_t k = 0; g && k < obs_data_array_count(g) && k < 32; k++) {
				obs_data_t *st = obs_data_array_item(g, k);
				e.gradient.push_back({(float)obs_data_get_double(st, "pos"),
						      parse_color(obs_data_get_string(st, "color"), 0xFFFFFFFF)});
				obs_data_release(st);
			}
			obs_data_array_release(g);
			e.gx0 = (float)obs_data_get_double(o, "gx0");
			e.gy0 = (float)obs_data_get_double(o, "gy0");
			e.gx1 = (float)obs_data_get_double(o, "gx1");
			e.gy1 = (float)obs_data_get_double(o, "gy1");
			e.stroke = parse_color(obs_data_get_string(o, "stroke"), 0);
			e.stroke_w = clampf(obs_data_get_double(o, "stroke_width"), 0, 200);
			if (obs_data_has_user_value(o, "crop_r")) {
				e.crop_l = clampf(obs_data_get_double(o, "crop_l"), 0, 1);
				e.crop_t = clampf(obs_data_get_double(o, "crop_t"), 0, 1);
				e.crop_r = clampf(obs_data_get_double(o, "crop_r"), 0, 1);
				e.crop_b = clampf(obs_data_get_double(o, "crop_b"), 0, 1);
			}
		} else {
			e.fill = with_index(obs_data_get_string(o, "fill"), idx);
			if (!e.fill.empty()) {
				collect_endpoints("{" + e.fill + "}", eps);
				if (obs_data_has_user_value(o, "fill_max"))
					e.fill_max = obs_data_get_double(o, "fill_max");
				if (e.fill_max <= 0)
					e.fill_max = 100;
				if (strcmp(obs_data_get_string(o, "fill_dir"), "y") == 0)
					e.fill_dir = "y";
			}
		}
		// Tope de píxeles dibujados (textos, imágenes y formas): unos 64 millones en total, como 8 pantallas 4K.
		// Un diseño ajeno con miles de cajas enormes no puede agotar la memoria
		if (e.is_text || e.is_image || e.is_shape) {
			double area = 0;
			for (const auto &x : out)
				if (x.is_text || x.is_image || x.is_shape)
					area += (double)x.w * x.h;
			if (area + (double)e.w * e.h > 64.0 * 1024 * 1024) {
				obs_data_release(o);
				continue;
			}
		}
		out.push_back(std::move(e));
		obs_data_release(o);
	}
}

// El UUID de una vista en lo que se pegó (el enlace entero o solo el UUID); vacío si no hay
static std::string view_uuid(const std::string &raw)
{
	static const char *pat = "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx";
	for (size_t i = 0; i + 36 <= raw.size(); i++) {
		bool ok = true;
		for (size_t j = 0; j < 36 && ok; j++) {
			char c = raw[i + j];
			ok = pat[j] == '-' ? c == '-' : isxdigit((unsigned char)c) != 0;
		}
		if (ok) {
			std::string u = raw.substr(i, 36);
			for (auto &c : u)
				c = (char)tolower((unsigned char)c);
			return u;
		}
	}
	return "";
}

// Color de OBS (0xAABBGGRR) a 0xAARRGGBB
static uint32_t obs_to_argb(long long v)
{
	uint32_t c = (uint32_t)v;
	return (c & 0xFF00FF00) | ((c & 0xFF) << 16) | ((c >> 16) & 0xFF);
}

// «Estilo» de la tarjeta: vale para todas las plantillas. Cambia la letra, el tamaño, la sombra, la animación y los
// colores de la paleta de ICU.Live (cada color de la plantilla pasa al que se eligió para ese papel).
static void apply_card_style(obs_data_t *settings, std::vector<Element> &els)
{
	std::string face;
	bool force_bold = false;
	obs_data_t *font = obs_data_get_obj(settings, "style_font");
	if (font) {
		face = obs_data_get_string(font, "face");
		force_bold = (obs_data_get_int(font, "flags") & OBS_FONT_BOLD) != 0;
		obs_data_release(font);
	}
	int scale = (int)clampf((double)obs_data_get_int(settings, "style_size"), 50, 200);
	bool shadow = obs_data_get_bool(settings, "style_shadow");
	std::string anim = obs_data_get_string(settings, "style_anim");
	uint32_t bg = obs_to_argb(obs_data_get_int(settings, "style_bg"));
	uint32_t accent = obs_to_argb(obs_data_get_int(settings, "style_accent"));
	uint32_t title = obs_to_argb(obs_data_get_int(settings, "style_title"));
	uint32_t text = obs_to_argb(obs_data_get_int(settings, "style_text"));
	uint32_t text2 = obs_to_argb(obs_data_get_int(settings, "style_text2"));
	uint32_t rail = obs_to_argb(obs_data_get_int(settings, "style_rail"));
	char sig[200];
	snprintf(sig, sizeof(sig), "|st:%s:%d:%d:%d:%s:%08X:%08X:%08X:%08X:%08X:%08X", face.c_str(), force_bold, scale,
		 shadow, anim.c_str(), bg, accent, title, text, text2, rail);
	for (auto &e : els) {
		e.sig += sig;
		if (e.is_text) {
			if (!face.empty())
				e.font = face;
			if (force_bold)
				e.bold = true;
			if (scale != 100)
				e.size = (int)clampf(e.size * scale / 100.0, 4, 1000);
			if (shadow)
				e.shadow = true;
			if (e.argb == 0xFFFFFFFF)
				e.argb = text;
			else if (e.argb == 0xFF3FF29A)
				e.argb = title;
			else if (text2 != 0xB3FFFFFF && (e.argb == 0xB3FFFFFF || e.argb == 0xCCFFFFFF || e.argb == 0xFFB8C7BF || e.argb == 0xFFC9D1D9 ||
				 e.argb == 0x80FFFFFF))
				e.argb = text2;
		} else if (!e.is_image) {
			if (e.argb == 0xE60A1410)
				e.argb = bg;
			else if (e.argb == 0xFF3FF29A)
				e.argb = accent;
			else if (e.argb == 0x33FFFFFF)
				e.argb = rail;
		}
		if (anim == "none")
			e.anim.clear();
		else if (!anim.empty() && !e.anim.empty())
			e.anim = anim;
	}
}

// Dónde se carga la clave: en Windows, en la app; en Mac y Linux, en las propiedades de la fuente
#ifdef _WIN32
#define KEY_DEAD_STATUS "ICU.Live ya no reconoce la clave (se borró o se generó otra): cargá la nueva en la app ICU.Live para OBS"
#define KEY_NONE_STATUS "Falta conectar tu canal: abrí la app ICU.Live para OBS y pegá la clave"
#define KEY_GONE_STATUS "El canal elegido ya no está en la app ICU.Live para OBS: elegí otro en las propiedades"
#define KEY_DEAD_INFO \
	"ICU.Live ya no reconoce la clave (se borró la consulta o se generó otra). Cargá la nueva en la app ICU.Live para " \
	"OBS y la placa vuelve sola."
#define KEY_NONE_INFO "Falta conectar tu canal: abrí la app ICU.Live para OBS y pegá la clave. La placa arranca sola."
#define KEY_LIST_INFO "De qué canal son los datos de esta fuente. Los canales se agregan y se quitan en la app ICU.Live para OBS."
#else
#define KEY_DEAD_STATUS "ICU.Live ya no reconoce la clave (se borró o se generó otra): pegá la nueva en las propiedades"
#define KEY_NONE_STATUS "Falta conectar tu canal: pegá la clave en las propiedades"
#define KEY_GONE_STATUS "La clave de esta fuente se quitó: elegí otro canal o pegá una clave nueva en las propiedades"
#define KEY_DEAD_INFO \
	"ICU.Live ya no reconoce la clave (se borró la consulta o se generó otra). Quitala, pegá la nueva en «Clave nueva» y " \
	"tocá Aceptar."
#define KEY_NONE_INFO \
	"Falta conectar tu canal: generá la clave en icu.live > Integración, pegala en «Clave nueva» y tocá Aceptar."
#define KEY_LIST_INFO "De qué canal son los datos de esta fuente. Para agregar otro, pegá su clave en «Clave nueva»."
#endif

#ifndef _WIN32
// OBS guarda la colección mientras la ventana de propiedades está abierta: lo escrito en «Clave nueva» pasa a la memoria
// antes de que vaya al archivo. La marca «new_key_held» (sin la clave) dice que falta aceptar; si se cancela, OBS repone
// los ajustes de antes, sin la marca, y la clave se descarta.
static void icu_save(void *p, obs_data_t *settings)
{
	auto *s = (IcuSource *)p;
	std::lock_guard<std::mutex> g(s->typed_lock);
	std::string typed = obs_data_get_string(settings, "new_key");
	if (typed.empty())
		return;
	s->typed_key = typed;
	obs_data_erase(settings, "new_key");
	obs_data_set_bool(settings, "new_key_held", true);
}
#endif

void IcuSource::apply(obs_data_t *settings)
{
#ifndef _WIN32
	// Clave recién pegada: se guarda aparte y se borra de la fuente, para que no quede en la colección de escenas
	std::string typed;
	{
		std::lock_guard<std::mutex> g(typed_lock);
		typed = obs_data_get_string(settings, "new_key");
		if (typed.empty() && obs_data_get_bool(settings, "new_key_held"))
			typed = typed_key;
		typed_key.clear();
		obs_data_erase(settings, "new_key");
		obs_data_erase(settings, "new_key_held");
	}
	if (!typed.empty()) {
		typed.erase(std::remove_if(typed.begin(), typed.end(), [](unsigned char c) { return c <= ' ' || c > '~'; }),
			    typed.end());
		std::string id = typed.empty() || typed.size() > 200 ? "" : key_store(typed);
		key_not_saved = id.empty();
		if (!id.empty())
			obs_data_set_string(settings, "key_id", id.c_str());
	}
#endif
	std::string mode = obs_data_get_string(settings, "mode");
	bool is_view = mode == "view";
	std::string vid = is_view ? view_uuid(obs_data_get_string(settings, "view_url")) : "";
	// Vista de la web: el diseño lo trae el servidor (se guarda en la fuente para arrancar sin esperar la consulta)
	std::string layout = mode == "single" ? single_layout(settings)
			     : is_view	      ? std::string(obs_data_get_string(settings, "view_layout"))
					      : std::string(obs_data_get_string(settings, "layout"));
	chat_list = is_block(settings);
	if (is_view && layout.empty())
		layout = "{\"width\":1920,\"height\":1080,\"elements\":[]}";
	obs_data_t *root = obs_data_create_from_json(layout.c_str());
	std::vector<Element> next;
	std::string sif;
	uint32_t w = 1920, h = 1080;
	std::set<std::string> eps;
	if (root) {
		w = (uint32_t)clampf((double)obs_data_get_int(root, "width"), 1, 8192);
		h = (uint32_t)clampf((double)obs_data_get_int(root, "height"), 1, 8192);
		sif = obs_data_get_string(root, "show_if");
		collect_endpoints("{" + sif + "}", eps);
		obs_data_array_t *arr = obs_data_get_array(root, "elements");
		parse_elements(arr, 0, 0, "", next, eps, 0);
		obs_data_array_release(arr);
		if (mode != "single" && !is_view)
			apply_card_style(settings, next);
		obs_data_release(root);
	}
	{
		std::lock_guard<std::mutex> g(lock);
		if (!root) {
			// JSON a medio escribir o con un error: queda la placa anterior al aire
			layout_error = "El diseño no es un JSON válido; se sigue mostrando el anterior";
		} else {
			layout_error.clear();
			for (size_t i = 0; i < next.size() && i < elements.size(); i++) {
				Element &o = elements[i];
				if (!same_drawing(o, next[i]))
					continue;
				next[i].fill_now = o.fill_now;
				next[i].shown = o.shown;
				next[i].anim_start = o.anim_start;
				next[i].rendered = o.rendered;
				next[i].pixels.swap(o.pixels);
				next[i].dirty = o.dirty;
				next[i].tex = o.tex;
				o.tex = nullptr;
			}
			// El listado del chat con otro tamaño: hasta que esté el dibujo nuevo sigue el anterior, sin parpadear
			for (auto &n : next)
				for (auto &o : elements)
					if (n.is_chat && o.is_chat && !n.tex && !n.rendered && o.tex) {
						n.tex = o.tex;
						n.shown = o.shown;
						n.alpha = o.alpha;
						o.tex = nullptr;
					}
			for (auto &e : elements)
				if (e.tex)
					graveyard.push_back(e.tex);
			elements = std::move(next);
			layout_gen++;
			show_if = sif;
			width = w;
			height = h;
		}
	}
	if (root && source) {
		std::set<std::string> groups;
		{
			std::lock_guard<std::mutex> g(lock);
			for (const auto &e : elements)
				if (!e.group.empty())
					groups.insert(e.group);
		}
		sync_group_hotkeys(this, groups);
	}
	// La clave: la elegida (key_id, cuando hay más de un canal); si no, la de antes (key_ref); si no, la única de la app
	std::string key_id = obs_data_get_string(settings, "key_id");
	std::string ref = obs_data_get_string(settings, "key_ref");
	std::string k;
	size_t n_keys = 0;
	bool key_gone = false, k_dead = false;
	if (is_view) {
		k = vid.empty() ? "" : "view:" + vid;
	} else {
		keys_seen = app_keys_stamp();
		std::vector<AppKey> all = app_keys();
		n_keys = all.size();
		auto usable = [&](const std::string &c) {
			bool dead = !c.empty() && key_rejected(c);
			k_dead |= dead;
			return dead ? std::string() : c;
		};
		if (!key_id.empty()) {
			std::string c = app_key(key_id);
			key_gone = c.empty();
			k = usable(c);
		} else {
			if (!ref.empty())
				k = usable(load_key(ref));
			if (k.empty() && n_keys == 1) {
				k = usable(decrypt_b64(all[0].enc));
				// Queda anotada: si después se agrega otro canal, esta fuente sigue con el suyo
				if (!k.empty()) {
					obs_data_set_string(settings, "key_id", all[0].id.c_str());
					obs_data_set_string(settings, "key_ref", "");
					obs_data_set_string(settings, "key_hint", "");
				}
			}
		}
	}
	bool k_none = !is_view && k.empty();
	needs_key = k_none;
	std::string b_check = obs_data_get_string(settings, "base_url");
	bool base_ok = base_allowed(b_check);
	if (!base_ok)
		k.clear();
	{
		std::lock_guard<std::mutex> g(wlock);
		std::string b = obs_data_get_string(settings, "base_url");
		if (!b.empty() && b.back() != '/')
			b += '/';
		int every = (int)obs_data_get_int(settings, "interval");
		int hide_after = (int)obs_data_get_int(settings, "hide_after");
		if (vid != view_id) {
			view_id = vid;
			view_rev.clear();
			view_next = 0;
		}
		if (root) {
			base = b;
			key = k;
			endpoints = eps;
			interval_s = every;
			hide_after_s = hide_after;
		}
		// Se avisa al hilo siempre que cambió la placa (para redibujar) o la consulta
		config_version++;
	}
	{
		std::lock_guard<std::mutex> g(lock);
		fade_s = clampf((double)obs_data_get_int(settings, "fade_ms"), 0, 5000) / 1000.0f;
		if (!base_ok)
			layout_error = "La dirección de la API tiene que ser https://cdn.icu.live/… (por ejemplo https://cdn.icu.live/v1/)";
#ifndef _WIN32
		else if (key_not_saved && k_none)
			layout_error = "No se pudo guardar la clave en esta computadora: probá pegarla de nuevo";
#endif
		else if (k_dead && k_none)
			layout_error = KEY_DEAD_STATUS;
		else if (k_none && n_keys == 0)
			layout_error = KEY_NONE_STATUS;
		else if (key_gone)
			layout_error = KEY_GONE_STATUS;
		else if (k_none)
			layout_error = "Elegí el canal en las propiedades";
		else if (is_view && vid.empty())
			layout_error = "Pegá el enlace de la vista (Vistas para superponer > Copiar enlace)";
	}
	wake.notify_all();
}

static std::string read_template(const char *name)
{
	std::string rel = std::string("templates/") + name + ".json";
	char *path = obs_module_file(rel.c_str());
	std::string out;
	if (path) {
		char *txt = os_quick_read_utf8_file(path);
		if (txt)
			out = txt;
		bfree(txt);
		bfree(path);
	}
	return out;
}

// ---------------------------------------------------------------------------------------------------------------
// Fuente de OBS

static void source_view_refresh(void *src)
{
	auto *s = (IcuSource *)src;
	s->view_refresh = true;
	s->wake.notify_all();
}

static void source_poke(void *src)
{
	auto *s = (IcuSource *)src;
	{
		std::lock_guard<std::mutex> g(s->wlock);
		s->data_gen++;
	}
	s->wake.notify_all();
}

// Atajos de OBS (Configuración > Atajos): se pueden asignar a una tecla, que también puede mandar el Stream Deck
static void hk_toggle_cb(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	if (pressed)
		((IcuSource *)data)->manual_off = !((IcuSource *)data)->manual_off;
}

static void hk_freeze_cb(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	auto *s = (IcuSource *)data;
	if (!pressed)
		return;
	s->frozen = !s->frozen;
	if (!s->frozen)
		source_poke(s); // vuelve con los datos de ahora, sin esperar la próxima vuelta
}

static void hk_group_cb(void *data, obs_hotkey_id, obs_hotkey_t *, bool pressed)
{
	auto *k = (IcuSource::GroupKey *)data;
	if (!pressed)
		return;
	std::lock_guard<std::mutex> g(k->src->lock);
	if (!k->src->groups_off.erase(k->name))
		k->src->groups_off.insert(k->name);
}

// Un atajo por grupo del diseño: los que aparecen se registran (OBS les devuelve la tecla guardada) y los que ya no
// están se borran
static void sync_group_hotkeys(IcuSource *s, const std::set<std::string> &groups)
{
	for (auto it = s->hk_groups.begin(); it != s->hk_groups.end();) {
		if (groups.count(it->first)) {
			++it;
			continue;
		}
		obs_hotkey_unregister(it->second->id);
		{
			std::lock_guard<std::mutex> g(s->lock);
			s->groups_off.erase(it->first);
		}
		it = s->hk_groups.erase(it);
	}
	for (const auto &name : groups) {
		if (s->hk_groups.count(name) || s->hk_groups.size() >= 32)
			continue;
		auto k = std::make_unique<IcuSource::GroupKey>();
		k->src = s;
		k->name = name;
		std::string id = "icu_live.group." + name, desc = "ICU.Live: mostrar u ocultar «" + name + "»";
		k->id = obs_hotkey_register_source(s->source, id.c_str(), desc.c_str(), hk_group_cb, k.get());
		s->hk_groups[name] = std::move(k);
	}
}

static const char *icu_get_name(void *)
{
	return "ICU.Live";
}

static void *icu_create(obs_data_t *settings, obs_source_t *source)
{
	auto *s = new IcuSource();
	s->source = source;
	s->hk_toggle = obs_hotkey_register_source(source, "icu_live.toggle", "ICU.Live: mostrar u ocultar la placa", hk_toggle_cb, s);
	s->hk_freeze = obs_hotkey_register_source(source, "icu_live.freeze", "ICU.Live: congelar o seguir los datos", hk_freeze_cb, s);
	s->apply(settings);
	s->worker = std::thread(&IcuSource::fetch_loop, s);
	return s;
}

static void icu_destroy(void *p)
{
	auto *s = (IcuSource *)p;
	s->stop = true;
	s->wake.notify_all();
	if (HINTERNET h = s->cancel.exchange(nullptr))
		net_close(h); // corta la consulta en curso: cerrar OBS sin red no espera los tiempos de la consulta
	if (s->worker.joinable())
		s->worker.join();
	ws_want(s, nullptr);
	for (auto &k : s->hk_groups)
		obs_hotkey_unregister(k.second->id);
	s->hk_groups.clear();
	obs_enter_graphics();
	{
		std::lock_guard<std::mutex> g(s->lock);
		for (auto &e : s->elements)
			if (e.tex)
				gs_texture_destroy(e.tex);
		for (auto *t : s->graveyard)
			gs_texture_destroy(t);
	}
	obs_leave_graphics();
	delete s;
}

static void icu_show(void *p)
{
	auto *s = (IcuSource *)p;
	s->showing = true;
	{
		std::lock_guard<std::mutex> g(s->wlock);
		s->config_version++; // consulta enseguida
	}
	s->wake.notify_all();
}

static void icu_hide(void *p)
{
	((IcuSource *)p)->showing = false;
}

static void icu_update(void *p, obs_data_t *settings)
{
	((IcuSource *)p)->apply(settings);
}

static std::string default_layout; // canal.json, se lee una vez

static void icu_defaults(obs_data_t *settings)
{
	if (default_layout.empty())
		default_layout = read_template("canal");
	obs_data_set_default_string(settings, "base_url", "https://cdn.icu.live/v1/");
	obs_data_set_default_int(settings, "interval", 3);
	obs_data_set_default_int(settings, "fade_ms", 300);
	obs_data_set_default_int(settings, "hide_after", 60);
	obs_data_set_default_string(settings, "mode", "card");
	obs_data_set_default_string(settings, "template", "canal");
	obs_data_set_default_string(settings, "template_applied", "canal");
	obs_data_set_default_string(settings, "layout", default_layout.c_str());
	obs_data_set_default_string(settings, "single_text", "{channel.viewers:n} espectadores");
	obs_data_t *font = obs_data_create();
	obs_data_set_string(font, "face", "Segoe UI");
	obs_data_set_int(font, "size", 48);
	obs_data_set_int(font, "flags", 1);
	obs_data_set_default_obj(settings, "single_font", font);
	obs_data_release(font);
	obs_data_set_default_int(settings, "single_color", 0xFFFFFFFF);
	obs_data_set_default_int(settings, "single_bg", 0);
	obs_data_set_default_string(settings, "single_align", "left");
	obs_data_set_default_int(settings, "single_w", 800);
	obs_data_set_default_int(settings, "single_h", 100);
	obs_data_set_default_int(settings, "single_pad", 0);
	obs_data_set_default_int(settings, "chat_bg_color", 0xFF000000);
	obs_data_set_default_int(settings, "chat_bg_opacity", 50);
	obs_data_set_default_int(settings, "chat_author_color", 0xFF9AF23F);
	obs_data_set_default_bool(settings, "chat_photos", true);
	obs_data_set_default_string(settings, "chat_newest", "bottom");
	obs_data_set_default_int(settings, "chat_count", 4);
	obs_data_set_default_int(settings, "chat_cols", 1);
	obs_data_set_default_string(settings, "chat_order", "up");
	obs_data_set_default_string(settings, "chat_pos", "bottom");
	// Colores de OBS: 0xAABBGGRR
	obs_data_set_default_int(settings, "style_bg", 0xE610140A);
	obs_data_set_default_int(settings, "style_accent", 0xFF9AF23F);
	obs_data_set_default_int(settings, "style_title", 0xFF9AF23F);
	obs_data_set_default_int(settings, "style_text", 0xFFFFFFFF);
	obs_data_set_default_int(settings, "style_text2", 0xB3FFFFFF);
	obs_data_set_default_int(settings, "style_rail", 0x33FFFFFF);
	obs_data_set_default_int(settings, "style_size", 100);
	obs_data_t *sfont = obs_data_create();
	obs_data_set_string(sfont, "face", "Segoe UI");
	obs_data_set_int(sfont, "size", 32);
	obs_data_set_default_obj(settings, "style_font", sfont);
	obs_data_release(sfont);
}

// Plantilla «Chat con foto»: el diseño se arma con la cantidad de mensajes, las columnas, el sentido y la ubicación
// elegidos. Cada mensaje es una caja con foto, autor y texto (hasta dos renglones; no se achica a un renglón).
static std::string build_chat_list(obs_data_t *settings)
{
	// Paleta base: los colores se cambian en «Estilo», igual que en las demás plantillas
	std::string c_bg = "#E60A1410", c_bar = "#FF3FF29A", c_author = "#FF3FF29A", c_text = "#FFFFFFFF";
	int count = (int)clampf((double)obs_data_get_int(settings, "chat_count"), 1, 12);
	int cols = (int)clampf((double)obs_data_get_int(settings, "chat_cols"), 1, 4);
	if (cols > count)
		cols = count;
	std::string order = obs_data_get_string(settings, "chat_order");
	bool top = strcmp(obs_data_get_string(settings, "chat_pos"), "top") == 0;
	int rows = (count + cols - 1) / cols;
	const int margin = 60, gapx = 20, gapy = 12;
	int cw = (1920 - 2 * margin - (cols - 1) * gapx) / cols;
	int pitch = (1080 - 2 * margin + gapy) / rows;
	// Con 3 o 4 columnas la caja es angosta: un renglón más de alto para que el mensaje largo no se achique
	int max_pitch = cols >= 3 ? 148 : 112;
	if (pitch > max_pitch)
		pitch = max_pitch;
	int ch = pitch - gapy;
	int photo = ch - 24 < 64 ? ch - 24 : 64;
	if (photo < 24)
		photo = 24;
	int tx = 24 + photo + 18;
	bool two_lines = ch >= 88;
	// Fila 0 = la del mensaje más nuevo; abajo, salvo «el más nuevo arriba»
	int bottom_y = 1080 - margin - ch;
	int top_y = bottom_y - (rows - 1) * pitch;
	int shift = top ? margin - top_y : 0;
	std::string out = "{\n \"name\": \"Chat con foto\",\n \"width\": 1920,\n \"height\": 1080,\n"
			  " \"show_if\": \"chat.messages_1_active\",\n \"elements\": [";
	char buf[1600];
	for (int k = 0; k < count; k++) {
		int col, row;
		if (order == "ltr" || order == "rtl") {
			col = k % cols;
			row = k / cols;
			if (order == "rtl")
				col = cols - 1 - col;
		} else {
			row = k % rows;
			col = k / rows;
		}
		int x = margin + col * (cw + gapx);
		int y = order == "down" ? top_y + row * pitch : bottom_y - row * pitch;
		y += shift;
		int n = k + 1;
		const char *anim = k == 0 ? ",\n   \"anim\": \"slide\"" : "";
		snprintf(buf, sizeof(buf),
			 "%s\n  {\"type\": \"rect\", \"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d, \"color\": \"%s\", "
			 "\"show_if\": \"chat.messages_%d_active\"},\n"
			 "  {\"type\": \"rect\", \"x\": %d, \"y\": %d, \"w\": 6, \"h\": %d, \"color\": \"%s\", "
			 "\"show_if\": \"chat.messages_%d_active\"},\n"
			 "  {\"type\": \"image\", \"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d, "
			 "\"src\": \"{chat.messages_%d_photo}\", \"round\": true, \"show_if\": \"chat.messages_%d_active\"%s},\n"
			 "  {\"type\": \"text\", \"x\": %d, \"y\": %d, \"w\": %d, \"h\": 34, "
			 "\"text\": \"{chat.messages_%d_author}\", \"font\": \"Segoe UI\", \"size\": %d, \"bold\": true, "
			 "\"color\": \"%s\", \"align\": \"left\", \"wrap\": false%s},\n"
			 "  {\"type\": \"text\", \"x\": %d, \"y\": %d, \"w\": %d, \"h\": %d, "
			 "\"text\": \"{chat.messages_%d_text}\", \"font\": \"Segoe UI\", \"size\": %d, \"bold\": false, "
			 "\"color\": \"%s\", \"align\": \"left\", \"valign\": \"top\", \"wrap\": %s%s}",
			 k ? "," : "", x, y, cw, ch, c_bg.c_str(), n, x, y, ch, c_bar.c_str(), n, x + 24,
			 y + (ch - photo) / 2, photo, photo, n, n, anim, x + tx, y + 2, cw - tx - 24, n, two_lines ? 24 : 20,
			 c_author.c_str(), anim, x + tx, y + 36, cw - tx - 24, ch - 38, n, two_lines ? 26 : 22,
			 c_text.c_str(), two_lines ? "true" : "false", anim);
		out += buf;
	}
	out += "\n ]\n}\n";
	return out;
}

static void show_chat_list(obs_properties_t *props, obs_data_t *settings)
{
	bool on = strcmp(obs_data_get_string(settings, "template_applied"), "chat_lista") == 0;
	for (const char *n : {"chat_count", "chat_cols", "chat_order", "chat_pos"}) {
		obs_property_t *pr = obs_properties_get(props, n);
		if (pr)
			obs_property_set_visible(pr, on);
	}
}

static bool chat_list_changed(obs_properties_t *, obs_property_t *, obs_data_t *settings)
{
	if (strcmp(obs_data_get_string(settings, "template_applied"), "chat_lista") != 0)
		return false;
	obs_data_set_string(settings, "layout", build_chat_list(settings).c_str());
	return true;
}

// Solo reemplaza el diseño cuando se elige OTRA plantilla: OBS llama a este callback también al abrir
// Propiedades, y no tiene que pisar lo que se editó a mano.
static bool template_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const char *t = obs_data_get_string(settings, "template");
	if (!*t)
		obs_data_set_string(settings, "template_applied", "");
	if (!*t || strcmp(t, obs_data_get_string(settings, "template_applied")) == 0) {
		show_chat_list(props, settings);
		return true;
	}
	std::string json = strcmp(t, "chat_lista") == 0 ? build_chat_list(settings) : read_template(t);
	if (json.empty())
		return false;
	obs_data_set_string(settings, "layout", json.c_str());
	obs_data_set_string(settings, "template_applied", t);
	show_chat_list(props, settings);
	return true;
}

// Se eligió un .gtzip: se convierte y pasa a ser el diseño (plantilla «Personalizada»)
static bool gt_chosen(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	std::string path = obs_data_get_string(settings, "gt_file");
	obs_property_t *rep = obs_properties_get(props, "gt_report");
	if (path.empty()) {
		obs_property_set_description(rep, obs_data_get_string(settings, "gt_report_text"));
		return true;
	}
	std::string report;
	std::string json = gt_import(path, report);
	if (!json.empty()) {
		obs_data_set_string(settings, "layout", json.c_str());
		obs_data_set_string(settings, "template", "");
		obs_data_set_string(settings, "template_applied", "");
		obs_data_set_string(settings, "mode", "card");
		obs_property_set_visible(obs_properties_get(props, "grp_card"), true);
		obs_property_set_visible(obs_properties_get(props, "grp_single"), false);
	}
	obs_data_set_string(settings, "gt_report_text", report.c_str());
	obs_data_set_string(settings, "gt_file", "");
	obs_property_set_description(rep, report.c_str());
	return true;
}

static void show_mode(obs_properties_t *props, obs_data_t *settings)
{
	std::string m = obs_data_get_string(settings, "mode");
	bool view = m == "view";
	obs_property_set_visible(obs_properties_get(props, "grp_card"), m != "single" && !view);
	obs_property_set_visible(obs_properties_get(props, "grp_single"), m == "single");
	obs_property_set_visible(obs_properties_get(props, "grp_view"), view);
	// Elemento suelto: los controles del texto o los del listado del chat
	if (m == "single") {
		bool list = is_block(settings), chat = is_chat_list(settings);
		for (const char *n : {"single_text", "single_title", "single_bg", "single_align", "single_wrap", "single_anim",
				      "single_show_if"})
			obs_property_set_visible(obs_properties_get(props, n), !list);
		for (const char *n : {"chat_bg_color", "chat_bg_opacity", "chat_author_color"})
			obs_property_set_visible(obs_properties_get(props, n), list);
		for (const char *n : {"chat_photos", "chat_newest"})
			obs_property_set_visible(obs_properties_get(props, n), chat);
		obs_property_set_description(obs_properties_get(props, "chat_author_color"), chat ? "Color del autor" : "Color de acento");
	}
	// La vista no usa clave: el enlace ya da acceso a lo que muestra
	for (const char *name : {"key_id", "key_app", "key_info"}) {
		obs_property_t *kp = obs_properties_get(props, name);
		if (kp)
			obs_property_set_visible(kp, !view);
	}
}

static bool mode_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	show_mode(props, settings);
	return true;
}

// Elegir un dato de la lista lo agrega al texto
static bool field_changed(obs_properties_t *props, obs_property_t *, obs_data_t *settings)
{
	const char *f = obs_data_get_string(settings, "single_field");
	// Al pasar de un elemento a otro cambia también el tamaño: el de un renglón no sirve para una lista, ni al revés.
	// OBS llama acá también al abrir las propiedades: si el elemento es el mismo, el tamaño elegido no se toca
	std::string applied = obs_data_get_string(settings, "single_applied"), now = is_block(settings) ? f : "";
	if (applied.empty() && now == "chat_list" && obs_data_get_int(settings, "single_h") >= 200)
		obs_data_set_string(settings, "single_applied", (applied = now).c_str()); // listado hecho con la 1.6.0
	if (applied != now) {
		int w = 800, h = 100, size = 48;
		block_size(now, w, h, size);
		obs_data_set_int(settings, "single_w", w);
		obs_data_set_int(settings, "single_h", h);
		obs_data_set_int(settings, "single_pad", now.empty() ? 0 : 16);
		obs_data_t *old = obs_data_get_obj(settings, "single_font"), *font = obs_data_create();
		obs_data_apply(font, old);
		obs_data_release(old);
		obs_data_set_int(font, "size", size);
		obs_data_set_int(font, "flags", now.empty() ? 1 : 0);
		obs_data_set_obj(settings, "single_font", font);
		obs_data_release(font);
		obs_data_set_string(settings, "single_applied", now.c_str());
	}
	if (!*f || !now.empty()) {
		show_mode(props, settings);
		return true;
	}
	std::string text = obs_data_get_string(settings, "single_text");
	if (!text.empty() && text.back() != ' ')
		text += ' ';
	obs_data_set_string(settings, "single_text", (text + f).c_str());
	obs_data_set_string(settings, "single_field", "");
	show_mode(props, settings);
	return true;
}

#ifdef _WIN32
// ---------------------------------------------------------------------------------------------------------------
// Aviso de versión nueva (21/12/2026): el plugin se instala y se actualiza con la app ICU.Live para OBS de la Microsoft
// Store. La Store actualiza la app (y la copia del plugin que trae adentro), pero la copia en la carpeta de OBS la hace la
// app cuando se abre. Al cargar, el plugin mira la versión que trae el paquete instalado (plugin\\version.txt) y, si es
// más nueva, avisa con un cartel una vez por versión y, hasta actualizar, con un aviso y un botón en las propiedades.
static const wchar_t *UPDATE_BOX_TITLE = L"ICU.Live para OBS: versión nueva";
static std::mutex update_lock;
static std::string update_version; // versión del plugin que trae la app, si es más nueva que la cargada
static std::thread update_thread;
static std::atomic<bool> update_stop{false};

// «v1.10.2» -> {1, 10, 2}
static std::vector<int> version_parts(const std::string &v)
{
	std::vector<int> out;
	int cur = -1;
	for (char c : v) {
		if (c >= '0' && c <= '9')
			cur = (cur < 0 ? 0 : cur * 10) + (c - '0');
		else if (c == '.' && cur >= 0) {
			out.push_back(cur);
			cur = -1;
		}
	}
	if (cur >= 0)
		out.push_back(cur);
	while (out.size() < 3)
		out.push_back(0);
	return out;
}

static bool version_newer(const std::string &a, const std::string &b)
{
	return version_parts(a) > version_parts(b);
}

static std::string update_file()
{
	char *p = obs_module_config_path("update.json");
	std::string out = p ? p : "";
	bfree(p);
	return out;
}

static void update_wait(int seconds)
{
	for (int i = 0; i < seconds * 10 && !update_stop; i++)
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

static std::string read_small(const std::string &path)
{
	char *txt = os_quick_read_utf8_file(path.c_str());
	std::string out = txt ? txt : "";
	bfree(txt);
	while (!out.empty() && (unsigned char)out.back() <= ' ')
		out.pop_back();
	size_t a = 0;
	while (a < out.size() && (unsigned char)out[a] <= ' ')
		a++;
	return out.substr(a);
}

static std::string plugin_dir()
{
	return programdata_dir() + "\\obs-studio\\plugins\\icu-live";
}

// Familia del paquete de la app que copió el plugin (package.txt, lo escribe la app); vacío si se copió a mano
static std::string installer_family()
{
	return read_small(plugin_dir() + "\\package.txt");
}

// Carpeta del paquete instalado de esa familia; vacío si la app ya no está instalada
static std::string package_path(const std::string &family)
{
	std::wstring fam = to_wide(family);
	UINT32 count = 0, buflen = 0;
	if (GetPackagesByPackageFamily(fam.c_str(), &count, nullptr, &buflen, nullptr) != ERROR_INSUFFICIENT_BUFFER ||
	    count == 0)
		return "";
	std::vector<PWSTR> names(count);
	std::vector<wchar_t> buf(buflen);
	if (GetPackagesByPackageFamily(fam.c_str(), &count, names.data(), &buflen, buf.data()) != ERROR_SUCCESS ||
	    count == 0)
		return "";
	UINT32 plen = 0;
	if (GetPackagePathByFullName(names[0], &plen, nullptr) != ERROR_INSUFFICIENT_BUFFER)
		return "";
	std::vector<wchar_t> path(plen);
	if (GetPackagePathByFullName(names[0], &plen, path.data()) != ERROR_SUCCESS)
		return "";
	return from_wide(path.data());
}

static void update_check(std::string family)
{
	std::string pkg = package_path(family);
	std::string latest = pkg.empty() ? "" : read_small(pkg + "\\plugin\\version.txt");
	if (latest.empty() || !version_newer(latest, ICU_PLUGIN_VERSION))
		return;
	{
		std::lock_guard<std::mutex> g(update_lock);
		update_version = latest;
	}
	blog(LOG_INFO, "[ICU.Live] la app trae una versión nueva del plugin: %s (cargada %s)", latest.c_str(),
	     ICU_PLUGIN_VERSION);
	std::string file = update_file();
	obs_data_t *st = file.empty() ? nullptr : obs_data_create_from_json_file(file.c_str());
	if (!st)
		st = obs_data_create();
	// El cartel sale una sola vez por versión, cuando OBS ya terminó de abrir
	if (latest != obs_data_get_string(st, "notified")) {
		update_wait(15);
		if (!update_stop) {
			obs_data_set_string(st, "notified", latest.c_str());
			if (!file.empty())
				obs_data_save_json_safe(st, file.c_str(), "tmp", "bak");
			std::wstring msg = to_wide("Hay una versión nueva del plugin ICU.Live: " + latest + " (tenés la " +
						   ICU_PLUGIN_VERSION + ").\n\nPara instalarla, cerrá OBS y abrí la app ICU.Live "
						   "para OBS: la copia sola.\n\n¿Abrir la app ahora?");
			int r = MessageBoxW(nullptr, msg.c_str(), UPDATE_BOX_TITLE,
					    MB_YESNO | MB_ICONINFORMATION | MB_SETFOREGROUND | MB_TOPMOST);
			if (r == IDYES && !update_stop)
				open_companion_app();
		}
	}
	obs_data_release(st);
}

#endif // _WIN32

// Listado del chat: al estirarlo con el mouse en la vista previa, OBS agranda la imagen (la letra se deformaría).
// Acá ese tamaño pasa a ser el ancho y el alto de la lista y la escala vuelve a 1, también durante el arrastre: la letra
// queda siempre del tamaño elegido y lo que cambia es cuántos mensajes entran.
struct StretchSearch {
	obs_source_t *source;
	obs_sceneitem_t *item = nullptr;
	float w = 0, h = 0;
};

static bool stretch_item(obs_scene_t *, obs_sceneitem_t *item, void *data)
{
	auto *f = (StretchSearch *)data;
	if (obs_sceneitem_is_group(item)) {
		obs_sceneitem_group_enum_items(item, stretch_item, data);
		return !f->item;
	}
	if (obs_sceneitem_get_source(item) != f->source || obs_sceneitem_locked(item) ||
	    obs_sceneitem_get_bounds_type(item) != OBS_BOUNDS_NONE)
		return true;
	struct vec2 sc;
	struct obs_sceneitem_crop crop;
	obs_sceneitem_get_scale(item, &sc);
	obs_sceneitem_get_crop(item, &crop);
	float w = (float)obs_source_get_width(f->source), h = (float)obs_source_get_height(f->source);
	// Espejado o recortado: se deja como está
	if (sc.x <= 0 || sc.y <= 0 || crop.left || crop.right || crop.top || crop.bottom ||
	    (fabsf(w * sc.x - w) < 1 && fabsf(h * sc.y - h) < 1))
		return true;
	f->item = item;
	f->w = w * sc.x;
	f->h = h * sc.y;
	obs_sceneitem_addref(item);
	return false;
}

static void stretch_task(void *param)
{
	auto *weak = (obs_weak_source_t *)param;
	obs_source_t *src = obs_weak_source_get_source(weak);
	obs_weak_source_release(weak);
	if (!src)
		return;
	StretchSearch f{src};
		obs_enum_scenes(
			[](void *data, obs_source_t *scene) {
				obs_scene_enum_items(obs_scene_from_source(scene), stretch_item, data);
				return !((StretchSearch *)data)->item;
			},
			&f);
	if (f.item) {
		int w = (int)(clampf(f.w, 40, 7680) + 0.5f), h = (int)(clampf(f.h, 40, 4320) + 0.5f);
		obs_data_t *st = obs_source_get_settings(src);
		obs_data_set_int(st, "single_w", w);
		obs_data_set_int(st, "single_h", h);
		struct vec2 one;
		vec2_set(&one, 1.0f, 1.0f);
		// Directo y no con obs_source_update, que lo deja para el cuadro siguiente: OBS calcula la escala del arrastre con
		// el tamaño de la fuente, así que tamaño y escala tienen que cambiar juntos (los dos en el hilo de la ventana)
		((IcuSource *)obs_obj_get_data(src))->apply(st);
		obs_sceneitem_set_scale(f.item, &one);
		obs_data_release(st);
		obs_sceneitem_release(f.item);
	}
	obs_source_release(src);
}

static void source_tick(void *data, float seconds)
{
	IcuSource *s = (IcuSource *)data;
	s->stretch_wait += seconds;
	if (s->chat_list && s->showing && s->stretch_wait >= 0.04f) {
		s->stretch_wait = 0;
		obs_queue_task(OBS_TASK_UI, stretch_task, obs_source_get_weak_source(s->source), false);
	}
	s->key_wait += seconds;
	s->key_retry += seconds;
	if (s->key_wait < 3)
		return;
	s->key_wait = 0;
	bool refresh;
	if (s->needs_key) {
		refresh = app_keys_stamp() != s->keys_seen || s->key_retry >= 60;
	} else {
		std::lock_guard<std::mutex> g(s->wlock);
		refresh = key_rejected(s->key);
	}
	if (refresh) {
		s->key_retry = 0;
		obs_source_update(s->source, nullptr);
	}
}

#ifdef _WIN32
static bool open_app_clicked(obs_properties_t *, obs_property_t *, void *)
{
	open_companion_app();
	return false;
}

// Arriba de las propiedades: el aviso y el botón, mientras la app traiga una versión más nueva
static void update_properties(obs_properties_t *props)
{
	std::string v;
	{
		std::lock_guard<std::mutex> g(update_lock);
		v = update_version;
	}
	if (v.empty())
		return;
	std::string text = "Hay una versión nueva del plugin: " + v + " (tenés la " ICU_PLUGIN_VERSION
			   "). Cerrá OBS y abrí la app ICU.Live para OBS para instalarla.";
	obs_property_t *info = obs_properties_add_text(props, "update_info", text.c_str(), OBS_TEXT_INFO);
	obs_property_text_set_info_type(info, OBS_TEXT_INFO_WARNING);
	obs_properties_add_button(props, "update_open", "Abrir ICU.Live para OBS", open_app_clicked);
}

#else
#ifdef __APPLE__
#define KEY_FIELD_INFO "La clave de la API de tu canal (icu.live > Integración). Se guarda en el Llavero de la Mac, no en la escena."
#else
#define KEY_FIELD_INFO \
	"La clave de la API de tu canal (icu.live > Integración). Se guarda en un archivo que solo puede leer tu usuario " \
	"(~/.config/ICU.Live/obs/keys.json), no en la escena."
#endif

static bool open_web_clicked(obs_properties_t *, obs_property_t *, void *)
{
	open_url("https://icu.live/");
	return false;
}

// El primer clic pide confirmación en el mismo botón; el segundo la quita (de todas las fuentes que la usan)
static bool remove_key_clicked(obs_properties_t *, obs_property_t *prop, void *data)
{
	auto *s = (IcuSource *)data;
	uint64_t now = os_gettime_ns();
	if (!s->remove_asked || now - s->remove_asked > 15000000000ULL) {
		s->remove_asked = now;
		obs_property_set_description(prop, "¿Quitarla? Tocá de nuevo para confirmar");
		return true;
	}
	s->remove_asked = 0;
	obs_source_t *src = s->source;
	obs_data_t *st = obs_source_get_settings(src);
	std::string id = obs_data_get_string(st, "key_id");
	std::vector<AppKey> all = app_keys();
	// Con una sola clave se usa esa, aunque la fuente tenga elegida una que ya no está
	bool listed = false;
	for (auto &k : all)
		listed = listed || k.id == id;
	if (!listed && all.size() == 1)
		id = all[0].id;
	if (!id.empty())
		key_remove(id);
	obs_data_set_string(st, "key_id", "");
	obs_data_release(st);
	obs_property_set_description(prop, "Clave quitada");
	obs_property_set_enabled(prop, false);
	obs_source_update(src, nullptr);
	return true;
}
#endif

static obs_properties_t *icu_properties(void *p)
{
	// Etiquetas cortas y grupos: la ventana de OBS arma dos columnas y la de las etiquetas toma el ancho de la más
	// larga, así que con etiquetas largas los campos quedaban angostos y cortados. El detalle va en el «?» (tooltip).
	obs_properties_t *props = obs_properties_create();
	// Los cambios se aplican al cerrar la ventana: evita una consulta por cada tecla
	obs_properties_set_flags(props, OBS_PROPERTIES_DEFER_UPDATE);
#ifdef _WIN32
	update_properties(props);
#endif
	// El canal sale de la clave cargada en la app ICU.Live para OBS. Con una sola no se muestra nada: no hay qué elegir
	//. La lista aparece con más de un canal, y sin ninguno, el aviso y el botón que abre la app.
	std::vector<AppKey> akeys = app_keys();
	std::string cur_id, cur_ref, cur_hint;
	if (p) {
		obs_data_t *cur = obs_source_get_settings(((IcuSource *)p)->source);
		cur_id = obs_data_get_string(cur, "key_id");
		cur_ref = obs_data_get_string(cur, "key_ref");
		cur_hint = obs_data_get_string(cur, "key_hint");
		obs_data_release(cur);
	}
	std::string legacy_key = cur_ref.empty() ? "" : load_key(cur_ref);
	bool dead = !legacy_key.empty() && key_rejected(legacy_key);
	bool legacy = !legacy_key.empty() && !dead;
	bool app_dead = false;
	for (auto &k : akeys)
		if ((akeys.size() == 1 || k.id == cur_id) && key_rejected(decrypt_b64(k.enc)))
			app_dead = true;
	bool gone = !cur_id.empty();
	for (auto &k : akeys)
		if (k.id == cur_id)
			gone = false;
	if ((akeys.empty() && !legacy) || app_dead) {
		obs_property_t *ki = obs_properties_add_text(
			props, "key_info",
			dead || app_dead ? KEY_DEAD_INFO : KEY_NONE_INFO,
			OBS_TEXT_INFO);
		obs_property_text_set_info_type(ki, OBS_TEXT_INFO_WARNING);
#ifdef _WIN32
		obs_properties_add_button(props, "key_app", "Abrir ICU.Live para OBS", open_app_clicked);
#else
		obs_properties_add_button(props, "key_web", "Abrir icu.live", open_web_clicked);
#endif
	}
	if (akeys.size() + (legacy ? 1 : 0) > 1 || (gone && !akeys.empty())) {
		obs_property_t *keyp =
			obs_properties_add_list(props, "key_id", "Canal", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
		std::string first = legacy ? "El que ya usaba esta fuente (clave …" + cur_hint + ")" : "Elegí un canal";
		obs_property_list_add_string(keyp, first.c_str(), "");
		for (auto &k : akeys) {
			// El nombre de la consulta solo si hace falta para distinguir dos claves del mismo canal
			int same = 0;
			for (auto &o : akeys)
				same += o.channel == k.channel;
			std::string label = k.channel.empty() ? k.name : k.channel;
			if (label.empty())
				label = "Clave …" + k.hint;
			if (same > 1 && !k.channel.empty())
				label += " · " + (k.name.empty() ? "…" + k.hint : k.name);
			obs_property_list_add_string(keyp, label.c_str(), k.id.c_str());
		}
		obs_property_set_long_description(
			keyp, KEY_LIST_INFO);
	}
#ifndef _WIN32
	obs_property_t *nk = obs_properties_add_text(props, "new_key", "Clave nueva", OBS_TEXT_PASSWORD);
	obs_property_set_long_description(nk, KEY_FIELD_INFO);
	if (p && !akeys.empty() && (akeys.size() == 1 || (!cur_id.empty() && !gone)))
		obs_properties_add_button2(props, "key_remove", "Quitar la clave de este canal", remove_key_clicked, p);
#endif

	obs_property_t *mode =
		obs_properties_add_list(props, "mode", "Tipo", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(mode, "Tarjeta (placa armada)", "card");
	obs_property_list_add_string(mode, "Elemento suelto", "single");
	obs_property_list_add_string(mode, "Vista de la web", "view");
	obs_property_set_modified_callback(mode, mode_changed);

	// Tarjeta
	obs_properties_t *card = obs_properties_create();
	obs_property_t *list = obs_properties_add_list(card, "template", "Plantilla", OBS_COMBO_TYPE_LIST,
						       OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(list, "Personalizada", "");
	for (auto &t : TEMPLATES)
		obs_property_list_add_string(list, t[1], t[0]);
	obs_property_set_long_description(list, "Al elegir otra plantilla se reemplaza el diseño de abajo.");
	obs_property_set_modified_callback(list, template_changed);
	obs_property_t *cc = obs_properties_add_int_slider(card, "chat_count", "Mensajes", 1, 12, 1);
	obs_property_set_long_description(cc, "Cuántos mensajes del chat se ven a la vez.");
	obs_property_set_modified_callback(cc, chat_list_changed);
	obs_property_t *ccol = obs_properties_add_int_slider(card, "chat_cols", "Columnas", 1, 4, 1);
	obs_property_set_long_description(ccol, "En cuántas columnas se reparten. Con 3 columnas y 3 mensajes queda una "
						"sola fila a lo ancho de la pantalla.");
	obs_property_set_modified_callback(ccol, chat_list_changed);
	obs_property_t *cord =
		obs_properties_add_list(card, "chat_order", "Sentido", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(cord, "El más nuevo abajo (los anteriores suben)", "up");
	obs_property_list_add_string(cord, "El más nuevo arriba (los anteriores bajan)", "down");
	obs_property_list_add_string(cord, "El más nuevo a la izquierda (corren a la derecha)", "ltr");
	obs_property_list_add_string(cord, "El más nuevo a la derecha (corren a la izquierda)", "rtl");
	obs_property_set_modified_callback(cord, chat_list_changed);
	obs_property_t *cpos =
		obs_properties_add_list(card, "chat_pos", "Ubicación", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(cpos, "Abajo de la pantalla", "bottom");
	obs_property_list_add_string(cpos, "Arriba de la pantalla", "top");
	obs_property_set_modified_callback(cpos, chat_list_changed);

	// Estilo: para todas las plantillas (también las personalizadas y los GT importados)
	obs_property_t *sf = obs_properties_add_font(card, "style_font", "Letra");
	obs_property_set_long_description(sf, "Tipo de letra de todos los textos de la placa. Si se elige negrita, todos "
					      "los textos van en negrita; el tamaño se ajusta abajo, en «Tamaño».");
	obs_property_t *ss = obs_properties_add_int_slider(card, "style_size", "Tamaño", 50, 200, 5);
	obs_property_int_set_suffix(ss, " %");
	obs_property_set_long_description(ss, "Agranda o achica todos los textos. Si un texto no entra en su caja, se "
					      "achica solo hasta entrar.");
	obs_properties_add_bool(card, "style_shadow", "Sombra en los textos");
	obs_property_t *sa =
		obs_properties_add_list(card, "style_anim", "Animación", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(sa, "La de la plantilla", "");
	obs_property_list_add_string(sa, "Sin animación", "none");
	obs_property_list_add_string(sa, "Aparece de a poco", "fade");
	obs_property_list_add_string(sa, "Sube", "slide");
	obs_property_list_add_string(sa, "Baja", "drop");
	obs_property_list_add_string(sa, "Entra por la izquierda", "left");
	obs_property_list_add_string(sa, "Entra por la derecha", "right");
	obs_property_list_add_string(sa, "Crece", "pop");
	obs_property_list_add_string(sa, "Rebota", "bounce");
	obs_property_set_long_description(sa, "Cómo entra lo que cambia (por ejemplo, el mensaje nuevo del chat).");
	const char *colors[][3] = {
		{"style_bg", "Fondo", "Fondo de las cajas de la placa."},
		{"style_accent", "Acento", "Barras, rayas y detalles de color."},
		{"style_title", "Títulos", "Títulos, autores del chat y números destacados."},
		{"style_text", "Texto", "Texto principal (mensajes, valores)."},
		{"style_text2", "Texto secundario", "Aclaraciones y textos más tenues."},
		{"style_rail", "Fondo de barras", "La parte vacía de las barras de progreso y de las encuestas."}};
	for (auto &c : colors)
		obs_property_set_long_description(obs_properties_add_color_alpha(card, c[0], c[1]), c[2]);
	obs_property_t *gt = obs_properties_add_path(card, "gt_file", "Importar título GT", OBS_PATH_FILE,
						     "Títulos GT (*.gtzip)", nullptr);
	obs_property_set_long_description(
		gt, "Un título GT de vMix (.gtzip). Convierte el título al diseño de abajo (reemplaza el diseño actual). "
		    "Los textos cuyo nombre es una columna de la API quedan conectados a ese dato; las animaciones y los "
		    "efectos no se importan.");
	obs_property_set_modified_callback(gt, gt_chosen);
	obs_properties_add_text(card, "gt_report", "", OBS_TEXT_INFO);
	obs_property_t *layout = obs_properties_add_text(card, "layout", "Diseño (JSON)", OBS_TEXT_MULTILINE);
	obs_property_set_long_description(
		layout, "Elementos «rect» y «text» con x, y, w, h y color (#AARRGGBB). Los textos usan marcadores "
			"{parte.campo}, por ejemplo {channel.viewers:n} o {chat.messages_1_text}; «:n» separa los miles. "
			"«show_if» muestra la placa o el elemento solo si ese campo trae algo.");
	obs_properties_add_group(props, "grp_card", "Tarjeta", OBS_GROUP_NORMAL, card);

	// Elemento suelto
	obs_properties_t *single = obs_properties_create();
	obs_property_t *field = obs_properties_add_list(single, "single_field", "Agregar dato", OBS_COMBO_TYPE_LIST,
							OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(field, "(elegir para agregarlo al texto)", "");
	for (auto &f : SINGLE_FIELDS)
		obs_property_list_add_string(field, f[1], f[0]);
	obs_property_set_modified_callback(field, field_changed);
	obs_property_t *text = obs_properties_add_text(single, "single_text", "Texto", OBS_TEXT_DEFAULT);
	obs_property_set_long_description(
		text, "Texto fijo con datos entre llaves, por ejemplo «{channel.viewers:n} espectadores». Se puede usar "
		      "cualquier campo de la API ({parte.campo}); «:n» separa los miles.");
	obs_property_t *ttl = obs_properties_add_text(single, "single_title", "Título", OBS_TEXT_DEFAULT);
	obs_property_set_long_description(ttl, "Opcional: un rótulo chico encima del dato, por ejemplo «Espectadores».");
	obs_properties_add_font(single, "single_font", "Tipografía");
	obs_properties_add_color_alpha(single, "single_color", "Color del texto");
	obs_property_t *bg = obs_properties_add_color_alpha(single, "single_bg", "Color del fondo");
	obs_property_set_long_description(bg, "Transparente = sin fondo.");
	obs_property_t *align = obs_properties_add_list(single, "single_align", "Alineación", OBS_COMBO_TYPE_LIST,
							OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(align, "Izquierda", "left");
	obs_property_list_add_string(align, "Centro", "center");
	obs_property_list_add_string(align, "Derecha", "right");
	obs_property_int_set_suffix(obs_properties_add_int(single, "single_w", "Ancho", 1, 7680, 1), " px");
	obs_property_int_set_suffix(obs_properties_add_int(single, "single_h", "Alto", 1, 4320, 1), " px");
	obs_property_t *pad = obs_properties_add_int(single, "single_pad", "Margen", 0, 500, 1);
	obs_property_int_set_suffix(pad, " px");
	obs_property_set_long_description(pad, "A los costados del texto (en el listado del chat, también del lado del mensaje nuevo).");
	// Solo para «Chat: Listado»
	obs_properties_add_color(single, "chat_author_color", "Color del autor");
	obs_properties_add_color(single, "chat_bg_color", "Color del fondo");
	obs_property_t *cbo = obs_properties_add_int_slider(single, "chat_bg_opacity", "Opacidad del fondo", 0, 100, 1);
	obs_property_int_set_suffix(cbo, " %");
	obs_property_set_long_description(cbo, "0 % = fondo transparente.");
	obs_property_t *cn = obs_properties_add_list(single, "chat_newest", "Mensaje nuevo", OBS_COMBO_TYPE_LIST,
						     OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(cn, "Abajo", "bottom");
	obs_property_list_add_string(cn, "Arriba", "top");
	obs_property_t *cph = obs_properties_add_bool(single, "chat_photos", "Foto del usuario");
	obs_property_set_long_description(cph, "La foto de cada autor a la izquierda del mensaje.");
	obs_property_t *wrap = obs_properties_add_bool(single, "single_wrap", "Varios renglones");
	obs_property_set_long_description(wrap, "Partir el texto en renglones si no entra en el ancho.");
	obs_property_t *an = obs_properties_add_list(single, "single_anim", "Animación", OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_STRING);
	obs_property_list_add_string(an, "Sin animación", "");
	obs_property_list_add_string(an, "Aparecer", "fade");
	obs_property_list_add_string(an, "Subir", "slide");
	obs_property_list_add_string(an, "Bajar", "drop");
	obs_property_list_add_string(an, "Desde la izquierda", "left");
	obs_property_list_add_string(an, "Desde la derecha", "right");
	obs_property_list_add_string(an, "Crecer", "pop");
	obs_property_list_add_string(an, "Rebotar", "bounce");
	obs_property_set_long_description(an, "Cómo entra el texto cada vez que cambia (un mensaje nuevo, un número nuevo).");
	obs_property_t *sif = obs_properties_add_text(single, "single_show_if", "Mostrar solo si", OBS_TEXT_DEFAULT);
	obs_property_set_long_description(
		sif, "Opcional: un campo (por ejemplo polls.poll_active); el elemento se ve solo si trae algo.");
	obs_properties_add_group(props, "grp_single", "Elemento", OBS_GROUP_NORMAL, single);

	// Vista de la web: la que se arma en icu.live > Integración > Vistas para superponer
	obs_properties_t *view = obs_properties_create();
	obs_property_t *vu = obs_properties_add_text(view, "view_url", "Enlace", OBS_TEXT_DEFAULT);
	obs_property_set_long_description(
		vu, "El enlace de la vista (icu.live > Integración > Vistas para superponer). La placa se dibuja como en "
		    "la web y se actualiza sola cuando la cambiás ahí; los datos llegan en tiempo real. No hace falta clave.");
	obs_properties_add_group(props, "grp_view", "Vista", OBS_GROUP_NORMAL, view);

	// Conexión
	obs_properties_t *conn = obs_properties_create();
	obs_property_int_set_suffix(obs_properties_add_int(conn, "interval", "Si se corta el tiempo real, consultar cada", 1, 60, 1), " s");
	obs_property_t *fd = obs_properties_add_int(conn, "fade_ms", "Fundido", 0, 5000, 50);
	obs_property_int_set_suffix(fd, " ms");
	obs_property_set_long_description(
		fd, "La placa y cada elemento aparecen y desaparecen de a poco (por ejemplo cuando empieza o termina una "
		    "encuesta, o cuando un texto queda vacío). 0 = sin fundido.");
	obs_property_t *ha = obs_properties_add_int(conn, "hide_after", "Ocultar sin datos a los", 0, 3600, 5);
	obs_property_int_set_suffix(ha, " s");
	obs_property_set_long_description(
		ha, "Si la API no responde (sin conexión, clave mala…) durante ese tiempo, la placa se oculta en vez de "
		    "quedar con números viejos. 0 = no ocultar nunca.");
	obs_properties_add_text(conn, "base_url", "Dirección API", OBS_TEXT_DEFAULT);
	obs_properties_add_group(props, "grp_conn", "Conexión", OBS_GROUP_NORMAL, conn);

	std::string st = "Estado: ";
	bool error = false;
	if (p) {
		auto *s = (IcuSource *)p;
		std::lock_guard<std::mutex> g(s->lock);
		error = !s->layout_error.empty();
		st += error ? s->layout_error : s->status;
	}
	obs_property_t *status = obs_properties_add_text(props, "status", st.c_str(), OBS_TEXT_INFO);
	if (error)
		obs_property_text_set_info_type(status, OBS_TEXT_INFO_ERROR);
	return props;
}

// Dibuja una textura premultiplicada con una opacidad (el efecto de OBS no la trae)
static gs_effect_t *fade_effect = nullptr;
static const char *FADE_EFFECT = R"(
uniform float4x4 ViewProj;
uniform texture2d image;
uniform float opacity;
sampler_state def_sampler { Filter = Linear; AddressU = Clamp; AddressV = Clamp; };
struct VertInOut { float4 pos : POSITION; float2 uv : TEXCOORD0; };
VertInOut VSDefault(VertInOut vert_in)
{
	VertInOut vert_out;
	vert_out.pos = mul(float4(vert_in.pos.xyz, 1.0), ViewProj);
	vert_out.uv = vert_in.uv;
	return vert_out;
}
float4 PSDraw(VertInOut vert_in) : TARGET
{
	return image.Sample(def_sampler, vert_in.uv) * opacity;
}
technique Draw
{
	pass
	{
		vertex_shader = VSDefault(vert_in);
		pixel_shader = PSDraw(vert_in);
	}
}
)";

// Acerca la opacidad a su objetivo: de 0 a 1 en fade_s segundos
static float step_alpha(float a, bool target, float dt, float fade_s)
{
	float t = target ? 1.0f : 0.0f;
	if (a < 0 || fade_s <= 0)
		return t;
	float d = dt / fade_s;
	return a < t ? (a + d > t ? t : a + d) : (a - d < t ? t : a - d);
}

static void draw_rect(const Element &e, float frac = 1.0f, float opacity = 1.0f)
{
	gs_effect_t *solid = obs_get_base_effect(OBS_EFFECT_SOLID);
	gs_eparam_t *color = gs_effect_get_param_by_name(solid, "color");
	struct vec4 c;
	// vec4_from_rgba espera 0xAABBGGRR; el diseño trae #AARRGGBB
	uint32_t r = (e.argb >> 16) & 0xFF, g = (e.argb >> 8) & 0xFF, b = e.argb & 0xFF,
		 a = (uint32_t)(((e.argb >> 24) & 0xFF) * opacity + 0.5f);
	vec4_from_rgba(&c, r | (g << 8) | (b << 16) | (a << 24));
	gs_effect_set_vec4(color, &c);
	gs_blend_state_push();
	// El alfa se acumula como ONE / INVSRCALPHA: así queda bien también dentro de filtros, grupos y transiciones
	gs_blend_function_separate(GS_BLEND_SRCALPHA, GS_BLEND_INVSRCALPHA, GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
	gs_matrix_push();
	// Una barra vertical crece desde abajo
	gs_matrix_translate3f(e.x, e.fill_dir == "y" ? e.y + e.h * (1.0f - frac) : e.y, 0.0f);
	while (gs_effect_loop(solid, "Solid"))
		gs_draw_sprite(nullptr, 0, (uint32_t)(e.fill_dir == "x" ? e.w * frac : e.w),
			       (uint32_t)(e.fill_dir == "y" ? e.h * frac : e.h));
	gs_matrix_pop();
	gs_blend_state_pop();
}

// Pasa a la textura lo que dibujó el hilo de fondo
static void apply_pixels(Element &e)
{
	if (!e.dirty)
		return;
	if (e.tex)
		gs_texture_destroy(e.tex);
	e.tex = nullptr;
	if (!e.pixels.empty()) {
		const uint8_t *rows = e.pixels.data();
		e.tex = gs_texture_create((uint32_t)e.w, (uint32_t)e.h, GS_BGRA, 1, &rows, 0);
	}
	e.dirty = false;
}

// Cómo se ve la entrada animada en este momento: corrimiento, escala y opacidad (0,45 s)
struct AnimPose {
	float dx = 0, dy = 0, scale = 1, alpha = 1;
};

static AnimPose anim_pose(const Element &e, uint64_t now)
{
	AnimPose a;
	if (e.anim.empty() || !e.anim_start)
		return a;
	float p = (float)((now - e.anim_start) / 1e9) / 0.45f;
	if (p >= 1)
		return a;
	if (p < 0)
		p = 0;
	float q = 1 - p, ease = 1 - q * q * q; // sale rápido y frena
	a.alpha = ease;
	if (e.anim == "slide")
		a.dy = q * q * e.h * 0.6f;
	else if (e.anim == "drop")
		a.dy = -q * q * e.h * 0.6f;
	else if (e.anim == "left")
		a.dx = -q * q * (e.w < 400 ? e.w : 400) * 0.5f;
	else if (e.anim == "right")
		a.dx = q * q * (e.w < 400 ? e.w : 400) * 0.5f;
	else if (e.anim == "pop")
		a.scale = 0.6f + 0.4f * ease;
	else if (e.anim == "bounce") {
		// Pasa un poco del tamaño y vuelve (como easeOutBack)
		float c = 1.70158f, x = p - 1;
		a.scale = 0.5f + 0.5f * (1 + (c + 1) * x * x * x + c * x * x);
	}
	return a;
}

static void draw_texture(Element &e, float opacity, const AnimPose &pose = AnimPose())
{
	opacity *= pose.alpha;
	if (!e.tex || opacity <= 0)
		return;
	gs_effect_t *eff = fade_effect ? fade_effect : obs_get_base_effect(OBS_EFFECT_DEFAULT);
	gs_effect_set_texture(gs_effect_get_param_by_name(eff, "image"), e.tex);
	if (fade_effect)
		gs_effect_set_float(gs_effect_get_param_by_name(eff, "opacity"), opacity);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA); // la textura viene premultiplicada
	gs_matrix_push();
	if (pose.scale != 1) {
		// Escala desde el centro del elemento
		gs_matrix_translate3f(e.x + pose.dx + e.w / 2, e.y + pose.dy + e.h / 2, 0.0f);
		gs_matrix_scale3f(pose.scale, pose.scale, 1.0f);
		gs_matrix_translate3f(-e.w / 2, -e.h / 2, 0.0f);
	} else
		gs_matrix_translate3f(e.x + pose.dx, e.y + pose.dy, 0.0f);
	if (e.is_chat && !e.newest_top)
		gs_matrix_translate3f(0.0f, e.h - (float)gs_texture_get_height(e.tex), 0.0f);
	while (gs_effect_loop(eff, "Draw")) {
		if (e.is_chat) // siempre a tamaño real: la letra no se estira
			gs_draw_sprite(e.tex, 0, 0, 0);
		else
			gs_draw_sprite(e.tex, 0, (uint32_t)e.w, (uint32_t)e.h);
	}
	gs_matrix_pop();
	gs_blend_state_pop();
}

static void icu_render(void *p, gs_effect_t *)
{
	auto *s = (IcuSource *)p;
	std::lock_guard<std::mutex> g(s->lock);
	for (auto *t : s->graveyard)
		gs_texture_destroy(t);
	s->graveyard.clear();
	auto shown = [&](const std::string &field) {
		if (field.empty())
			return true;
		// «!campo»: se muestra si el campo NO trae nada (por ejemplo «¡Meta alcanzada!» y «Faltan…»)
		bool neg = field[0] == '!';
		auto it = s->data.find(neg ? field.substr(1) : field);
		bool v = it != s->data.end() && truthy(it->second);
		return neg ? !v : v;
	};
	uint64_t now = os_gettime_ns();
	float dt = s->last_render ? (float)((now - s->last_render) / 1e9) : 0.0f;
	if (dt > 0.5f)
		dt = 0.5f;
	s->last_render = now;
	// Sin datos recientes (clave mala, sin conexión) la placa no se muestra con la caja vacía ni con números viejos;
	// tampoco si su show_if no trae nada. Aparece y desaparece con un fundido.
	bool plate_on = !(s->uses_api && !s->has_data) && shown(s->show_if) && !s->manual_off;
	auto group_on = [&](const Element &e) { return e.group.empty() || !s->groups_off.count(e.group); };
	s->plate_alpha = step_alpha(s->plate_alpha, plate_on, dt, s->fade_s);
	if (s->plate_alpha <= 0) {
		// Oculta: igual se pasan los dibujos nuevos y los elementos quedan en su estado, sin fundido pendiente
		for (auto &e : s->elements) {
			apply_pixels(e);
			bool on = shown(e.show_if) && group_on(e) && (!(e.is_text || e.is_image || e.is_shape) || (e.tex && !e.shown.empty()));
			e.alpha = on ? 1.0f : 0.0f;
		}
		return;
	}
	for (auto &e : s->elements) {
		if (e.is_text || e.is_image || e.is_shape) {
			// Un texto que quedó vacío se desvanece con lo último que mostraba antes de borrarse
			bool pending_empty = e.dirty && e.pixels.empty() && e.tex && s->fade_s > 0 && e.alpha > 0;
			if (!pending_empty)
				apply_pixels(e);
			bool on = !pending_empty && shown(e.show_if) && group_on(e) && e.tex && !e.shown.empty();
			e.alpha = step_alpha(e.alpha, on, dt, s->fade_s);
			if (pending_empty && e.alpha <= 0)
				apply_pixels(e);
			draw_texture(e, e.alpha * s->plate_alpha, anim_pose(e, now));
			continue;
		}
		e.alpha = step_alpha(e.alpha, shown(e.show_if) && group_on(e), dt, s->fade_s);
		if (e.alpha <= 0)
			continue;
		float frac = 1.0f;
		if (!e.fill.empty()) {
			auto it = s->data.find(e.fill);
			double v = it == s->data.end() ? 0 : os_strtod(it->second.c_str());
			float target = (float)(v / e.fill_max);
			target = target < 0 ? 0 : (target > 1 ? 1 : target);
			// La barra llega al valor nuevo en medio segundo, más o menos
			if (e.fill_now < 0)
				e.fill_now = target;
			else
				e.fill_now += (target - e.fill_now) * (dt * 6 > 1 ? 1 : dt * 6);
			frac = e.fill_now;
			if (frac * (e.fill_dir == "x" ? e.w : e.h) < 1)
				continue;
		}
		draw_rect(e, frac, e.alpha * s->plate_alpha);
	}
}

static uint32_t icu_width(void *p)
{
	return ((IcuSource *)p)->width;
}

static uint32_t icu_height(void *p)
{
	return ((IcuSource *)p)->height;
}

MODULE_EXPORT bool obs_module_load(void)
{
#ifdef _WIN32
	// Si la app que copió el plugin se desinstaló (MSIX no deja borrar la copia), el plugin no registra la fuente
	std::string family = installer_family();
	if (!family.empty() && package_path(family).empty()) {
		blog(LOG_WARNING, "[ICU.Live] la app ICU.Live para OBS ya no está instalada: el plugin no se carga (%s)",
		     plugin_dir().c_str());
		return true;
	}
#endif
	obs_source_info info = {};
	info.id = "icu_live_source";
	info.type = OBS_SOURCE_TYPE_INPUT;
	info.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_CUSTOM_DRAW;
	info.icon_type = OBS_ICON_TYPE_TEXT;
	info.get_name = icu_get_name;
	info.create = icu_create;
	info.destroy = icu_destroy;
	info.update = icu_update;
#ifndef _WIN32
	info.save = icu_save;
#endif
	info.get_defaults = icu_defaults;
	info.get_properties = icu_properties;
	info.video_tick = source_tick;
	info.video_render = icu_render;
	info.get_width = icu_width;
	info.get_height = icu_height;
	info.show = icu_show;
	info.hide = icu_hide;
	obs_register_source(&info);
	obs_enter_graphics();
	char *err = nullptr;
	fade_effect = gs_effect_create(FADE_EFFECT, "icu-live-fade", &err);
	if (!fade_effect)
		blog(LOG_WARNING, "[ICU.Live] no se pudo crear el efecto de fundido: %s", err ? err : "");
	bfree(err);
	obs_leave_graphics();
	blog(LOG_INFO, "[ICU.Live] plugin cargado (versión %s)", ICU_PLUGIN_VERSION);
#ifdef _WIN32
	update_stop = false;
	if (!family.empty())
		update_thread = std::thread(update_check, family);
#endif
	return true;
}

MODULE_EXPORT void obs_module_unload(void)
{
#ifdef _WIN32
	// El aviso de versión: se corta la consulta y, si el cartel quedó abierto, se cierra antes de esperar al hilo
	update_stop = true;
	if (HWND box = FindWindowW(L"#32770", UPDATE_BOX_TITLE))
		PostMessageW(box, WM_COMMAND, IDNO, 0);
	if (update_thread.joinable())
		update_thread.join();
#endif
	// Las conexiones en tiempo real se cortan y se esperan (no pueden quedar hilos andando sin el plugin)
	std::vector<std::shared_ptr<WsConn>> conns;
	{
		std::lock_guard<std::mutex> g(ws_lock);
		ws_unloading = true;
		for (auto &c : ws_all) {
			c->stop = true;
			ws_close_handles(*c);
		}
		conns = ws_all;
		ws_conns.clear();
	}
	for (auto &c : conns)
		if (c->th.joinable())
			c->th.join();
	if (fade_effect) {
		obs_enter_graphics();
		gs_effect_destroy(fade_effect);
		obs_leave_graphics();
		fade_effect = nullptr;
	}
}
