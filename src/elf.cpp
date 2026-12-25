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

static const Sym* find_symbol(const Module& m, const char* name) {
    u32 h = 5381;
    for (const char* p = name; *p; p++) h = h * 33 + (u8)*p;
    u32 buckets = m.gnu_hash[0], first = m.gnu_hash[1], bloom = m.gnu_hash[2];
    const u32* bucket = m.gnu_hash + 4 + bloom * 2;
    const u32* chain = bucket + buckets;
    for (u32 i = bucket[h % buckets]; i >= first && i; i++) {
        u32 c = chain[i - first];
        if ((c | 1) == (h | 1) && !strcmp(m.strings + m.symbols[i].name, name)) return &m.symbols[i];
        if (c & 1) break;
    }
    return nullptr;
}
u64 symbol(const Module& m, const char* name) {
    const Sym* s = find_symbol(m, name);
    return s ? m.base + s->value : 0;
}

// Each version of the Exvius Offline project is the last official library with its own part behind it; calls and symbols
// lead from the one into the other. So what we know of the inside of the official part holds for all of them.
void check_game() {
    static constexpr u64 kFrom = 0x30e0728, kTo = 0x361ff58, kHash = 0x04b3ab9ed8e7177d;  // constants and the table of functions
    if (game.end - game.base < kTo || hash((void*)(game.base + kFrom), kTo - kFrom, 0) != kHash) die("This is another game library than the one that this program knows.");
}

u64 known_function(const char* name, u64 code) {
    const Sym* s = find_symbol(game, name);
    if (s && hash((void*)(game.base + s->value), s->size, 0) == code) return game.base + s->value;
    logf("this version of the game has another %s", name);
    return 0;
}

// The code without what depends on its place and on that of others: targets of calls, addresses of data.
static u64 hash_of_moved_code(const u32* code, size_t n) {
    std::vector<u32> words(code, code + n);
    size_t page[32] = {};  // where a register got the address of a page, from 1
    for (size_t i = 0; i < n; i++) {
        u32& w = words[i];
        size_t from = page[w >> 5 & 31];
        if ((w & 0x7c000000) == 0x14000000) {  // b, bl
            i64 to = (i64)i + ((i32)(w << 6) >> 6);
            if (to < 0 || to >= (i64)n) w &= 0xfc000000;
        } else if ((w & 0x1f000000) == 0x10000000) page[w & 31] = i + 1, w &= 0x9f00001f;  // adr, adrp
        else if (from && i + 1 - from < 16 && ((w & 0xffc00000) == 0x91000000 || (w & 0x3b000000) == 0x39000000)) w &= ~(0xfffu << 10);  // add, ldr, str
    }
    return hash(words.data(), n * 4, 0);
}

u64 moved_function(u64 last_place, u64 starts_with, size_t size, u64 code) {
    auto is = [&](u64 at) { return *(u64*)at == starts_with && hash_of_moved_code((u32*)at, size / 4) == code; };
    if (game.base + last_place + size <= game.end && is(game.base + last_place)) return game.base + last_place;
    for (int i = 0; i < game.phnum; i++) {
        const Phdr& p = ((Phdr*)game.phdr)[i];
        if (p.type != 1 || !(p.flags & 1)) continue;
        for (u64 at = game.base + p.vaddr, end = at + p.filesz; at + size <= end; at += 4)
            if (is(at)) return at;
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
