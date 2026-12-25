// OpenGL runs in a thread of its own. The game only writes down what it wants, so it never waits for the driver,
// except where it asks for something that is not known.
#pragma once
#include <mimalloc.h>

#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>

struct SDL_Window;
void gl_start_thread(SDL_Window* window);  // takes the OpenGL context of this thread. Before it, everything runs at once.
void gl_finish();    // waits until everything is done
void gl_end_frame(bool show);  // shows it; waits while the frame before is not done
double gl_shown();    // when the last frame was given to Windows, in seconds()
double gl_drawing();  // how long the graphics chip then still works on it: 9 of 10 frames need no longer

namespace gl_queue {
extern bool threaded;
void* room(void (*run)(void*), size_t size);  // for the data of a command, in the order of the calls
void note_large(size_t size);                  // memory that waits outside of the queue
}

template <class F> void gl_do(F f) {
    static_assert(std::is_trivially_copyable_v<F> && std::is_trivially_destructible_v<F>);
    if (!gl_queue::threaded) return (void)f();
    new (gl_queue::room([](void* p) { (*(F*)p)(); }, sizeof(F))) F(f);
}

// f gets a copy of the data, or nullptr.
template <class F> void gl_do_with(const void* data, size_t size, F f) {
    if (!gl_queue::threaded || !data) return gl_do([=] { f(data); });
    if (size > 4096) {
        void* copy = mi_malloc(size);
        memcpy(copy, data, size);
        gl_queue::note_large(size);
        return gl_do([=] { f((const void*)copy), mi_free(copy); });
    }
    constexpr size_t start = (sizeof(F) + 15) & ~15;
    static_assert(std::is_trivially_copyable_v<F> && std::is_trivially_destructible_v<F>);
    void* p = gl_queue::room([](void* p) { (*(F*)p)((const void*)((uint8_t*)p + start)); }, start + size);
    new (p) F(f);
    memcpy((uint8_t*)p + start, data, size);
}

template <class F> auto gl_ask(F f) {
    if (!gl_queue::threaded) return f();
    if constexpr (std::is_void_v<decltype(f())>) {
        gl_do([&f] { f(); });
        gl_finish();
    } else {
        std::optional<decltype(f())> result;
        gl_do([&] { result = f(); });
        gl_finish();
        return *result;
    }
}
