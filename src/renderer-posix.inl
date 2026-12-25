// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Mac y Linux: el mismo TextRenderer que en Windows (mismas medidas y reglas), sobre gfx_text y gfx_surface de posix.h.
// Lo incluye icu-live-source.cpp después de «Element».

struct EmojiImg {
	std::string code;
	std::vector<BYTE> bytes;
};

struct TextRenderer {
	struct Pic {
		std::string code;
		GfxImage img;
	};

	static std::vector<Pic> decode(const std::vector<EmojiImg> &emojis, const std::string *only)
	{
		std::vector<Pic> out;
		for (auto &em : emojis) {
			if (em.code.empty() || (only && only->find(em.code) == std::string::npos))
				continue;
			Pic p;
			p.code = em.code;
			if (gfx_decode(em.bytes, p.img) && p.img.w <= 1024 && p.img.h <= 1024)
				out.push_back(std::move(p));
		}
		return out;
	}

	// Cambia cada código de emoji (desde «from») por un U+FFFC con su imagen
	static void place(GfxTextSpec &s, const std::vector<Pic> &pics, size_t from)
	{
		if (pics.empty())
			return;
		std::string out = s.text.substr(0, from);
		for (size_t i = from; i < s.text.size();) {
			const Pic *hit = nullptr;
			if (s.text[i] == ':' && s.inlines.size() < 200)
				for (auto &p : pics)
					if (s.text.compare(i, p.code.size(), p.code) == 0) {
						hit = &p;
						break;
					}
			if (hit) {
				s.inlines.push_back({out.size(), &hit->img});
				out += "\xEF\xBF\xBC";
				i += hit->code.size();
			} else
				out += s.text[i++];
		}
		s.text.swap(out);
	}

	static uint32_t shadow_of(uint32_t argb) { return (uint32_t)(((argb >> 24) & 0xFF) * 0.75f + 0.5f) << 24; }

	bool draw(const Element &e, const std::string &text, std::vector<uint8_t> &out, const std::vector<EmojiImg> *emojis = nullptr)
	{
		int w = (int)e.w, h = (int)e.h;
		if (w <= 0 || h <= 0)
			return false;
		auto surf = gfx_surface(w, h);
		if (!surf)
			return false;
		std::vector<Pic> pics;
		if (emojis)
			pics = decode(*emojis, &text);
		GfxTextSpec s;
		s.text = text;
		s.font = e.font;
		s.bold = e.bold;
		s.argb = e.argb;
		s.align = e.align == "right" ? 2 : e.align == "center" ? 1 : 0;
		s.width = e.wrap ? (float)w : 0;
		place(s, pics, 0);
		// Si el texto no entra en la caja, se achica la letra hasta que entre (nunca se corta)
		std::unique_ptr<GfxText> t;
		s.size = (float)e.size;
		for (int tries = 0; tries < 6; tries++) {
			s.inline_side = s.size * 1.15f;
			t = gfx_text(s);
			if (!t)
				return false;
			float fx = t->w > w ? w / t->w : 1.0f, fy = t->h > h ? h / t->h : 1.0f;
			float f = fx < fy ? fx : fy;
			if (f >= 1.0f || s.size <= 8.0f)
				break;
			s.size = s.size * f * 0.98f;
			if (s.size < 8.0f)
				s.size = 8.0f;
		}
		float x = s.width > 0 ? 0 : s.align == 2 ? w - t->w : s.align == 1 ? (w - t->w) / 2 : 0;
		float y = e.valign == "top" ? 0 : e.valign == "bottom" ? h - t->h : (h - t->h) / 2;
		if (e.shadow && s.inlines.empty()) {
			// Sombra: el mismo texto en negro, corrido hacia abajo (con emojis como imagen no lleva sombra)
			GfxTextSpec d = s;
			d.argb = shadow_of(e.argb);
			float off = s.size / 20.0f < 1.0f ? 1.0f : s.size / 20.0f;
			if (auto st = gfx_text(d))
				surf->draw_text(*st, x + off * 0.5f, y + off);
		}
		surf->draw_text(*t, x, y);
		surf->read(out);
		return true;
	}

	struct ChatRow {
		std::string author, text, amount;
		std::vector<BYTE> photo;
	};

