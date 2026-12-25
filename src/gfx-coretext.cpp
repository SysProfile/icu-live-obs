// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 SysProfile
// Mac: textos con Core Text (emojis de color y letras de reemplazo), imágenes con ImageIO y formas con Core Graphics.
#include "posix.h"

#include <CoreFoundation/CoreFoundation.h>
#include <CoreGraphics/CoreGraphics.h>
#include <CoreText/CoreText.h>
#include <ImageIO/ImageIO.h>

#include <cmath>
#include <cstring>

template<typename T> struct CF {
	T v;
	CF(T x = nullptr) : v(x) {}
	~CF()
	{
		if (v)
			CFRelease(v);
	}
	CF(const CF &) = delete;
	CF &operator=(const CF &) = delete;
	CF(CF &&o) : v(o.v) { o.v = nullptr; }
	operator T() const { return v; }
};

static CGColorSpaceRef srgb()
{
	static CGColorSpaceRef cs = CGColorSpaceCreateWithName(kCGColorSpaceSRGB);
	return cs;
}

static const CGBitmapInfo BGRA = (CGBitmapInfo)kCGImageAlphaPremultipliedFirst | (CGBitmapInfo)kCGBitmapByteOrder32Little;

static CGColorRef make_color(uint32_t c)
{
	CGFloat v[4] = {((c >> 16) & 0xFF) / 255.0, ((c >> 8) & 0xFF) / 255.0, (c & 0xFF) / 255.0, ((c >> 24) & 0xFF) / 255.0};
	return CGColorCreate(srgb(), v);
}

bool gfx_decode(const std::vector<BYTE> &bytes, GfxImage &out)
{
	if (bytes.empty())
		return false;
	CF<CFDataRef> data(CFDataCreate(nullptr, bytes.data(), (CFIndex)bytes.size()));
	CF<CGImageSourceRef> src(CGImageSourceCreateWithData(data, nullptr));
	if (!src.v)
		return false;
	CF<CGImageRef> img(CGImageSourceCreateImageAtIndex(src, 0, nullptr));
	size_t w = img.v ? CGImageGetWidth(img) : 0, h = img.v ? CGImageGetHeight(img) : 0;
	if (!w || !h || w > 8192 || h > 8192)
		return false;
	out.w = (int)w;
	out.h = (int)h;
	out.px.assign(w * h * 4, 0);
	CF<CGContextRef> cg(CGBitmapContextCreate(out.px.data(), w, h, 8, w * 4, srgb(), BGRA));
	if (!cg.v)
		return false;
	CGContextDrawImage(cg, CGRectMake(0, 0, (CGFloat)w, (CGFloat)h), img);
	return true;
}

static CGImageRef to_cg(const GfxImage &img)
{
	CF<CFDataRef> data(CFDataCreate(nullptr, img.px.data(), (CFIndex)img.px.size()));
	CF<CGDataProviderRef> prov(CGDataProviderCreateWithCFData(data));
	return CGImageCreate((size_t)img.w, (size_t)img.h, 8, 32, (size_t)img.w * 4, srgb(), BGRA, prov, nullptr, true,
			     kCGRenderingIntentDefault);
}

// El contexto trabaja con el origen arriba (como el diseño); imágenes y letras se dan vuelta al dibujar
static void paint_image(CGContextRef cg, const GfxImage &img, CGFloat x, CGFloat y, CGFloat w, CGFloat h)
{
	if (!img.w || !img.h || w <= 0 || h <= 0)
		return;
	CF<CGImageRef> im(to_cg(img));
	CGContextSaveGState(cg);
	CGContextSetInterpolationQuality(cg, kCGInterpolationHigh);
	CGContextTranslateCTM(cg, x, y + h);
	CGContextScaleCTM(cg, 1, -1);
	CGContextDrawImage(cg, CGRectMake(0, 0, w, h), im);
	CGContextRestoreGState(cg);
}

static CFStringRef cfstr(const std::string &s)
{
	CFStringRef r = CFStringCreateWithBytes(nullptr, (const UInt8 *)s.data(), (CFIndex)s.size(), kCFStringEncodingUTF8, false);
	if (r)
		return r;
	// UTF-8 roto: se cambia lo que no es ASCII, así el largo en unidades coincide con el de los bytes
	std::string plain = s;
	for (auto &c : plain)
		if ((unsigned char)c >= 0x80)
			c = '?';
	return CFStringCreateWithBytes(nullptr, (const UInt8 *)plain.data(), (CFIndex)plain.size(), kCFStringEncodingUTF8, false);
}

