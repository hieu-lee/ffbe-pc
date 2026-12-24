#include "text.h"

#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_STROKER_H
#include FT_TRUETYPE_TABLES_H
#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>

#include "android.h"
#include "guest.h"
#include "host.h"

static std::mutex text_lock;
static FT_Library library;

struct Font {
    std::string data;
    FT_Face face = nullptr;
};

static Font* open_font(const std::string& path_or_asset, bool asset) {
    static std::map<std::string, std::unique_ptr<Font>> fonts;
    auto& f = fonts[path_or_asset];
    if (f) return f->face ? f.get() : nullptr;
    f = std::make_unique<Font>();
    if (asset) {
        if (auto a = open_asset(path_or_asset)) f->data = a->bytes;
    } else read_file(wide(path_or_asset), f->data);
    if (f->data.empty() || FT_New_Memory_Face(library, (FT_Byte*)f->data.data(), (FT_Long)f->data.size(), 0, &f->face)) {
        f->face = nullptr;
        logf("font %s is missing", path_or_asset.c_str());
    }
    return f->face ? f.get() : nullptr;
}

// The font asked for, then those that fill its gaps, as Android's fallback list does.
struct FontSet {
    std::vector<Font*> fonts;
    float size;
    FontSet(const std::string& name, float size) : size(size) {
        if (!library) FT_Init_FreeType(&library);
        Font* f = nullptr;
        if (name.ends_with(".ttf") || name.ends_with(".otf")) f = name.starts_with("/") ? open_font(narrow(host_path(name)), false) : open_font(name, true);
        if (f) fonts.push_back(f);
        if ((f = open_font(narrow(program_dir) + "\\fonts\\Roboto-Regular.ttf", false))) fonts.push_back(f);
    }
    // Windows fonts, only opened when a character needs them.
    std::pair<FT_Face, u32> glyph(u32 c) {
        for (Font* f : fonts)
            if (u32 g = FT_Get_Char_Index(f->face, c)) return {f->face, g};
        static const char* const more[] = {"meiryo.ttc", "msgothic.ttc", "YuGothM.ttc", "msyh.ttc", "malgun.ttf", "seguisym.ttf", "seguiemj.ttf", "segoeui.ttf"};
        for (const char* n : more)
            if (Font* f = open_font(std::string("C:\\Windows\\Fonts\\") + n, false))
                if (u32 g = FT_Get_Char_Index(f->face, c)) return {f->face, g};
        return {fonts[0]->face, 0};
    }
    void use(FT_Face face, float at) const { FT_Set_Char_Size(face, 0, (FT_F26Dot6)lroundf(at * 64), 72, 72); }
};

struct Metrics { float ascent, descent, top, bottom; };  // ascent and top are negative

static Metrics metrics(const FontSet& s) {
    FT_Face f = s.fonts[0]->face;
    float scale = s.size / f->units_per_EM;
    return {-f->ascender * scale, -f->descender * scale, -f->bbox.yMax * scale, -f->bbox.yMin * scale};
}

// Android's default hinting. Roboto has no instructions, so FreeType's own hinter works in both directions.
static constexpr int kLoad = FT_LOAD_TARGET_NORMAL | FT_LOAD_NO_BITMAP;

static std::vector<u32> characters(const std::string& s) {
    std::vector<u32> r;
    std::wstring w = wide(s);
    for (size_t i = 0; i < w.size(); i++) {
        u32 c = w[i];
        if (c >= 0xd800 && c < 0xdc00 && i + 1 < w.size()) c = 0x10000 + ((c - 0xd800) << 10) + (w[++i] - 0xdc00);
        r.push_back(c);
    }
    return r;
}

static bool invisible(u32 c) { return c < 32 || c == 0x200b || c == 0xfeff || (c >= 0xfe00 && c < 0xfe10); }

static float advance(FontSet& s, u32 c) {
    if (invisible(c)) return 0;
    auto [face, g] = s.glyph(c);
    s.use(face, s.size);
    if (FT_Load_Glyph(face, g, kLoad)) return 0;
    return roundf((float)face->glyph->advance.x / 64);  // no subpixel positions without SUBPIXEL_TEXT_FLAG
}

static std::vector<float> advances(FontSet& s, const std::vector<u32>& text) {
    std::vector<float> r;
    std::map<u32, float> seen;
    for (u32 c : text) {
        auto [i, fresh] = seen.try_emplace(c);
        if (fresh) i->second = advance(s, c);
        r.push_back(i->second);
    }
    return r;
}

static float desired_width(FontSet& s, const std::vector<u32>& text) {
    float widest = 0, line = 0;
    std::vector<float> a = advances(s, text);
    for (size_t i = 0; i < text.size(); i++) {
        if (text[i] == '\n') line = 0;
        else widest = std::max(widest, line += a[i]);
    }
    return widest;
}

struct Line { size_t start, end; };  // without the break character

