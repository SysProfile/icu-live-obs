// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Linux: textos con Pango (emojis de color y letras de reemplazo), imágenes con GdkPixbuf y formas con Cairo.
#include "posix.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <fontconfig/fontconfig.h>
#include <pango/pangocairo.h>
#include <pango/pangofc-fontmap.h>

#include <algorithm>
#include <cmath>
#include <cstring>

// Con el tamaño a la vista, antes de reservar memoria: con 0 el decodificador se detiene
static void check_size(GdkPixbufLoader *ld, int w, int h, gpointer too_big)
{
	if (w <= 8192 && h <= 8192)
		return;
	*(bool *)too_big = true;
	gdk_pixbuf_loader_set_size(ld, 0, 0);
}

bool gfx_decode(const std::vector<BYTE> &bytes, GfxImage &out)
{
	if (bytes.empty())
		return false;
	GdkPixbufLoader *ld = gdk_pixbuf_loader_new();
	bool too_big = false;
	g_signal_connect(ld, "size-prepared", G_CALLBACK(check_size), &too_big);
	// De a partes, para cortar apenas se sabe el tamaño
	bool ok = true;
	for (size_t at = 0; ok && !too_big && at < bytes.size(); at += 4096)
		ok = gdk_pixbuf_loader_write(ld, bytes.data() + at, std::min<size_t>(4096, bytes.size() - at), nullptr);
	ok = gdk_pixbuf_loader_close(ld, nullptr) && ok && !too_big;
	GdkPixbuf *pb = ok ? gdk_pixbuf_loader_get_pixbuf(ld) : nullptr;
	int w = pb ? gdk_pixbuf_get_width(pb) : 0, h = pb ? gdk_pixbuf_get_height(pb) : 0;
	if (w > 0 && h > 0 && w <= 8192 && h <= 8192) {
		int n = gdk_pixbuf_get_n_channels(pb), stride = gdk_pixbuf_get_rowstride(pb);
		bool alpha = gdk_pixbuf_get_has_alpha(pb);
		const guint8 *src = gdk_pixbuf_read_pixels(pb);
		out.w = w;
		out.h = h;
		out.px.resize((size_t)w * h * 4);
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				const guint8 *s = src + (size_t)y * stride + (size_t)x * n;
				uint8_t *d = &out.px[((size_t)y * w + x) * 4];
				unsigned a = alpha ? s[3] : 255;
				d[0] = (uint8_t)((s[2] * a + 127) / 255);
				d[1] = (uint8_t)((s[1] * a + 127) / 255);
				d[2] = (uint8_t)((s[0] * a + 127) / 255);
				d[3] = (uint8_t)a;
			}
	} else
		ok = false;
	g_object_unref(ld);
	return ok;
}

static void paint_image(cairo_t *cr, const GfxImage &img, double x, double y, double w, double h)
{
	if (!img.w || !img.h || w <= 0 || h <= 0)
		return;
	cairo_surface_t *s = cairo_image_surface_create_for_data((unsigned char *)img.px.data(), CAIRO_FORMAT_ARGB32, img.w,
								 img.h, img.w * 4);
	cairo_save(cr);
	cairo_translate(cr, x, y);
	cairo_scale(cr, w / img.w, h / img.h);
	cairo_set_source_surface(cr, s, 0, 0);
	cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_BEST);
	cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
	cairo_rectangle(cr, 0, 0, img.w, img.h);
	cairo_fill(cr);
	cairo_restore(cr);
	cairo_surface_destroy(s);
}

