// Memory, strings, characters, numbers, time and system calls of the phone's C library.
#include "guest.h"

#include <windows.h>
#include <bcrypt.h>
#include <mimalloc.h>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <map>
#include <mutex>

#include "host.h"
#include "lazy.h"
#include "libc.h"

int fail(int error) {
    cpu().error = error;
    return -1;
}

// ---- memory

static std::mutex map_lock;
static std::map<u64, u64> maps;  // base, size of mmap areas

static u64 guest_mmap(u64 at, u64 size, int prot, int flags, int fd, i64 offset) {
    if (flags & 0x10) {  // MAP_FIXED: inside an area of ours
        VirtualAlloc((void*)at, size, MEM_COMMIT, PAGE_READWRITE);
        if (flags & 0x20) memset((void*)at, 0, size);
        return at;
    }
    size = (size + 4095) & ~4095ull;
    void* p = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!p) return fail(kENOMEM), ~0ull;
    if (!(flags & 0x20) && !fd_read_at(fd, p, size, offset)) {
        VirtualFree(p, 0, MEM_RELEASE);
        return fail(kEBADF), ~0ull;
    }
    if (prot & 4) logf("mmap asks for executable memory");
    std::lock_guard l(map_lock);
    maps[(u64)p] = size;
    return (u64)p;
}

static int guest_munmap(u64 at, u64 size) {
    size = (size + 4095) & ~4095ull;
    std::lock_guard l(map_lock);
    auto i = maps.upper_bound(at);
    if (i == maps.begin()) return 0;
    --i;
    if (i->first == at && size >= i->second) {
        VirtualFree((void*)at, 0, MEM_RELEASE);
        maps.erase(i);
    } else if (at + size <= i->first + i->second) {
        VirtualFree((void*)at, size, MEM_DECOMMIT);
    }
    return 0;
}

static void init_memory() {
    bind("malloc", +[](u64 n) { return mi_malloc(n); });
    bind("calloc", +[](u64 n, u64 size) { return mi_calloc(n, size); });
    bind("realloc", +[](void* p, u64 n) { return is_lazy(p) ? lazy_realloc(p, n) : mi_realloc(p, n); });
    bind("free", +[](void* p) { is_lazy(p) ? lazy_free(p) : mi_free(p); });
    bind("memalign", +[](u64 align, u64 n) { return mi_malloc_aligned(n, align); });
    bind("posix_memalign", +[](void** out, u64 align, u64 n) { return (*out = mi_malloc_aligned(n, align)) ? 0 : kENOMEM; });
    bind("mmap", guest_mmap);
    bind("munmap", guest_munmap);
    bind("mprotect", +[](u64 at, u64 n, int prot) {
        if (prot & 4) logf("mprotect makes %llx + %llx executable", (unsigned long long)at, (unsigned long long)n);
        return 0;
    });
    bind("madvise", +[](u64, u64, int) { return 0; });
    bind("mlock", +[](u64, u64) { return 0; });

    bind("memcpy", +[](void* d, const void* s, u64 n) { return memcpy(d, s, n); });
    bind("memmove", +[](void* d, const void* s, u64 n) { return memmove(d, s, n); });
    bind("memset", +[](void* d, int c, u64 n) { return memset(d, c, n); });
    bind("memcmp", +[](const void* a, const void* b, u64 n) { return memcmp(a, b, n); });
    bind("memchr", +[](const void* a, int c, u64 n) { return (void*)memchr(a, c, n); });
    bind("memrchr", +[](const u8* a, int c, u64 n) -> const u8* {
        while (n--)
            if (a[n] == (u8)c) return a + n;
        return nullptr;
    });
    bind("__memcpy_chk", +[](void* d, const void* s, u64 n, u64) { return memcpy(d, s, n); });
    bind("__memmove_chk", +[](void* d, const void* s, u64 n, u64) { return memmove(d, s, n); });
    bind("__memset_chk", +[](void* d, int c, u64 n, u64) { return memset(d, c, n); });
}

// ---- strings

static u64 length(const char* s) { return strlen(s); }
static char* copy_n(char* d, const char* s, u64 n) { return strncpy(d, s, n); }
static const char* rchr(const char* s, int c) { return strrchr(s, c); }
static const char* chr(const char* s, int c) { return strchr(s, c); }

static char* token(char* s, const char* separators, char** state) {
    if (!s) s = *state;
    if (!s) return nullptr;
    s += strspn(s, separators);
    if (!*s) return *state = nullptr;
    char* end = s + strcspn(s, separators);
    *state = *end ? end + 1 : nullptr;
    *end = 0;
    return s;
}

static const char* error_text(int e) {
    switch (e) {
    case 0: return "Success";
    case kENOENT: return "No such file or directory";
    case kEBADF: return "Bad file descriptor";
    case kEAGAIN: return "Try again";
    case kENOMEM: return "Out of memory";
    case kEACCES: return "Permission denied";
    case kEEXIST: return "File exists";
    case kENOTDIR: return "Not a directory";
    case kEISDIR: return "Is a directory";
    case kEINVAL: return "Invalid argument";
    case kENOSPC: return "No space left on device";
    case kERANGE: return "Math result not representable";
    case kENOSYS: return "Function not implemented";
    case kETIMEDOUT: return "Connection timed out";
    }
    return "Unknown error";
}

static int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }
static int upper(int c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }
static int compare_nocase(const char* a, const char* b, u64 n) {
    for (; n--; a++, b++) {
        int d = lower((u8)*a) - lower((u8)*b);
        if (d || !*a) return d;
    }
    return 0;
}