static bool ideograph(u32 c) { return (c >= 0x2e80 && c < 0xa4d0) || (c >= 0xac00 && c < 0xd7b0) || (c >= 0xf900 && c < 0xfb00) || (c >= 0xff00 && c < 0xfff0); }
static bool space(u32 c) { return c == ' ' || c == '\t' || c == 0x3000; }
static bool break_before(u32 before, u32 c) {  // line breaking, the parts of UAX 14 that game text needs
    if (space(c)) return false;
    if (space(before)) return true;
    static const std::u32string closing = U"!),.:;?]}\u3001\u3002\u300d\u300f\u3011\uff09\uff01\uff1f\u30fc\u2026%", opening = U"([{\u300c\u300e\u3010\uff08";
    if (closing.find(c) != closing.npos || opening.find(before) != opening.npos) return false;
    if (before == '-' || before == 0x2013 || before == 0x2014) return !(c >= '0' && c <= '9');
    return ideograph(before) || ideograph(c);
}

static std::vector<Line> break_lines(FontSet& s, const std::vector<u32>& text, float width) {
    std::vector<Line> lines;
    std::vector<float> a = advances(s, text);
    size_t start = 0;
    while (start <= text.size()) {
        size_t end = std::find(text.begin() + (i64)start, text.end(), U'\n') - text.begin();
        size_t at = start;
        do {
            float x = 0;
            size_t i = at, last = at;
            for (; i < end; i++) {
                if (i > at && break_before(text[i - 1], text[i])) last = i;
                x += a[i];
                if (x > width && !space(text[i])) break;
            }
            if (i < end) i = last > at ? last : std::max(i, at + 1);
            lines.push_back({at, i});
            at = i;
        } while (at < end);
        start = end + 1;
    }
    return lines;
}

struct Layout {
    std::vector<Line> lines;
    std::vector<int> baselines;
    int height = 0;
};

static Layout layout(FontSet& s, const std::vector<u32>& text, int width, float spacing, bool pad) {
    Layout l;
    l.lines = break_lines(s, text, (float)width);
    Metrics m = metrics(s);
    int ascent = (int)lroundf(m.ascent), descent = (int)lroundf(m.descent), top = (int)floorf(m.top), bottom = (int)ceilf(m.bottom);
    int y = 0;
    for (size_t i = 0; i < l.lines.size(); i++) {
        int above = i == 0 && pad ? top : ascent, below = i + 1 == l.lines.size() && pad ? bottom : descent, extra = 0;
        if (spacing != 1 && i + 1 < l.lines.size()) {
            double x = (below - above) * (spacing - 1.0);
            extra = x >= 0 ? (int)(x + 0.5) : -(int)(-x + 0.5);
        }
        l.baselines.push_back(y - above);
        y += below - above + extra;
    }
    l.height = y;
    return l;
}

// Counts lines of characters, without word boundaries (Paint.breakText).
static float broken_height(const std::string& font, const std::vector<u32>& text, int width, float size) {
    FontSet s(font, size);
    std::vector<float> a = advances(s, text);
    int lines = 0;
    for (size_t i = 0; i < text.size(); lines++) {
        float x = 0;
        size_t start = i;
        while (i < text.size() && x + a[i] <= (float)width) x += a[i++];
        if (i == start) i++;
    }
    Metrics m = metrics(s);
    return floorf((float)lines * (fabsf(m.ascent) + fabsf(m.descent)));
}

// Cocos2dxBitmap.calculateShrinkTypeFace: the size that fits.
static float shrink(const TextRequest& t, const std::vector<u32>& text) {
    float size = (float)t.size, used = size;
    if (!t.width || !t.height) return size;
    float w = (float)t.width + 1, h = (float)t.height + 1, next = size + 1;
    while (w > (float)t.width || h > (float)t.height) {
        if (!t.wrap) {
            next -= 1;
            FontSet s(t.font, used);
            w = ceilf(desired_width(s, text));
            h = broken_height(t.font, text, (int)w, next);
        } else {
            next -= 1;
            FontSet s(t.font, used);
            w = (float)t.width;
            h = (float)layout(s, text, t.width, 1, false).height;
        }
        if (next <= 0) return size;
        used = next;
    }
    return used;
}

struct Canvas {
    TextBitmap& b;
    std::array<u8, 4> color;
    void coverage(int x, int y, const FT_Bitmap& m) {
        for (int j = 0; j < (int)m.rows; j++) {
            int py = y + j;
            if (py < 0 || py >= b.height) continue;
            for (int i = 0; i < (int)m.width; i++) {
                int px = x + i;
                u32 a = m.buffer[j * m.pitch + i];
                if (!a || px < 0 || px >= b.width) continue;
                a = (a * color[3] + 127) / 255;
                u8* d = &b.pixels[((size_t)py * b.width + px) * 4];
                for (int k = 0; k < 3; k++) d[k] = (u8)((color[k] * a + d[k] * (255 - a) + 127) / 255);
                d[3] = (u8)(a + (d[3] * (255 - a) + 127) / 255);
            }
        }
    }
};

