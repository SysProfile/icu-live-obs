// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Importa un título GT de vMix (.gtzip) al diseño JSON de la fuente ICU.Live.
//
// Un .gtzip es un zip con document.xml (la composición: capas, rectángulos, elipses, triángulos, textos, imágenes),
// resources.xml (qué entrada del zip es cada imagen) y las imágenes. vMix guarda las entradas sin comprimir; si alguna
// viene comprimida se descomprime con el zlib.dll que trae OBS.
//
// Se convierte lo que se ve quieto: posición, tamaño, colores (lisos o degradados), bordes, letras e imágenes. Las
// animaciones, efectos, recortes y máscaras quedan afuera y se avisa en el informe. Un texto cuyo nombre es una
// columna de la API (como en los títulos del portal: «viewers», «messages_1_text»…) queda conectado a ese dato; el
// resto queda como texto fijo, que se puede editar en el diseño.
#include "gt-import.h"

#include <obs-module.h>
#include <util/platform.h>

#ifdef _WIN32
#include <windows.h>
#include <shlwapi.h>
#include <xmllite.h>
#include <wrl/client.h>
#else
#include <strings.h>
#include <zlib.h>
typedef uint8_t BYTE;
#define _stricmp strcasecmp
#endif

#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <set>

#ifdef _WIN32
using Microsoft::WRL::ComPtr;
#endif

// ---------------------------------------------------------------------------------------------------------------
// Zip

struct ZipEntry {
	std::string name;
	uint16_t method = 0;
	uint32_t csize = 0, usize = 0, offset = 0;
};

static uint16_t rd16(const std::vector<BYTE> &z, size_t p)
{
	return p + 2 <= z.size() ? (uint16_t)(z[p] | (z[p + 1] << 8)) : 0;
}

static uint32_t rd32(const std::vector<BYTE> &z, size_t p)
{
	return p + 4 <= z.size() ? (uint32_t)(z[p] | (z[p + 1] << 8) | (z[p + 2] << 16) | ((uint32_t)z[p + 3] << 24)) : 0;
}

static bool zip_list(const std::vector<BYTE> &z, std::vector<ZipEntry> &out)
{
	if (z.size() < 22)
		return false;
	size_t eocd = std::string::npos;
	size_t stop = z.size() > 65557 ? z.size() - 65557 : 0;
	for (size_t p = z.size() - 22 + 1; p-- > stop;)
		if (rd32(z, p) == 0x06054b50) {
			eocd = p;
			break;
		}
	if (eocd == std::string::npos)
		return false;
	uint16_t count = rd16(z, eocd + 10);
	size_t p = rd32(z, eocd + 16);
	if (count > 1000)
		return false;
	for (uint16_t i = 0; i < count; i++) {
		if (rd32(z, p) != 0x02014b50)
			return false;
		ZipEntry e;
		e.method = rd16(z, p + 10);
		e.csize = rd32(z, p + 20);
		e.usize = rd32(z, p + 24);
		uint16_t nlen = rd16(z, p + 28), elen = rd16(z, p + 30), clen = rd16(z, p + 32);
		e.offset = rd32(z, p + 42);
		if (p + 46 + nlen > z.size())
			return false;
		e.name.assign((const char *)&z[p + 46], nlen);
		out.push_back(e);
		p += 46 + (size_t)nlen + elen + clen;
	}
	return true;
}

#ifdef _WIN32
// zlib de OBS, cargado al usarlo (estructura z_stream de zlib en Windows de 64 bits)
struct ZStream {
	const BYTE *next_in;
	unsigned avail_in;
	unsigned long total_in;
	BYTE *next_out;
	unsigned avail_out;
	unsigned long total_out;
	const char *msg;
	void *state, *zalloc, *zfree, *opaque;
	int data_type;
	unsigned long adler, reserved;
};
typedef const char *(*zlibVersion_t)(void);
typedef int (*inflateInit2_t)(ZStream *, int, const char *, int);
typedef int (*inflate_t)(ZStream *, int);
typedef int (*inflateEnd_t)(ZStream *);

