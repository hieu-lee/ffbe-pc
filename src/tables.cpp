#include "tables.h"

#include <windows.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>

#include "guest.h"
#include "host.h"
#include "lazy.h"

// ---- packing. Rows of a table have the same columns, so most words are as in the row before or 0. Each step: so many
// words of its own, and so many as those at a distance before.

struct Step { u16 own, same, distance; };

std::vector<u8> pack_block(const u64* words, size_t n) {
    std::vector<u8> r;
    r.reserve(n * 2);
    static thread_local u16 last[8192];  // where a pair of words was seen, from 1
    std::fill_n(last, std::size(last), 0);
    size_t own = 0;
    auto add = [&](size_t end, size_t same, size_t distance) {
        Step step{(u16)(end - own), (u16)same, (u16)distance};
        r.insert(r.end(), (u8*)&step, (u8*)(&step + 1));
        r.insert(r.end(), (u8*)(words + own), (u8*)(words + end));
        own = end + same;
    };
    for (size_t i = 0; i + 1 < n;) {
        u16& seen = last[((words[i] ^ words[i + 1] << 1) * 0x9E3779B97F4A7C15) >> 51];
        size_t from = seen, same = 0;
        seen = (u16)(i + 1);
        if (from)
            while (i + same < n && words[i + same] == words[from - 1 + same]) same++;
        if (same < 2) {
            i++;
            continue;
        }
        add(i, same, i + 1 - from);
        i += same;
    }
    add(n, 0, 0);
    r.shrink_to_fit();
    return r;
}

void unpack_block(const u8* p, u64* to, size_t n) {
    for (const u64* end = to + n; to < end;) {
        Step step;
        memcpy(&step, p, sizeof step);
        memcpy(to, p + sizeof step, step.own * 8u);
        p += sizeof step + step.own * 8u, to += step.own;
        for (const u64* stop = to + step.same; to < stop; to++) *to = to[-step.distance];
    }
}

namespace {

// ---- the memory

constexpr size_t kBlock = 65536, kWords = kBlock / 8;
enum class State : u8 {
    none,     // not used yet
    changing, // may be written
    packing,  // read only, while the other thread packs it
    there,    // read only, and there is a packed copy
    packed,   // only that
};
struct Block {
    std::vector<u8> packed;
    u32 turn = 0;        // of its last entry in `open`; older ones do not count
    double changed = 0;  // when it was given out, taken back or written; the time does not count for new tables
    State state = State::none;
};
struct Area {
    const u64 at;
    const size_t size;
    std::vector<Block> blocks;
    u64 next, committed;
    u64 written;  // up to here all is filled

    Area(u64 at, size_t size) : at(at), size(size), blocks(size / kBlock), next(at), committed(at), written(at) {}
    bool holds(u64 address) const { return address - at < size; }
    size_t block(u64 address) const { return (address - at) / kBlock; }
    void* place(size_t block) const { return (void*)(at + block * kBlock); }

