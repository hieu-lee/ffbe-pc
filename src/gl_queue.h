// OpenGL runs in a thread of its own. The game only writes down what it wants, so it never waits for the driver,
// except where it asks for something that is not known.
#pragma once
#include <mimalloc.h>

#include <atomic>
#include <cstdint>
#include <cstring>
#include <new>
#include <optional>
#include <type_traits>
#include <utility>

struct SDL_Window;
void gl_start_frames(SDL_Window* window);  // moves the context to the OpenGL thread unless checking shortcuts
void gl_restore_window();  // renews the binding on the thread that owns it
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

// New names of OpenGL objects, made in advance: the game would have to wait for all that is in the queue each time.
template <int kNames, void (*make)(uint32_t*)> uint32_t gl_new_name() {
    struct Names { uint32_t all[kNames]; int left = 0; bool asked = false; std::atomic<bool> there = false; };
    static Names now, next;
    static Names *names = &now, *spare = &next;
    auto ask = [] {
        spare->asked = true;
        gl_do([n = spare] { make(n->all), n->there = true; });
    };
    if (!names->left) {
        if (!spare->asked) ask();
        if (!spare->there) gl_finish();
        std::swap(names, spare);
        names->left = kNames;
        spare->asked = spare->there = false;
    }
    if (names->left < kNames / 2 && !spare->asked) ask();
    return names->all[--names->left];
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