static bool inflate_raw(const BYTE *in, size_t inlen, std::vector<BYTE> &out, size_t usize)
{
	HMODULE z = GetModuleHandleW(L"zlib.dll");
	if (!z) // solo la de la carpeta de OBS (nunca una del directorio actual)
		z = LoadLibraryExW(L"zlib.dll", nullptr, LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
	if (!z)
		return false;
	auto ver = (zlibVersion_t)GetProcAddress(z, "zlibVersion");
	auto init = (inflateInit2_t)GetProcAddress(z, "inflateInit2_");
	auto inf = (inflate_t)GetProcAddress(z, "inflate");
	auto end = (inflateEnd_t)GetProcAddress(z, "inflateEnd");
	if (!ver || !init || !inf || !end)
		return false;
	ZStream s = {};
	if (init(&s, -15, ver(), (int)sizeof(ZStream)) != 0)
		return false;
	out.assign(usize, 0);
	s.next_in = in;
	s.avail_in = (unsigned)inlen;
	s.next_out = out.data();
	s.avail_out = (unsigned)usize;
	int r = inf(&s, 4 /* Z_FINISH */);
	end(&s);
	return r == 1 /* Z_STREAM_END */ && s.total_out == usize;
}

#else
static bool inflate_raw(const BYTE *in, size_t inlen, std::vector<BYTE> &out, size_t usize)
{
	z_stream s = {};
	if (inflateInit2(&s, -15) != Z_OK)
		return false;
	out.assign(usize, 0);
	s.next_in = (Bytef *)in;
	s.avail_in = (uInt)inlen;
	s.next_out = out.data();
	s.avail_out = (uInt)usize;
	int r = inflate(&s, Z_FINISH);
	inflateEnd(&s);
	return r == Z_STREAM_END && s.total_out == usize;
}
#endif

static bool zip_read(const std::vector<BYTE> &z, const ZipEntry &e, std::vector<BYTE> &out)
{
	if (e.usize > 30 * 1024 * 1024 || e.csize > 30 * 1024 * 1024)
		return false;
	size_t p = e.offset;
	if (rd32(z, p) != 0x04034b50)
		return false;
	size_t data = p + 30 + rd16(z, p + 26) + rd16(z, p + 28);
	if (data + e.csize > z.size())
		return false;
	if (e.method == 0) {
		if (e.csize != e.usize)
			return false;
		out.assign(z.begin() + data, z.begin() + data + e.csize);
		return true;
	}
	if (e.method == 8)
		return inflate_raw(&z[data], e.csize, out, e.usize);
	return false;
}

// ---------------------------------------------------------------------------------------------------------------
// XML (XmlLite en Windows; en Mac y Linux, el lector de abajo) a un árbol simple

struct XNode {
	std::wstring name;
	std::map<std::wstring, std::wstring> attrs;
	std::vector<std::unique_ptr<XNode>> kids;

	const XNode *child(const std::wstring &n) const
	{
		for (auto &k : kids)
			if (k->name == n)
				return k.get();
		return nullptr;
	}
	std::wstring attr(const std::wstring &n) const
	{
		auto it = attrs.find(n);
		return it == attrs.end() ? L"" : it->second;
	}
};

#ifndef _WIN32
// UTF-8 a wchar_t (32 bits en Mac y Linux); lo que no sea válido se cambia por «?»
static std::wstring widen(const std::string &s)
{
	std::wstring out;
	for (size_t i = 0; i < s.size();) {
		unsigned char c = (unsigned char)s[i++];
		int more = c < 0x80 ? 0 : (c & 0xE0) == 0xC0 ? 1 : (c & 0xF0) == 0xE0 ? 2 : (c & 0xF8) == 0xF0 ? 3 : -1;
		uint32_t v = more <= 0 ? c : c & (0x3F >> more);
		for (int k = 0; k < more; k++) {
			if (i >= s.size() || ((unsigned char)s[i] & 0xC0) != 0x80) {
				more = -1;
				break;
			}
			v = (v << 6) | ((unsigned char)s[i++] & 0x3F);
		}
		out += more < 0 || v > 0x10FFFF ? L'?' : (wchar_t)v;
	}
	return out;
}

static void put_utf8(std::string &out, uint32_t v)
{
	if (v < 0x80)
		out += (char)v;
	else if (v < 0x800) {
		out += (char)(0xC0 | (v >> 6));
		out += (char)(0x80 | (v & 0x3F));
	} else if (v < 0x10000) {
		out += (char)(0xE0 | (v >> 12));
		out += (char)(0x80 | ((v >> 6) & 0x3F));
		out += (char)(0x80 | (v & 0x3F));
	} else {
		out += (char)(0xF0 | (v >> 18));
		out += (char)(0x80 | ((v >> 12) & 0x3F));
		out += (char)(0x80 | ((v >> 6) & 0x3F));
		out += (char)(0x80 | (v & 0x3F));
	}
}

// Valor de un atributo: entidades de XML y numéricas; saltos de línea y tabulaciones sueltos cuentan como espacio
static std::string unescape(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size(); i++) {
		size_t end = s[i] == '&' ? s.find(';', i) : std::string::npos;
		if (end == std::string::npos || end - i > 12) {
			out += s[i] == '\n' || s[i] == '\r' || s[i] == '\t' ? ' ' : s[i];
			continue;
		}
		std::string e = s.substr(i + 1, end - i - 1);
		if (e == "amp")
			out += '&';
		else if (e == "lt")
			out += '<';
		else if (e == "gt")
			out += '>';
		else if (e == "quot")
			out += '"';
		else if (e == "apos")
			out += '\'';
		else if (e.size() > 1 && e[0] == '#') {
			bool hex = e[1] == 'x';
			uint32_t v = 0;
			std::from_chars(e.data() + (hex ? 2 : 1), e.data() + e.size(), v, hex ? 16 : 10);
			put_utf8(out, v && v <= 0x10FFFF && (v < 0xD800 || v > 0xDFFF) ? v : '?');
		}
		i = end;
	}
	return out;
}

