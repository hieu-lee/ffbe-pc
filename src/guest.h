// Running the ARM64 code of libgame.so inside this process.
// Guest and host share one address space: a guest pointer is a host pointer.
#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <tuple>
#include <type_traits>
#include <utility>
#include <vector>

#include <dynarmic/interface/A64/a64.h>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i32 = int32_t;
using i16 = int16_t;
using i64 = int64_t;

#define PRINTF_LIKE(a, b) __attribute__((format(gnu_printf, a, b)))
void logf(const char* format, ...) PRINTF_LIKE(1, 2);
[[noreturn]] void die(const char* format, ...) PRINTF_LIKE(1, 2);

// The state of one guest thread. A finished thread leaves its Cpu, with the code already
// translated, to the next new thread.
struct Cpu {
    Dynarmic::A64::Jit* jit = nullptr;
    u64* r = nullptr;  // x0..x30
    u64* v = nullptr;  // v0..v31, two words each
    int id = 0;
    int pending = -1;  // import to run once the JIT has returned
    int error = 0;     // errno of the guest
    char* token = nullptr;  // of strtok
    u32 tid = 0;
    u64 tpidr = 0;
    alignas(16) u64 tls[64] = {};
    u8* stack = nullptr;
    size_t stack_size = 0;
    int depth = 0;
    bool foreign_code = false;    // translated something that is not in the game library
    std::vector<void*> specific;  // pthread keys
    void* self = nullptr;         // guest pthread_t
    std::vector<void*> locals;    // JNI local references

    double d(int i) const { double x; memcpy(&x, &v[i * 2], 8); return x; }
    float s(int i) const { float x; memcpy(&x, &v[i * 2], 4); return x; }
    void d(int i, double x) { memcpy(&v[i * 2], &x, 8); v[i * 2 + 1] = 0; }
    void s(int i, float x) { v[i * 2] = v[i * 2 + 1] = 0; memcpy(&v[i * 2], &x, 4); }
    u64 sp() const { return jit->GetSP(); }
};

Cpu& cpu();              // of the calling thread, made on first use
void cpu_release();      // the thread is about to end
u64 guest_address(u64 host);  // the guest code that this translated code of the thread belongs to, or 0
void log_guest_state();  // registers and guest call stack of this thread
void log_all_guest_threads();

// Calls a guest function. Floats go to the vector registers, everything else to x0..x7.
u64 guest_run(Cpu& c, u64 fn);
template <class... A> u64 guest_call(u64 fn, A... args) {
    static_assert((std::is_floating_point_v<A> + ... + 0) <= 8 && (!std::is_floating_point_v<A> + ... + 0) <= 8, "arguments on the stack are not supported");
    Cpu& c = cpu();
    int gp = 0, fp = 0;
    auto put = [&](auto a) {
        using T = decltype(a);
        if constexpr (std::is_same_v<T, float>) c.s(fp++, a);
        else if constexpr (std::is_same_v<T, double>) c.d(fp++, a);
        else if constexpr (std::is_pointer_v<T>) c.r[gp++] = (u64)a;
        else c.r[gp++] = (u64)a;
    };
    (put(args), ...);
    (void)put;
    return guest_run(c, fn);
}

using Handler = void (*)(Cpu&, void* target);
using HostCall = Dynarmic::A64::HostCall;
// How an import runs. Inside: called by the translated code that needs it. Outside: the handler
// itself calls guest code, so it has to run after the JIT has returned.
// Jump: it goes on somewhere else than behind the call.
enum class Runs { inside, outside, jump };
// Makes a guest-callable function and returns its address. `direct`: how translated code can call
// the target without the handler, if it can.
u64 make_import(const char* name, Handler h, void* target, Runs runs, const HostCall& direct = {});
u64 hash_imports(u64 seed);  // of everything about them that translated code depends on
u64 make_data(const char* name, void* data);
u64 find_import(const char* name);

// Reads arguments by the ARM64 calling convention.
struct Args {
    Cpu& c;
    int gp = 0, fp = 0;
    u8* stack;
    explicit Args(Cpu& c) : c(c), stack((u8*)c.sp()) {}
    u64 word() {
        if (gp < 8) return c.r[gp++];
        u64 x = *(u64*)stack;
        stack += 8;
        return x;
    }
    double real() {
        if (fp < 8) return c.d(fp++);
        double x = *(double*)stack;
        stack += 8;
        return x;
    }
    __float128 quad() {
        __float128 q;
        if (fp < 8) memcpy(&q, &c.v[2 * fp++], 16);
        else {
            stack = (u8*)(((u64)stack + 15) & ~15ull);
            memcpy(&q, stack, 16);
            stack += 16;
        }
        return q;
    }
    template <class T> T next() {
        if constexpr (std::is_same_v<T, float>) {
            if (fp < 8) return c.s(fp++);
            float x = *(float*)stack;
            stack += 8;
            return x;
        } else if constexpr (std::is_same_v<T, double>) return real();
        else return (T)word();
    }
};

