// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Mac y Linux: consultas y WebSocket con libcurl, y las claves (Llavero en Mac, archivo del usuario en Linux).
#include "posix.h"

#include <obs-module.h>
#include <util/platform.h>

#include <curl/curl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <unistd.h>
#ifdef __APPLE__
#include <CoreFoundation/CoreFoundation.h>
#include <Security/Security.h>
#endif

#include <cstring>
#include <map>
#include <mutex>
#include <random>
#include <thread>

extern char **environ;

// ---------------------------------------------------------------------------------------------------------------
// Red

static void net_release(HINTERNET h)
{
	if (h && --h->refs == 0)
		delete h;
}

void net_close(HINTERNET h)
{
	if (!h)
		return;
	h->abort = true;
	net_release(h);
}

static void curl_ready()
{
	static std::once_flag once;
	std::call_once(once, [] { curl_global_init(CURL_GLOBAL_DEFAULT); });
}

static const size_t BODY_MAX = 4 * 1024 * 1024;

static size_t on_body(char *p, size_t size, size_t n, void *user)
{
	auto *body = (std::string *)user;
	body->append(p, size * n);
	return body->size() > BODY_MAX ? 0 : size * n;
}

static int on_progress(void *user, curl_off_t, curl_off_t, curl_off_t, curl_off_t)
{
	return ((NetHandle *)user)->abort ? 1 : 0;
}

#ifndef CURL_IGNORE_DEPRECATION
#define CURL_IGNORE_DEPRECATION(statements) statements
#endif

static void only_https(CURL *c)
{
#if LIBCURL_VERSION_NUM >= 0x075500
	if (curl_easy_setopt(c, CURLOPT_PROTOCOLS_STR, "https") == CURLE_OK)
		return;
#endif
	// La biblioteca del sistema puede ser más vieja que los encabezados con que se compiló
	CURL_IGNORE_DEPRECATION(curl_easy_setopt(c, CURLOPT_PROTOCOLS, (long)CURLPROTO_HTTPS);)
}

std::string http_get_once(const std::string &url, const std::string &api_key, int &status, int &retry_after,
			  std::atomic<HINTERNET> *cancel, std::string &location)
{
	status = 0;
	retry_after = 0;
	curl_ready();
	std::string body;
	CURL *c = curl_easy_init();
	if (!c)
		return body;
	HINTERNET h = new NetHandle();
	if (cancel)
		cancel->store(h);
	else
		net_release(h);
	only_https(c);
	curl_easy_setopt(c, CURLOPT_URL, url.c_str());
	curl_easy_setopt(c, CURLOPT_USERAGENT, "ICU.Live OBS/1.0");
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 6L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_LIMIT, 1L);
	curl_easy_setopt(c, CURLOPT_LOW_SPEED_TIME, 5L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 30L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
	curl_easy_setopt(c, CURLOPT_WRITEDATA, &body);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, h);
	curl_slist *headers = nullptr;
	if (!api_key.empty()) {
		// La clave va en una cabecera, no en la URL
		headers = curl_slist_append(headers, ("X-API-Key: " + api_key).c_str());
		curl_easy_setopt(c, CURLOPT_HTTPHEADER, headers);
	}
	CURLcode r = curl_easy_perform(c);
	if (r == CURLE_OK || r == CURLE_WRITE_ERROR) {
		long code = 0;
		curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
		status = (int)code;
		curl_off_t ra = 0;
		if (curl_easy_getinfo(c, CURLINFO_RETRY_AFTER, &ra) == CURLE_OK)
			retry_after = (int)ra;
		char *to = nullptr;
		if (curl_easy_getinfo(c, CURLINFO_REDIRECT_URL, &to) == CURLE_OK && to)
			location = to;
	} else
		body.clear();
	curl_slist_free_all(headers);
	curl_easy_cleanup(c);
	// Si ya lo cortó otro hilo, la referencia del lugar compartido la soltó él
	if (cancel)
		net_release(cancel->exchange(nullptr));
	net_release(h);
	return body;
}

// Manda todo; false si se cortó
static bool send_all(CURL *c, curl_socket_t s, const std::string &data, NetHandle &h, const std::atomic<bool> &stop)
{
	size_t done = 0;
	uint64_t start = os_gettime_ns();
	while (done < data.size()) {
		size_t n = 0;
		CURLcode r = curl_easy_send(c, data.data() + done, data.size() - done, &n);
		if (r == CURLE_AGAIN) {
			if (stop || h.abort || os_gettime_ns() - start > 10ULL * 1000000000ULL)
				return false;
			pollfd p = {s, POLLOUT, 0};
			poll(&p, 1, 200);
			continue;
		}
		if (r != CURLE_OK)
			return false;
		done += n;
	}
	return true;
}