static void draw_glyph(FontSet& s, Canvas& canvas, u32 c, int x, int y, FT_Stroker stroker) {
    auto [face, g] = s.glyph(c);
    s.use(face, s.size);
    if (FT_Load_Glyph(face, g, kLoad)) return;
    FT_Glyph glyph;
    if (FT_Get_Glyph(face->glyph, &glyph)) return;
    if (stroker) FT_Glyph_Stroke(&glyph, stroker, 1);
    if (!FT_Glyph_To_Bitmap(&glyph, FT_RENDER_MODE_NORMAL, nullptr, 1)) {
        auto* b = (FT_BitmapGlyph)glyph;
        canvas.coverage(x + b->left, y - b->top, b->bitmap);
    }
    FT_Done_Glyph(glyph);
}

bool draw_text(const TextRequest& t, TextBitmap& out) {
    std::lock_guard l(text_lock);
    std::vector<u32> text = characters(t.text);
    float size = (float)t.size;
    if (t.overflow == 2) size = shrink(t, text);
    FontSet s(t.font, size);
    FontSet asked(t.font, (float)t.size);
    int width = t.width > 0 && !(t.overflow == 1 && !t.wrap) ? t.width : (int)ceilf(desired_width(asked, text));
    Layout lay = layout(s, text, width, t.line_spacing, true);
    int w = std::max(width, t.width), h = t.height > 0 ? t.height : lay.height;
    if (t.overflow == 1 && !t.wrap && t.width > 0) w = t.width;
    if (w <= 0 || h <= 0) return false;
    int horizontal = t.align & 15, vertical = t.align >> 4 & 15;
    int left = horizontal == 3 ? (w - width) / 2 : horizontal == 2 ? w - width : 0;
    int top = vertical == 2 ? h - lay.height : vertical == 3 ? (h - lay.height) / 2 : 0;
    out.width = w;
    out.height = h;
    out.pixels.assign((size_t)w * h * 4, 0);
    std::vector<float> a = advances(s, text);
    auto draw = [&](std::array<u8, 4> color, FT_Stroker stroker) {
        Canvas canvas{out, color};
        for (size_t i = 0; i < lay.lines.size(); i++) {
            Line line = lay.lines[i];
            size_t end = line.end;
            while (end > line.start && space(text[end - 1])) end--;
            float used = 0;
            for (size_t k = line.start; k < end; k++) used += a[k];
            float x = horizontal == 2 ? (float)width - used : horizontal == 3 ? (float)((width - (int)used) >> 1) : 0;
            for (size_t k = line.start; k < end; k++) {
                if (!invisible(text[k]) && !space(text[k])) draw_glyph(s, canvas, text[k], left + (int)floorf(x + 0.5f), top + lay.baselines[i], stroker);
                x += a[k];
            }
        }
    };
    if (t.stroke) {
        FT_Stroker stroker;
        FT_Stroker_New(library, &stroker);
        FT_Stroker_Set(stroker, (FT_Fixed)(t.stroke_size * 32), FT_STROKER_LINECAP_BUTT, FT_STROKER_LINEJOIN_MITER_FIXED, 4 << 16);
        draw(t.stroke_color, stroker);
        FT_Stroker_Done(stroker);
    }
    draw(t.color, nullptr);
    return true;
}

// Bounds of the drawn glyphs, as Paint.getTextBounds gives them.
static int bounds_height(FontSet& s, const std::vector<u32>& text) {
    float up = 0, down = 0;
    bool any = false;
    for (u32 c : text) {
        auto [face, g] = s.glyph(c);
        s.use(face, s.size);
        if (FT_Load_Glyph(face, g, kLoad)) continue;
        FT_BBox b;
        FT_Outline_Get_CBox(&face->glyph->outline, &b);
        if (b.yMax == b.yMin) continue;
        up = any ? std::max(up, (float)b.yMax / 64) : (float)b.yMax / 64;
        down = any ? std::min(down, (float)b.yMin / 64) : (float)b.yMin / 64;
        any = true;
    }
    return any ? (int)(ceilf(up) - floorf(down)) : 0;
}

void measure_text(const std::string& text, const std::string& font, int size, float& width, float& height) {
    std::lock_guard l(text_lock);
    FontSet s(font, (float)size);
    std::vector<u32> c = characters(text);
    width = 0;
    for (float a : advances(s, c)) width += a;
    height = (float)bounds_height(s, c);
}

int font_size_for_height(int height) {
    std::lock_guard l(text_lock);
    std::vector<u32> sample = characters("SghMNy");
    for (int size = 1;; size++) {
        FontSet s("", (float)size);
        if (height - bounds_height(s, sample) <= 2) return size + 1;
    }
}