    u64 take(size_t bytes) {
        if (next + bytes > at + size) die("The tables of the game are too large");
        if (next + bytes > committed) {
            u64 more = std::max<u64>(1 << 20, (next + bytes - committed + kBlock - 1) / kBlock * kBlock);
            if (!VirtualAlloc((void*)committed, more, MEM_COMMIT, PAGE_READWRITE)) die("Out of memory");
            for (size_t i = block(committed); i < block(committed + more - 1) + 1; i++) blocks[i].state = State::changing;
            committed += more;
        }
        next += bytes;
        return next - bytes;
    }
};
Area rows(kTablesAt, kTablesSize), copies(kCopiesAt, kCopiesSize);

// So many blocks stay unpacked. But some work reads a whole table again and again, and then all may stay until it is done.
constexpr size_t kFewBlocks = (32 << 20) / kBlock, kAllBlocks = ~0ull;
constexpr size_t kManyFaults = 1000;  // in a second
constexpr double kDone = 5;           // seconds without a fault
constexpr double kOld = 20;           // seconds after which a block that was changed is packed
size_t faults;
double last_fault;
size_t most_open = kAllBlocks;
bool packs;  // see pack_tables
struct Open { Area* area; size_t block; u32 turn; };
std::deque<Open> open;  // those that are `there`; the first one goes first
u32 turns;
std::mutex lock;
std::condition_variable work;

void protect(void* at, DWORD how) {
    DWORD old;
    VirtualProtect(at, kBlock, how, &old);
}

void close_blocks() {
    while (open.size() > most_open) {
        auto [area, i, turn] = open.front();
        open.pop_front();
        if (area->blocks[i].state != State::there || area->blocks[i].turn != turn) continue;
        VirtualFree(area->place(i), kBlock, MEM_DECOMMIT);
        area->blocks[i].state = State::packed;
    }
}

void now_there(Area* area, size_t i) {
    area->blocks[i].state = State::there;
    area->blocks[i].turn = ++turns;
    open.push_back({area, i, turns});
    close_blocks();
}

void pack_blocks() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    std::unique_lock l(lock);
    for (;; work.wait_for(l, std::chrono::seconds(1))) {
        double now = seconds();
        for (Area* area : {&rows, &copies})
            for (size_t i = 0; i < area->block(area->written); i++) {
                Block& b = area->blocks[i];
                if (b.state != State::changing || now - b.changed < (b.changed ? kOld : 0)) continue;
                b.state = State::packing;
                protect(area->place(i), PAGE_READONLY);  // who writes now comes to table_fault
                l.unlock();
                auto packed = pack_block((u64*)area->place(i), kWords);
                l.lock();
                if (b.state != State::packing) continue;
                b.packed = std::move(packed);
                now_there(area, i);
            }
        if (packs && most_open > kFewBlocks && now - last_fault > kDone) most_open = kFewBlocks, close_blocks();
    }
}

// ---- the files

struct Table {
    std::string text;
    size_t at = 0;
    std::vector<u8> values;     // of the rows, whose lists are in our memory; until the file is read
    const u8* again = nullptr;  // the same in our memory, once it is
    size_t row = 0;

    std::string_view next() {  // without the space around it; empty at the end
        while (at < text.size()) {
            size_t end = std::min(text.find('\n', at), text.size());
            std::string_view line(text.data() + at, end - at);
            size_t from = line.find_first_not_of(" \t\r");
            at = end + 1;
            if (from != line.npos) return line.substr(from, line.find_last_not_of(" \t\r") + 1 - from);
        }
        return {};
    }
};
std::unordered_map<std::string, Table> tables;  // the texts are only there while a file is read
Table* now;

}

bool use_table_memory() {
    static const bool ours = VirtualAlloc((void*)kTablesAt, kTablesSize + kCopiesSize, MEM_RESERVE, PAGE_READWRITE) != nullptr;
    static std::once_flag once;
    if (ours) std::call_once(once, [] { std::thread(pack_blocks).detach(); });
    return ours;
}

void table_opened(const char* path) {
    if (!strstr(path, "/mst_decoded/")) return;
    if (now) now->text = {};
    now = nullptr;
    std::string text;
    if (!use_table_memory() || !read_file(host_path(path), text)) return;
    now = &tables[path];
    now->text = std::move(text);
    now->at = now->row = 0;
    now->values.clear();
}

bool table_row(std::string_view text, void* value, size_t size) {
    if (!now) return false;
    if (now->next() != text) {
        now->text = {};
        now = nullptr;
        return false;
    }
    if (now->again) memcpy(value, now->again + now->row++ * size, size);
    return true;
}

void table_row_done(const void* value, size_t size) {
    now->values.insert(now->values.end(), (u8*)value, (u8*)value + size);
    if (now->text.find_first_not_of(" \t\r\n", now->at) == now->text.npos) {
        now->again = (u8*)memcpy(table_memory(now->values.size()), now->values.data(), now->values.size());
        now->values = {};
    }
}

