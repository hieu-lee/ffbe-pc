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
#include "translations.h"

extern "C" IMAGE_DOS_HEADER __ImageBase;

using namespace Dynarmic;

static constexpr int kMaxThreads = 128;
static constexpr int kMaxImports = 2048;
static ExclusiveMonitor monitor(kMaxThreads);

static std::mutex import_lock;
alignas(8) static u32 stubs[kMaxImports * 2];  // guest code
static int import_count;
static struct Import { const char* name; Handler run; void* target; Runs runs; HostCall direct; } imports[kMaxImports];
static std::unordered_map<std::string_view, u64> import_index;
static int return_import;

static FILE* log_file;
static std::mutex log_lock;
bool trace_imports = false, check_shortcuts = false;
std::string timed_imports;
static struct { double seconds; int calls; } import_times[kMaxImports];
static bool is_timed(const char* name) { return !timed_imports.empty() && !strncmp(name, timed_imports.c_str(), timed_imports.size()); }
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

// The Cpu of this thread, in a slot of Windows: thread variables of mingw are slow, and most imports need this one.
static const DWORD slot = [] {
    DWORD i = TlsAlloc();
    if (i >= TLS_MINIMUM_AVAILABLE) abort();  // those further on are somewhere else
    return i;
}();
static Cpu* current() { return (Cpu*)__readgsqword(0x1480 + slot * 8); }  // TlsSlots of the TEB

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

u64 guest_address(u64 host) {
    Cpu* c = current();
    if (!c || host - c->jit->CodeStart() >= c->jit->CodeSize()) return 0;
    for (auto& b : c->jit->TranslatedBlocks())
        if (host - (u64)b.host < b.size) return b.guest;
    return 0;
}

void log_guest_state() {
    if (Cpu* c = current()) log_state(*c);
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
    // A restart truncates log.txt. Preserve the stack before showing the error.
    if (log_file) CopyFileW((data_dir + L"\\log.txt").c_str(), (data_dir + L"\\last-crash.txt").c_str(), FALSE);
    fatal_message(text);
    logf("end after a fatal error");
    TerminateProcess(GetCurrentProcess(), 3);
    __builtin_unreachable();
}

static void run_handler(Cpu& c, const Import& i) { i.run(c, i.target); }

struct Callbacks final : A64::UserCallbacks {
    Cpu& c;
    std::unordered_map<u32, HostCall> handlers;
    explicit Callbacks(Cpu& c) : c(c) {}

    // Translated code does not use these: guest memory is our own.
    template <class T> static T load(u64 a) { return *(T*)a; }
    template <class T> static void store(u64 a, T x) { *(T*)a = x; }

