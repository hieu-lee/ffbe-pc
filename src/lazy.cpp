#include "lazy.h"

#include <mimalloc.h>
#include <windows.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <mutex>
#include <utility>

#include "host.h"
#include "tables.h"

namespace {

struct Piece {
    size_t size;
    std::shared_ptr<const Fill> fill;  // null once it is filled
};
constexpr size_t kStep = 65536;
std::map<uint64_t, Piece> pieces;
std::mutex lock;

size_t room_of(size_t size) { return (size + kStep - 1) / kStep * kStep; }

}

void* lazy_memory(size_t size, Fill fill) {
    std::lock_guard l(lock);
    static const bool ours = VirtualAlloc((void*)kLazyAt, kPicturesSize, MEM_RESERVE, PAGE_READWRITE) != nullptr;
    static uint64_t next = kLazyAt;  // always behind the last one, so that an address does not come back soon
    size_t room = room_of(size);
    for (size_t tries = 0; ours && tries < pieces.size() + 2; tries++) {
        if (next + room > kLazyAt + kPicturesSize) next = kLazyAt;
        auto i = pieces.lower_bound(next);
        if (i == pieces.end() || i->first >= next + room) {
            uint64_t at = std::exchange(next, next + room);
            pieces[at] = {size, std::make_shared<const Fill>(std::move(fill))};
            return (void*)at;
        }
        next = i->first + room_of(i->second.size);
    }
    return nullptr;
}

void lazy_free(void* p) {
    if ((uint64_t)p >= kCopiesAt) return copy_free(p);
    if ((uint64_t)p >= kTablesAt) return;  // those stay
    std::lock_guard l(lock);
    auto i = pieces.find((uint64_t)p);
    if (i == pieces.end()) return;
    if (!i->second.fill) VirtualFree(p, i->second.size, MEM_DECOMMIT);
    pieces.erase(i);
}

void* lazy_realloc(void* p, size_t size) {
    size_t old = 0;
    if ((uint64_t)p >= kTablesAt) old = table_rest(p);
    else {
        std::lock_guard l(lock);
        if (auto i = pieces.find((uint64_t)p); i != pieces.end()) old = i->second.size;
    }
    void* to = mi_malloc(size);
    memcpy(to, p, std::min(size, old));
    lazy_free(p);
    return to;
}

std::shared_ptr<const Fill> lazy_source(const void* p, size_t size) {
    std::lock_guard l(lock);
    auto i = pieces.find((uint64_t)p);
    return i != pieces.end() && i->second.size == size ? i->second.fill : nullptr;
}

// A picture belongs to one thread at a time, so nobody else reads it while it is filled.
bool lazy_fault(uint64_t address) {
    if (address - kLazyAt >= kPicturesSize) return false;
    std::lock_guard l(lock);
    auto i = pieces.upper_bound(address);
    if (i == pieces.begin()) return false;
    auto& [at, piece] = *--i;
    if (address - at >= piece.size) return false;
    if (!piece.fill) return true;  // another thread was first
    if (!VirtualAlloc((void*)at, piece.size, MEM_COMMIT, PAGE_READWRITE)) return false;
    (*piece.fill)((void*)at);
    piece.fill = nullptr;
    return true;
}
