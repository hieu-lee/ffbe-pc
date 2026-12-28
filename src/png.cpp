// cocos2d::Image::initWithPngData without libpng: reading pictures is what a page waits for most.
#include <emmintrin.h>
#include <libdeflate.h>
#include <mimalloc.h>

#include <algorithm>
#include <cstring>
#include <list>
#include <memory>
#include <mutex>
#include <utility>

#include "faster.h"
#include "guest.h"
#include "guest_string.h"
#include "host.h"
#include "lazy.h"

static u32 big_endian(const u8* p) { return (u32)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3]; }

struct Png {
    u32 width = 0, height = 0;
    int type = 0;                 // of the colors, as in the file
    std::vector<u8> rows;         // each begins with the number of its filter
    u8 palette[256][4];
    bool transparent = false;     // the palette has alpha
};

// False for every kind of picture that the game does not have, and for damaged ones.
static bool unpack(const u8* p, u64 size, Png& png) {
    if (size < 33 || memcmp(p, "\x89PNG\r\n\x1a\n\0\0\0\rIHDR", 16)) return false;
    png.width = big_endian(p + 16);
    png.height = big_endian(p + 20);
    png.type = p[25];
    if (!png.width || !png.height || png.width > 16384 || png.height > 16384 || p[24] != 8 || p[26] || p[27] || p[28]) return false;
    static const int channels[7] = {1, 0, 3, 1, 2, 0, 4};
    if (png.type > 6 || !channels[png.type]) return false;
    png.rows.resize((size_t)png.height * (1 + (size_t)png.width * channels[png.type]));
    memset(png.palette, 255, sizeof png.palette);
    std::vector<std::pair<const u8*, u32>> parts;
    int colors = 0;
    bool end = false;
    for (u64 at = 33; !end && at + 12 <= size;) {
        u32 n = big_endian(p + at);
        const u8 *name = p + at + 4, *body = name + 4;
        if (n > size - at - 12) break;
        if (!memcmp(name, "IDAT", 4)) parts.push_back({body, n});
        else if (!memcmp(name, "PLTE", 4)) {
            colors = (int)n / 3;
            if (n > 768) return false;
            for (int i = 0; i < colors; i++) memcpy(png.palette[i], body + i * 3, 3);
        } else if (!memcmp(name, "tRNS", 4)) {
            if (png.type != 3 || n > 256) return false;
            png.transparent = true;
            for (u32 i = 0; i < n; i++) png.palette[i][3] = body[i];
        } else if (!memcmp(name, "IEND", 4)) end = true;
        else if (!(name[0] & 32)) return false;  // needed, and unknown
        at += n + 12;
    }
    if (parts.empty()) return false;
    std::vector<u8> joined;
    if (parts.size() > 1)
        for (auto [body, n] : parts) joined.insert(joined.end(), body, body + n);
    auto packed = parts.size() > 1 ? std::pair{(const u8*)joined.data(), joined.size()} : std::pair{parts[0].first, (size_t)parts[0].second};
    static thread_local libdeflate_decompressor* unpacker = libdeflate_alloc_decompressor();
    if (libdeflate_zlib_decompress(unpacker, packed.first, packed.second, png.rows.data(), png.rows.size(), nullptr)) return false;
    return png.type != 3 || colors;
}

static int paeth(int a, int b, int c) {
    int pa = abs(b - c), pb = abs(a - c), pc = abs(a + b - 2 * c);
    return pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
}

static __m128i load4(const u8* p) { int x; memcpy(&x, p, 4); return _mm_cvtsi32_si128(x); }
static void store4(u8* p, __m128i x) { int y = _mm_cvtsi128_si32(x); memcpy(p, &y, 4); }
static __m128i absolute(__m128i x) { return _mm_max_epi16(x, _mm_sub_epi16(_mm_setzero_si128(), x)); }
static __m128i choose(__m128i mask, __m128i yes, __m128i no) { return _mm_or_si128(_mm_and_si128(mask, yes), _mm_andnot_si128(mask, no)); }

// Four bytes for each point, the usual kind.
static void paeth4(u8* row, const u8* above, size_t n) {
    const __m128i zero = _mm_setzero_si128();
    __m128i a = zero, c = zero;
    for (size_t i = 0; i < n; i += 4) {
        __m128i b = _mm_unpacklo_epi8(load4(above + i), zero), x = load4(row + i);
        __m128i pa = _mm_sub_epi16(b, c), pb = _mm_sub_epi16(a, c), pc = absolute(_mm_add_epi16(pa, pb));
        pa = absolute(pa);
        pb = absolute(pb);
        __m128i least = _mm_min_epi16(pc, _mm_min_epi16(pa, pb));
        __m128i nearest = choose(_mm_cmpeq_epi16(least, pa), a, choose(_mm_cmpeq_epi16(least, pb), b, c));
        c = b;
        x = _mm_add_epi8(x, _mm_packus_epi16(nearest, nearest));
        store4(row + i, x);
        a = _mm_unpacklo_epi8(x, zero);
    }
}

