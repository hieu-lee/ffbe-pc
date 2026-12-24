#include "guest.h"

#include <algorithm>
#include <cstdio>
#include <mutex>

#include <cxxabi.h>
#include <windows.h>

#include "host.h"

struct Ehdr { u8 ident[16]; u16 type, machine; u32 version; u64 entry, phoff, shoff; u32 flags; u16 ehsize, phentsize, phnum, shentsize, shnum, shstrndx; };
struct Phdr { u32 type, flags; u64 offset, vaddr, paddr, filesz, memsz, align; };
struct Dyn { u64 tag, value; };
struct Rela { u64 offset; u32 type, sym; i64 addend; };

Module game;
std::vector<const Module*> modules;

// The game library is always at the same place, for the translated code of the last run (translations.cpp).
// Below 4 GB because addresses are shorter there in x64 code. Taken early, before drivers and heaps are there.
static constexpr size_t kPlaceSize = 256 << 20;
static u8* place = (u8*)VirtualAlloc((void*)0x40000000, kPlaceSize, MEM_RESERVE, PAGE_READWRITE);

Module load_library(const std::string& path) {
    Module m;
    FILE* f = _wfopen(wide(path).c_str(), L"rb");
    if (!f) die("Cannot open %s", path.c_str());
    auto read_at = [&](u64 offset, void* to, size_t n) {
        if (_fseeki64(f, (i64)offset, SEEK_SET) || fread(to, 1, n, f) != n) die("%s is damaged", path.c_str());
    };
    Ehdr eh;
    read_at(0, &eh, sizeof eh);
    if (memcmp(eh.ident, "\177ELF", 4) || eh.machine != 183) die("%s is not an ARM64 library", path.c_str());
    std::vector<Phdr> ph(eh.phnum);
    read_at(eh.phoff, ph.data(), ph.size() * sizeof(Phdr));
    u64 size = 0;
    for (auto& p : ph)
        if (p.type == 1) size = std::max(size, p.vaddr + p.memsz);
    size = (size + 0xffff) & ~0xffffull;
    u8* base = nullptr;
    if (!game.base && size <= kPlaceSize) base = (u8*)VirtualAlloc(std::exchange(place, nullptr), size, MEM_COMMIT, PAGE_READWRITE);
    if (!base) base = (u8*)VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!base) die("No memory for %s", path.c_str());
    const Dyn* dyn = nullptr;
    for (auto& p : ph) {
        if (p.type == 1) read_at(p.offset, base + p.vaddr, p.filesz);
        if (p.type == 2) dyn = (Dyn*)(base + p.vaddr);
    }
    fclose(f);
    m.base = (u64)base;
    m.end = (u64)base + size;
    m.phdr = (u64)base + eh.phoff;
    m.phnum = eh.phnum;

    const Rela *rela = nullptr, *plt = nullptr;
    size_t rela_n = 0, plt_n = 0;
    for (; dyn->tag; dyn++) {
        u64 v = dyn->value;
        switch (dyn->tag) {
        case 4: m.symbol_count = ((u32*)(base + v))[1]; break;
        case 5: m.strings = (char*)(base + v); break;
        case 6: m.symbols = (Sym*)(base + v); break;
        case 7: rela = (Rela*)(base + v); break;
        case 8: rela_n = v / sizeof *rela; break;
        case 23: plt = (Rela*)(base + v); break;
        case 2: plt_n = v / sizeof *plt; break;
        case 25: m.constructors = (u64)base + v; break;
        case 27: m.constructor_count = v / 8; break;
        case 0x6ffffef5: m.gnu_hash = (u32*)(base + v); break;
        }
    }
    int missing = 0;
    std::vector<u64> address(m.symbol_count);
    for (size_t i = 1; i < m.symbol_count; i++) {
        const Sym& s = m.symbols[i];
        const char* name = m.strings + s.name;
        if (s.shndx) {
            address[i] = (u64)base + s.value;
            continue;
        }
        u64 a = find_import(name);
        if (!a && game.base) a = game_symbol(name);
        if (!a && s.info >> 4 != 2) {
            missing++;
            logf("missing import %s", name);
            a = make_import(name, [](Cpu&, void* n) { die("import %s is not written yet", (const char*)n); }, (void*)name, Runs::inside);
        }
        address[i] = a;
    }
    auto relocate = [&](const Rela* r, size_t n) {
        for (; n--; r++) {
            u64* at = (u64*)(base + r->offset);
            switch (r->type) {
            case 0: break;
            case 1027: *at = (u64)base + r->addend; break;  // RELATIVE
            case 257: case 1025: case 1026: *at = address[r->sym] + r->addend; break;  // ABS64, GLOB_DAT, JUMP_SLOT
            default: die("relocation type %u", r->type);
            }
        }
    };
    relocate(rela, rela_n);
    relocate(plt, plt_n);
    logf("%s at %llx, %d symbols, %d imports missing", path.substr(path.rfind('\\') + 1).c_str(), (unsigned long long)m.base, (int)m.symbol_count, missing);
    return m;
}