static void init_strings() {
    bind("strlen", length);
    bind("__strlen_chk", +[](const char* s, u64) { return length(s); });
    bind("strcpy", +[](char* d, const char* s) { return strcpy(d, s); });
    bind("__strcpy_chk", +[](char* d, const char* s, u64) { return strcpy(d, s); });
    bind("strncpy", copy_n);
    bind("__strncpy_chk", +[](char* d, const char* s, u64 n, u64) { return copy_n(d, s, n); });
    bind("__strncpy_chk2", +[](char* d, const char* s, u64 n, u64, u64) { return copy_n(d, s, n); });
    bind("strcat", +[](char* d, const char* s) { return strcat(d, s); });
    bind("__strcat_chk", +[](char* d, const char* s, u64) { return strcat(d, s); });
    bind("strncat", +[](char* d, const char* s, u64 n) { return strncat(d, s, n); });
    bind("__strncat_chk", +[](char* d, const char* s, u64 n, u64) { return strncat(d, s, n); });
    bind("strcmp", +[](const char* a, const char* b) { return strcmp(a, b); });
    bind("strcoll", +[](const char* a, const char* b) { return strcmp(a, b); });
    bind("strncmp", +[](const char* a, const char* b, u64 n) { return strncmp(a, b, n); });
    bind("strcasecmp", +[](const char* a, const char* b) { return compare_nocase(a, b, ~0ull); });
    bind("strncasecmp", compare_nocase);
    bind("strchr", chr);
    bind("__strchr_chk", +[](const char* s, int c, u64) { return chr(s, c); });
    bind("strrchr", rchr);
    bind("__strrchr_chk", +[](const char* s, int c, u64) { return rchr(s, c); });
    bind("strstr", +[](const char* a, const char* b) { return (const char*)strstr(a, b); });
    bind("strpbrk", +[](const char* a, const char* b) { return (const char*)strpbrk(a, b); });
    bind("strspn", +[](const char* a, const char* b) -> u64 { return strspn(a, b); });
    bind("strcspn", +[](const char* a, const char* b) -> u64 { return strcspn(a, b); });
    bind("strxfrm", +[](char* d, const char* s, u64 n) -> u64 {
        u64 l = strlen(s);
        if (n) { u64 k = std::min(l, n - 1); memcpy(d, s, k); d[k] = 0; }
        return l;
    });
    bind("strdup", +[](const char* s) { u64 n = strlen(s) + 1; return (char*)memcpy(mi_malloc(n), s, n); });
    bind("strtok_r", token);
    bind("strtok", +[](char* s, const char* d) { return token(s, d, &cpu().token); });
    bind("strerror", error_text);
    bind("strerror_r", +[](int e, char* b, u64 n) { strncpy(b, error_text(e), n); if (n) b[n - 1] = 0; return 0; });
    bind("basename", +[](const char* p) -> const char* { const char* s = p ? strrchr(p, '/') : nullptr; return s ? s + 1 : p; });

    bind("isalpha", +[](int c) -> int { return (unsigned)lower(c) - 'a' < 26; });
    bind("isalnum", +[](int c) -> int { return (unsigned)lower(c) - 'a' < 26 || (unsigned)c - '0' < 10; });
    bind("isxdigit", +[](int c) -> int { return (unsigned)lower(c) - 'a' < 6 || (unsigned)c - '0' < 10; });
    bind("isspace", +[](int c) -> int { return c == ' ' || (unsigned)c - 9 < 5; });
    bind("isupper", +[](int c) -> int { return (unsigned)c - 'A' < 26; });
    bind("islower", +[](int c) -> int { return (unsigned)c - 'a' < 26; });
    bind("isprint", +[](int c) -> int { return (unsigned)c - 32 < 95; });
    bind("isgraph", +[](int c) -> int { return (unsigned)c - 33 < 94; });
    bind("tolower", lower);
    bind("toupper", upper);
}

// ---- wide characters: 32 bits on the phone, UTF-8 when narrow

static int decode(const u8* s, u64 n, u32* out) {  // bytes used, -1 invalid, -2 incomplete
    if (!n) return -2;
    u32 c = s[0];
    if (c < 0x80) { *out = c; return c ? 1 : 0; }
    int len = c >= 0xf0 && c < 0xf5 ? 4 : c >= 0xe0 && c < 0xf0 ? 3 : c >= 0xc2 && c < 0xe0 ? 2 : 0;
    if (!len) return -1;
    c &= 0x7f >> len;
    for (int i = 1; i < len; i++) {
        if ((u64)i >= n) return -2;
        if ((s[i] & 0xc0) != 0x80) return -1;
        c = c << 6 | (s[i] & 0x3f);
    }
    if (c > 0x10ffff || (len == 3 && (c < 0x800 || (c >= 0xd800 && c < 0xe000))) || (len == 4 && c < 0x10000)) return -1;
    *out = c;
    return len;
}

int encode_utf8(u32 c, char* s) {
    if (c < 0x80) { s[0] = (char)c; return 1; }
    if (c < 0x800) { s[0] = (char)(0xc0 | c >> 6); s[1] = (char)(0x80 | (c & 63)); return 2; }
    if (c < 0x10000) { s[0] = (char)(0xe0 | c >> 12); s[1] = (char)(0x80 | (c >> 6 & 63)); s[2] = (char)(0x80 | (c & 63)); return 3; }
    if (c > 0x10ffff) return -1;
    s[0] = (char)(0xf0 | c >> 18); s[1] = (char)(0x80 | (c >> 12 & 63)); s[2] = (char)(0x80 | (c >> 6 & 63)); s[3] = (char)(0x80 | (c & 63));
    return 4;
}