// Posición en UTF-16 de una posición en bytes de UTF-8
static CFIndex utf16_at(const std::string &s, size_t bytes)
{
	CFIndex n = 0;
	for (size_t i = 0; i < bytes && i < s.size(); i++) {
		unsigned char c = (unsigned char)s[i];
		if ((c & 0xC0) != 0x80)
			n += c >= 0xF0 ? 2 : 1;
	}
	return n;
}

static CTFontRef make_font(const std::string &face, float size, bool bold)
{
	CTFontRef f = nullptr;
	if (!face.empty() && face.compare(0, 8, "Segoe UI") != 0) {
		CF<CFStringRef> name(cfstr(face));
		CF<CFMutableDictionaryRef> at(CFDictionaryCreateMutable(nullptr, 0, &kCFTypeDictionaryKeyCallBacks,
									&kCFTypeDictionaryValueCallBacks));
		CFDictionarySetValue(at, kCTFontFamilyNameAttribute, name);
		CF<CTFontDescriptorRef> d(CTFontDescriptorCreateWithAttributes(at));
		// Que exista de verdad: Core Text devuelve otra cualquiera si no está
		CF<CTFontDescriptorRef> match(CTFontDescriptorCreateMatchingFontDescriptor(d, nullptr));
		if (match.v)
			f = CTFontCreateWithFontDescriptor(match, size, nullptr);
		else {
			f = CTFontCreateWithName(name, size, nullptr);
			CF<CFStringRef> got(f ? CTFontCopyPostScriptName(f) : nullptr);
			if (f && got.v && CFStringCompare(got, name, kCFCompareCaseInsensitive) != kCFCompareEqualTo) {
				CFRelease(f);
				f = nullptr;
			}
		}
	}
	// «Segoe UI» (la letra de las plantillas) no existe en Mac: la del sistema
	if (!f)
		f = CTFontCreateUIFontForLanguage(bold ? kCTFontUIFontEmphasizedSystem : kCTFontUIFontSystem, size, nullptr);
	if (bold && f) {
		CTFontRef b = CTFontCreateCopyWithSymbolicTraits(f, size, nullptr, kCTFontBoldTrait, kCTFontBoldTrait);
		if (b) {
			CFRelease(f);
			f = b;
		}
	}
	return f;
}

struct CoreText : GfxText {
	CTFramesetterRef fs = nullptr;
	float box = 0;   // ancho del marco
	float shift = 0; // lo que el margen del marco corre a un texto alineado al centro o a la derecha
	std::vector<GfxImage> pics;
	std::vector<CFIndex> at;
	float side = 0;
	~CoreText() override
	{
		if (fs)
			CFRelease(fs);
	}
};

static CGFloat run_ascent(void *p) { return *(float *)p * 0.82; }
static CGFloat run_descent(void *p) { return *(float *)p * 0.18; }
static CGFloat run_width(void *p) { return *(float *)p; }
static void run_free(void *p) { delete (float *)p; }

