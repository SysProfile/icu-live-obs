// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Mac y Linux: lo que en Windows resuelven WinHTTP y DPAPI (posix.cpp) y el dibujo de textos, imágenes y formas, con
// Core Text en Mac (gfx-coretext.cpp) y Pango y Cairo en Linux (gfx-cairo.cpp).
#pragma once
#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <set>
#include <string>
#include <vector>

typedef uint8_t BYTE;

// ---------------------------------------------------------------------------------------------------------------
// Red

// Un pedido en curso, para poder cortarlo desde otro hilo. Lo comparten quien lo hace y quien lo puede cortar.
struct NetHandle {
	std::atomic<bool> abort{false};
	std::atomic<int> refs{2};
};
typedef NetHandle *HINTERNET;

// Corta el pedido y suelta la referencia (lo mismo que hace WinHttpCloseHandle con la sesión)
void net_close(HINTERNET h);

// GET https://… ; devuelve el cuerpo o vacío si falla. Nunca sigue redirecciones: deja la dirección en «location».
std::string http_get_once(const std::string &url, const std::string &api_key, int &status, int &retry_after,
			  std::atomic<HINTERNET> *cancel, std::string &location);

// WebSocket: conecta a wss://<host><path>, avisa cada mensaje de texto y vuelve cuando se corta. Devuelve el código de
// cierre (0 si no llegó a conectarse o se cortó la red). Manda un ping cada 25 s y se da por muerta a los 75 s sin nada.
int ws_run_session(const std::string &host, const std::string &path, const std::string &api_key, NetHandle &handle,
		   const std::atomic<bool> &stop, const std::function<void(const std::string &)> &on_message);

// ---------------------------------------------------------------------------------------------------------------
// Claves: en Mac, en el Llavero; en Linux, en un archivo que solo puede leer el usuario. La lista (canal y últimos cuatro
// caracteres) va en keys.json, en la carpeta de configuración del usuario.

std::string keys_path();
// Guarda una clave y devuelve su identificador (el mismo si ya estaba); vacío si no se pudo
std::string key_store(const std::string &key);
std::string key_read(const std::string &enc);
void key_remove(const std::string &id);
void key_set_channel(const std::string &key, const std::string &channel);

std::string cache_dir(); // imágenes del chat
void open_url(const std::string &url);

// ---------------------------------------------------------------------------------------------------------------
// Dibujo

struct GfxImage {
	int w = 0, h = 0;
	std::vector<uint8_t> px; // BGRA con alfa premultiplicado
};

bool gfx_decode(const std::vector<BYTE> &bytes, GfxImage &out);

// Un texto ya armado (partido en renglones). Cada «carácter de reemplazo de objeto» (U+FFFC) de «inlines» es una imagen.
struct GfxInline {
	size_t pos; // en bytes de UTF-8
	const GfxImage *img;
};

struct GfxTextSpec {
	std::string text, font;
	bool bold = false;
	float size = 32;
	float width = 0; // ancho para partir y alinear; 0 = en un solo renglón, sin partir
	int align = 0;   // 0 izquierda, 1 centro, 2 derecha
	uint32_t argb = 0xFFFFFFFF;
	size_t head = 0; // los primeros bytes van en negrita y con head_argb
	uint32_t head_argb = 0;
	float inline_side = 0;
	std::vector<GfxInline> inlines;
};

struct GfxText {
	virtual ~GfxText() = default;
	float w = 0, h = 0;
};

struct GfxSurface {
	virtual ~GfxSurface() = default;
	virtual void draw_text(GfxText &t, float x, float y) = 0;
	virtual void draw_image(const GfxImage &img, float x, float y, float w, float h) = 0;
	virtual void clip_ellipse(float x, float y, float w, float h) = 0; // hasta unclip
	virtual void unclip() = 0;
	// kind: rect, ellipse o triangle
	virtual void draw_shape(const std::string &kind, uint32_t argb, const std::vector<std::pair<float, uint32_t>> &gradient,
				float gx0, float gy0, float gx1, float gy1, uint32_t stroke, float stroke_w) = 0;
	virtual void read(std::vector<uint8_t> &out) = 0; // BGRA premultiplicado, sin relleno
};

std::unique_ptr<GfxText> gfx_text(const GfxTextSpec &spec);
std::unique_ptr<GfxSurface> gfx_surface(int w, int h);
