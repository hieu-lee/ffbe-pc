// With --leaks: which parts of the game take memory and never give it back. Each block that the game asks for is
// written down with the functions that called for it.
#include <mimalloc.h>

#include <algorithm>
#include <array>
#include <mutex>
#include <unordered_map>

#include "guest.h"
#include "host.h"
#include "lazy.h"
#include "profile.h"

bool trace_memory;

namespace {

constexpr int kDepth = 14;
using Stack = std::array<u64, kDepth>;
struct Block { u32 stack, time; u64 size; };

std::mutex lock;
std::unordered_map<u64, u32> stack_numbers;  // by hash
std::vector<Stack> stacks;
std::unordered_map<void*, Block> blocks;
u32 now;  // how often `leaks mark` was given

u32 stack_of(Cpu& c) {
    Stack s{c.r[30]};
    u64 low = (u64)c.stack, high = low + c.stack_size, fp = c.r[29];
    for (int i = 1; i < kDepth && fp > low && fp < high - 16 && !(fp & 7); fp = *(u64*)fp) {
        s[i++] = *(u64*)(fp + 8);
        if (*(u64*)fp <= fp) break;
    }
    auto [i, first] = stack_numbers.try_emplace(hash(s.data(), sizeof s, 0), (u32)stacks.size());
    if (first) stacks.push_back(s);
    return i->second;
}

void* note(Cpu& c, void* p, u64 size) {
    std::lock_guard l(lock);
    if (p) blocks[p] = {stack_of(c), now, size};
    return p;
}
void forget(void* p) {
    std::lock_guard l(lock);
    blocks.erase(p);
}

}

void note_memory(void* p, u64 size) { note(cpu(), p, size); }
void forget_memory(void* p) { forget(p); }

void trace_memory_calls() {
    bind_raw("malloc", [](Cpu& c) { c.r[0] = (u64)note(c, mi_malloc(c.r[0]), c.r[0]); });
    bind_raw("calloc", [](Cpu& c) { c.r[0] = (u64)note(c, mi_calloc(c.r[0], c.r[1]), c.r[0] * c.r[1]); });
    bind_raw("free", [](Cpu& c) { forget((void*)c.r[0]), is_lazy((void*)c.r[0]) ? lazy_free((void*)c.r[0]) : mi_free((void*)c.r[0]); });
    bind_raw("realloc", [](Cpu& c) {
        forget((void*)c.r[0]);
        c.r[0] = (u64)note(c, is_lazy((void*)c.r[0]) ? lazy_realloc((void*)c.r[0], c.r[1]) : mi_realloc((void*)c.r[0], c.r[1]), c.r[1]);
    });
}

void mark_leaks() { std::lock_guard l(lock); now++; }

// What was taken between the last two marks and is still there; or everything.
std::string leak_report(bool all_blocks) {
    std::lock_guard l(lock);
    struct Sum { u64 size = 0, count = 0; };
    std::unordered_map<u32, Sum> sums;
    Sum all;
    for (auto& [p, b] : blocks) {
        if (!all_blocks && b.time + 1 != now) continue;
        if (!mi_is_in_heap_region(p)) continue;
        Sum& s = sums[b.stack];
        s.size += b.size, s.count++;
        all.size += b.size, all.count++;
    }
    std::vector<std::pair<u32, Sum>> v(sums.begin(), sums.end());
    std::sort(v.begin(), v.end(), [](auto& a, auto& b) { return a.second.size > b.second.size; });
    std::string r = std::to_string(all.size) + " bytes in " + std::to_string(all.count) + " blocks\n";
    for (size_t i = 0; i < v.size() && i < 400; i++) {
        r += std::to_string(v[i].second.size) + " bytes in " + std::to_string(v[i].second.count) + ":";
        for (u64 a : stacks[v[i].first])
            if (a) r += " " + describe(a - 4);
        r += "\n";
    }
    return r;
}