std::unique_ptr<GfxText> gfx_text(const GfxTextSpec &spec)
{
	auto t = std::make_unique<CoreText>();
	t->side = spec.inline_side;
	CF<CFStringRef> str(cfstr(spec.text));
	CF<CFMutableAttributedStringRef> as(CFAttributedStringCreateMutable(nullptr, 0));
	CFAttributedStringReplaceString(as, CFRangeMake(0, 0), str);
	CFRange all = CFRangeMake(0, CFAttributedStringGetLength(as));
	CF<CTFontRef> font(make_font(spec.font, spec.size, spec.bold));
	if (!font.v)
		return nullptr;
	CFAttributedStringSetAttribute(as, all, kCTFontAttributeName, font);
	CF<CGColorRef> color(make_color(spec.argb));
	CFAttributedStringSetAttribute(as, all, kCTForegroundColorAttributeName, color);
	CTTextAlignment al = spec.align == 2 ? kCTTextAlignmentRight : spec.align == 1 ? kCTTextAlignmentCenter : kCTTextAlignmentLeft;
	CTWritingDirection dir = kCTWritingDirectionLeftToRight;
	CTLineBreakMode brk = kCTLineBreakByWordWrapping;
	CTParagraphStyleSetting ps[] = {{kCTParagraphStyleSpecifierAlignment, sizeof(al), &al},
					{kCTParagraphStyleSpecifierBaseWritingDirection, sizeof(dir), &dir},
					{kCTParagraphStyleSpecifierLineBreakMode, sizeof(brk), &brk}};
	CF<CTParagraphStyleRef> style(CTParagraphStyleCreate(ps, 3));
	CFAttributedStringSetAttribute(as, all, kCTParagraphStyleAttributeName, style);
	if (spec.head) {
		CFRange r = CFRangeMake(0, utf16_at(spec.text, spec.head));
		if (r.length > all.length)
			r.length = all.length;
		CF<CTFontRef> bf(make_font(spec.font, spec.size, true));
		CFAttributedStringSetAttribute(as, r, kCTFontAttributeName, bf);
		if (spec.head_argb) {
			CF<CGColorRef> hc(make_color(spec.head_argb));
			CFAttributedStringSetAttribute(as, r, kCTForegroundColorAttributeName, hc);
		}
	}
	for (auto &in : spec.inlines) {
		CFIndex pos = utf16_at(spec.text, in.pos);
		if (pos >= all.length)
			continue;
		CTRunDelegateCallbacks cb = {kCTRunDelegateCurrentVersion, run_free, run_ascent, run_descent, run_width};
		CF<CTRunDelegateRef> d(CTRunDelegateCreate(&cb, new float(spec.inline_side)));
		CFAttributedStringSetAttribute(as, CFRangeMake(pos, 1), kCTRunDelegateAttributeName, d);
		t->pics.push_back(*in.img);
		t->at.push_back(pos);
	}
	t->fs = CTFramesetterCreateWithAttributedString(as);
	CGFloat lim = spec.width > 0 ? spec.width : 1000000;
	CGSize s = CTFramesetterSuggestFrameSizeWithConstraints(t->fs, CFRangeMake(0, 0), nullptr, CGSizeMake(lim, 1000000), nullptr);
	t->w = (float)s.width;
	t->h = (float)s.height;
	// Sin ancho fijo, el marco es del ancho del texto (con un margen: justo, a veces parte el último renglón)
	t->box = spec.width > 0 ? spec.width : ceilf(t->w) + 2;
	if (spec.width <= 0)
		t->shift = (t->box - t->w) * (spec.align == 2 ? 1.0f : spec.align == 1 ? 0.5f : 0.0f);
	return t;
}

