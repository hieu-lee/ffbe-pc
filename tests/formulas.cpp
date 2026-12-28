// A second part of the test library: calls functions of the game with fixed input and writes down the results.
// tests/original.sh runs the same code in QEMU, which interprets every instruction as ARM describes it, and keeps
// what comes out in tests/formulas.txt. --selftest compares that with what the port gives.
typedef unsigned long u64;
typedef unsigned char u8;
typedef unsigned int u32;

extern "C" {
int snprintf(char*, u64, const char*, ...);
void* memset(void*, int, u64);
u64 strlen(const char*);
void* malloc(u64);
void free(void*);
int compress(u8*, u64*, const u8*, u64);
int uncompress(u8*, u64*, const u8*, u64);
u8* SHA1(const u8*, u64, u8*);
u8* SHA256(const u8*, u64, u8*);
u8* SHA512(const u8*, u64, u8*);
int AES_set_encrypt_key(const u8*, int, void*);
void AES_cbc_encrypt(const u8*, u8*, u64, const void*, u8*, int);
}

struct String {  // of libc++
    u64 capacity, size;
    char* data;
    String(const char* s = "") {
        size = strlen(s);
        capacity = 1025;
        data = (char*)malloc(1024);
        for (u64 i = 0; i <= size; i++) data[i] = s[i];
    }
};
struct Map {  // an empty one
    void* first = &root;
    void* root = nullptr;
    u64 size = 0;
};

#define GAME(result, name, symbol, ...) result name(__VA_ARGS__) asm(symbol)
GAME(int, magnification, "_ZN10BattleCalc21getLevelMagnificationEi", int);
GAME(float, magnification_real, "_ZN10BattleCalc21getLevelMagnificationEi", int);
GAME(double, limit_burst, "_ZN10BattleCalc15applyLbDamageUpEdi", double, int);
GAME(long, limit_burst_whole, "_ZN10BattleCalc15applyLbDamageUpEdi", double, int);
GAME(long, clamp, "_ZN10BattleCalc11clampDamageEx", long);
GAME(void, damage_param, "_ZN11DamageParamC1Ev", void*);
GAME(void, set_damage, "_ZN11DamageParam9setDamageEx", void*, long);
GAME(long, damage, "_ZNK11DamageParam9getDamageEv", const void*);
GAME(void, set_physics, "_ZN11DamageParam19setPhysicsResistFlgEb", void*, bool);
GAME(void, set_magic, "_ZN11DamageParam17setMagicResistFlgEb", void*, bool);
GAME(void, set_element, "_ZN11DamageParam16setElemResistFlgEb", void*, bool);
GAME(void, set_tribe, "_ZN11DamageParam17setTribeResistFlgEb", void*, bool);
GAME(void, set_resist, "_ZN11DamageParam16setCalcResistFlgEb", void*, bool);
GAME(void, resist, "_ZN10BattleCalc16calcDamageResistEP11DamageParamRKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEESA_SA_SA_SA_SA_SA_SA_SA_SA_RKNS2_3mapIiiNS2_4lessIiEENS6_INS2_4pairIKiiEEEEEEiSK_SK_SA_b",
    void*, const String&, const String&, const String&, const String&, const String&, const String&, const String&, const String&, const String&, const String&, const Map&, int, const Map&, const Map&, const String&, bool);
GAME(void, file_decode, "_ZN9FileCrypt6decodeEPhi", u8*, int);
GAME(float, to_float, "_ZN11CommonUtils10StrToFloatEPKc", const char*);
GAME(double, to_double, "_ZN11CommonUtils11StrToDoubleEPKc", const char*);
GAME(int, to_int, "_ZN11CommonUtils8StrToIntEPKc", const char*);
GAME(bool, invert, "_ZN7cocos2d4Mat47inverseEv", float*);
GAME(void, multiply, "_ZN7cocos2d4Mat48multiplyERKS0_S2_PS0_", const float*, const float*, float*);
GAME(void, rotation, "_ZN7cocos2d4Mat414createRotationERKNS_10QuaternionEPS0_", const float*, float*);
GAME(void, perspective, "_ZN7cocos2d4Mat417createPerspectiveEffffPS0_", float, float, float, float, float*);
GAME(void, slerp, "_ZN7cocos2d10Quaternion5slerpERKS0_S2_fPS0_", const float*, const float*, float, float*);
GAME(float, tween, "_ZN7cocos2d9tweenfunc7tweenToEfNS0_9TweenTypeEPf", float, int, float*);
GAME(void, locator, "_ZN2ml2bm6module17transform_locator6update7DefaultERNS1_13UpdateContextE", void*);
GAME(void, image, "_ZN7cocos2d5ImageC1Ev", void*);
GAME(bool, png, "_ZN7cocos2d5Image15initWithPngDataEPKhl", void*, const u8*, long);
GAME(bool, jpg, "_ZN7cocos2d5Image15initWithJpgDataEPKhl", void*, const u8*, long);