void load_game(const std::string& path) {
    game = load_library(path);
    modules.push_back(&game);
}

void run_constructors(const Module& m) {
    for (size_t i = 0; i < m.constructor_count; i++) {
        u64 f = ((u64*)m.constructors)[i];
        if (f && f != ~0ull) guest_call(f);
    }
}

u64 game_symbol(const char* name) { return symbol(game, name); }

u64 symbol(const Module& m, const char* name) {
    u32 h = 5381;
    for (const char* p = name; *p; p++) h = h * 33 + (u8)*p;
    u32 buckets = m.gnu_hash[0], first = m.gnu_hash[1], bloom = m.gnu_hash[2];
    const u32* bucket = m.gnu_hash + 4 + bloom * 2;
    const u32* chain = bucket + buckets;
    for (u32 i = bucket[h % buckets]; i >= first && i; i++) {
        u32 c = chain[i - first];
        if ((c | 1) == (h | 1) && !strcmp(m.strings + m.symbols[i].name, name)) return m.base + m.symbols[i].value;
        if (c & 1) break;
    }
    return 0;
}

// Start of the function around an offset in the library, from the table for exceptions: it also has the functions without a name.
static u64 function_start(u64 off) {
    for (int i = 0; i < game.phnum; i++) {
        const Phdr& p = ((Phdr*)game.phdr)[i];
        if (p.type != 0x6474e550) continue;  // PT_GNU_EH_FRAME
        u64 at = game.base + p.vaddr;
        if (*(u32*)at != 0x3b031b01) return 0;  // sorted pairs of offsets from here
        struct Entry { i32 start, info; } *first = (Entry*)(at + 12), *last = first + *(u32*)(at + 8);
        auto e = std::upper_bound(first, last, (i64)off - (i64)p.vaddr, [](i64 x, const Entry& y) { return x < y.start; });
        if (e == first) return 0;
        u64 start = p.vaddr + (i64)e[-1].start;
        u32 size = *(u32*)(at + e[-1].info + 12);  // the part that replaces the server has no entries
        return off - start < size ? start : off & ~0xffull;
    }
    return 0;
}

std::string describe(u64 a) {
    char b[1024];
    if (a < game.base || a >= game.end) {
        const char* import = import_name_at(a);
        __mingw_snprintf(b, sizeof b, "%llx%s%s", (unsigned long long)a, import ? " import " : "", import ? import : "");
        return b;
    }
    static std::unordered_map<u64, u32> names;
    static std::once_flag once;
    std::call_once(once, [] {
        for (u32 i = 1; i < game.symbol_count; i++)
            if (game.symbols[i].shndx && (game.symbols[i].info & 15) == 2) names.emplace(game.symbols[i].value, i);
    });
    u64 off = a - game.base, start = function_start(off);
    auto i = names.find(start);
    if (i == names.end()) {
        __mingw_snprintf(b, sizeof b, "libgame+%llx function_%llx+%llx", (unsigned long long)off, (unsigned long long)start, (unsigned long long)(off - start));
        return b;
    }
    const char* name = game.strings + game.symbols[i->second].name;
    int status = 0;
    char* nice = abi::__cxa_demangle(name, nullptr, nullptr, &status);
    __mingw_snprintf(b, sizeof b, "libgame+%llx %.700s+%llx", (unsigned long long)off, nice ? nice : name, (unsigned long long)(off - start));
    free(nice);
    return b;
}