std::string from_wide32(const u32* s, u64 max) {
    std::string r;
    char b[4];
    for (; max-- && *s; s++) {
        int n = encode_utf8(*s, b);
        if (n > 0) r.append(b, n);
    }
    return r;
}

// The state of an unfinished character: up to 3 bytes, the count in the fourth.
static i64 mb_to_wide(u32* out, const char* s, u64 n, u8* state) {
    static thread_local u8 own[4];
    if (!state) state = own;
    if (!s) { memset(state, 0, 4); return 0; }
    u8 b[8];
    u64 have = state[3], take = std::min<u64>(n, 4);
    memcpy(b, state, have);
    memcpy(b + have, s, std::min<u64>(take, 8 - have));
    u32 c = 0;
    int used = decode(b, have + take, &c);
    if (used == -1) { cpu().error = kEILSEQ; return -1; }
    if (used == -2) {
        if (have + n < 4) { memcpy(state, b, have + n); state[3] = (u8)(have + n); }
        return -2;
    }
    memset(state, 0, 4);
    if (out) *out = c;
    return used - (i64)have > 0 ? used - (i64)have : 0;
}

static i64 mbs_to_wide(u32* d, const char** src, u64 bytes, u64 n, u8* state) {
    const char* s = *src;
    u64 count = 0;
    while (!d || count < n) {
        if (!bytes) break;
        u32 c;
        i64 used = mb_to_wide(&c, s, std::min<u64>(bytes, 4), state);
        if (used == -1) { *src = s; return -1; }
        if (used == -2) { s += bytes; break; }
        if (d) d[count] = c;
        if (!c) { if (d) *src = nullptr; return (i64)count; }
        s += used;
        bytes -= used;
        count++;
    }
    if (d) *src = s;
    return (i64)count;
}

static i64 wides_to_mb(char* d, const u32** src, u64 n, u64 bytes) {
    const u32* s = *src;
    u64 count = 0;
    for (; n--; s++) {
        char b[4];
        int k = encode_utf8(*s, b);
        if (k < 0) { cpu().error = kEILSEQ; return -1; }
        if (d && count + k > bytes) break;
        if (d) memcpy(d + count, b, k);
        if (!*s) { if (d) *src = nullptr; return (i64)count; }
        count += k;
    }
    if (d) *src = s;
    return (i64)count;
}

template <int (*F)(wint_t)> static int wide_class(u32 c) { return c < 0x10000 ? F((wint_t)c) != 0 : 0; }

static std::string ascii(const u32* s) {
    std::string r;
    for (; *s && *s < 128; s++) r += (char)*s;
    return r;
}
template <class R, R (*F)(const char*, char**, int)> static R wide_number(const u32* s, u32** end, int base) {
    std::string a = ascii(s);
    char* e;
    R r = F(a.c_str(), &e, base);
    if (end) *end = (u32*)s + (e - a.c_str());
    return r;
}

static void init_wide() {
    bind("btowc", +[](int c) -> int { return c >= 0 && c < 128 ? c : -1; });
    bind("wctob", +[](u32 c) -> int { return c < 128 ? (int)c : -1; });
    bind("mbtowc", +[](u32* out, const char* s, u64 n) -> int {
        if (!s) return 0;
        u32 c = 0;
        int used = decode((const u8*)s, n, &c);
        if (used < 0) return -1;
        if (out) *out = c;
        return used;
    });
    bind("mbrtowc", mb_to_wide);
    bind("mbrlen", +[](const char* s, u64 n, u8* state) { return mb_to_wide(nullptr, s, n, state); });
    bind("mbsrtowcs", +[](u32* d, const char** s, u64 n, u8* state) { return mbs_to_wide(d, s, ~0ull, n, state); });
    bind("mbsnrtowcs", +[](u32* d, const char** s, u64 bytes, u64 n, u8* state) { return mbs_to_wide(d, s, bytes, n, state); });
    bind("wcrtomb", +[](char* d, u32 c, void*) -> i64 {
        if (!d) return 1;
        int n = encode_utf8(c, d);
        return n < 0 ? fail(kEILSEQ) : n;
    });
    bind("wcsnrtombs", +[](char* d, const u32** s, u64 n, u64 bytes, void*) { return wides_to_mb(d, s, n, bytes); });
    bind("wcslen", +[](const u32* s) -> u64 { u64 n = 0; while (s[n]) n++; return n; });
    bind("wmemchr", +[](const u32* s, u32 c, u64 n) -> const u32* { for (; n--; s++) if (*s == c) return s; return nullptr; });
    bind("wmemcmp", +[](const i32* a, const i32* b, u64 n) -> int { for (; n--; a++, b++) if (*a != *b) return *a < *b ? -1 : 1; return 0; });
    bind("wmemcpy", +[](u32* d, const u32* s, u64 n) { return memcpy(d, s, n * 4); });
    bind("wmemmove", +[](u32* d, const u32* s, u64 n) { return memmove(d, s, n * 4); });
    bind("wmemset", +[](u32* d, u32 c, u64 n) { std::fill_n(d, n, c); return d; });
    bind("wcscoll", +[](const i32* a, const i32* b) -> int { while (*a && *a == *b) a++, b++; return *a < *b ? -1 : *a > *b; });
    bind("wcsxfrm", +[](u32* d, const u32* s, u64 n) -> u64 {
        u64 l = 0;
        while (s[l]) l++;
        if (n) { u64 k = std::min(l, n - 1); memcpy(d, s, k * 4); d[k] = 0; }
        return l;
    });
    bind("iswalpha", wide_class<iswalpha>);
    bind("iswblank", +[](u32 c) -> int { return c == ' ' || c == '\t' || c == 0x3000; });
    bind("iswcntrl", wide_class<iswcntrl>);
    bind("iswdigit", +[](u32 c) -> int { return c - '0' < 10; });
    bind("iswlower", wide_class<iswlower>);
    bind("iswprint", wide_class<iswprint>);
    bind("iswpunct", wide_class<iswpunct>);
    bind("iswspace", wide_class<iswspace>);
    bind("iswupper", wide_class<iswupper>);
    bind("iswxdigit", +[](u32 c) -> int { return c - '0' < 10 || (c | 32) - 'a' < 6; });
    bind("towlower", +[](u32 c) -> u32 { return c < 0x10000 ? towlower((wint_t)c) : c; });
    bind("towupper", +[](u32 c) -> u32 { return c < 0x10000 ? towupper((wint_t)c) : c; });
    bind("wcstol", wide_number<long long, strtoll>);
    bind("wcstoll", wide_number<long long, strtoll>);
    bind("wcstoul", wide_number<unsigned long long, strtoull>);
    bind("wcstoull", wide_number<unsigned long long, strtoull>);
    bind("wcstod", +[](const u32* s, u32** end) -> double {
        std::string a = ascii(s); char* e; double r = strtod(a.c_str(), &e);
        if (end) *end = (u32*)s + (e - a.c_str());
        return r;
    });
    bind("wcstof", +[](const u32* s, u32** end) -> float {
        std::string a = ascii(s); char* e; float r = strtof(a.c_str(), &e);
        if (end) *end = (u32*)s + (e - a.c_str());
        return r;
    });
    bind("wcstold", +[](const u32* s, u32** end) -> __float128 {
        std::string a = ascii(s); char* e; long double r = strtold(a.c_str(), &e);
        if (end) *end = (u32*)s + (e - a.c_str());
        return r;
    });
}

