// The fog that moves over the card of the Arena on Home in December. The game paints its 344 x 212 pixels anew for
// each frame, with four values of a noise function for each pixel, and needs 50 ms and more for that. Here eight
// pixels are painted at a time. Every operation is the one of the original, so the results are the same to the last
// bit. Compiled without joining operations.
#include <immintrin.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "faster.h"

extern "C" float g_sinf(float);

namespace {

using V = __m256;
using I = __m256i;

constexpr int kWidth = 344, kHeight = 212;
constexpr float kTurn = 6.2831855f;

struct Fog {
    float random[4096];
    float cover[kHeight][kWidth];  // where the fog is
    float light[kHeight][kWidth];
    uint8_t pixels[kHeight][kWidth][4];
};
static_assert(offsetof(Fog, light) == 0x4b380 && offsetof(Fog, pixels) == 0x92700 && sizeof(Fog) == 0xd9a80);

V v(float x) { return _mm256_set1_ps(x); }
I i(int x) { return _mm256_set1_epi32(x); }
V add(V a, V b, V c) { return _mm256_fmadd_ps(a, b, c); }  // a * b + c
float add(float a, float b, float c) { return __builtin_fmaf(a, b, c); }

// Between 0 and 1.
V limited(V x) {
    x = _mm256_blendv_ps(x, v(1), _mm256_cmp_ps(x, v(1), _CMP_GT_OQ));
    return _mm256_andnot_ps(_mm256_cmp_ps(x, v(0), _CMP_LT_OQ), x);
}
float limited(float x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
V smooth(V x) { return _mm256_mul_ps(_mm256_mul_ps(x, x), add(x, v(-2), v(3))); }

// One layer: random values at whole places, repeated after `rows` rows, with smooth steps between.
V layer(const float* random, V x, V y, int rows) {
    V left = _mm256_floor_ps(x), top = _mm256_floor_ps(y);
    I column = _mm256_cvtps_epi32(left), row = _mm256_cvtps_epi32(top);
    auto repeated = [&](I row) {
        I turns = _mm256_cvtps_epi32(_mm256_floor_ps(_mm256_div_ps(_mm256_cvtepi32_ps(row), v((float)rows))));
        return _mm256_mullo_epi32(_mm256_sub_epi32(row, _mm256_mullo_epi32(turns, i(rows))), i(0xb2f));
    };
    I a = _mm256_mullo_epi32(column, i(0x7b1)), b = _mm256_mullo_epi32(column, i(0xf61));
    I a1 = _mm256_add_epi32(a, i(0x7b1)), b1 = _mm256_add_epi32(b, i(0xf61));
    I upper = repeated(row), lower = repeated(_mm256_add_epi32(row, i(1)));
    auto at = [&](I row, I a, I b) {
        return _mm256_i32gather_ps(random, _mm256_and_si256(_mm256_xor_si256(_mm256_add_epi32(row, a), b), i(0xfff)), 4);
    };
    V sx = smooth(_mm256_sub_ps(x, left)), sy = smooth(_mm256_sub_ps(y, top));
    V u0 = at(upper, a, b), l0 = at(lower, a, b);
    V u = add(_mm256_sub_ps(at(upper, a1, b1), u0), sx, u0), l = add(_mm256_sub_ps(at(lower, a1, b1), l0), sx, l0);
    return add(_mm256_sub_ps(l, u), sy, u);
}
V noise(const float* random, V x, V y, int rows) {
    V a = layer(random, x, y, rows);
    V b = layer(random, add(x, v(2), v(3.1f)), _mm256_add_ps(y, y), rows * 2);
    V c = layer(random, add(x, v(4), v(7.7f)), _mm256_mul_ps(y, v(4)), rows * 4);
    return add(c, v(0.14f), add(a, v(0.56f), _mm256_mul_ps(b, v(0.3f))));
}

I rounded(V x) { return _mm256_cvttps_epi32(_mm256_add_ps(x, v(0.5f))); }  // none is below zero

void paint_fog(Fog& fog, float time) {
    float strength = add(g_sinf(time * kTurn), 0.1f, 0.9f), back = -time;
    const V first = _mm256_setr_ps(0, 1, 2, 3, 4, 5, 6, 7);
    for (int row = 0; row < kHeight; row++) {
        float down = (float)row * 0.03f, y1 = add(back, 6, down), y3 = add(back, 8, down), y4 = add(down, 1.35f, time * -12);
        for (int column = 0; column < kWidth; column += 8) {
            V cover = _mm256_loadu_ps(&fog.cover[row][column]);
            V there = _mm256_cmp_ps(cover, v(0.01f), _CMP_GT_OQ);
            if (!_mm256_movemask_ps(there)) continue;
            V x = _mm256_add_ps(v((float)column), first);
            V side = _mm256_div_ps(_mm256_add_ps(x, v(-172)), v(172));
            V across = add(x, v(0.026f), _mm256_mul_ps(side, v(-0.35f)));
            V n1 = _mm256_add_ps(noise(fog.random, _mm256_add_ps(across, v(4.1f)), v(y1), 6), v(-0.5f));
            V n2 = _mm256_add_ps(noise(fog.random, _mm256_add_ps(across, v(11.7f)), v(y1 + 3.2f), 6), v(-0.5f));
            V n3 = noise(fog.random, add(n1, v(0.95f), across), add(n2, v(0.55f), v(y3)), 8);
            V x4 = add(n1, v(-0.65f), add(across, v(1.45f), _mm256_mul_ps(side, v(-0.25f))));
            V n4 = noise(fog.random, _mm256_add_ps(x4, v(7.3f)), add(n2, v(0.45f), v(y4)), 12);

            V thick = _mm256_div_ps(_mm256_add_ps(add(n3, v(0.6f), _mm256_mul_ps(n4, v(0.4f))), v(-0.3f)), v(0.48f));
            V a = _mm256_mul_ps(cover, add(smooth(limited(thick)), v(0.86f), v(0.14f)));
            a = _mm256_mul_ps(add(_mm256_loadu_ps(&fog.light[row][column]), v(-0.62f), v(1)), _mm256_mul_ps(v(strength), a));
            a = limited(_mm256_mul_ps(a, v(0.86f)));
            there = _mm256_and_ps(there, _mm256_cmp_ps(a, v(0.004f), _CMP_GT_OQ));

            V edge = limited(add(cover, v(1.15f), v(-0.15f)));
            V bright = smooth(limited(_mm256_div_ps(_mm256_add_ps(n4, v(-0.42f)), v(0.42f))));
            bright = limited(add(bright, v(0.68f), _mm256_mul_ps(_mm256_sub_ps(v(1), edge), v(0.32f))));
            I colour = rounded(add(bright, v(78), v(172)));
            colour = _mm256_or_si256(colour, _mm256_slli_epi32(rounded(add(bright, v(33), v(220))), 8));
            colour = _mm256_or_si256(colour, _mm256_slli_epi32(rounded(add(bright, v(7), v(248))), 16));
            colour = _mm256_or_si256(colour, _mm256_slli_epi32(rounded(_mm256_mul_ps(a, v(255))), 24));
            _mm256_storeu_si256((I*)fog.pixels[row][column], _mm256_and_si256(colour, _mm256_castps_si256(there)));
        }
    }
}

int byte(float x) { return x < 0 ? 0 : x > 255 ? 255 : (int)(x + 0.5f); }

// A round light, over what is there.
void paint_spark(Fog& fog, float x, float y, float strength, float size) {
    if (!(strength > 0.04f)) return;
    int top = std::max(0, (int)std::floor(y - size - 1)), bottom = std::min(kHeight - 1, (int)std::ceil(y + size + 1));
    int left = std::max(0, (int)std::floor(x - size - 1)), right = std::min(kWidth - 1, (int)std::ceil(x + size + 1));
    for (int row = top; row <= bottom; row++)
        for (int column = left; column <= right; column++) {
            float dx = (float)column - x, dy = (float)row - y;
            float s = strength * limited(1 - std::sqrt(add(dx, dx, dy * dy)) / size);
            if (!(s > 0)) continue;
            uint8_t* p = fog.pixels[row][column];
            float below = (float)p[3] / 255, rest = 1 - s, whole = add(below, rest, s);
            if (!(whole > 0)) continue;
            auto mixed = [&](float light, uint8_t old) { return byte(add(s, light, rest * (below * (float)old)) / whole); };
            p[0] = (uint8_t)mixed(238, p[0]), p[1] = (uint8_t)mixed(249, p[1]), p[2] = (uint8_t)mixed(255, p[2]);
            p[3] = (uint8_t)byte(whole * 255);
        }
}

void paint_sparks(Fog& fog, float time) {
    for (int n = 0; n < 20; n++) {
        float moment = time + (float)(n * 37 % 20) / 20, z = (float)n;
        moment = std::copysign(moment - std::trunc(moment), moment);
        float far = add((float)(n * 7 % 13) / 12, 0.8f, 0.12f);
        float x = n % 2 ? add(far, 124, 140) : add(far, -124, 204), y = add(far, -130, 152);
        x = add(n % 2 ? 1 : -1, add(moment, 28, 6), x);
        x = add(g_sinf(add(moment, kTurn, z)), 5, x);
        y = add(moment, add((float)(n & 3), 8, 32), y);
        float turn = moment * kTurn, rise = g_sinf(turn * 0.5f);
        float strength = rise * rise * add(g_sinf(add(turn, 2, z)), 0.45f, 0.55f);
        paint_spark(fog, x, y, strength * 0.82f, (uint8_t)(n * -85) < 0x56 ? 1.75f : 1.25f);
    }
}

}

const void* paint_frost(void* memory, float seconds) {
    auto& fog = *(Fog*)memory;
    float time = std::fmod(seconds > 0 ? seconds : 0, 5.0f) / 5;
    memset(fog.pixels, 0, sizeof fog.pixels);
    paint_fog(fog, time);
    paint_sparks(fog, time);
    return fog.pixels;
}
