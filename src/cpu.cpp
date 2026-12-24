#include "guest.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>

#include <dynarmic/interface/exclusive_monitor.h>

#include "host.h"

using namespace Dynarmic;

static constexpr int kMaxThreads = 128;
static constexpr int kMaxImports = 2048;
static ExclusiveMonitor monitor(kMaxThreads);

static std::mutex import_lock;
static u32* stubs;
static int import_count;
static struct Import { const char* name; Handler run; void* target; bool outside; } imports[kMaxImports];
static std::unordered_map<std::string_view, u64> import_index;
static int return_import;

static FILE* log_file;
static std::mutex log_lock;
bool trace_imports = false;
static const char quiet[] = "memcmp malloc free memmove memcpy memchr memset strlen strcmp calloc realloc pthread_self pthread_mutex_lock pthread_mutex_unlock gettimeofday clock_gettime div pthread_getspecific OpenSL ES";

void open_log(const std::wstring& path) {
    if (log_file) fclose(log_file);
    log_file = _wfopen(path.c_str(), L"wb");
}

static void vlog(const char* format, va_list ap) {
    char line[8192];
    int n = __mingw_vsnprintf(line, sizeof line - 1, format, ap);
    if (n < 0) return;
    n = n < (int)sizeof line - 1 ? n : (int)sizeof line - 2;
    if (!n || line[n - 1] != '\n') line[n++] = '\n';
    char head[32];
    int h = __mingw_snprintf(head, sizeof head, "%9.3f ", seconds());
    std::lock_guard l(log_lock);
    if (!log_file) return;
    fwrite(head, 1, h, log_file);
    fwrite(line, 1, n, log_file);
    fflush(log_file);
}

void logf(const char* format, ...) {
    va_list ap;
    va_start(ap, format);
    vlog(format, ap);
    va_end(ap);
}

static thread_local Cpu* current;

bool readable(const void* p, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    for (u64 a = (u64)p; a < (u64)p + n;) {
        if (!VirtualQuery((void*)a, &m, sizeof m) || m.State != MEM_COMMIT || (m.Protect & (PAGE_NOACCESS | PAGE_GUARD))) return false;
        a = (u64)m.BaseAddress + m.RegionSize;
    }
    return true;
}

static void log_state(Cpu& c) {
    logf("  guest thread %d pc %s lr %s sp %llx", c.id, describe(c.jit->GetPC()).c_str(), describe(c.r[30]).c_str(), (unsigned long long)c.sp());
    for (int i = 0; i < 30; i += 5)
        logf("  x%-2d %llx %llx %llx %llx %llx", i, (unsigned long long)c.r[i], (unsigned long long)c.r[i + 1], (unsigned long long)c.r[i + 2],
             (unsigned long long)c.r[i + 3], (unsigned long long)c.r[i + 4]);
    u64 fp = c.r[29];
    for (int i = 0; i < 48 && fp > (u64)c.stack && fp < (u64)c.stack + c.stack_size; i++) {
        logf("  #%d %s", i, describe(((u64*)fp)[1]).c_str());
        fp = *(u64*)fp;
    }
}

void log_guest_state() {
    if (current) log_state(*current);
}

void die(const char* format, ...) {
    static std::atomic<bool> dying;
    va_list ap;
    va_start(ap, format);
    char text[2048];
    __mingw_vsnprintf(text, sizeof text, format, ap);
    va_end(ap);
    if (dying.exchange(true)) Sleep(5000);
    logf("FATAL: %s", text);
    log_guest_state();
    fatal_message(text);
    logf("end after a fatal error");
    TerminateProcess(GetCurrentProcess(), 3);
    __builtin_unreachable();
}

// The JIT comes here after a fault on a guest address.
static u64 checked(u64 a, size_t n, const char* what) {
    if (!readable((void*)a, n)) die("guest %s at %llx", what, (unsigned long long)a);
    return a;
}

struct Callbacks final : A64::UserCallbacks {
    Cpu& c;
    explicit Callbacks(Cpu& c) : c(c) {}