// ---- numbers

template <class R, class F> static R number(F f, const char* s, char** end) {
    int before = errno;
    errno = 0;
    R r = f(s, end);
    if (errno == ERANGE) cpu().error = kERANGE;
    errno = before;
    return r;
}

double text_to_double(const char* s, char** end) { return number<double>([](auto a, auto b) { return strtod(a, b); }, s, end); }

// random() of BSD with the default 31-word state. rand() is the same generator on the phone.
struct Random {
    std::mutex lock;
    u32 state[31];
    int f = 3, r = 0;
    Random() { seed(1); }
    void seed(u32 s) {
        i32 x = s ? (i32)s : 1;
        for (int i = 0; i < 31; i++) {
            state[i] = (u32)x;
            i32 hi = x / 127773, lo = x % 127773;
            x = 16807 * lo - 2836 * hi;
            if (x < 0) x += 0x7fffffff;
        }
        f = 3, r = 0;
        for (int i = 0; i < 310; i++) step();
    }
    int step() {
        u32 v = state[f] += state[r];
        if (++f == 31) f = 0;
        if (++r == 31) r = 0;
        return (int)(v >> 1);
    }
};
static Random generator;

void random_bytes(void* p, size_t n) { BCryptGenRandom(nullptr, (u8*)p, (ULONG)n, BCRYPT_USE_SYSTEM_PREFERRED_RNG); }

extern "C" {
double g_acos(double), g_asin(double), g_atan(double), g_atan2(double, double), g_cos(double), g_sin(double), g_tan(double);
double g_exp(double), g_log(double), g_log10(double), g_pow(double, double);
float g_acosf(float), g_asinf(float), g_atanf(float), g_atan2f(float, float), g_cosf(float), g_sinf(float), g_tanf(float);
float g_expf(float), g_exp2f(float), g_logf(float), g_log10f(float), g_powf(float, float);
void g_sincos(double, double*, double*), g_sincosf(float, float*, float*);
}

static void init_numbers() {
    bind("atoi", +[](const char* s) { return (int)strtoll(s, nullptr, 10); });
    bind("atol", +[](const char* s) -> i64 { return strtoll(s, nullptr, 10); });
    bind("atoll", +[](const char* s) -> i64 { return strtoll(s, nullptr, 10); });
    bind("atof", +[](const char* s) { return strtod(s, nullptr); });
    auto signed_number = +[](const char* s, char** end, int base) -> i64 { return number<i64>([base](auto a, auto b) { return strtoll(a, b, base); }, s, end); };
    auto unsigned_number = +[](const char* s, char** end, int base) -> u64 { return number<u64>([base](auto a, auto b) { return strtoull(a, b, base); }, s, end); };
    for (const char* n : {"strtol", "strtoll", "strtoll_l"}) bind(n, signed_number);
    for (const char* n : {"strtoul", "strtoull", "strtoull_l"}) bind(n, unsigned_number);
    bind("strtod", text_to_double);
    bind("strtof", +[](const char* s, char** end) { return number<float>([](auto a, auto b) { return strtof(a, b); }, s, end); });
    for (const char* n : {"strtold", "strtold_l"})
        bind(n, +[](const char* s, char** end) -> __float128 { return number<long double>([](auto a, auto b) { return strtold(a, b); }, s, end); });
    bind("div", +[](int a, int b) -> u64 { return (u32)(a / b) | (u64)(u32)(a % b) << 32; });
    bind("rand", +[] { std::lock_guard l(generator.lock); return generator.step(); });
    bind("srand", +[](u32 s) { std::lock_guard l(generator.lock); generator.seed(s); });
    bind("arc4random", +[] { u32 r; random_bytes(&r, 4); return r; });

    bind("acos", g_acos); bind("acosf", g_acosf); bind("asin", g_asin); bind("asinf", g_asinf);
    bind("atan", g_atan); bind("atan2", g_atan2); bind("atan2f", g_atan2f);
    bind("cos", g_cos); bind("cosf", g_cosf); bind("sin", g_sin); bind("sinf", g_sinf); bind("tan", g_tan); bind("tanf", g_tanf);
    bind("sincos", g_sincos); bind("sincosf", g_sincosf);
    bind("exp", g_exp); bind("expf", g_expf); bind("exp2f", g_exp2f);
    bind("log", g_log); bind("logf", g_logf); bind("log10", g_log10); bind("log10f", g_log10f);
    bind("pow", g_pow); bind("powf", g_powf);
    // Exact by definition, so the host's versions are the same.
    bind("sqrt", +[](double x) { return __builtin_sqrt(x); });
    bind("sqrtf", +[](float x) { return __builtin_sqrtf(x); });
    bind("fmodf", +[](float a, float b) { return (float)fmod(a, b); });
    bind("ldexp", +[](double x, int e) { return ldexp(x, e); });
    bind("ldexpf", +[](float x, int e) { return (float)ldexp(x, e); });
    bind("frexp", +[](double x, int* e) { return frexp(x, e); });
    bind("frexpf", +[](float x, int* e) { return (float)frexp((double)x, e); });
    bind("modf", +[](double x, double* i) { return modf(x, i); });
}