struct CGSurface : GfxSurface {
	int w, h;
	std::vector<uint8_t> px;
	CGContextRef cg;
	CGSurface(int width, int height) : w(width), h(height), px((size_t)width * height * 4, 0)
	{
		cg = CGBitmapContextCreate(px.data(), (size_t)w, (size_t)h, 8, (size_t)w * 4, srgb(), BGRA);
		if (!cg)
			return;
		CGContextTranslateCTM(cg, 0, h);
		CGContextScaleCTM(cg, 1, -1);
		CGContextSetShouldSmoothFonts(cg, false); // bordes en grises: la placa va sobre video
		CGContextSetShouldAntialias(cg, true);
	}
	~CGSurface() override
	{
		if (cg)
			CGContextRelease(cg);
	}
	void draw_text(GfxText &gt, float x, float y) override
	{
		auto &t = (CoreText &)gt;
		CGFloat fh = ceilf(t.h) + 2;
		CGContextSaveGState(cg);
		// Marco con su origen abajo a la izquierda: el texto arranca en su borde de arriba (y)
		CGContextTranslateCTM(cg, x - t.shift, y + fh);
		CGContextScaleCTM(cg, 1, -1);
		CGContextSetTextMatrix(cg, CGAffineTransformIdentity);
		CF<CGPathRef> path(CGPathCreateWithRect(CGRectMake(0, 0, t.box, fh), nullptr));
		CF<CTFrameRef> frame(CTFramesetterCreateFrame(t.fs, CFRangeMake(0, 0), path, nullptr));
		CTFrameDraw(frame, cg);
		if (!t.pics.empty()) {
			CFArrayRef lines = CTFrameGetLines(frame);
			CFIndex n = CFArrayGetCount(lines);
			std::vector<CGPoint> org((size_t)n);
			CTFrameGetLineOrigins(frame, CFRangeMake(0, 0), org.data());
			for (CFIndex i = 0; i < n; i++) {
				CTLineRef line = (CTLineRef)CFArrayGetValueAtIndex(lines, i);
				CFRange r = CTLineGetStringRange(line);
				for (size_t k = 0; k < t.at.size(); k++) {
					if (t.at[k] < r.location || t.at[k] >= r.location + r.length)
						continue;
					CGFloat ox = CTLineGetOffsetForStringIndex(line, t.at[k], nullptr);
					CF<CGImageRef> im(to_cg(t.pics[k]));
					CGContextSetInterpolationQuality(cg, kCGInterpolationHigh);
					CGContextDrawImage(cg,
							   CGRectMake(org[(size_t)i].x + ox, org[(size_t)i].y - t.side * 0.18, t.side,
								      t.side),
							   im);
				}
			}
		}
		CGContextRestoreGState(cg);
	}
	void draw_image(const GfxImage &img, float x, float y, float iw, float ih) override { paint_image(cg, img, x, y, iw, ih); }
	void clip_ellipse(float x, float y, float ew, float eh) override
	{
		CGContextSaveGState(cg);
		CGContextBeginPath(cg);
		CGContextAddEllipseInRect(cg, CGRectMake(x, y, ew, eh));
		CGContextClip(cg);
	}
	void unclip() override { CGContextRestoreGState(cg); }
	void shape_path(const std::string &kind, CGFloat in)
	{
		CGRect r = CGRectMake(in, in, w - in * 2, h - in * 2);
		CGContextBeginPath(cg);
		if (kind == "ellipse")
			CGContextAddEllipseInRect(cg, r);
		else if (kind == "triangle") {
			CGContextMoveToPoint(cg, w / 2.0, in);
			CGContextAddLineToPoint(cg, w - in, h - in);
			CGContextAddLineToPoint(cg, in, h - in);
			CGContextClosePath(cg);
		} else
			CGContextAddRect(cg, r);
	}
	void draw_shape(const std::string &kind, uint32_t argb, const std::vector<std::pair<float, uint32_t>> &gradient, float gx0,
			float gy0, float gx1, float gy1, uint32_t stroke, float stroke_w) override
	{
		CGFloat in = stroke_w / 2;
		shape_path(kind, in);
		if (gradient.size() >= 2) {
			CF<CFMutableArrayRef> cols(CFArrayCreateMutable(nullptr, 0, &kCFTypeArrayCallBacks));
			std::vector<CGFloat> pos;
			for (auto &g : gradient) {
				CF<CGColorRef> c(make_color(g.second));
				CFArrayAppendValue(cols, c);
				pos.push_back(g.first);
			}
			CF<CGGradientRef> gr(CGGradientCreateWithColors(srgb(), cols, pos.data()));
			CGContextSaveGState(cg);
			CGContextClip(cg);
			CGContextDrawLinearGradient(cg, gr, CGPointMake(gx0 * w, gy0 * h), CGPointMake(gx1 * w, gy1 * h),
						    kCGGradientDrawsBeforeStartLocation | kCGGradientDrawsAfterEndLocation);
			CGContextRestoreGState(cg);
		} else {
			CF<CGColorRef> c(make_color(gradient.size() == 1 ? gradient[0].second : argb));
			CGContextSetFillColorWithColor(cg, c);
			CGContextFillPath(cg);
		}
		if (stroke_w > 0) {
			CF<CGColorRef> c(make_color(stroke));
			CGContextSetStrokeColorWithColor(cg, c);
			CGContextSetLineWidth(cg, stroke_w);
			shape_path(kind, in);
			CGContextStrokePath(cg);
		}
	}
	void read(std::vector<uint8_t> &out) override
	{
		CGContextFlush(cg);
		out = px;
	}
};

std::unique_ptr<GfxSurface> gfx_surface(int w, int h)
{
	auto s = std::make_unique<CGSurface>(w, h);
	if (!s->cg)
		return nullptr;
	return s;
}
