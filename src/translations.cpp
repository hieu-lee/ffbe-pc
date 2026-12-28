#include "translations.h"

#include <windows.h>

#include <atomic>
#include <cpuid.h>
#include <mutex>
#include <thread>

#include "guest.h"
#include "host.h"
#include "profile.h"

// Translated code contains addresses of the program, of the library and of itself. All of them are fixed:
// the program has no relocations, the library and the code cache ask for these places.
static constexpr u64 kCodeAt = 0x50000000;
static constexpr size_t kPrelude = Dynarmic::A64::UserConfig::code_cache_prelude_size, kStep = 65536;

extern "C" IMAGE_DOS_HEADER __ImageBase;

static u8* const memory = [] {  // early, before drivers and heaps are there
    u8* p = (u8*)VirtualAlloc((void*)kCodeAt, kCodeCacheSize, MEM_RESERVE, PAGE_READWRITE);
    if (!p) return p;
    VirtualFree(p, 0, MEM_RELEASE);
    // The code behind the prelude is a reservation of its own: a file may take its place.
    VirtualAlloc(p, kPrelude, MEM_RESERVE, PAGE_READWRITE);
    VirtualAlloc(p + kPrelude, kCodeCacheSize - kPrelude, MEM_RESERVE, PAGE_READWRITE);
    return p;
}();

uint8_t* translation_memory() { return memory; }

uint64_t hash(const void* data, size_t n, uint64_t seed) {
    const u64 k = 0x9E3779B97F4A7C15;
    u64 h[4] = {seed ^ n, seed + k, seed ^ k, seed - k};
    const u8* p = (const u8*)data;
    for (; n >= 32; n -= 32, p += 32)
        for (int i = 0; i < 4; i++) {
            u64 x;
            memcpy(&x, p + i * 8, 8);
            h[i] = (h[i] ^ x) * k;
            h[i] ^= h[i] >> 29;
        }
    u64 tail[4] = {};
    memcpy(tail, p, n);
    for (int i = 0; i < 4; i++) h[0] = ((h[0] ^ h[i] ^ tail[i]) * k) ^ (h[0] >> 31);
    return h[0];
}

// The end of a file. Before it: the code, up to a multiple of kStep, and the tables.
struct Footer {
    u64 key;         // of the program, the library and the PC
    u64 generation;  // the higher one of two files is newer
    u64 code_size, tables_size;
    u64 code_hash, tables_hash;
    u64 self;  // hash of the rest
    bool good() const { return self == hash(this, offsetof(Footer, self), 0) && code_size % kStep == 0; }
    u64 size() const { return code_size + tables_size + sizeof *this; }
};

static Cpu* owner;  // the main thread
static u64 key;
static u64 generation;
static int next_file;  // the one that is not in use
static std::atomic<size_t> saved_size;
static std::mutex saving;

static std::wstring file_name(int i) { return data_dir + (i ? L"\\translations1.bin" : L"\\translations0.bin"); }

static u64 make_key() {
    auto* nt = (IMAGE_NT_HEADERS*)((u64)&__ImageBase + __ImageBase.e_lfanew);
    u64 h = 0;
    auto* s = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; i++)
        if (s[i].Characteristics & IMAGE_SCN_MEM_EXECUTE) h = hash((void*)((u64)&__ImageBase + s[i].VirtualAddress), s[i].Misc.VirtualSize, h);
    h = hash_imports(h);
    h = hash((void*)game.base, game.end - game.base, h);
    unsigned cpu[12] = {};
    __get_cpuid(1, &cpu[0], &cpu[1], &cpu[2], &cpu[3]);
    cpu[1] = 0;  // number of the core that runs this
    __get_cpuid_count(7, 0, &cpu[4], &cpu[5], &cpu[6], &cpu[7]);
    u64 places[] = {(u64)&__ImageBase, (u64)owner, (u64)memory, game.base};
    return hash(places, sizeof places, hash(cpu, sizeof cpu, h));
}

static bool read_footer(HANDLE file, Footer& f) {
    LARGE_INTEGER size, at;
    DWORD n;
    if (!GetFileSizeEx(file, &size)) return false;
    at.QuadPart = size.QuadPart - (i64)sizeof f;
    return at.QuadPart >= 0 && SetFilePointerEx(file, at, nullptr, FILE_BEGIN) && ReadFile(file, &f, sizeof f, &n, nullptr) && n == sizeof f && f.good() &&
           f.size() == (u64)size.QuadPart;
}