// `row` begins with the number of the filter; `above` is the finished row before it.
static bool unfilter(u8* row, const u8* above, size_t n, size_t step) {
    int filter = *row++;
    switch (filter) {
        case 0: return true;
        case 1:
            for (size_t i = step; i < n; i++) row[i] = (u8)(row[i] + row[i - step]);
            return true;
        case 2:
            for (size_t i = 0; i < n; i++) row[i] = (u8)(row[i] + above[i]);
            return true;
        case 3:
            for (size_t i = 0; i < step; i++) row[i] = (u8)(row[i] + above[i] / 2);
            for (size_t i = step; i < n; i++) row[i] = (u8)(row[i] + (row[i - step] + above[i]) / 2);
            return true;
        case 4:
            if (step == 4) return paeth4(row, above, n), true;
            for (size_t i = 0; i < step; i++) row[i] = (u8)(row[i] + above[i]);
            for (size_t i = step; i < n; i++) row[i] = (u8)(row[i] + paeth(row[i - step], above[i], above[i - step]));
            return true;
    }
    return false;
}

// The colors times (alpha + 1) / 256, like cocos does it.
static void premultiply(u8* p, size_t points) {
    const __m128i zero = _mm_setzero_si128(), one = _mm_set1_epi16(1), whole = _mm_set_epi16(256, 0, 0, 0, 256, 0, 0, 0);
    const __m128i colors = _mm_set_epi16(0, -1, -1, -1, 0, -1, -1, -1);
    auto two = [&](__m128i x) {
        __m128i alpha = _mm_shufflehi_epi16(_mm_shufflelo_epi16(x, 0xff), 0xff);
        return _mm_srli_epi16(_mm_mullo_epi16(x, _mm_or_si128(_mm_and_si128(_mm_add_epi16(alpha, one), colors), whole)), 8);
    };
    size_t i = 0;
    for (; i + 4 <= points; i += 4) {
        __m128i x = _mm_loadu_si128((__m128i*)(p + i * 4));
        _mm_storeu_si128((__m128i*)(p + i * 4), _mm_packus_epi16(two(_mm_unpacklo_epi8(x, zero)), two(_mm_unpackhi_epi8(x, zero))));
    }
    for (; i < points; i++)
        for (int c = 0; c < 3; c++) p[i * 4 + c] = (u8)(p[i * 4 + c] * (p[i * 4 + 3] + 1) >> 8);
}

struct Image {
    u8 before[0x28];
    u8* data;
    i64 size;
    i32 width, height;
    u8 between[8];
    i32 format;
    u8 more[0x154 - 0x4c];
    bool premultiplied;
};
static_assert(offsetof(Image, format) == 0x48 && offsetof(Image, premultiplied) == 0x154);

static bool read_png(Image& image, const u8* file, u64 size) {
    Png png;
    if (!unpack(file, size, png)) return false;
    int type = png.type == 3 ? png.transparent ? 6 : 2 : png.type;  // of the result
    static const int channels[7] = {1, 0, 3, 1, 2, 0, 4};
    size_t from = channels[png.type], to = channels[type], n = png.width * from;
    std::vector<u8> nothing(n);
    u8* out = (u8*)mi_malloc((size_t)png.width * png.height * to);
    const u8* above = nothing.data();
    for (u32 y = 0; y < png.height; y++) {
        u8 *row = &png.rows[(size_t)y * (n + 1)], *line = out + (size_t)y * png.width * to;
        if (!unfilter(row, above, n, from)) {
            mi_free(out);
            return false;
        }
        above = row + 1;
        if (png.type != 3) memcpy(line, above, n);
        else if (to == 4)
            for (size_t x = 0; x < n; x++) memcpy(line + x * 4, png.palette[above[x]], 4);
        else
            for (size_t x = 0; x < n; x++) memcpy(line + x * 3, png.palette[above[x]], 3);
    }
    static const u32* const formats = (u32*)(game.base + 0x3044614);  // of cocos, by the type
    static const u8* const wanted = (u8*)game_symbol("_ZN7cocos2d5Image31PNG_PREMULTIPLIED_ALPHA_ENABLEDE");
    image.width = (i32)png.width;
    image.height = (i32)png.height;
    image.format = (i32)formats[type];
    image.size = (i64)((size_t)png.width * png.height * to);
    image.data = out;
    if (type == 6 && *wanted) premultiply(out, (size_t)png.width * png.height), image.premultiplied = true;
    return true;
}