// ---- time

struct Timespec { i64 sec, nsec; };
struct Timeval { i64 sec, usec; };
struct Tm { int sec, min, hour, mday, mon, year, wday, yday, isdst, pad; i64 gmtoff; const char* zone; };

static i64 days_from_civil(i64 y, int m, int d) {
    y -= m <= 2;
    i64 era = (y >= 0 ? y : y - 399) / 400;
    int yoe = (int)(y - era * 400), doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1, doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + doe - 719468;
}

static i64 to_seconds(const Tm* t) {
    i64 mon = t->mon, year = t->year + 1900LL + (mon >= 0 ? mon / 12 : -((11 - mon) / 12));
    mon = ((mon % 12) + 12) % 12;
    return (days_from_civil(year, (int)mon + 1, 1) + t->mday - 1) * 86400 + t->hour * 3600LL + t->min * 60LL + t->sec;
}

static Tm* to_civil(i64 t, i64 offset, Tm* r) {
    static const int before[] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    i64 x = t + offset, days = x >= 0 ? x / 86400 : -((86399 - x) / 86400), rest = x - days * 86400;
    i64 z = days + 719468, era = (z >= 0 ? z : z - 146096) / 146097;
    int doe = (int)(z - era * 146097), yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    int mp = (5 * doy + 2) / 153, m = mp < 10 ? mp + 3 : mp - 9;
    i64 y = yoe + era * 400 + (m <= 2);
    bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    *r = {(int)(rest % 60), (int)(rest / 60 % 60), (int)(rest / 3600), doy - (153 * mp + 2) / 5 + 1, m - 1, (int)(y - 1900), (int)((days % 7 + 11) % 7),
          before[m - 1] + (leap && m > 2), 0, 0, offset, "GMT"};
    r->yday += r->mday - 1;
    return r;
}

i64 local_offset(i64 t) {
    __time64_t x = t;
    tm l;
    if (_localtime64_s(&l, &x)) return 0;
    Tm g{l.tm_sec, l.tm_min, l.tm_hour, l.tm_mday, l.tm_mon, l.tm_year, 0, 0, 0, 0, 0, nullptr};
    return to_seconds(&g) - t;
}

static Tm* local(const i64* t, Tm* r) {
    i64 offset = local_offset(*t);
    to_civil(*t, offset, r);
    r->zone = "LOC";
    return r;
}

static const char* const kDays[] = {"Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday"};
static const char* const kMonths[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};

static std::string time_text(const char* f, const Tm* t) {
    std::string r;
    auto put = [&](const char* format, auto... a) { char b[64]; __mingw_snprintf(b, sizeof b, format, a...); r += b; };
    for (; *f; f++) {
        if (*f != '%' || !f[1]) { r += *f; continue; }
        if (*++f == 'E' || *f == 'O' || *f == '-' || *f == '_') f++;
        int h12 = t->hour % 12 ? t->hour % 12 : 12;
        switch (*f) {
        case 'a': r.append(kDays[t->wday % 7], 3); break;
        case 'A': r += kDays[t->wday % 7]; break;
        case 'b': case 'h': r.append(kMonths[t->mon % 12], 3); break;
        case 'B': r += kMonths[t->mon % 12]; break;
        case 'c': r += time_text("%a %b %e %H:%M:%S %Y", t); break;
        case 'C': put("%02d", (t->year + 1900) / 100); break;
        case 'd': put("%02d", t->mday); break;
        case 'D': case 'x': r += time_text("%m/%d/%y", t); break;
        case 'e': put("%2d", t->mday); break;
        case 'F': r += time_text("%Y-%m-%d", t); break;
        case 'H': put("%02d", t->hour); break;
        case 'I': put("%02d", h12); break;
        case 'j': put("%03d", t->yday + 1); break;
        case 'k': put("%2d", t->hour); break;
        case 'l': put("%2d", h12); break;
        case 'm': put("%02d", t->mon + 1); break;
        case 'M': put("%02d", t->min); break;
        case 'n': r += '\n'; break;
        case 'p': r += t->hour < 12 ? "AM" : "PM"; break;
        case 'r': r += time_text("%I:%M:%S %p", t); break;
        case 'R': r += time_text("%H:%M", t); break;
        case 's': put("%lld", (long long)(to_seconds(t) - t->gmtoff)); break;
        case 'S': put("%02d", t->sec); break;
        case 't': r += '\t'; break;
        case 'T': case 'X': r += time_text("%H:%M:%S", t); break;
        case 'u': put("%d", t->wday ? t->wday : 7); break;
        case 'w': put("%d", t->wday); break;
        case 'y': put("%02d", t->year % 100); break;
        case 'Y': put("%d", t->year + 1900); break;
        case 'z': { int o = (int)(t->gmtoff / 60); put("%c%02d%02d", o < 0 ? '-' : '+', abs(o) / 60, abs(o) % 60); break; }
        case 'Z': r += t->zone ? t->zone : ""; break;
        case '%': r += '%'; break;
        default: logf("strftime %%%c is not supported", *f);
        }
    }
    return r;
}