asm(".section .rodata\n.global png_file, png_end, jpg_file, jpg_end\n.hidden png_file, png_end, jpg_file, jpg_end\n"
    "png_file: .incbin \"tests/picture.png\"\npng_end:\n"
    "jpg_file: .incbin \"tests/picture.jpg\"\njpg_end:\n"
    ".text\n");
extern const u8 png_file[], png_end[], jpg_file[], jpg_end[];

static char report[8192], *at;
static u64 seed;
static u32 next() {
    seed = seed * 6364136223846793005ul + 1442695040888963407ul;
    return (u32)(seed >> 33);
}
static float real(float most) { return ((float)(next() % 2000001) / 1000000 - 1) * most; }

static u64 sum;
static void add(const void* p, u64 n) {
    for (u64 i = 0; i < n; i++) sum = (sum ^ ((const u8*)p)[i]) * 1099511628211ul;
}
template <class T> static void add(T x) {
    static_assert(!__is_pointer(T));
    add(&x, sizeof x);
}
static void line(const char* name) {
    at += snprintf(at, report + sizeof report - at, "%s %016lx\n", name, sum);
    sum = 14695981039346656037ul;
}

extern "C" const char* formulas() {
    at = report;
    seed = 1;
    sum = 14695981039346656037ul;

    for (int i = -5; i < 260; i++) add(magnification(i)), add(magnification_real(i));
    line("magnification by level");
    for (int i = 0; i < 2000; i++) {
        double d = (double)next() * (i % 7 ? 1e-3 : 1e6);
        int percent = (int)(next() % 2000) - 300;
        add(limit_burst(d, percent)), add(limit_burst_whole(d, percent));
    }
    line("limit burst damage");
    for (int i = 0; i < 100; i++) add(clamp((long)next() * (long)next() * (i & 1 ? 1 : -1))), add(clamp(next()));
    line("limit of damage");

    for (int i = 0; i < 500; i++) {
        alignas(16) u8 param[0x200];
        memset(param, 0, sizeof param);
        damage_param(param);
        set_damage(param, next() % 1000000);
        set_physics(param, next() & 1), set_magic(param, next() & 1), set_element(param, next() & 1), set_tribe(param, next() & 1), set_resist(param, next() % 4 > 0);
        String s[11];
        for (String& x : s) {  // eight values each: elements, tribes, percents
            char* to = x.data;
            for (int k = 0; k < 8; k++) to += snprintf(to, 20, "%s%d", k ? "," : "", (int)(next() % 3 ? next() % 250 : 0) - (next() % 4 ? 0 : 100));
            x.size = (u64)(to - x.data);
        }
        Map empty;
        resist(param, s[0], s[1], s[2], s[3], s[4], s[5], s[6], s[7], s[8], s[9], empty, (int)(next() % 200), empty, empty, s[10], i & 1);
        add(damage(param));
    }
    line("resistance to damage");

    u8 bytes[1000];
    for (int n = 1; n < 1000; n += 111) {
        for (u8& b : bytes) b = (u8)next();
        file_decode(bytes, n);
        add(bytes, sizeof bytes);
    }
    line("file decoding");
    static const char* const numbers[] = {"0", "-1.5", "3.14159265358979", "1e10", "1.17549435e-38", "0.1", "123456789", "abc", " 7", "-0", "99999999999", "2.5e-3x"};
    for (const char* s : numbers) add(to_float(s)), add(to_double(s)), add(to_int(s));
    line("text to numbers");

    for (int i = 0; i < 2000; i++) {
        alignas(16) float a[16], b[16], c[16] = {}, q[4], p[4], r[4] = {};
        for (float& x : a) x = real(10);
        for (float& x : b) x = real(3);
        for (float& x : q) x = real(1);
        for (float& x : p) x = real(1);
        multiply(a, b, c), add(c, sizeof c);
        rotation(q, c), add(c, sizeof c);
        perspective(30 + real(20), 1 + real(0.5f), 0.1f, 1000 + real(500), c), add(c, sizeof c);
        slerp(q, p, (real(1) + 1) / 2, r), add(r, sizeof r);
        add(invert(a)), add(a, sizeof a);
    }
    line("matrices");
    for (int type = -1; type < 31; type++)
        for (int i = 0; i <= 50; i++) {
            float easing[8] = {0.1f, 0.7f, 0.2f, 1, 0.3f, 0.4f, 0.5f, 0.6f};
            add(tween((float)i / 50, type, easing));
        }
    line("movement curves");
    for (int i = 0; i < 5000; i++) {
        float parent[9], angles[3];
        for (float& x : parent) x = real(2);
        for (float& x : angles) x = real(12);
        alignas(16) u8 context[0x100];
        memset(context, 0, sizeof context);
        *(float**)(context + 0x88) = parent;
        *(float**)(context + 0xd8) = angles;
        for (int o = 0xf0; o < 0xfc; o += 4) *(float*)(context + o) = real(3);
        locator(context);
        add(context + 0x90, 36), add(context + 0xe0, 28);
    }
    line("particles");
    for (u32 i = 0; i < 1 << 18; i += 4) {  // every exponent, sign, and upper nine bits of the mantissa
        alignas(16) u32 x[4], full[4], half[4];
        for (u32 k = 0; k < 4; k++) x[k] = (i + k) << 14 | (next() & 0x3fff);
        if (i % 512 == 0) x[0] &= 0xff800000;  // zeros and infinities
        asm("ldr q0, %2\nfrecpe v1.4s, v0.4s\nstr q1, %0\nfrecpe v1.2s, v0.2s\nstr q1, %1" : "=m"(full), "=m"(half) : "m"(x) : "v0", "v1");
        add(full, sizeof full), add(half, sizeof half);
    }
    line("reciprocal estimates");
    static const u32 special[] = {0, 0x80000000, 0x7f800000, 0xff800000, 0x7fc00001, 0x7f800001, 0xffc12345, 1, 0x3f800000, 0x41efffff};
    for (int i = 0; i < 20000; i++) {  // single numbers in registers that had more in them, and the way through memory and back
        alignas(16) u32 in[12], out[80];
        for (u32& x : in) x = next() % 4 ? (next() & 0x80ffffff) | (120 + next() % 16) << 23 : special[next() % 10];
        asm("ldp q0, q1, [%0]\nldr q2, [%0, 32]\n"
            "fadd s3, s0, s1\nfmul s4, s3, s2\nfmadd s5, s4, s0, s1\nfsub s6, s5, s2\n"
            "stp q3, q4, [%1]\nstp q5, q6, [%1, 32]\n"
            "ldr s3, [%0, 4]\nldr s4, [%0, 12]\nfadd s5, s3, s4\nfnmsub s6, s5, s3, s4\nfabs s7, s6\nfneg s7, s7\n"
            "stp q5, q6, [%1, 64]\nstr q7, [%1, 96]\nstr s5, [%1, 112]\nstp s6, s7, [%1, 116]\nstr s3, [%1, 124]\n"
            "ldp d3, d4, [%0, 8]\nfadd d5, d3, d4\nfcvt d6, s0\nfcvt s7, d6\nfsqrt s16, s7\nfmul d17, d6, d3\n"
            "stp q5, q6, [%1, 128]\nstp q7, q16, [%1, 160]\nstr q17, [%1, 192]\nstp d3, d17, [%1, 208]\n"
            "ldr w9, [%0, 16]\nscvtf s3, w9\nucvtf s4, w9\nscvtf d5, w9\nfadd s6, s3, s0\nfmov w10, s6\nadd w10, w10, w9\nfmov s7, w10\n"
            "stp q3, q4, [%1, 224]\nstp q5, q6, [%1, 256]\nstr q7, [%1, 288]\n"
            "fmov s3, s0\nmov v4.s[0], v1.s[0]\nmov v4.s[1], v3.s[0]\nfcmp s0, s1\nfcsel s5, s0, s2, gt\nstr s5, [%1, 304]\nstr d4, [%1, 312]\nstr s3, [%1, 308]\n"
            : : "r"(in), "r"(out) : "x9", "x10", "v0", "v1", "v2", "v3", "v4", "v5", "v6", "v7", "v16", "v17", "cc", "memory");
        add(out, sizeof out);
    }
    line("single numbers");

    static u8 text[60000], packed[70000], again[60000];
    for (u64 i = 0; i < sizeof text; i++) text[i] = (u8)(i % 1000 < 700 ? "The quick brown fox "[i % 20] : next());
    u64 n = sizeof packed, m = sizeof again;
    add(compress(packed, &n, text, sizeof text)), add(packed, n);
    add(uncompress(again, &m, packed, n)), add(again, m);
    line("zlib");
    u8 digest[64], key[32], start[16] = {}, wide[256];
    for (int i = 0; i < 40; i++) {
        add(SHA1(text, i * 77, digest), 20);
        add(SHA256(text, i * 77, digest), 32);
        add(SHA512(text, i * 77, digest), 64);
    }
    for (u8& x : key) x = (u8)next();
    AES_set_encrypt_key(key, 256, wide);
    AES_cbc_encrypt(text, again, 4096, wide, start, 1);
    add(again, 4096);
    line("hashes and AES");

    for (int kind = 0; kind < 2; kind++) {
        alignas(16) u8 picture[0x200];
        memset(picture, 0, sizeof picture);
        image(picture);
        add(kind ? jpg(picture, jpg_file, jpg_end - jpg_file) : png(picture, png_file, png_end - png_file));
        add(picture + 0x30, 0x10);  // size of the data, width, height
        add(*(u8**)(picture + 0x28), *(long*)(picture + 0x30));
        line(kind ? "JPEG" : "PNG");
    }
    return report;
}
