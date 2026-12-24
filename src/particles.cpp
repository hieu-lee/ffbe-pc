// The function that takes most of the processor in a battle with many effects:
// ml::bm::module::transform_locator::update::Default. It turns the angles and the size of a particle and the
// matrix of its parent into a matrix, sizes and a quaternion. Every operation is the one of the original, in
// its order, so the results are the same to the last bit. Compiled without joining operations.
#include <cmath>
#include <cstring>

#include "dynarmic/common/fp/fpcr.h"
#include "dynarmic/common/fp/fpsr.h"
#include "dynarmic/common/fp/op/FPRSqrtEstimate.h"
#include "dynarmic/common/fp/op/FPRecipEstimate.h"
#include "faster.h"

static float add(float a, float b, float c) { return __builtin_fmaf(a, b, c); }        // fmadd: a * b + c
static float subtract(float a, float b, float c) { return __builtin_fmaf(-a, b, c); }  // fmsub: c - a * b

template <class F> static float estimate(F f, float x) {
    Dynarmic::FP::FPSR status;
    uint32_t bits;
    memcpy(&bits, &x, 4);
    bits = f(bits, Dynarmic::FP::FPCR{}, status);
    memcpy(&x, &bits, 4);
    return x;
}
static float reciprocal(float x) { return estimate(Dynarmic::FP::FPRecipEstimate<uint32_t>, x); }
static float reciprocal_root(float x) { return estimate(Dynarmic::FP::FPRSqrtEstimate<uint32_t>, x); }

static int whole(float x) {
    if (x != x) return 0;
    return x >= 2147483648.f ? INT32_MAX : x < -2147483648.f ? INT32_MIN : (int)x;
}

struct Wave { float cosine, sine; };

// sin of |x|, x at most a few turns; the other one is a quarter turn further.
static float wave(float x) {
    float t = std::fabs(x) * 1.2732394933700562f;
    int n = whole(t);
    t = t - (float)n;
    if (n & 1) t = 1 - t;
    float s = t * t, r;
    if (n + 1 & 2) r = add(add(add(s, -3.595043745008297e-05f, 0.00249000103212893f), s, -0.08074543625116348f), s, 0.7853981852531433f) * t;
    else r = add(add(add(s, -0.00031872783438302577f, 0.015849683433771133f), s, -0.308424174785614f), s, 0.9999999403953552f);
    return ((n + 2) & 7) > 3 ? -r : r;
}
static Wave angle(float a) {
    const float pi = 3.1415927410125732f;
    float v = a + pi, size = std::fabs(v);
    float r = subtract((float)whole(size * 0.15915493667125702f), 6.2831854820251465f, size) - pi;
    if (!(v >= 0)) r = -r;
    return {wave(r + 4.71238899230957f), wave(r)};
}

struct Locator {
    unsigned char a[0x88];
    const float* parent;  // 3 x 3
    float matrix[9];
    unsigned char b[0xd8 - 0xb4];
    const float* angles;
    float quaternion[4];
    float size[3];
};
static_assert(offsetof(Locator, matrix) == 0x90 && offsetof(Locator, quaternion) == 0xe0 && offsetof(Locator, size) == 0xf0);

static void update_locator(Locator* l) {
    Wave x = angle(l->angles[0]), y = angle(l->angles[1]), z = angle(l->angles[2]);
    const float* m = l->parent;
    float (&q)[4] = l->quaternion;
    float sx = l->size[0], sy = l->size[1], sz = l->size[2];

    float zx = z.cosine * x.cosine, zs = z.sine * x.cosine;
    float a0 = add(z.sine, y.sine, zx * y.cosine) * sx, a1 = x.sine * sx * z.cosine, a2 = subtract(y.cosine, z.sine, zx * y.sine) * sx;
    float b0 = subtract(z.cosine, y.sine, zs * y.cosine) * sy, b1 = x.sine * sy * z.sine, b2 = add(z.cosine, y.cosine, zs * y.sine) * sy;
    float c = x.sine * sz, c0 = y.cosine * c, c1 = -(x.cosine * sz), c2 = y.sine * c;

    float r00 = add(a1, m[3], add(a0, m[0], a2 * m[6])), r01 = add(a1, m[4], add(a0, m[1], a2 * m[7])), r02 = add(a1, m[5], add(a0, m[2], a2 * m[8]));
    float r10 = add(b1, m[3], add(b0, m[0], b2 * m[6])), r11 = add(b1, m[4], add(b0, m[1], b2 * m[7])), r12 = add(b1, m[5], add(b0, m[2], b2 * m[8]));
    float r20 = add(c2, m[6], add(c0, m[0], c1 * m[3])), r21 = add(c2, m[7], add(c0, m[1], c1 * m[4])), r22 = add(c2, m[8], add(c0, m[2], c1 * m[5]));
    const float matrix[9] = {r00, r01, r02, r10, r11, r12, r20, r21, r22};
    memcpy(l->matrix, matrix, sizeof matrix);

    auto length = [](float a, float b, float c) { return std::sqrt(add(c, c, add(a, a, b * b))); };
    auto shorten = [](float n, float& a, float& b, float& c) {
        const float least = 9.999999974752427e-07f;
        if (!(std::fabs(n - 1) >= least) || !(std::fabs(n) >= least)) return;
        float r = reciprocal(n);
        a = a * r, b = b * r, c = c * r;
    };
    float n0 = length(r00, r01, r02), n1 = length(r10, r11, r12), n2 = length(r20, r21, r22);
    shorten(n0, r00, r01, r02);
    shorten(n1, r10, r11, r12);
    shorten(n2, r20, r21, r22);
    l->size[0] = n0, l->size[1] = n1, l->size[2] = n2;

    float trace = r11 + r00 + r22;
    if (trace > 1.1920928955078125e-07f) {
        float half = reciprocal_root(trace + 1) * 0.5f;
        q[3] = 0.25f / half;
        q[0] = half * (r21 - r12);
        q[1] = half * (r02 - r20);
        q[2] = half * (r10 - r01);
        return;
    }
    auto root = [](float x) { x = std::sqrt(x); return x + x; };
    if (r00 == 0 && r11 == 0 && r22 == 0) {
        q[0] = q[1] = q[2] = 0;
        q[3] = 1;
    } else if (r11 - r00 < 0 && r22 - r00 < 0) {
        float s = root(r00 + 1 - r11 - r22), r = reciprocal(s);
        q[0] = s * 0.25f;
        q[1] = r * (r10 + r01);
        q[2] = r * (r20 + r02);
        q[3] = r * (r21 - r12);
    } else if (r22 - r11 < 0) {
        float s = root(r11 - r00 + 1 - r22), r = reciprocal(s);
        q[1] = s * 0.25f;
        q[0] = r * (r10 + r01);
        q[2] = r * (r21 + r12);
        q[3] = r * (r02 - r20);
    } else {
        float s = root(1 - r00 - r11 + r22), r = reciprocal(s);
        q[2] = s * 0.25f;
        q[0] = r * (r20 + r02);
        q[1] = r * (r21 + r12);
        q[3] = r * (r10 - r01);
    }
}

void (*const update_locator_of_particle)(void*) = [](void* l) { update_locator((Locator*)l); };