    template <class T> static T load(u64 a) { T x; memcpy(&x, (void*)checked(a, sizeof x, "read"), sizeof x); return x; }
    template <class T> static void store(u64 a, T x) { memcpy((void*)checked(a, sizeof x, "write"), &x, sizeof x); }
    template <class T> static bool swap(u64 a, T x, T old) { return __sync_bool_compare_and_swap((T*)checked(a, sizeof x, "write"), old, x); }

    std::optional<u32> MemoryReadCode(u64 a) override {
        if (a < 0x10000) return std::nullopt;
        return *(u32*)a;
    }
    u8 MemoryRead8(u64 a) override { return load<u8>(a); }
    u16 MemoryRead16(u64 a) override { return load<u16>(a); }
    u32 MemoryRead32(u64 a) override { return load<u32>(a); }
    u64 MemoryRead64(u64 a) override { return load<u64>(a); }
    A64::Vector MemoryRead128(u64 a) override { return load<A64::Vector>(a); }
    void MemoryWrite8(u64 a, u8 x) override { store(a, x); }
    void MemoryWrite16(u64 a, u16 x) override { store(a, x); }
    void MemoryWrite32(u64 a, u32 x) override { store(a, x); }
    void MemoryWrite64(u64 a, u64 x) override { store(a, x); }
    void MemoryWrite128(u64 a, A64::Vector x) override { store(a, x); }
    bool MemoryWriteExclusive8(u64 a, u8 x, u8 e) override { return swap(a, x, e); }
    bool MemoryWriteExclusive16(u64 a, u16 x, u16 e) override { return swap(a, x, e); }
    bool MemoryWriteExclusive32(u64 a, u32 x, u32 e) override { return swap(a, x, e); }
    bool MemoryWriteExclusive64(u64 a, u64 x, u64 e) override { return swap(a, x, e); }
    bool MemoryWriteExclusive128(u64 a, A64::Vector x, A64::Vector e) override {
        unsigned __int128 now, old;
        memcpy(&now, &x, 16);
        memcpy(&old, &e, 16);
        return swap(a, now, old);
    }
    void InterpreterFallback(u64 pc, size_t n) override { die("no translation for %d instructions at %s", (int)n, describe(pc).c_str()); }
    void CallSVC(u32 n) override {
        const Import& i = imports[n];
        if (trace_imports && !strstr(quiet, i.name)) logf("[%d] %s %llx %llx %llx from %s", c.id, i.name, (unsigned long long)c.r[0], (unsigned long long)c.r[1], (unsigned long long)c.r[2], describe(c.r[30]).c_str());
        if (i.outside) {
            c.pending = (int)n;
            c.jit->HaltExecution();
        } else {
            i.run(c, i.target);
        }
    }
    void ExceptionRaised(u64 pc, A64::Exception e) override {
        c.jit->SetPC(pc);
        die("exception %d at %s", (int)e, describe(pc).c_str());
    }
    void AddTicks(u64) override {}
    u64 GetTicksRemaining() override { return ~0ull; }
    u64 GetCNTPCT() override { return nanoseconds(); }
};