// Solo lo que hace falta: elementos y atributos. No admite DOCTYPE (así no hay entidades propias que expandir).
static std::unique_ptr<XNode> parse_xml(std::vector<BYTE> bytes)
{
	std::string x;
	if (bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE) {
		for (size_t i = 2; i + 1 < bytes.size(); i += 2) {
			uint32_t v = bytes[i] | (bytes[i + 1] << 8);
			if (v >= 0xD800 && v < 0xDC00 && i + 3 < bytes.size()) {
				uint32_t low = bytes[i + 2] | (bytes[i + 3] << 8);
				v = 0x10000 + ((v - 0xD800) << 10) + ((low - 0xDC00) & 0x3FF);
				i += 2;
			}
			put_utf8(x, v);
		}
	} else
		x.assign(bytes.begin(), bytes.end());
	auto local = [](const std::string &n) {
		size_t c = n.find(':');
		return widen(c == std::string::npos ? n : n.substr(c + 1));
	};
	static const char *SPACE = " \t\r\n";
	auto root = std::make_unique<XNode>();
	std::vector<XNode *> stack = {root.get()};
	size_t count = 0, p = 0;
	while ((p = x.find('<', p)) != std::string::npos) {
		if (x.compare(p, 4, "<!--") == 0 || x.compare(p, 9, "<![CDATA[") == 0 || x.compare(p, 2, "<?") == 0) {
			const char *close = x[p + 1] == '?' ? "?>" : x[p + 2] == '-' ? "-->" : "]]>";
			size_t e = x.find(close, p);
			if (e == std::string::npos)
				return root;
			p = e + strlen(close);
			continue;
		}
		if (x.compare(p, 2, "<!") == 0)
			return nullptr;
		if (x.compare(p, 2, "</") == 0) {
			if (stack.size() > 1)
				stack.pop_back();
			p++;
			continue;
		}
		if (++count > 50000 || stack.size() > 64)
			return nullptr;
		size_t e = x.find_first_of(" \t\r\n/>", ++p);
		if (e == std::string::npos)
			return root;
		auto n = std::make_unique<XNode>();
		n->name = local(x.substr(p, e - p));
		p = e;
		bool empty = false;
		for (;;) {
			p = x.find_first_not_of(SPACE, p);
			if (p == std::string::npos)
				return root;
			if (x[p] == '>' || x[p] == '/') {
				empty = x[p] == '/';
				break;
			}
			size_t eq = x.find('=', p), q = eq == std::string::npos ? eq : x.find_first_not_of(SPACE, eq + 1);
			if (q == std::string::npos || (x[q] != '"' && x[q] != '\''))
				return root;
			size_t end = x.find(x[q], q + 1);
			if (end == std::string::npos)
				return root;
			std::string an = x.substr(p, eq - p);
			an.erase(an.find_last_not_of(SPACE) + 1);
			n->attrs[local(an)] = widen(unescape(x.substr(q + 1, end - q - 1)));
			p = end + 1;
		}
		XNode *raw = n.get();
		stack.back()->kids.push_back(std::move(n));
		if (!empty)
			stack.push_back(raw);
	}
	return root;
}
#else
static std::unique_ptr<XNode> parse_xml(std::vector<BYTE> bytes)
{
	bool utf16 = bytes.size() >= 2 && bytes[0] == 0xFF && bytes[1] == 0xFE;
	if (!utf16) {
		// vMix declara utf-16 pero guarda UTF-8: se saca la declaración y se lee como UTF-8
		size_t start = (bytes.size() >= 3 && bytes[0] == 0xEF && bytes[1] == 0xBB && bytes[2] == 0xBF) ? 3 : 0;
		std::string head(bytes.begin() + start, bytes.begin() + (bytes.size() < start + 200 ? bytes.size() : start + 200));
		if (head.compare(0, 5, "<?xml") == 0) {
			size_t q = head.find("?>");
			if (q != std::string::npos)
				start += q + 2;
		}
		bytes.erase(bytes.begin(), bytes.begin() + start);
	}
	ComPtr<IStream> st;
	st.Attach(SHCreateMemStream(bytes.data(), (UINT)bytes.size()));
	ComPtr<IXmlReader> r;
	if (!st || FAILED(CreateXmlReader(__uuidof(IXmlReader), (void **)r.GetAddressOf(), nullptr)))
		return nullptr;
	if (FAILED(r->SetProperty(XmlReaderProperty_DtdProcessing, DtdProcessing_Prohibit)))
		return nullptr;
	ComPtr<IUnknown> input;
	if (FAILED(CreateXmlReaderInputWithEncodingName(st.Get(), nullptr, utf16 ? L"utf-16" : L"utf-8", FALSE, nullptr,
							   input.GetAddressOf())) ||
	    FAILED(r->SetInput(input.Get())))
		return nullptr;
	auto root = std::make_unique<XNode>();
	std::vector<XNode *> stack = {root.get()};
	size_t count = 0;
	XmlNodeType t;
	while (r->Read(&t) == S_OK) {
		if (t == XmlNodeType_Element) {
			if (++count > 50000 || stack.size() > 64)
				return nullptr;
			const wchar_t *nm = nullptr;
			r->GetLocalName(&nm, nullptr);
			auto n = std::make_unique<XNode>();
			n->name = nm ? nm : L"";
			bool empty = r->IsEmptyElement() != FALSE;
			for (HRESULT h = r->MoveToFirstAttribute(); h == S_OK; h = r->MoveToNextAttribute()) {
				const wchar_t *an = nullptr, *av = nullptr;
				r->GetLocalName(&an, nullptr);
				r->GetValue(&av, nullptr);
				n->attrs[an ? an : L""] = av ? av : L"";
			}
			XNode *raw = n.get();
			stack.back()->kids.push_back(std::move(n));
			if (!empty)
				stack.push_back(raw);
		} else if (t == XmlNodeType_EndElement) {
			if (stack.size() > 1)
				stack.pop_back();
		}
	}
	return root;
}
#endif