// Maps the code of the file into the code cache. Pages are only copied when they are changed.
static bool load(HANDLE file, const Footer& f) {
    if (f.code_size > kCodeCacheSize - kPrelude) return false;
    std::vector<u8> tables(f.tables_size);
    LARGE_INTEGER at;
    at.QuadPart = (i64)f.code_size;
    DWORD n;
    if (!SetFilePointerEx(file, at, nullptr, FILE_BEGIN) || !ReadFile(file, tables.data(), (DWORD)tables.size(), &n, nullptr) || n != tables.size()) return false;
    if (hash(tables.data(), tables.size(), 0) != f.tables_hash) return false;
    HANDLE mapping = CreateFileMappingW(file, nullptr, PAGE_EXECUTE_WRITECOPY, 0, 0, nullptr);
    if (!mapping) return false;
    u8* code = memory + kPrelude;
    VirtualFree(code, 0, MEM_RELEASE);
    void* view = MapViewOfFileEx(mapping, FILE_MAP_COPY | FILE_MAP_EXECUTE, 0, 0, f.code_size, code);
    CloseHandle(mapping);
    size_t used = view ? f.code_size : 0;
    bool ok = view && hash(code, f.code_size, 0) == f.code_hash && owner->jit->ImportCode(tables.data(), tables.size());
    if (view && !ok) {
        UnmapViewOfFile(view);
        used = 0;
    }
    if (!VirtualAlloc(code + used, kCodeCacheSize - kPrelude - used, MEM_RESERVE, PAGE_READWRITE)) die("The memory for translated code is gone");
    return ok;
}

static bool save() {
    if (owner->foreign_code) return false;  // it may be somewhere else next time
    std::lock_guard l(saving);
    double start = seconds();
    std::wstring name = file_name(next_file), temporary = name + L".new";
    HANDLE file = CreateFileW(temporary.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return false;
    Footer f{};
    HANDLE mapping = nullptr;
    u8* view = nullptr;
    std::vector<u8> tables;
    bool ok = owner->jit->ExportCode([&](size_t size) {
        f.code_size = (size + kStep - 1) / kStep * kStep;
        mapping = CreateFileMappingW(file, nullptr, PAGE_READWRITE, 0, (DWORD)f.code_size, nullptr);
        return view = mapping ? (u8*)MapViewOfFile(mapping, FILE_MAP_WRITE, 0, 0, 0) : nullptr;
    }, tables);
    if (view) {
        f.code_hash = hash(view, f.code_size, 0);
        UnmapViewOfFile(view);
    }
    if (mapping) CloseHandle(mapping);
    f.key = key;
    f.generation = generation + 1;
    f.tables_size = tables.size();
    f.tables_hash = hash(tables.data(), tables.size(), 0);
    f.self = hash(&f, offsetof(Footer, self), 0);
    tables.insert(tables.end(), (u8*)&f, (u8*)(&f + 1));
    DWORD n;
    ok = ok && SetFilePointer(file, 0, nullptr, FILE_END) == f.code_size && WriteFile(file, tables.data(), (DWORD)tables.size(), &n, nullptr) && n == tables.size();
    CloseHandle(file);
    ok = ok && MoveFileExW(temporary.c_str(), name.c_str(), MOVEFILE_REPLACE_EXISTING);
    if (!ok) DeleteFileW(temporary.c_str());
    else generation++;
    logf("translated code: %s %d MB in %.2f s", ok ? "saved" : "could not save", (int)(f.size() >> 20), seconds() - start);
    return ok;
}

void load_translations() {
    owner = &cpu();
    if (!memory || owner->jit->CodeStart() != (u64)memory || !trace_after.empty() || !timed_imports.empty() || trace_memory) return;
    double start = seconds();
    key = make_key();
    HANDLE files[2];
    Footer f[2] = {};
    for (int i = 0; i < 2; i++) {
        files[i] = CreateFileW(file_name(i).c_str(), GENERIC_READ | GENERIC_EXECUTE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (files[i] == INVALID_HANDLE_VALUE || !read_footer(files[i], f[i]) || f[i].key != key) f[i] = {};
        generation = std::max(generation, f[i].generation);
    }
    int newest = f[1].generation > f[0].generation;
    bool ok = false;
    for (int i : {newest, 1 - newest}) {
        if (!f[i].generation || !(ok = load(files[i], f[i]))) continue;
        next_file = 1 - i;
        break;
    }
    for (HANDLE h : files)
        if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    saved_size = owner->jit->CodeSize();
    logf("translated code: %s, %d MB in %.2f s", ok ? "loaded" : "nothing to load", (int)((saved_size - kPrelude) >> 20), seconds() - start);
    std::thread([] {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
        for (double last = seconds();;) {
            Sleep(10000);
            // Much new code soon, little new code seldom.
            size_t now = owner->jit->CodeSize(), old = saved_size;
            if (now == old || (now - old < (old - kPrelude) / 16 && seconds() - last < 300)) continue;
            if (save()) saved_size = now;
            last = seconds();
        }
    }).detach();
}

void save_translations() {
    if (key && owner->jit->CodeSize() != saved_size) save();
}