	// Listado del chat: desde el mensaje más nuevo hasta llenar el alto
	bool draw_chat(const Element &e, const std::vector<ChatRow> &rows, std::vector<uint8_t> &out,
		       const std::vector<EmojiImg> &emojis)
	{
		int w = (int)e.w, h = (int)e.h;
		if (w <= 0 || h <= 0)
			return false;
		auto surf = gfx_surface(w, h);
		if (!surf)
			return false;
		float size = (float)e.size, gap = size * 0.45f, side = e.photos ? size * 1.5f : 0;
		float left = e.photos ? side + size * 0.45f : 0;
		if (left > w * 0.5f) // caja muy angosta: sin fotos
			left = side = 0;
		std::vector<Pic> pics = decode(emojis, nullptr);
		float used = 0;
		bool first = true;
		for (auto &row : rows) {
			std::string head = row.author + (row.amount.empty() ? "" : " · " + row.amount);
			GfxTextSpec s;
			s.text = head + (row.text.empty() ? "" : "  " + row.text);
			s.font = e.font;
			s.bold = e.bold;
			s.size = size;
			s.width = (float)w - left;
			s.argb = e.argb;
			s.head = head.size();
			s.head_argb = e.author_argb;
			s.inline_side = size * 1.15f;
			place(s, pics, head.size());
			auto lay = gfx_text(s);
			if (!lay)
				continue;
			float rh = lay->h > side ? lay->h : side;
			// Se llena hasta el borde: el mensaje más viejo queda cortado ahí, sin dejar un hueco
			if (!first && used + gap >= h)
				break;
			float y0 = used + (first ? 0 : gap);
			float y = e.newest_top ? y0 : (float)h - y0 - rh;
			if (first && rh > h)
				y = 0;
			used = y0 + rh;
			first = false;
			float ty = y + (rh > lay->h ? (rh - lay->h) / 2 : 0);
			if (side > 0) {
				GfxImage ph;
				if (gfx_decode(row.photo, ph) && ph.w <= 1024 && ph.h <= 1024) {
					float k = side / (ph.w < ph.h ? ph.w : ph.h);
					surf->clip_ellipse(0, y, side, side);
					surf->draw_image(ph, (side - ph.w * k) / 2, y + (side - ph.h * k) / 2, ph.w * k, ph.h * k);
					surf->unclip();
				} else if (!row.author.empty()) {
					// Sin foto: un círculo con el color del autor
					GfxImage dot;
					dot.w = dot.h = 1;
					uint32_t c = e.author_argb;
					float a = ((c >> 24) & 0xFF) / 255.0f * 0.35f;
					dot.px = {(uint8_t)((c & 0xFF) * a), (uint8_t)(((c >> 8) & 0xFF) * a),
						  (uint8_t)(((c >> 16) & 0xFF) * a), (uint8_t)(255 * a)};
					surf->clip_ellipse(0, y, side, side);
					surf->draw_image(dot, 0, y, side, side);
					surf->unclip();
				}
			}
			if (e.shadow && pics.empty()) {
				GfxTextSpec d = s;
				d.argb = d.head_argb = 0xBF000000;
				float off = size / 20.0f < 1.0f ? 1.0f : size / 20.0f;
				if (auto sh = gfx_text(d))
					surf->draw_text(*sh, left + off * 0.5f, ty + off);
			}
			surf->draw_text(*lay, left, ty);
		}
		surf->read(out);
		return true;
	}

	// Rectángulo, elipse o triángulo, color liso o degradado, con borde
	bool draw_shape(const Element &e, std::vector<uint8_t> &out)
	{
		int w = (int)e.w, h = (int)e.h;
		if (w <= 0 || h <= 0)
			return false;
		auto surf = gfx_surface(w, h);
		if (!surf)
			return false;
		bool stroke = e.stroke_w > 0 && (e.stroke >> 24);
		surf->draw_shape(e.kind, e.argb, e.gradient, e.gx0, e.gy0, e.gx1, e.gy1, e.stroke, stroke ? e.stroke_w : 0);
		surf->read(out);
		if (e.crop_l > 0 || e.crop_t > 0 || e.crop_r < 1 || e.crop_b < 1) {
			int x0 = (int)(e.crop_l * w), x1 = (int)(e.crop_r * w), y0 = (int)(e.crop_t * h), y1 = (int)(e.crop_b * h);
			for (int y = 0; y < h; y++)
				for (int x = 0; x < w; x++)
					if (x < x0 || x >= x1 || y < y0 || y >= y1)
						memset(&out[((size_t)y * w + x) * 4], 0, 4);
		}
		return true;
	}

	// La imagen llena la caja sin deformarse (o entra entera, con «contain») y, si se pide, en círculo
	bool draw_image(const Element &e, const std::vector<BYTE> &bytes, std::vector<uint8_t> &out)
	{
		int w = (int)e.w, h = (int)e.h;
		GfxImage img;
		if (w <= 0 || h <= 0 || !gfx_decode(bytes, img))
			return false;
		auto surf = gfx_surface(w, h);
		if (!surf)
			return false;
		bool contain = e.fit == "contain";
		float kx = (float)w / img.w, ky = (float)h / img.h, k = (kx > ky) != contain ? kx : ky;
		float iw = img.w * k, ih = img.h * k;
		bool circle = e.round && !contain;
		float d = (float)(w < h ? w : h);
		if (circle)
			surf->clip_ellipse((w - d) / 2, (h - d) / 2, d, d);
		surf->draw_image(img, (w - iw) / 2, (h - ih) / 2, iw, ih);
		if (circle)
			surf->unclip();
		surf->read(out);
		return true;
	}
};