// ---------------------------------------------------------------------------------------------------------------
// Conversión

#ifdef _WIN32
static std::string utf8(const std::wstring &w)
{
	if (w.empty())
		return std::string();
	int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
	std::string s(n, '\0');
	WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
	return s;
}

static std::wstring to_wide_path(const std::string &s)
{
	if (s.empty())
		return std::wstring();
	int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
	std::wstring w(n, L'\0');
	MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
	return w;
}

#else
static std::string utf8(const std::wstring &w)
{
	std::string s;
	for (wchar_t c : w)
		put_utf8(s, (uint32_t)c);
	return s;
}

static const std::string &to_wide_path(const std::string &s)
{
	return s;
}
#endif

// «0.1,0.2,…» a números, siempre con punto decimal (en Linux OBS usa el idioma del sistema); devuelve cuántos leyó
static int numbers(const std::wstring &v, double *out, int max)
{
	std::string s = utf8(v);
	int n = 0;
	for (size_t a = 0; n < max && a < s.size();) {
		size_t b = s.find(',', a);
		std::string one = s.substr(a, b == std::string::npos ? b : b - a);
		if (one.find_first_of("0123456789") == std::string::npos)
			break;
		out[n++] = os_strtod(one.c_str());
		if (b == std::string::npos)
			break;
		a = b + 1;
	}
	return n;
}

// «12.5,40,0» -> {12.5, 40}
static void pair_of(const std::wstring &v, double &a, double &b)
{
	double d[2] = {0, 0};
	numbers(v, d, 2);
	a = d[0];
	b = d[1];
}

static double num(const std::wstring &v, double def)
{
	if (v.empty())
		return def;
	return os_strtod(utf8(v).c_str());
}

// Columnas conocidas de cada parte de la API (formato vmix), para conectar los textos por su nombre
static std::string endpoint_of(const std::string &col)
{
	static const char *tools_pre[] = {"chat_watch_", "likes_counter_", "raffle_", "moment_", "chat_meter_",
					  "super_chats_", "alerts_", "featured_", "goal_"};
	static const std::set<std::string> channel_cols = {
		"name", "channel", "handle", "status_code", "status_text", "viewers", "likes", "chat_per_min",
		"subscribers", "program", "title", "program_peak", "program_avg", "day_peak", "day_avg",
		"rank_position", "rank_channels", "rank_share", "health_code", "health_text", "stale",
		"measurement_age_s", "last_update_date", "last_update_time", "last_measurement_date",
		"last_measurement_time"};
	if (col.compare(0, 9, "messages_") == 0)
		return "chat";
	if (col.compare(0, 5, "poll_") == 0)
		return "polls";
	for (auto *p : tools_pre)
		if (col.compare(0, strlen(p), p) == 0)
			return "tools";
	if (col.compare(0, 5, "mood_") == 0)
		return "participation";
	if (col.compare(0, 9, "channels_") == 0 || col.compare(0, 5, "mine_") == 0 || col == "live_channels" ||
	    col == "live_viewers")
		return "ranking";
	if (channel_cols.count(col) || col.compare(0, 6, "trend_") == 0 || col.compare(0, 18, "production_alerts_") == 0)
		return "channel";
	return "";
}