// ---- the last pictures, because each page reads its own again whenever it opens: 140 MB for Home. Most points are
// empty or like the one before, so they are kept as runs: so many different points, then so many like the last one.

std::vector<u32> pack_points(const u32* p, size_t n) {
    std::vector<u32> r;
    r.reserve(n / 8);
    for (size_t i = 0; i < n;) {
        size_t from = i, equal = 0;
        for (; i < n; i++) {  // until four in a row are equal
            if (i + 4 <= n && p[i] == p[i + 1] && p[i] == p[i + 2] && p[i] == p[i + 3]) {
                equal = 4;
                while (i + equal < n && p[i + equal] == p[i]) equal++;
                break;
            }
        }
        r.push_back((u32)(i - from));
        r.push_back((u32)equal);
        r.insert(r.end(), p + from, p + i);
        if (equal) r.push_back(p[i]);
        i += equal;
    }
    r.shrink_to_fit();
    return r;
}
void unpack_points(const std::vector<u32>& packed, u32* to) {
    for (const u32 *p = packed.data(), *end = p + packed.size(); p < end;) {
        size_t different = p[0], equal = p[1];
        memcpy(to, p + 2, different * 4);
        to += different, p += 2 + different;
        if (equal) std::fill_n(to, equal, *p++);
        to += equal;
    }
}

constexpr size_t kKept = 128 << 20;
struct Kept {
    u64 key;
    Image image;
    std::vector<u32> points;
};
static Fill unpacking(std::shared_ptr<Kept> known) {
    return [known](void* to) { unpack_points(known->points, (u32*)to); };
}
static bool read_kept_png(Image& image, const u8* file, u64 size) {
    static std::list<std::shared_ptr<Kept>> kept;  // the last used one first
    static size_t used;
    static std::mutex lock;
    u64 key = hash(file, size, size);
    std::shared_ptr<Kept> known;
    {
        std::lock_guard l(lock);
        auto i = std::find_if(kept.begin(), kept.end(), [&](auto& k) { return k->key == key; });
        if (i != kept.end()) kept.splice(kept.begin(), kept, i), known = kept.front();
    }
    if (known) {
        const Image& from = known->image;
        image.width = from.width, image.height = from.height, image.format = from.format, image.size = from.size;
        if (from.premultiplied) image.premultiplied = true;
        image.data = (u8*)lazy_memory((size_t)image.size, unpacking(known));
        return image.data != nullptr;
    }
    if (!read_png(image, file, size)) return false;
    if ((size_t)image.size != (size_t)image.width * image.height * 4) return true;
    known = std::make_shared<Kept>(key, image, pack_points((u32*)image.data, (size_t)image.size / 4));
    if (void* again = lazy_memory((size_t)image.size, unpacking(known))) mi_free(std::exchange(image.data, (u8*)again));
    std::lock_guard l(lock);
    kept.push_front(known);
    for (used += known->points.size() * 4; used > kKept; kept.pop_back()) used -= kept.back()->points.size() * 4;
    return true;
}

static u64 original_reader;
static void init_with_png(Cpu& c) {
    Image& image = *(Image*)c.r[0];
    const u8* file = (u8*)c.r[1];
    u64 size = c.r[2];
    if (check_shortcuts) {
        Image a = image, b = image;
        bool ours = read_kept_png(a, file, size), theirs = guest_call(original_reader, &b, file, size) & 1;
        if (ours && (!theirs || a.width != b.width || a.height != b.height || a.format != b.format || a.size != b.size || a.premultiplied != b.premultiplied || memcmp(a.data, b.data, a.size)))
            die("A picture of %d x %d is not the same as with libpng", a.width, a.height);
        if (!ours) logf("a picture for libpng: %d x %d, bits %d, type %d, interlace %d, %d", b.width, b.height, file[24], file[25], file[28], theirs);
        if (ours) guest_free(a.data);
        if (theirs) guest_free(b.data);
    }
    c.r[0] = read_kept_png(image, file, size) || (guest_call(original_reader, &image, file, size) & 1);
}

void use_fast_png() {
    original_reader = known_function("_ZN7cocos2d5Image15initWithPngDataEPKhl", 0xab80a7a46a0b5127);
    redirect(original_reader, bind_raw("initWithPngData", init_with_png, Runs::outside));
}
