// Memory as the game takes it with malloc, and its std::string (libc++).
#pragma once
#include <mimalloc.h>

#include <algorithm>
#include <cstring>
#include <string_view>

#include "guest.h"
#include "lazy.h"

extern bool trace_memory;  // see leaks.cpp
void note_memory(void* p, u64 size);
void forget_memory(void* p);

inline void* guest_malloc(u64 size) {
    void* p = mi_malloc(size);
    if (trace_memory) note_memory(p, size);
    return p;
}
inline void guest_free(void* p) {
    if (is_lazy(p)) return lazy_free(p);
    if (trace_memory) forget_memory(p);
    mi_free(p);
}

struct String {
    union {
        struct { u64 capacity; u64 size; char* data; } large;  // the lowest bit of the capacity is set
        struct { u8 twice_size; char data[23]; } small;
    };
    bool is_large() const { return small.twice_size & 1; }
    std::string_view view() const { return is_large() ? std::string_view(large.data, large.size) : std::string_view(small.data, small.twice_size >> 1); }
    void set(std::string_view s) {  // the string has no memory yet
        char* to = small.data;
        if (s.size() <= 22) small.twice_size = (u8)(s.size() * 2);
        else {
            u64 capacity = (s.size() + 16) & ~15ull;
            to = (char*)guest_malloc(capacity);
            large = {capacity | 1, s.size(), to};
        }
        memcpy(to, s.data(), s.size());
        to[s.size()] = 0;
    }
    void free() {
        if (is_large()) guest_free(large.data);
    }
    void append(std::string_view s) {
        size_t n = view().size(), room = is_large() ? (large.capacity & ~1ull) - 1 : 22;
        if (n + s.size() > room) {
            u64 capacity = (std::max(room * 2, n + s.size()) + 16) & ~15ull;
            char* to = (char*)guest_malloc(capacity);
            memcpy(to, view().data(), n);
            free();
            large = {capacity | 1, n, to};
        }
        char* to = is_large() ? large.data : small.data;
        memcpy(to + n, s.data(), s.size());
        to[n + s.size()] = 0;
        if (is_large()) large.size = n + s.size();
        else small.twice_size = (u8)((n + s.size()) * 2);
    }
    void replace(std::string_view s) {  // keeps its memory when that is enough
        u64 capacity = is_large() ? (large.capacity & ~1ull) - 1 : 22;
        if (s.size() > capacity) {
            free();
            set(s);
            return;
        }
        char* to = is_large() ? large.data : small.data;
        memmove(to, s.data(), s.size());
        to[s.size()] = 0;
        if (is_large()) large.size = s.size();
        else small.twice_size = (u8)(s.size() * 2);
    }
};
static_assert(sizeof(String) == 24);