static void set_argb(cairo_t *cr, uint32_t c)
{
	cairo_set_source_rgba(cr, ((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0, (c & 0xFF) / 255.0,
			      ((c >> 24) & 0xFF) / 255.0);
}

struct CairoText : GfxText {
	cairo_surface_t *scratch = nullptr;
	cairo_t *cr = nullptr;
	PangoLayout *layout = nullptr;
	std::vector<GfxImage> pics;
	uint32_t argb = 0;
	~CairoText() override
	{
		if (layout)
			g_object_unref(layout);
		if (cr)
			cairo_destroy(cr);
		if (scratch)
			cairo_surface_destroy(scratch);
	}
};

static void draw_inline(cairo_t *cr, PangoAttrShape *attr, gboolean do_path, gpointer)
{
	double x, y;
	cairo_get_current_point(cr, &x, &y);
	if (do_path || !attr->data)
		return;
	paint_image(cr, *(const GfxImage *)attr->data, x, y + (double)attr->ink_rect.y / PANGO_SCALE,
		    (double)attr->ink_rect.width / PANGO_SCALE, (double)attr->ink_rect.height / PANGO_SCALE);
}

// «Segoe UI» (la letra de las plantillas) no existe en Linux: las más parecidas que suelen estar
static std::string family_of(const std::string &face)
{
	return face.compare(0, 8, "Segoe UI") == 0 || face.empty() ? "Open Sans,Noto Sans,Selawik,DejaVu Sans,sans-serif"
								   : face + ",Noto Sans,DejaVu Sans,sans-serif";
}

// Las letras instaladas en el sistema, leídas aparte. En la configuración compartida del programa, OBS agrega «Open Sans»
// desde adentro de su ejecutable: Pango la elige, no la puede abrir y los textos salen como cuadraditos.
// Un mapa por hilo, porque Pango no los comparte entre hilos.
static PangoFontMap *font_map()
{
	static FcConfig *system_fonts = FcInitLoadConfigAndFonts();
	struct Holder {
		PangoFontMap *map = pango_cairo_font_map_new();
		Holder()
		{
			if (system_fonts && PANGO_IS_FC_FONT_MAP(map))
				pango_fc_font_map_set_config(PANGO_FC_FONT_MAP(map), system_fonts);
		}
		~Holder() { g_object_unref(map); }
	};
	static thread_local Holder h;
	return h.map;
}

std::unique_ptr<GfxText> gfx_text(const GfxTextSpec &spec)
{
	auto t = std::make_unique<CairoText>();
	t->argb = spec.argb;
	t->scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	t->cr = cairo_create(t->scratch);
	cairo_font_options_t *fo = cairo_font_options_create();
	cairo_font_options_set_antialias(fo, CAIRO_ANTIALIAS_GRAY);
	cairo_font_options_set_hint_style(fo, CAIRO_HINT_STYLE_NONE);
	cairo_font_options_set_hint_metrics(fo, CAIRO_HINT_METRICS_OFF);
	PangoContext *ctx = pango_font_map_create_context(font_map());
	pango_cairo_update_context(t->cr, ctx);
	t->layout = pango_layout_new(ctx);
	pango_cairo_context_set_font_options(ctx, fo);
	cairo_font_options_destroy(fo);
	pango_cairo_context_set_shape_renderer(ctx, draw_inline, nullptr, nullptr);
	pango_context_set_base_dir(ctx, PANGO_DIRECTION_LTR);
	g_object_unref(ctx); // la sigue teniendo el texto
	pango_layout_set_auto_dir(t->layout, FALSE);
	PangoFontDescription *fd = pango_font_description_new();
	pango_font_description_set_family(fd, family_of(spec.font).c_str());
	pango_font_description_set_absolute_size(fd, (double)spec.size * PANGO_SCALE);
	pango_font_description_set_weight(fd, spec.bold ? PANGO_WEIGHT_BOLD : PANGO_WEIGHT_NORMAL);
	pango_layout_set_font_description(t->layout, fd);
	pango_font_description_free(fd);
	pango_layout_set_text(t->layout, spec.text.data(), (int)spec.text.size());
	pango_layout_set_alignment(t->layout, spec.align == 2   ? PANGO_ALIGN_RIGHT
					      : spec.align == 1 ? PANGO_ALIGN_CENTER
								: PANGO_ALIGN_LEFT);
	if (spec.width > 0) {
		pango_layout_set_width(t->layout, (int)(spec.width * PANGO_SCALE));
		pango_layout_set_wrap(t->layout, PANGO_WRAP_WORD_CHAR);
	}
	PangoAttrList *attrs = pango_attr_list_new();
	if (spec.head) {
		PangoAttribute *b = pango_attr_weight_new(PANGO_WEIGHT_BOLD);
		b->start_index = 0;
		b->end_index = (guint)spec.head;
		pango_attr_list_insert(attrs, b);
		if (spec.head_argb) {
			auto ch = [&](int s) { return (guint16)(((spec.head_argb >> s) & 0xFF) * 257); };
			PangoAttribute *c = pango_attr_foreground_new(ch(16), ch(8), ch(0));
			c->end_index = (guint)spec.head;
			pango_attr_list_insert(attrs, c);
			PangoAttribute *a = pango_attr_foreground_alpha_new(ch(24) ? ch(24) : 1);
			a->end_index = (guint)spec.head;
			pango_attr_list_insert(attrs, a);
		}
	}
	t->pics.reserve(spec.inlines.size());
	for (auto &in : spec.inlines) {
		t->pics.push_back(*in.img);
		int side = (int)(spec.inline_side * PANGO_SCALE);
		PangoRectangle r = {0, (int)(-0.82 * side), side, side};
		PangoAttribute *a = pango_attr_shape_new_with_data(&r, &r, &t->pics.back(), nullptr, nullptr);
		a->start_index = (guint)in.pos;
		a->end_index = (guint)in.pos + 3;
		pango_attr_list_insert(attrs, a);
	}
	pango_layout_set_attributes(t->layout, attrs);
	pango_attr_list_unref(attrs);
	PangoRectangle log;
	pango_layout_get_extents(t->layout, nullptr, &log);
	t->w = (float)log.width / PANGO_SCALE;
	t->h = (float)log.height / PANGO_SCALE;
	return t;
}

struct CairoSurface : GfxSurface {
	int w, h;
	cairo_surface_t *s;
	cairo_t *cr;
	CairoSurface(int width, int height) : w(width), h(height)
	{
		s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
		cr = cairo_create(s);
	}
	~CairoSurface() override
	{
		cairo_destroy(cr);
		cairo_surface_destroy(s);
	}
	void draw_text(GfxText &t, float x, float y) override
	{
		auto &c = (CairoText &)t;
		set_argb(cr, c.argb);
		cairo_move_to(cr, x, y);
		pango_cairo_show_layout(cr, c.layout);
		cairo_new_path(cr);
	}
	void draw_image(const GfxImage &img, float x, float y, float iw, float ih) override { paint_image(cr, img, x, y, iw, ih); }
	void ellipse(double x, double y, double ew, double eh)
	{
		cairo_save(cr);
		cairo_translate(cr, x + ew / 2, y + eh / 2);
		cairo_scale(cr, ew / 2, eh / 2);
		cairo_new_path(cr);
		cairo_arc(cr, 0, 0, 1, 0, 2 * M_PI);
		cairo_close_path(cr);
		cairo_restore(cr);
	}
	void clip_ellipse(float x, float y, float ew, float eh) override
	{
		cairo_save(cr);
		ellipse(x, y, ew, eh);
		cairo_clip(cr);
	}
	void unclip() override { cairo_restore(cr); }
	void draw_shape(const std::string &kind, uint32_t argb, const std::vector<std::pair<float, uint32_t>> &gradient, float gx0,
			float gy0, float gx1, float gy1, uint32_t stroke, float stroke_w) override
	{
		double in = stroke_w / 2;
		if (kind == "ellipse")
			ellipse(in, in, w - stroke_w, h - stroke_w);
		else if (kind == "triangle") {
			cairo_move_to(cr, w / 2.0, in);
			cairo_line_to(cr, w - in, h - in);
			cairo_line_to(cr, in, h - in);
			cairo_close_path(cr);
		} else
			cairo_rectangle(cr, in, in, w - stroke_w, h - stroke_w);
		if (gradient.size() >= 2) {
			cairo_pattern_t *g = cairo_pattern_create_linear(gx0 * w, gy0 * h, gx1 * w, gy1 * h);
			for (auto &st : gradient)
				cairo_pattern_add_color_stop_rgba(g, st.first, ((st.second >> 16) & 0xFF) / 255.0,
								  ((st.second >> 8) & 0xFF) / 255.0, (st.second & 0xFF) / 255.0,
								  ((st.second >> 24) & 0xFF) / 255.0);
			cairo_set_source(cr, g);
			cairo_pattern_destroy(g);
		} else
			set_argb(cr, gradient.size() == 1 ? gradient[0].second : argb);
		cairo_fill_preserve(cr);
		if (stroke_w > 0) {
			set_argb(cr, stroke);
			cairo_set_line_width(cr, stroke_w);
			cairo_stroke_preserve(cr);
		}
		cairo_new_path(cr);
	}
	void read(std::vector<uint8_t> &out) override
	{
		cairo_surface_flush(s);
		const unsigned char *src = cairo_image_surface_get_data(s);
		int stride = cairo_image_surface_get_stride(s);
		out.assign((size_t)w * h * 4, 0);
		for (int y = 0; src && y < h; y++)
			memcpy(&out[(size_t)y * w * 4], src + (size_t)y * stride, (size_t)w * 4);
	}
};

std::unique_ptr<GfxSurface> gfx_surface(int w, int h)
{
	auto s = std::make_unique<CairoSurface>(w, h);
	if (cairo_surface_status(s->s) != CAIRO_STATUS_SUCCESS)
		return nullptr;
	return s;
}