static bool numeric_col(const std::string &col)
{
	static const std::set<std::string> n = {"viewers", "likes", "subscribers", "program_peak", "program_avg",
						 "day_peak", "day_avg", "poll_votes", "goal_current", "goal_target",
						 "goal_remaining", "raffle_participants"};
	return n.count(col) > 0 || (col.size() > 8 && col.compare(col.size() - 8, 8, "_viewers") == 0);
}

// #AARRGGBB de vMix tal cual (el diseño usa el mismo orden)
static std::string color_of(const XNode *n, const wchar_t *prop, bool *gradient = nullptr, obs_data_t *shape = nullptr)
{
	const XNode *p = n->child(n->name + L"." + prop);
	const XNode *b = p ? p->child(L"Brush") : nullptr;
	if (!b)
		return "";
	std::string c = utf8(b->attr(L"Color"));
	const XNode *stops = b->child(L"Brush.Stops");
	if (stops && !stops->kids.empty()) {
		if (gradient)
			*gradient = true;
		if (shape) {
			obs_data_array_t *arr = obs_data_array_create();
			for (auto &g : stops->kids) {
				obs_data_t *s = obs_data_create();
				obs_data_set_double(s, "pos", num(g->attr(L"Position"), 0));
				obs_data_set_string(s, "color", utf8(g->attr(L"Color")).c_str());
				obs_data_array_push_back(arr, s);
				obs_data_release(s);
			}
			obs_data_set_array(shape, "gradient", arr);
			obs_data_array_release(arr);
			double sx, sy, ex, ey;
			pair_of(b->attr(L"StartPoint").empty() ? L"0.5,0" : b->attr(L"StartPoint"), sx, sy);
			pair_of(b->attr(L"EndPoint").empty() ? L"0.5,1" : b->attr(L"EndPoint"), ex, ey);
			obs_data_set_double(shape, "gx0", sx);
			obs_data_set_double(shape, "gy0", sy);
			obs_data_set_double(shape, "gx1", ex);
			obs_data_set_double(shape, "gy1", ey);
		}
		c = utf8(stops->kids.front()->attr(L"Color"));
	}
	return c;
}

struct ImportState {
	std::map<std::string, std::string> images; // ruta en resources.xml -> archivo local
	obs_data_array_t *out = nullptr;
	int texts = 0, linked = 0, shapes = 0, pictures = 0;
	std::map<std::string, int> skipped; // lo que no se convierte
};

static void convert(const XNode *comp, double ox, double oy, double sx, double sy, ImportState &st);