// Un cuadro del cliente: siempre enmascarado
static std::string ws_frame(int opcode, const std::string &payload)
{
	static thread_local std::mt19937 rng{std::random_device{}()};
	std::string f;
	f += (char)(0x80 | opcode);
	size_t n = payload.size();
	if (n < 126)
		f += (char)(0x80 | n);
	else {
		f += (char)(0x80 | 126);
		f += (char)(n >> 8);
		f += (char)n;
	}
	uint32_t m = rng();
	char mask[4];
	memcpy(mask, &m, 4);
	f.append(mask, 4);
	for (size_t i = 0; i < n; i++)
		f += (char)(payload[i] ^ mask[i % 4]);
	return f;
}

static std::string ws_nonce()
{
	static const char *abc = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
	std::random_device rd;
	std::string k;
	// 16 bytes al azar en base64: 21 caracteres libres, el 22 con 4 bits en cero y «==»
	for (int i = 0; i < 21; i++)
		k += abc[rd() % 64];
	k += abc[(rd() % 4) * 16];
	return k + "==";
}

int ws_run_session(const std::string &host, const std::string &path, const std::string &api_key, NetHandle &handle,
		   const std::atomic<bool> &stop, const std::function<void(const std::string &)> &on_message)
{
	curl_ready();
	CURL *c = curl_easy_init();
	if (!c)
		return 0;
	struct Guard {
		CURL *c;
		~Guard() { curl_easy_cleanup(c); }
	} guard{c};
	only_https(c);
	curl_easy_setopt(c, CURLOPT_URL, ("https://" + host + "/").c_str());
	curl_easy_setopt(c, CURLOPT_CONNECT_ONLY, 1L);
	curl_easy_setopt(c, CURLOPT_HTTP_VERSION, (long)CURL_HTTP_VERSION_1_1);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_NOPROGRESS, 0L);
	curl_easy_setopt(c, CURLOPT_XFERINFOFUNCTION, on_progress);
	curl_easy_setopt(c, CURLOPT_XFERINFODATA, &handle);
	if (curl_easy_perform(c) != CURLE_OK)
		return 0;
	curl_socket_t s = CURL_SOCKET_BAD;
	if (curl_easy_getinfo(c, CURLINFO_ACTIVESOCKET, &s) != CURLE_OK || s == CURL_SOCKET_BAD)
		return 0;
	std::string req = "GET " + path + " HTTP/1.1\r\nHost: " + host +
			  "\r\nUser-Agent: ICU.Live OBS/1.1\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
			  "Sec-WebSocket-Version: 13\r\nSec-WebSocket-Key: " +
			  ws_nonce() + "\r\n";
	if (!api_key.empty())
		req += "X-API-Key: " + api_key + "\r\n";
	if (!send_all(c, s, req + "\r\n", handle, stop))
		return 0;

	std::string in, msg;
	std::vector<char> buf(64 * 1024);
	uint64_t last = os_gettime_ns(), last_ping = last;
	bool open = false;
	while (!stop && !handle.abort) {
		uint64_t now = os_gettime_ns();
		if (now - last > (open ? 75ULL : 10ULL) * 1000000000ULL)
			return 0;
		if (open && now - last_ping > 25ULL * 1000000000ULL) {
			last_ping = now;
			if (!send_all(c, s, ws_frame(1, "{\"type\":\"ping\"}"), handle, stop))
				return 0;
		}
		size_t got = 0;
		CURLcode r = curl_easy_recv(c, buf.data(), buf.size(), &got);
		if (r == CURLE_AGAIN) {
			pollfd p = {s, POLLIN, 0};
			poll(&p, 1, 200);
			continue;
		}
		if (r != CURLE_OK || !got)
			return 0;
		last = now;
		in.append(buf.data(), got);
		if (!open) {
			size_t end = in.find("\r\n\r\n");
			if (end == std::string::npos) {
				if (in.size() > 64 * 1024)
					return 0;
				continue;
			}
			if (in.compare(0, 12, "HTTP/1.1 101") != 0)
				return 0;
			in.erase(0, end + 4);
			open = true;
		}
		// Los cuadros completos que haya
		while (in.size() >= 2) {
			unsigned char b0 = (unsigned char)in[0], b1 = (unsigned char)in[1];
			size_t head = 2;
			uint64_t len = b1 & 0x7F;
			if (len == 126 || len == 127) {
				size_t n = len == 126 ? 2 : 8;
				if (in.size() < 2 + n)
					break;
				len = 0;
				for (size_t i = 0; i < n; i++)
					len = (len << 8) | (unsigned char)in[2 + i];
				head += n;
			}
			// El servidor nunca enmascara; un mensaje de más de 4 MB no es de ICU.Live
			if ((b1 & 0x80) || len > BODY_MAX || msg.size() + len > BODY_MAX)
				return 0;
			if (in.size() < head + len)
				break;
			std::string body = in.substr(head, (size_t)len);
			in.erase(0, head + (size_t)len);
			int op = b0 & 0x0F;
			if (op == 8) {
				int code = body.size() >= 2 ? ((unsigned char)body[0] << 8) | (unsigned char)body[1] : 0;
				send_all(c, s, ws_frame(8, body.substr(0, 2)), handle, stop);
				return code;
			}
			if (op == 9) {
				if (!send_all(c, s, ws_frame(10, body.substr(0, 125)), handle, stop))
					return 0;
				continue;
			}
			if (op == 10)
				continue;
			msg += body;
			if (b0 & 0x80) {
				on_message(msg);
				msg.clear();
			}
		}
	}
	return 0;
}