// The va_list of the guest. Has the same reading functions as Args.
struct VaList {
    u8* stack;
    u8* gr_top;
    u8* vr_top;
    i32 gr_offs, vr_offs;
    u64 word() {
        u64 x;
        if (gr_offs < 0) { x = *(u64*)(gr_top + gr_offs); gr_offs += 8; }
        else { x = *(u64*)stack; stack += 8; }
        return x;
    }
    double real() {
        double x;
        if (vr_offs < 0) { x = *(double*)(vr_top + vr_offs); vr_offs += 16; }
        else { x = *(double*)stack; stack += 8; }
        return x;
    }
    __float128 quad() {
        __float128 q;
        if (vr_offs < 0) { memcpy(&q, vr_top + vr_offs, 16); vr_offs += 16; }
        else { stack = (u8*)(((u64)stack + 15) & ~15ull); memcpy(&q, stack, 16); stack += 16; }
        return q;
    }
};

template <class R> void give(Cpu& c, R x) {
    if constexpr (std::is_same_v<R, float>) c.s(0, x);
    else if constexpr (std::is_same_v<R, double>) c.d(0, x);
    else if constexpr (std::is_same_v<R, __float128>) memcpy(c.v, &x, 16);
    else if constexpr (std::is_pointer_v<R>) c.r[0] = (u64)x;
    else if constexpr (std::is_signed_v<R>) c.r[0] = sizeof(R) == 8 ? (u64)x : (u64)(u32)(i32)x;
    else c.r[0] = (u64)x;
}

template <class R, class... A> void call_host(Cpu& c, void* target) {
    Args a(c);
    std::tuple<A...> t{a.next<A>()...};
    auto f = (R(*)(A...))target;
    if constexpr (std::is_void_v<R>) std::apply(f, t);
    else give<R>(c, std::apply(f, t));
}

// The same for translated code, or an empty HostCall when the arguments do not fit into registers.
template <class R, class... A> HostCall direct_call(R (*f)(A...)) {
    constexpr auto fits = [](size_t size) { return size == 4 || size == 8; };
    constexpr bool simple = sizeof...(A) <= 4 && (std::is_scalar_v<A> && ...) && ((sizeof(A) <= 8) && ...);
    HostCall c;
    if constexpr (std::is_void_v<R>) c.result = HostCall::Kind::None;
    else if constexpr (std::is_same_v<R, float>) c.result = HostCall::Kind::S;
    else if constexpr (std::is_same_v<R, double>) c.result = HostCall::Kind::D;
    else if constexpr (std::is_scalar_v<R> && fits(sizeof(R))) c.result = sizeof(R) == 8 ? HostCall::Kind::X : HostCall::Kind::W;
    else return {};
    if constexpr (!simple) return {};
    u64 n = 0, gp = 0, fp = 0;
    ((c.args[n++] = std::is_same_v<A, float>    ? HostCall::Argument{HostCall::Kind::S, fp++}
                    : std::is_same_v<A, double> ? HostCall::Argument{HostCall::Kind::D, fp++}
                                                : HostCall::Argument{sizeof(A) == 8 ? HostCall::Kind::X : HostCall::Kind::W, gp++}), ...);
    c.function = (void (*)())f;
    return c;
}

// bind("strlen", +[](const char* s) -> u64 { ... }): the types of the lambda decide how the
// arguments are read, so guest `long` must be written as i64.
template <class R, class... A> u64 bind(const char* name, R (*f)(A...), Runs runs = Runs::inside) {
    return make_import(name, call_host<R, A...>, (void*)f, runs, direct_call(f));
}
inline u64 bind_raw(const char* name, void (*f)(Cpu&), Runs runs = Runs::inside) {
    return make_import(name, [](Cpu& c, void* t) { ((void (*)(Cpu&))t)(c); }, (void*)f, runs);
}

struct Sym { u32 name; u8 info, other; u16 shndx; u64 value, size; };

struct Module {  // an ARM64 library in memory
    u64 base = 0, end = 0;
    u64 phdr = 0;
    int phnum = 0;
    const Sym* symbols = nullptr;
    size_t symbol_count = 0;
    const char* strings = nullptr;
    const u32* gnu_hash = nullptr;
    u64 constructors = 0;
    size_t constructor_count = 0;
};
extern Module game;
extern std::vector<const Module*> modules;  // what the unwinder of the game may see
Module load_library(const std::string& path);
void load_game(const std::string& path);
void run_constructors(const Module& m);
u64 symbol(const Module& m, const char* name);  // 0 when missing
u64 game_symbol(const char* name);
void check_game();  // ends the program when the library is not one that we know the inside of
u64 known_function(const char* name, u64 code);  // 0 when its code has another hash
u64 moved_function(u64 last_place, u64 starts_with, size_t size, u64 code);  // the one with this code, wherever it is now; or 0
std::string describe(u64 address);  // "function+0x12"

void kernel_call(Cpu& c);  // a system call without the C library: number in x8, result or -errno in x0

void init_libc();
void init_stdio();
void init_threads();
void init_android();
void init_gl();

void init_jni();
