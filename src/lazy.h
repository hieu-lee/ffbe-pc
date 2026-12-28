// Memory that is only filled when somebody reads it. A page brings up to 150 MB of pictures, and the game hands most of
// them to OpenGL without a look at them: those never take memory, and the OpenGL thread unpacks them.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>

using Fill = std::function<void(void* to)>;
void* lazy_memory(size_t size, Fill fill);  // null when there is no room
void lazy_free(void* p);
void* lazy_realloc(void* p, size_t size);  // the new one is as malloc gives it
// How to fill it, for the whole of one that nobody has read or changed yet; or null.
std::shared_ptr<const Fill> lazy_source(const void* p, size_t size);
bool lazy_fault(uint64_t address);  // for the handler of exceptions: is it such memory? Then it is there now.

// Only addresses: pictures, and behind them the tables (tables.h).
inline constexpr uint64_t kLazyAt = 0x100000000000, kPicturesSize = 64ull << 30, kTablesAt = kLazyAt + kPicturesSize, kTablesSize = 2ull << 30,
                          kCopiesAt = kTablesAt + kTablesSize, kCopiesSize = 2ull << 30;
inline bool is_lazy(const void* p) { return (uint64_t)p - kLazyAt < kPicturesSize + kTablesSize + kCopiesSize; }  // of any kind