void* table_memory(size_t size) {
    std::lock_guard l(lock);
    return (void*)rows.take((size + 15) & ~(size_t)15);
}

void table_memory_written() {
    std::lock_guard l(lock);
    if (rows.block(rows.next) > rows.block(rows.written)) work.notify_one();
    rows.written = rows.next;
}

// Each copy has its size before it. What was given back waits for one of the same size. While the lock is held nobody may
// look into this memory: table_fault would wait for the lock, too.
static std::vector<u64> spare_copies[4096];                 // by the size / 16
static std::unordered_multimap<size_t, u64> large_spare_copies;

void* copy_memory(size_t size) {
    size = (size + 15) & ~(size_t)15;
    std::unique_lock l(lock);
    u64 at = 0;
    if (size / 16 >= std::size(spare_copies)) {
        if (auto i = large_spare_copies.find(size); i != large_spare_copies.end()) at = i->second, large_spare_copies.erase(i);
    } else if (auto& spare = spare_copies[size / 16]; !spare.empty()) at = spare.back(), spare.pop_back();
    if (!at) {
        at = copies.take(size + 16) + 16;
        copies.written = copies.next;
    }
    double now = seconds();
    for (size_t i = copies.block(at - 16); i <= copies.block(at + size - 1); i++) copies.blocks[i].changed = now;
    l.unlock();
    *(size_t*)(at - 16) = size;
    return (void*)at;
}

void copy_free(void* p) {
    size_t size = ((size_t*)p)[-2];
    std::lock_guard l(lock);
    if (size / 16 >= std::size(spare_copies)) large_spare_copies.emplace(size, (u64)p);
    else spare_copies[size / 16].push_back((u64)p);
    copies.blocks[copies.block((u64)p)].changed = seconds();
}

void pack_tables() {
    std::lock_guard l(lock);
    packs = true;
    most_open = kFewBlocks;
    close_blocks();
}

std::string table_report() {
    std::lock_guard l(lock);
    std::string r;
    for (Area* area : {&rows, &copies}) {
        size_t packed = 0, there = 0, changing = 0;
        for (auto& b : area->blocks) packed += b.packed.size(), there += b.state == State::there, changing += b.state == State::changing || b.state == State::packing;
        r += std::string(area == &rows ? "  tables: " : "  copies: ") + std::to_string((area->next - area->at) >> 20) + " MB, packed " + std::to_string(packed >> 20) + " MB, there again " +
             std::to_string(there * kBlock >> 20) + " MB, not packed " + std::to_string(changing * kBlock >> 20) + " MB\n";
    }
    return r + "  unpacked " + std::to_string(faults) + " times\n";
}

size_t table_rest(const void* p) {
    std::lock_guard l(lock);
    return ((u64)p < kCopiesAt ? rows : copies).next - (u64)p;
}

// The block can be read before it is filled. That is fine: the server does all its work under one mutex of its own, so no
// other thread of the game looks at the tables meanwhile.
bool table_fault(u64 address, bool write) {
    Area* area = rows.holds(address) ? &rows : copies.holds(address) ? &copies : nullptr;
    if (!area) return false;
    std::lock_guard l(lock);
    if (address >= area->committed) return false;
    size_t i = area->block(address);
    Block& b = area->blocks[i];
    if (b.state == State::packed) {
        if (!VirtualAlloc(area->place(i), kBlock, MEM_COMMIT, PAGE_READWRITE)) return false;
        unpack_block(b.packed.data(), (u64*)area->place(i), kWords);
        protect(area->place(i), PAGE_READONLY);
        static double since;
        static size_t before;
        last_fault = seconds();
        if (last_fault - since > 1) since = last_fault, before = faults;
        if (++faults - before > kManyFaults) most_open = kAllBlocks;
        now_there(area, i);  // it is the last one in `open`, so it stays
    }
    if (write && b.state != State::changing) {
        protect(area->place(i), PAGE_READWRITE);
        b.state = State::changing;
        b.changed = seconds();
        b.packed = {};
    }
    return true;
}