static void add_text(const XNode *n, const std::wstring &text, double x, double y, double w, double h, double sx,
		     double sy, ImportState &st, const XNode *fontsrc = nullptr)
{
	const XNode *f = fontsrc ? fontsrc : n;
	obs_data_t *e = obs_data_create();
	obs_data_set_string(e, "type", "text");
	obs_data_set_double(e, "x", x);
	obs_data_set_double(e, "y", y);
	obs_data_set_double(e, "w", w);
	obs_data_set_double(e, "h", h);
	std::string name = utf8(n->attr(L"Name"));
	std::string t = utf8(text);
	std::string ep = name.find('.') != std::string::npos ? name.substr(0, name.find('.')) : endpoint_of(name);
	std::string col = name.find('.') != std::string::npos ? name.substr(name.find('.') + 1) : name;
	// vMix no deja repetir un nombre: las copias de una barra alta terminan en _2, _3… y muestran la misma columna
	size_t bar = col.rfind("_bar_");
	if (bar != std::string::npos && col.find_first_not_of("0123456789", bar + 5) == std::string::npos)
		col.resize(bar + 4);
	if (!ep.empty() && t.find('{') == std::string::npos) {
		std::string marker = "{" + ep + "." + col + (numeric_col(col) ? ":n" : "") + "}";
		// El texto fijo de alrededor (vMix lo guarda aparte, en el formato del Data Source) se saca de la muestra:
		// si tiene un solo número, el número es el dato. «27647 espectadores» -> «{channel.viewers:n} espectadores».
		// Solo en columnas que son números (no en textos como «Opción 1» ni en montos, que ya traen la moneda).
		size_t a = t.find_first_of("0123456789");
		size_t b = a == std::string::npos ? a : t.find_first_not_of("0123456789.,", a);
		bool one = a != std::string::npos && (b == std::string::npos || t.find_first_of("0123456789", b) == std::string::npos);
		auto ends = [&](const char *suf) {
			size_t n = strlen(suf);
			return col.size() >= n && col.compare(col.size() - n, n, suf) == 0;
		};
		bool number_col = numeric_col(col) || ends("_pct") || ends("_position") || ends("_votes") ||
				  ends("_count") || ends("_today") || ends("_min") || ends("_share") || ends("_channels");
		if (one && number_col)
			t = t.substr(0, a) + marker + (b == std::string::npos ? "" : t.substr(b));
		else
			t = marker;
		st.linked++;
	}
	obs_data_set_string(e, "text", t.c_str());
	obs_data_set_string(e, "name", name.c_str());
	std::string family = utf8(f->attr(L"FontFamily"));
	obs_data_set_string(e, "font", family.empty() ? "Segoe UI" : family.c_str());
	double scale = (sx + sy) / 2;
	obs_data_set_int(e, "size", (long long)std::lround(num(f->attr(L"FontSize"), 48) * scale));
	std::wstring weight = f->attr(L"FontWeight");
	obs_data_set_bool(e, "bold", weight == L"Bold" || weight == L"SemiBold" || weight == L"ExtraBold" || weight == L"Black");
	std::wstring al = f->attr(L"TextAlign");
	obs_data_set_string(e, "align", al == L"Center" ? "center" : (al == L"Right" ? "right" : "left"));
	std::wstring va = f->attr(L"VerticalAlign");
	obs_data_set_string(e, "valign", va == L"Center" ? "center" : (va == L"Bottom" ? "bottom" : "top"));
	obs_data_set_bool(e, "wrap", f->attr(L"TextWordWrapping") == L"Wrap");
	std::string c = color_of(n, L"Fill");
	obs_data_set_string(e, "color", c.empty() ? "#FFFFFFFF" : c.c_str());
	obs_data_array_push_back(st.out, e);
	obs_data_release(e);
	st.texts++;
}