// ---------------------------------------------------------------------------------------------------------------
// Claves

static std::mutex store_lock;

static std::string config_dir()
{
	char *p = os_get_config_path_ptr("ICU.Live/obs");
	std::string out = p ? p : "";
	bfree(p);
	return out;
}

std::string keys_path()
{
	return config_dir() + "/keys.json";
}

static obs_data_t *keys_load()
{
	std::string path = keys_path();
	obs_data_t *root = obs_data_create_from_json_file(path.c_str());
	if (root)
		return root;
	// Un archivo que no se entiende se aparta en lugar de pisarlo: puede tener las claves de otros canales
	if (os_file_exists(path.c_str()) && rename(path.c_str(), (path + ".bak").c_str()) == 0)
		blog(LOG_WARNING, "[ICU.Live] no se pudo leer keys.json: quedó como keys.json.bak");
	return obs_data_create();
}

// Escribe con permiso solo para el usuario desde el principio, y recién entonces reemplaza el anterior
static bool keys_save(obs_data_t *root)
{
	std::string dir = config_dir(), path = keys_path(), tmp = path + ".tmp";
	os_mkdirs(dir.c_str());
	chmod(dir.c_str(), 0700);
	const char *json = obs_data_get_json(root);
	unlink(tmp.c_str());
	int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return false;
	size_t n = strlen(json), done = 0;
	while (done < n) {
		ssize_t w = write(fd, json + done, n - done);
		if (w <= 0)
			break;
		done += (size_t)w;
	}
	close(fd);
	if (done != n || rename(tmp.c_str(), path.c_str()) != 0) {
		unlink(tmp.c_str());
		return false;
	}
	return true;
}

#ifdef __APPLE__
static const char *KEYCHAIN_SERVICE = "ICU.Live para OBS";

static CFMutableDictionaryRef keychain_query(const std::string &id)
{
	CFMutableDictionaryRef q = CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
							      &kCFTypeDictionaryValueCallBacks);
	CFStringRef service = CFStringCreateWithCString(nullptr, KEYCHAIN_SERVICE, kCFStringEncodingUTF8);
	CFStringRef account = CFStringCreateWithCString(nullptr, id.c_str(), kCFStringEncodingUTF8);
	CFDictionarySetValue(q, kSecClass, kSecClassGenericPassword);
	CFDictionarySetValue(q, kSecAttrService, service);
	CFDictionarySetValue(q, kSecAttrAccount, account);
	CFRelease(service);
	CFRelease(account);
	return q;
}
#endif

// Lo que va en el campo «enc»: en Mac, dónde está en el Llavero; en Linux, la clave
static std::string key_protect(const std::string &id, const std::string &key)
{
#ifdef __APPLE__
	CFMutableDictionaryRef q = keychain_query(id);
	SecItemDelete(q);
	CFDataRef data = CFDataCreate(nullptr, (const UInt8 *)key.data(), (CFIndex)key.size());
	CFDictionarySetValue(q, kSecValueData, data);
	OSStatus st = SecItemAdd(q, nullptr);
	CFRelease(data);
	CFRelease(q);
	if (st != errSecSuccess) {
		blog(LOG_WARNING, "[ICU.Live] no se pudo guardar la clave en el Llavero (%d)", (int)st);
		return "";
	}
	return "keychain:" + id;
#else
	(void)id;
	return "file:" + key;
#endif
}