static const char* parse_time(const char* s, const char* f, Tm* t) {
    auto digits = [&](int max, int& out) {
        while (*s == ' ') s++;
        if (*s < '0' || *s > '9') return false;
        out = 0;
        while (max-- && *s >= '0' && *s <= '9') out = out * 10 + *s++ - '0';
        return true;
    };
    auto name = [&](const char* const* names, int n, int& out) {
        for (int i = 0; i < n; i++)
            for (u64 l : {strlen(names[i]), (size_t)3})
                if (!compare_nocase(s, names[i], l)) { s += l; out = i; return true; }
        return false;
    };
    int v;
    for (; *f; f++) {
        if (*f == ' ') { while (*s == ' ' || *s == '\t' || *s == '\n') s++; continue; }
        if (*f != '%') { if (*s++ != *f) return nullptr; continue; }
        if (*++f == 'E' || *f == 'O') f++;
        switch (*f) {
        case 'Y': if (!digits(4, v)) return nullptr; t->year = v - 1900; break;
        case 'y': if (!digits(2, v)) return nullptr; t->year = v < 69 ? v + 100 : v; break;
        case 'm': if (!digits(2, v)) return nullptr; t->mon = v - 1; break;
        case 'd': case 'e': if (!digits(2, v)) return nullptr; t->mday = v; break;
        case 'H': case 'k': if (!digits(2, v)) return nullptr; t->hour = v; break;
        case 'I': case 'l': if (!digits(2, v)) return nullptr; t->hour = v % 12; break;
        case 'M': if (!digits(2, v)) return nullptr; t->min = v; break;
        case 'S': if (!digits(2, v)) return nullptr; t->sec = v; break;
        case 'j': if (!digits(3, v)) return nullptr; t->yday = v - 1; break;
        case 'p': if (!compare_nocase(s, "PM", 2)) t->hour += 12; else if (compare_nocase(s, "AM", 2)) return nullptr; s += 2; break;
        case 'a': case 'A': if (!name(kDays, 7, t->wday)) return nullptr; break;
        case 'b': case 'B': case 'h': if (!name(kMonths, 12, t->mon)) return nullptr; break;
        case 'T': s = parse_time(s, "%H:%M:%S", t); if (!s) return nullptr; break;
        case 'R': s = parse_time(s, "%H:%M", t); if (!s) return nullptr; break;
        case 'F': s = parse_time(s, "%Y-%m-%d", t); if (!s) return nullptr; break;
        case 'D': s = parse_time(s, "%m/%d/%y", t); if (!s) return nullptr; break;
        case 'Z': while (upper(*s) >= 'A' && upper(*s) <= 'Z') s++; break;
        case 'z': {
            if (*s == 'Z') { s++; t->gmtoff = 0; break; }
            int sign = *s == '-' ? -1 : 1;
            if (*s != '-' && *s != '+') return nullptr;
            s++;
            if (!digits(4, v)) return nullptr;
            t->gmtoff = sign * (v / 100 * 3600 + v % 100 * 60);
            break;
        }
        case 'n': case 't': while (*s == ' ' || *s == '\t' || *s == '\n') s++; break;
        case '%': if (*s++ != '%') return nullptr; break;
        default: logf("strptime %%%c is not supported", *f); return nullptr;
        }
    }
    return s;
}

void sleep_ns(i64 ns) {
    if (ns <= 0) { SwitchToThread(); return; }
    static thread_local HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, 2 /* CREATE_WAITABLE_TIMER_HIGH_RESOLUTION */, TIMER_ALL_ACCESS);
    if (!timer) { Sleep((DWORD)((ns + 999999) / 1000000)); return; }
    LARGE_INTEGER due;
    due.QuadPart = -std::max<i64>(1, ns / 100);
    SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
    WaitForSingleObject(timer, INFINITE);
}

static int clock_get(int id, Timespec* t) {
    u64 ns;
    if (id == 0 || id == 5) ns = unix_nanoseconds();
    else if (id == 2 || id == 3) {
        FILETIME a, b, k, u;
        id == 2 ? GetProcessTimes(GetCurrentProcess(), &a, &b, &k, &u) : GetThreadTimes(GetCurrentThread(), &a, &b, &k, &u);
        ns = (((u64)k.dwHighDateTime << 32 | k.dwLowDateTime) + ((u64)u.dwHighDateTime << 32 | u.dwLowDateTime)) * 100;
    } else ns = nanoseconds();
    *t = {(i64)(ns / 1000000000), (i64)(ns % 1000000000)};
    return 0;
}