static void convert(const XNode *comp, double ox, double oy, double sx, double sy, ImportState &st)
{
	for (auto &kid : comp->kids) {
		const XNode *n = kid.get();
		double x, y, w, h;
		pair_of(n->attr(L"Location"), x, y);
		pair_of(n->attr(L"Dimensions"), w, h);
		double X = ox + x * sx, Y = oy + y * sy, W = w * sx, H = h * sy;
		for (auto &part : n->kids) {
			std::wstring pn = part->name;
			size_t dot = pn.find(L'.');
			std::wstring prop = dot == std::wstring::npos ? L"" : pn.substr(dot + 1);
			bool shape = n->name == L"Rectangle" || n->name == L"Ellipse" || n->name == L"Triangle";
			if (prop == L"Effects" || prop == L"Mask" || (prop == L"Crop" && !shape))
				st.skipped[prop == L"Effects" ? "efectos" : (prop == L"Crop" ? "recortes" : "máscaras")]++;
		}
		if (n->name == L"Layer") {
			const XNode *lc = n->child(L"Layer.Composition");
			const XNode *inner = lc ? lc->child(L"Composition") : nullptr;
			if (!inner)
				continue;
			double cw = num(inner->attr(L"Width"), w), ch = num(inner->attr(L"Height"), h);
			double lsx = cw > 0 && w > 0 ? w / cw : 1, lsy = ch > 0 && h > 0 ? h / ch : 1;
			convert(inner, X, Y, sx * lsx, sy * lsy, st);
		} else if (n->name == L"Rectangle" || n->name == L"Ellipse" || n->name == L"Triangle") {
			obs_data_t *e = obs_data_create();
			bool gradient = false;
			std::string fill = color_of(n, L"Fill", &gradient, e);
			double stroke_w = num(n->attr(L"StrokeThickness"), 0) * (sx + sy) / 2;
			std::string stroke = stroke_w > 0 ? color_of(n, L"Stroke") : "";
			bool plain = n->name == L"Rectangle" && !gradient && stroke.empty();
			obs_data_set_string(e, "type", plain ? "rect" : "shape");
			if (!plain) {
				obs_data_set_string(e, "kind", n->name == L"Ellipse" ? "ellipse"
							       : (n->name == L"Triangle" ? "triangle" : "rect"));
				if (!stroke.empty()) {
					obs_data_set_string(e, "stroke", stroke.c_str());
					obs_data_set_double(e, "stroke_width", stroke_w);
				}
			}
			// Recorte (Crop Range="izq,arriba,der,abajo" en fracciones): se dibuja la forma entera y se muestra esa parte
			const XNode *cp = n->child(n->name + L".Crop");
			const XNode *crop = cp ? cp->child(L"Crop") : nullptr;
			double cr[4] = {0, 0, 1, 1};
			bool ranged = crop && numbers(crop->attr(L"Range"), cr, 4) == 4;
			double c0 = cr[0], c1 = cr[1], c2 = cr[2], c3 = cr[3];
			if (ranged &&
			    (c0 > 0 || c1 > 0 || c2 < 1 || c3 < 1)) {
				if (plain) {
					plain = false;
					obs_data_set_string(e, "type", "shape");
					obs_data_set_string(e, "kind", "rect");
				}
				obs_data_set_double(e, "crop_l", c0);
				obs_data_set_double(e, "crop_t", c1);
				obs_data_set_double(e, "crop_r", c2);
				obs_data_set_double(e, "crop_b", c3);
			}
			obs_data_set_double(e, "x", X);
			obs_data_set_double(e, "y", Y);
			obs_data_set_double(e, "w", W);
			obs_data_set_double(e, "h", H);
			obs_data_set_string(e, "color", fill.empty() ? "#00000000" : fill.c_str());
			obs_data_set_string(e, "name", utf8(n->attr(L"Name")).c_str());
			obs_data_array_push_back(st.out, e);
			obs_data_release(e);
			st.shapes++;
		} else if (n->name == L"TextBlock") {
			add_text(n, n->attr(L"Text"), X, Y, W, H, sx, sy, st);
		} else if (n->name == L"Ticker") {
			const XNode *tp = n->child(L"Ticker.Template");
			const XNode *tb = tp ? tp->child(L"TextBlock") : nullptr;
			add_text(tb ? tb : n, tb ? tb->attr(L"Text") : L"", X, Y, W, H, sx, sy, st, n);
			st.skipped["desplazamiento del ticker"]++;
		} else if (n->name == L"Image") {
			const XNode *ib = n->child(L"Image.Bitmap");
			const XNode *bm = ib ? ib->child(L"Bitmap") : nullptr;
			auto it = bm ? st.images.find(utf8(bm->attr(L"Source"))) : st.images.end();
			if (it == st.images.end()) {
				st.skipped["imágenes sin archivo"]++;
				continue;
			}
			obs_data_t *e = obs_data_create();
			obs_data_set_string(e, "type", "image");
			obs_data_set_double(e, "x", X);
			obs_data_set_double(e, "y", Y);
			obs_data_set_double(e, "w", W);
			obs_data_set_double(e, "h", H);
			obs_data_set_string(e, "src", ("local:" + it->second).c_str());
			obs_data_set_string(e, "fit", "contain");
			obs_data_set_string(e, "name", utf8(n->attr(L"Name")).c_str());
			obs_data_array_push_back(st.out, e);
			obs_data_release(e);
			st.pictures++;
		} else if (n->name == L"Storyboard") {
			st.skipped["animaciones"]++;
		} else if (!n->name.empty() && n->name.find(L'.') == std::wstring::npos) {
			st.skipped["elementos «" + utf8(n->name) + "»"]++;
		}
	}
}

std::string gt_images_dir()
{
#ifdef GT_TEST
	return std::string(getenv("GT_TEST_IMAGES") ? getenv("GT_TEST_IMAGES") : ".");
#endif
	char *p = obs_module_config_path("images");
	std::string out = p ? p : "";
	bfree(p);
	return out;
}