std::string key_read(const std::string &enc)
{
#ifdef __APPLE__
	if (enc.compare(0, 9, "keychain:") != 0)
		return "";
	// Se lee una vez por sesión: el Llavero puede pedir permiso y la clave se consulta seguido
	static std::mutex m;
	static std::vector<std::pair<std::string, std::string>> known;
	// Si se niega el permiso, no se vuelve a preguntar por 5 minutos
	static std::map<std::string, uint64_t> denied;
	std::lock_guard<std::mutex> g(m);
	auto no = denied.find(enc);
	if (no != denied.end() && os_gettime_ns() - no->second < 300000000000ULL)
		return "";
	for (auto &k : known)
		if (k.first == enc)
			return k.second;
	CFMutableDictionaryRef q = keychain_query(enc.substr(9));
	CFDictionarySetValue(q, kSecReturnData, kCFBooleanTrue);
	CFTypeRef found = nullptr;
	OSStatus st = SecItemCopyMatching(q, &found);
	CFRelease(q);
	std::string key;
	if (st == errSecSuccess && found) {
		key.assign((const char *)CFDataGetBytePtr((CFDataRef)found), (size_t)CFDataGetLength((CFDataRef)found));
		known.push_back({enc, key});
	} else
		denied[enc] = os_gettime_ns();
	if (found)
		CFRelease(found);
	return key;
#else
	return enc.compare(0, 5, "file:") == 0 ? enc.substr(5) : "";
#endif
}

std::string key_store(const std::string &key)
{
	std::lock_guard<std::mutex> g(store_lock);
	obs_data_t *root = keys_load();
	obs_data_array_t *arr = obs_data_get_array(root, "keys");
	if (!arr)
		arr = obs_data_array_create();
	std::string id;
	for (size_t i = 0; i < obs_data_array_count(arr) && id.empty(); i++) {
		obs_data_t *o = obs_data_array_item(arr, i);
		if (key_read(obs_data_get_string(o, "enc")) == key)
			id = obs_data_get_string(o, "id");
		obs_data_release(o);
	}
	if (id.empty()) {
		char *u = os_generate_uuid();
		id = u;
		bfree(u);
		std::string enc = key_protect(id, key);
		if (enc.empty())
			id.clear();
		else {
			obs_data_t *o = obs_data_create();
			obs_data_set_string(o, "id", id.c_str());
			obs_data_set_string(o, "hint", key.size() > 4 ? key.substr(key.size() - 4).c_str() : "");
			obs_data_set_string(o, "enc", enc.c_str());
			obs_data_array_push_back(arr, o);
			obs_data_release(o);
			obs_data_set_array(root, "keys", arr);
			if (!keys_save(root))
				id.clear();
		}
	}
	obs_data_array_release(arr);
	obs_data_release(root);
	return id;
}

void key_remove(const std::string &id)
{
	std::lock_guard<std::mutex> g(store_lock);
	obs_data_t *root = keys_load();
	obs_data_array_t *arr = obs_data_get_array(root, "keys");
	for (size_t i = arr ? obs_data_array_count(arr) : 0; i-- > 0;) {
		obs_data_t *o = obs_data_array_item(arr, i);
		if (id == obs_data_get_string(o, "id"))
			obs_data_array_erase(arr, i);
		obs_data_release(o);
	}
	if (arr) {
		obs_data_set_array(root, "keys", arr);
		keys_save(root);
	}
	obs_data_array_release(arr);
	obs_data_release(root);
#ifdef __APPLE__
	CFMutableDictionaryRef q = keychain_query(id);
	SecItemDelete(q);
	CFRelease(q);
#endif
}

void key_set_channel(const std::string &key, const std::string &channel)
{
	std::lock_guard<std::mutex> g(store_lock);
	obs_data_t *root = keys_load();
	obs_data_array_t *arr = obs_data_get_array(root, "keys");
	bool changed = false;
	for (size_t i = 0; arr && i < obs_data_array_count(arr); i++) {
		obs_data_t *o = obs_data_array_item(arr, i);
		if (channel != obs_data_get_string(o, "channel") && key_read(obs_data_get_string(o, "enc")) == key) {
			obs_data_set_string(o, "channel", channel.c_str());
			changed = true;
		}
		obs_data_release(o);
	}
	if (changed)
		keys_save(root);
	obs_data_array_release(arr);
	obs_data_release(root);
}

// ---------------------------------------------------------------------------------------------------------------

std::string cache_dir()
{
	const char *home = getenv("HOME");
#ifdef __APPLE__
	return home ? std::string(home) + "/Library/Caches/ICU.Live/chat-images" : "";
#else
	const char *xdg = getenv("XDG_CACHE_HOME");
	if (xdg && *xdg)
		return std::string(xdg) + "/icu-live/chat-images";
	return home ? std::string(home) + "/.cache/icu-live/chat-images" : "";
#endif
}

void open_url(const std::string &url)
{
#ifdef __APPLE__
	const char *cmd = "/usr/bin/open";
#else
	const char *cmd = "xdg-open";
#endif
	char *args[] = {(char *)cmd, (char *)url.c_str(), nullptr};
	pid_t pid = 0;
	if (posix_spawnp(&pid, cmd, nullptr, nullptr, args, environ) == 0)
		std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
}