static void init_time() {
    bind("time", +[](i64* t) { i64 s = (i64)(unix_nanoseconds() / 1000000000); if (t) *t = s; return s; });
    bind("clock", +[]() -> i64 { Timespec t; clock_get(2, &t); return t.sec * 1000000 + t.nsec / 1000; });
    bind("clock_gettime", clock_get);
    bind("gettimeofday", +[](Timeval* t, void*) { u64 ns = unix_nanoseconds(); if (t) *t = {(i64)(ns / 1000000000), (i64)(ns % 1000000000 / 1000)}; return 0; });
    bind("nanosleep", +[](const Timespec* t, void*) { sleep_ns(t->sec * 1000000000 + t->nsec); return 0; });
    bind("usleep", +[](u32 us) { sleep_ns(us * 1000LL); return 0; });
    bind("clock_nanosleep", +[](int id, int flags, const Timespec* t, void*) {
        i64 ns = t->sec * 1000000000 + t->nsec;
        if (flags & 1) { Timespec now; clock_get(id, &now); ns -= now.sec * 1000000000 + now.nsec; }
        if (ns > 0) sleep_ns(ns);
        return 0;
    });
    bind("difftime", +[](i64 a, i64 b) { return (double)(a - b); });
    bind("gmtime_r", +[](const i64* t, Tm* r) { return to_civil(*t, 0, r); });
    bind("gmtime", +[](const i64* t) { static thread_local Tm r; return to_civil(*t, 0, &r); });
    bind("localtime", +[](const i64* t) { static thread_local Tm r; return local(t, &r); });
    bind("timegm", +[](Tm* t) { i64 s = to_seconds(t); to_civil(s, 0, t); return s; });
    bind("mktime", +[](Tm* t) { i64 s = to_seconds(t); s -= local_offset(s - local_offset(s)); local(&s, t); return s; });
    bind("strftime", +[](char* b, u64 n, const char* f, const Tm* t) -> u64 {
        std::string s = time_text(f, t);
        if (s.size() >= n) return 0;
        memcpy(b, s.c_str(), s.size() + 1);
        return s.size();
    });
    bind("strptime", parse_time);
}

// ---- the system

static i64 guest_sysconf(int name) {
    SYSTEM_INFO s;
    GetSystemInfo(&s);
    MEMORYSTATUSEX m{};
    m.dwLength = sizeof m;
    switch (name) {
    case 6: return 100;
    case 39: case 40: return 4096;
    case 96: case 97: return s.dwNumberOfProcessors;
    case 98: GlobalMemoryStatusEx(&m); return (i64)(m.ullTotalPhys / 4096);
    case 99: GlobalMemoryStatusEx(&m); return (i64)(m.ullAvailPhys / 4096);
    }
    logf("sysconf(%d) is unknown", name);
    return -1;
}