static bool safe_name(const std::string &n)
{
	if (n.empty() || n.size() >= 120 || n.find("..") != std::string::npos ||
	    n.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789._-") != std::string::npos)
		return false;
	// Nombres reservados de Windows (CON, NUL, COM1…), con o sin extensión
	std::string stem = n.substr(0, n.find('.'));
	for (auto &c : stem)
		c = (char)toupper((unsigned char)c);
	static const std::set<std::string> reserved = {"CON", "PRN", "AUX", "NUL", "COM1", "COM2", "COM3", "COM4",
						       "COM5", "COM6", "COM7", "COM8", "COM9", "LPT1", "LPT2", "LPT3",
						       "LPT4", "LPT5", "LPT6", "LPT7", "LPT8", "LPT9"};
	return !reserved.count(stem);
}

// Solo extensiones de imagen: un .gtzip no puede dejar programas ni accesos directos en la carpeta del plugin
static std::string image_ext(const std::string &fname)
{
	size_t dot = fname.find_last_of('.');
	if (dot == std::string::npos)
		return "";
	std::string ext = fname.substr(dot);
	for (auto &c : ext)
		c = (char)tolower((unsigned char)c);
	static const std::set<std::string> ok = {".png", ".jpg", ".jpeg", ".gif", ".bmp", ".webp", ".tif", ".tiff"};
	return ok.count(ext) ? ext : "";
}

bool gt_read_local_image(const std::string &name, std::vector<unsigned char> &out)
{
	if (!safe_name(name))
		return false;
	std::ifstream f(to_wide_path(gt_images_dir() + "/" + name), std::ios::binary);
	if (!f)
		return false;
	out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	return !out.empty() && out.size() < 30 * 1024 * 1024;
}

std::string gt_import(const std::string &path, std::string &report)
{
	std::vector<BYTE> zip;
	{
		std::ifstream f(to_wide_path(path), std::ios::binary | std::ios::ate);
		if (!f) {
			report = "No se pudo abrir el archivo.";
			return "";
		}
		std::streamoff size = f.tellg();
		if (size <= 0 || size > 100 * 1024 * 1024) {
			report = "El archivo está vacío o es demasiado grande para ser un título GT (más de 100 MB).";
			return "";
		}
		f.seekg(0);
		zip.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
	}
	std::vector<ZipEntry> entries;
	if (zip.size() > 100 * 1024 * 1024 || !zip_list(zip, entries)) {
		report = "El archivo no es un título GT (.gtzip) válido.";
		return "";
	}
	auto find = [&](const std::string &n) -> const ZipEntry * {
		for (auto &e : entries)
			if (_stricmp(e.name.c_str(), n.c_str()) == 0)
				return &e;
		return nullptr;
	};
	std::vector<BYTE> doc, res;
	const ZipEntry *de = find("document.xml");
	if (!de || !zip_read(zip, *de, doc)) {
		report = "El .gtzip no tiene document.xml (o viene comprimido de una forma que no se puede leer).";
		return "";
	}
	ImportState st;
	// Imágenes: resources.xml dice qué entrada del zip (guid) es cada archivo
	const ZipEntry *re = find("resources.xml");
	if (re && zip_read(zip, *re, res)) {
		auto rx = parse_xml(res);
		const XNode *list = rx ? rx->child(L"resources") : nullptr;
		std::string dir = gt_images_dir();
		os_mkdirs(dir.c_str());
		size_t written = 0, total = 0;
		std::set<std::string> done;
		for (size_t ri = 0; list && ri < list->kids.size() && written < 200; ri++) {
			const XNode *r = list->kids[ri].get();
			std::string fname = utf8(r->attr(L"filename"));
			const XNode *src = r->child(L"source");
			std::string guid = src ? utf8(src->attr(L"guid")) : "";
			std::string ext = image_ext(fname);
			const ZipEntry *ie = find(guid);
			std::vector<BYTE> img;
			if (ext.empty() || !ie || !safe_name(guid) || done.count(guid) || !zip_read(zip, *ie, img))
				continue;
			// Tope de 200 imágenes y 200 MB por título
			if (total + img.size() > 200 * 1024 * 1024)
				break;
			done.insert(guid);
			total += img.size();
			written++;
			std::string local = guid + ext;
			std::ofstream o(to_wide_path(dir + "/" + local), std::ios::binary);
			o.write((const char *)img.data(), (std::streamsize)img.size());
			if (o)
				st.images[fname] = local;
		}
	}
	auto x = parse_xml(doc);
	const XNode *root = x ? x->child(L"Composition") : nullptr;
	if (!root) {
		report = "No se pudo leer document.xml del título.";
		return "";
	}
	st.out = obs_data_array_create();
	convert(root, 0, 0, 1, 1, st);
	obs_data_t *layout = obs_data_create();
	obs_data_set_int(layout, "width", (long long)num(root->attr(L"Width"), 1920));
	obs_data_set_int(layout, "height", (long long)num(root->attr(L"Height"), 1080));
	obs_data_set_array(layout, "elements", st.out);
	obs_data_array_release(st.out);
	std::string json = obs_data_get_json_pretty(layout);
	obs_data_release(layout);

	char buf[256];
	snprintf(buf, sizeof(buf), "Importado: %d formas, %d textos (%d conectados a la API), %d imágenes.", st.shapes,
		 st.texts, st.linked, st.pictures);
	report = buf;
	if (!st.skipped.empty()) {
		report += " Quedó afuera: ";
		bool first = true;
		for (auto &s : st.skipped) {
			report += (first ? "" : ", ") + s.first + " (" + std::to_string(s.second) + ")";
			first = false;
		}
		report += ".";
	}
	return json;
}