    std::optional<u32> MemoryReadCode(u64 a) override {
        if (a < 0x10000) return std::nullopt;
        c.foreign_code |= a - game.base >= game.end - game.base && a - (u64)stubs >= sizeof stubs;
        return *(u32*)a;
    }
    // Every call between functions of the library goes through a PLT stub, whose target no longer changes:
    // adrp x16, page; ldr x17, [x16, #n]; add x16, x16, #n; br x17
    u64 BranchTarget(u64 a) override {
        while (a >= 0x10000) {
            const u32* p = (u32*)a;
            if ((p[0] & 0x9F00001F) != 0x90000010 || (p[1] & 0xFFC003FF) != 0xF9400211 || p[3] != 0xD61F0220) break;
            i64 pages = (i32)((p[0] & 0xFFFFE0) << 8) >> 11 | (i32)(p[0] >> 29 & 3);
            a = *(u64*)((a & ~0xFFFull) + pages * 4096 + (p[1] >> 10 & 0xFFF) * 8);
        }
        return a;
    }
    const HostCall* GetHostCall(u64 a) override {
        if (a < 0x10000 || !trace_after.empty()) return nullptr;
        const u32* p = (u32*)a;
        u32 n = p[0] >> 5 & 0xFFFF;
        if ((p[0] & 0xFFE0001F) != 0xD4000001 || p[1] != 0xD65F03C0 || !n || n >= (u32)import_count) return nullptr;
        const Import& i = imports[n];
        if (i.runs != Runs::inside || is_timed(i.name)) return nullptr;
        if (i.direct.function) return &i.direct;
        HostCall& h = handlers[n];
        h.function = (void (*)())run_handler;
        h.args = {{{HostCall::Kind::Constant, (u64)&c}, {HostCall::Kind::Constant, (u64)&i}}};
        return &h;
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
    void InterpreterFallback(u64 pc, size_t n) override { die("no translation for %d instructions at %s", (int)n, describe(pc).c_str()); }
    void CallSVC(u32 n) override {
        const Import& i = imports[n];
        if (trace_imports && !strstr(quiet, i.name)) logf("[%d] %s %llx %llx %llx from %s", c.id, i.name, (unsigned long long)c.r[0], (unsigned long long)c.r[1], (unsigned long long)c.r[2], describe(c.r[30]).c_str());
        if (i.runs == Runs::outside) {
            c.pending = (int)n;
            c.jit->HaltExecution();
        } else {
            double start = is_timed(i.name) ? seconds() : 0;
            run_handler(c, i);
            if (start) import_times[n].seconds += seconds() - start, import_times[n].calls++;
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

u64 make_import(const char* name, Handler h, void* target, Runs runs, const HostCall& direct) {
    std::lock_guard l(import_lock);
    auto add = [](const Import& import) {
        if (import_count == kMaxImports) die("too many imports");
        int i = import_count++;
        imports[i] = import;
        stubs[i * 2] = 0xD4000001 | i << 5;  // svc #i
        stubs[i * 2 + 1] = 0xD65F03C0;       // ret
        return i;
    };
    if (!import_count) {
        add({"<kernel>", [](Cpu& c, void*) { kernel_call(c); }, nullptr, Runs::inside, {}});  // `svc #0` of the game itself
        return_import = add({"<return>", [](Cpu&, void*) {}, nullptr, Runs::outside, {}});
    }
    // Translated code is kept for the next start, when a DLL may be somewhere else.
    bool ours = (u64)target - (u64)&__ImageBase < ((IMAGE_NT_HEADERS*)((u64)&__ImageBase + __ImageBase.e_lfanew))->OptionalHeader.SizeOfImage;
    u64 at = (u64)&stubs[add({name, h, target, runs, ours ? direct : HostCall{}}) * 2];
    import_index[name] = at;
    return at;
}

std::string import_time_report() {
    std::vector<std::pair<double, int>> v;
    for (int i = 0; i < import_count; i++)
        if (import_times[i].calls) v.push_back({import_times[i].seconds, i});
    std::sort(v.rbegin(), v.rend());
    std::string r;
    char b[200];
    for (size_t i = 0; i < v.size() && i < 25; i++) {
        auto& t = import_times[v[i].second];
        snprintf(b, sizeof b, "%8.2f ms %7d calls of %s\n", t.seconds * 1000, t.calls, imports[v[i].second].name);
        r += b;
    }
    memset(import_times, 0, sizeof import_times);
    return r;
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

u64 hash_imports(u64 h) {
    for (int i = 0; i < import_count; i++) {
        const Import& m = imports[i];
        h = hash(m.name, strlen(m.name), h);
        h = hash(&m.runs, sizeof m.runs, h);
        h = hash(&m.direct.function, sizeof m.direct.function, h);
    }
    return h;
}

const char* import_name_at(u64 address) {
    if (address < (u64)stubs || address >= (u64)(stubs + import_count * 2)) return nullptr;
    return imports[(address - (u64)stubs) / 8].name;
}

static std::mutex cpu_lock;
static std::vector<Cpu*> idle, all;
static int cpu_count;

static Cpu* new_cpu() {
    static Cpu first;
    static Callbacks first_callbacks(first);
    Cpu* c = cpu_count ? new Cpu : &first;
    c->id = cpu_count++;
    if (c->id >= kMaxThreads) die("too many threads");
    c->stack_size = c->id == 0 ? 16 << 20 : 2 << 20;
    c->stack = (u8*)VirtualAlloc(nullptr, c->stack_size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    c->tpidr = (u64)c->tls;
    c->tls[5] = stack_guard;  // bionic keeps the stack protector value in TLS slot 5

    A64::UserConfig conf;
    conf.callbacks = c->id ? new Callbacks(*c) : &first_callbacks;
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
    conf.fastmem_fallback = false;  // a fault is a bug and goes to the crash handler
    conf.asynchronous_halt = false;
    // An exclusive store is one compare-and-swap with the loaded value, like QEMU does it.
    // The code of the game only needs that; the monitor would be one lock for all threads.
    conf.unsafe_optimizations = true;
    conf.optimizations = all_safe_optimizations | OptimizationFlag::Unsafe_IgnoreGlobalMonitor;
    conf.define_unpredictable_behaviour = true;
    conf.code_cache_size = kCodeCacheSize;
    if (!c->id) conf.code_cache_memory = translation_memory();
    c->jit = new A64::Jit(conf);
    c->r = c->jit->RegisterData();
    c->v = c->jit->VectorData();
    all.push_back(c);
    return c;
}

Cpu& cpu() {
    if (Cpu* c = current()) return *c;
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
    TlsSetValue(slot, c);
    return *c;
}

void cpu_release() {
    Cpu* c = current();
    if (!c) return;
    c->specific.clear();
    c->self = nullptr;
    std::lock_guard l(cpu_lock);
    idle.push_back(c);
    TlsSetValue(slot, nullptr);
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
        run_handler(c, imports[p]);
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