static void init_system() {
    static u64 guard = stack_guard;
    make_data("__stack_chk_guard", &guard);
    bind("__stack_chk_fail", +[] { die("stack corruption in the game code"); });
    bind("__errno", +[] { return &cpu().error; });
    bind("__cxa_atexit", +[](u64, u64, u64) { return 0; });
    bind("__cxa_finalize", +[](u64) {});
    bind("abort", +[] { die("the game aborted"); });
    bind("android_set_abort_message", +[](const char* s) { logf("abort message: %s", s); });
    bind("exit", +[](int code) { quit_process(code); });
    bind("kill", +[](int, int sig) { logf("kill(%d)", sig); if (sig) quit_process(0); return 0; });
    bind("raise", +[](int sig) { die("raise(%d)", sig); });
    bind("alarm", +[](u32) { return 0; });
    bind("sigaction", +[](int, void*, u8* old) { if (old) memset(old, 0, 32); return 0; });
    bind("signal", +[](int, u64) { return (u64)0; });
    bind("sigprocmask", +[](int, void*, void*) { return 0; });
    bind("sigfillset", +[](u64* s) { *s = ~0ull; return 0; });
    bind("sigdelset", +[](u64* s, int n) { *s &= ~(1ull << (n - 1)); return 0; });
    bind("getpid", +[] { return (int)GetCurrentProcessId(); });
    bind("gettid", +[] { return (int)GetCurrentThreadId(); });
    for (const char* n : {"getuid", "geteuid", "getgid", "getegid"}) bind(n, +[] { return 10100; });
    bind("getpriority", +[](int, int) { return 0; });
    bind("setpriority", +[](int, int, int) { return 0; });
    bind("getpwuid_r", +[](int, void*, void*, u64, void** r) { *r = nullptr; return 0; });
    // Tells OpenSSL what the CPU can do, so that it does not try forbidden instructions.
    static char armcap[] = "0x3d";
    bind("getenv", +[](const char* n) -> char* { return strcmp(n, "OPENSSL_armcap") ? nullptr : armcap; });
    bind("getauxval", +[](u64 type) -> u64 {
        if (type == 16) return 0xff;  // FP, ASIMD, event stream, AES, PMULL, SHA1, SHA2, CRC32
        return type == 6 ? 4096 : 0;
    });
    bind("sysconf", guest_sysconf);
    for (const char* n : {"fork", "system", "execl", "waitpid"}) bind(n, +[] { return fail(kENOSYS); });
    for (const char* n : {"openlog", "closelog", "syslog"}) bind(n, +[] {});
    for (const char* n : {"tcgetattr", "tcsetattr"}) bind(n, +[] { return fail(kENOSYS); });

    static char c_name[] = "C.UTF-8", dot[] = ".", empty[] = "";
    bind("setlocale", +[](int, const char*) { return c_name; });
    bind("newlocale", +[](int, const char*, void*) { return c_name; });
    bind("uselocale", +[](void*) { return c_name; });
    bind("freelocale", +[](void*) {});
    static struct { char* s[10]; char c[16]; } lconv = {{dot, empty, empty, empty, empty, empty, empty, empty, empty, empty}, {}};
    memset(lconv.c, 0x7f, sizeof lconv.c);
    bind("localeconv", +[] { return &lconv; });

    bind("dlopen", +[](const char* n, int) -> u64 { logf("dlopen %s", n ? n : "(self)"); return n ? 0 : 1; });
    bind("dlsym", +[](u64, const char* n) -> u64 {
        u64 a = find_import(n);
        if (!a) a = game_symbol(n);
        logf("dlsym %s%s", n, a ? "" : ": not found");
        return a;
    });
    bind("dlclose", +[](u64) { return 0; });
    bind("dlerror", +[]() -> const char* { return "not available"; });
    bind_raw("dl_iterate_phdr", [](Cpu& c) {
        u64 fn = c.r[0], data = c.r[1];
        i32 r = 0;
        for (const Module* m : modules) {
            struct { u64 addr; const char* name; u64 phdr; u16 phnum; u64 adds, subs, tls_id, tls; } info = {m->base, "libgame.so", m->phdr, (u16)m->phnum, modules.size(), 0, 0, 0};
            if ((r = (i32)guest_call(fn, &info, sizeof info, data))) break;
        }
        c.r[0] = (u64)(i64)r;
    }, Runs::outside);

    // The registers a call has to keep, in the order of our own jmp_buf (32 words on the phone).
    static auto save = [](Cpu& c) {
        u64* b = (u64*)c.r[0];
        memcpy(b, c.r + 19, 12 * 8);
        b[12] = c.sp();
        for (int i = 0; i < 8; i++) b[13 + i] = c.v[(8 + i) * 2];
        b[21] = c.depth;
        c.r[0] = 0;
    };
    static auto load = [](Cpu& c) {
        u64* b = (u64*)c.r[0];
        u64 value = (u32)c.r[1];
        if ((int)b[21] != c.depth) die("longjmp across a call from outside");
        memcpy(c.r + 19, b, 12 * 8);
        c.jit->SetSP(b[12]);
        for (int i = 0; i < 8; i++) c.v[(8 + i) * 2] = b[13 + i];
        c.r[0] = value ? value : 1;
    };
    for (const char* n : {"setjmp", "sigsetjmp"}) bind_raw(n, [](Cpu& c) { save(c); });
    // The stub ends with `ret`, which goes to the restored x30.
    for (const char* n : {"longjmp", "siglongjmp"}) bind_raw(n, [](Cpu& c) { load(c); }, Runs::jump);

    bind_raw("qsort", [](Cpu& c) {
        u8* base = (u8*)c.r[0];
        u64 n = c.r[1], size = c.r[2], compare = c.r[3];
        std::vector<u8*> at(n);
        for (u64 i = 0; i < n; i++) at[i] = base + i * size;
        std::stable_sort(at.begin(), at.end(), [&](u8* a, u8* b) { return (i32)guest_call(compare, a, b) < 0; });
        std::vector<u8> sorted(n * size);
        for (u64 i = 0; i < n; i++) memcpy(&sorted[i * size], at[i], size);
        if (n) memcpy(base, sorted.data(), sorted.size());
    }, Runs::outside);
    bind_raw("bsearch", [](Cpu& c) {
        u64 key = c.r[0], base = c.r[1], n = c.r[2], size = c.r[3], compare = c.r[4], lo = 0;
        while (lo < n) {
            u64 mid = (lo + n) / 2;
            i32 d = (i32)guest_call(compare, key, base + mid * size);
            if (!d) { c.r[0] = base + mid * size; return; }
            if (d < 0) n = mid; else lo = mid + 1;
        }
        c.r[0] = 0;
    }, Runs::outside);

    // The port has no network.
    for (const char* n : {"socket", "accept", "bind", "connect", "listen", "recv", "recvfrom", "send", "sendto", "shutdown", "socketpair",
                          "getpeername", "getsockname", "getsockopt", "setsockopt", "inotify_init", "inotify_add_watch"})
        bind(n, +[] { return fail(kEACCES); });
    bind("getaddrinfo", +[] { return 4; });  // EAI_FAIL
    bind("getnameinfo", +[] { return 4; });
    bind("gai_strerror", +[](int) { return "no network"; });
    bind("freeaddrinfo", +[](void*) {});
    bind("gethostbyname", +[](void*) { return (void*)nullptr; });
    bind("gethostname", +[](char* b, u64 n) { strncpy(b, "localhost", n); return 0; });
    bind("if_nametoindex", +[](void*) { return 0; });
    bind("inet_ntop", +[](int, const u8* a, char* b, u32 n) { __mingw_snprintf(b, n, "%d.%d.%d.%d", a[0], a[1], a[2], a[3]); return b; });
    bind("inet_pton", +[](int, const char*, void*) { return 0; });
    bind("select", +[](int, void*, void*, void*, const Timeval* t) { if (t) sleep_ns(t->sec * 1000000000 + t->usec * 1000); return 0; });
    bind("poll", +[](void*, u64, int ms) { if (ms > 0) sleep_ns(ms * 1000000LL); return 0; });
    bind("__FD_SET_chk", +[](int fd, u64* s, u64) { s[fd / 64] |= 1ull << fd % 64; });
    bind("__FD_CLR_chk", +[](int fd, u64* s, u64) { s[fd / 64] &= ~(1ull << fd % 64); });
    bind("__FD_ISSET_chk", +[](int fd, u64* s, u64) -> int { return s[fd / 64] >> fd % 64 & 1; });
}

void init_libc() {
    init_memory();
    init_strings();
    init_wide();
    init_numbers();
    init_time();
    init_system();
}