u64 make_import(const char* name, Handler h, void* target, bool outside) {
    std::lock_guard l(import_lock);
    auto add = [&](const char* n, Handler run, void* t, bool out) {
        if (import_count == kMaxImports) die("too many imports");
        int i = import_count++;
        imports[i] = {n, run, t, out};
        stubs[i * 2] = 0xD4000001 | i << 5;  // svc #i
        stubs[i * 2 + 1] = 0xD65F03C0;       // ret
        return i;
    };
    if (!stubs) {
        stubs = (u32*)VirtualAlloc(nullptr, kMaxImports * 8, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
        add("<kernel>", [](Cpu& c, void*) { kernel_call(c); }, nullptr, false);  // `svc #0` of the game itself
        return_import = add("<return>", [](Cpu&, void*) {}, nullptr, true);
    }
    u64 at = (u64)&stubs[add(name, h, target, outside) * 2];
    import_index[name] = at;
    return at;
}

u64 make_data(const char* name, void* data) {
    std::lock_guard l(import_lock);
    return import_index[name] = (u64)data;
}

u64 find_import(const char* name) {
    std::lock_guard l(import_lock);
    auto i = import_index.find(name);
    return i == import_index.end() ? 0 : i->second;
}

const char* import_name_at(u64 address) {
    if (!stubs || address < (u64)stubs || address >= (u64)(stubs + import_count * 2)) return nullptr;
    return imports[(address - (u64)stubs) / 8].name;
}

static std::mutex cpu_lock;
static std::vector<Cpu*> idle, all;
static int cpu_count;

static Cpu* new_cpu() {
    Cpu* c = new Cpu;
    c->id = cpu_count++;
    if (c->id >= kMaxThreads) die("too many threads");
    c->stack_size = c->id == 0 ? 16 << 20 : 2 << 20;
    c->stack = (u8*)VirtualAlloc(nullptr, c->stack_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    c->tpidr = (u64)c->tls;
    c->tls[5] = stack_guard;  // bionic keeps the stack protector value in TLS slot 5

    A64::UserConfig conf;
    conf.callbacks = new Callbacks(*c);
    conf.processor_id = c->id;
    conf.global_monitor = &monitor;
    conf.tpidr_el0 = &c->tpidr;
    conf.tpidrro_el0 = &c->tpidr;
    conf.cntfrq_el0 = 1000000000;
    conf.wall_clock_cntpct = true;
    conf.enable_cycle_counting = false;
    conf.fastmem_pointer = 0;
    conf.fastmem_address_space_bits = 64;
    conf.fastmem_exclusive_access = true;
    // An exclusive store is one compare-and-swap with the loaded value, like QEMU does it.
    // The code of the game only needs that; the monitor would be one lock for all threads.
    conf.unsafe_optimizations = true;
    conf.optimizations = all_safe_optimizations | OptimizationFlag::Unsafe_IgnoreGlobalMonitor;
    conf.define_unpredictable_behaviour = true;
    conf.code_cache_size = 512 << 20;  // only reserved; committed as it fills
    c->jit = new A64::Jit(conf);
    c->r = c->jit->RegisterData();
    c->v = c->jit->VectorData();
    all.push_back(c);
    return c;
}

Cpu& cpu() {
    if (current) return *current;
    Cpu* c = nullptr;
    {
        std::lock_guard l(cpu_lock);
        if (!idle.empty()) {
            c = idle.back();
            idle.pop_back();
        } else {
            c = new_cpu();
        }
    }
    c->jit->SetSP((u64)c->stack + c->stack_size - 64);
    c->tid = GetCurrentThreadId();
    c->error = 0;
    current = c;
    return *c;
}

void cpu_release() {
    if (!current) return;
    current->specific.clear();
    current->self = nullptr;
    std::lock_guard l(cpu_lock);
    idle.push_back(current);
    current = nullptr;
}

u64 guest_run(Cpu& c, u64 fn) {
    auto* j = c.jit;
    if (j->IsExecuting()) die("guest call to %s from inside the JIT", describe(fn).c_str());
    u64 pc = j->GetPC(), sp = j->GetSP(), lr = c.r[30], fp = c.r[29];
    j->SetSP((sp - 256) & ~15ull);
    c.r[30] = (u64)&stubs[return_import * 2];
    j->SetPC(fn);
    c.depth++;
    for (;;) {
        j->Run();
        int p = c.pending;
        if (p < 0) continue;
        c.pending = -1;
        if (p == return_import) break;
        imports[p].run(c, imports[p].target);
    }
    c.depth--;
    j->SetPC(pc);
    j->SetSP(sp);
    c.r[30] = lr;
    c.r[29] = fp;
    return c.r[0];
}

// What every guest thread is doing. The registers are only roughly right while a thread runs.
void log_all_guest_threads() {
    std::lock_guard l(cpu_lock);
    for (Cpu* c : all)
        if (std::find(idle.begin(), idle.end(), c) == idle.end()) log_state(*c);
}
