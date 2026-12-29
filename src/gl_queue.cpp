#include "gl_queue.h"

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <iterator>
#include <thread>
#include <vector>

#include <SDL.h>

#include "gl_driver.h"
#include "guest.h"
#include "host.h"

bool gl_queue::threaded;

namespace {

struct Command {
    void (*run)(void*);
    size_t size;  // with this head
};
static_assert(sizeof(Command) == 16);

constexpr size_t kChunk = 256 << 10;
struct Chunk {
    size_t used = 0;
    alignas(16) uint8_t data[kChunk];
};

SRWLOCK lock = SRWLOCK_INIT;  // for everything here
CONDITION_VARIABLE work = CONDITION_VARIABLE_INIT, done = CONDITION_VARIABLE_INIT;
std::vector<Chunk*> waiting, spare;
u64 given, finished;  // chunks
std::atomic<bool> idle;

Chunk* current;  // of the game thread
size_t large;    // bytes of this frame in memory of their own
u64 last_frame;  // where it ended, in chunks

SDL_Window* window;
SDL_GLContext context;
std::atomic<double> shown, drawing;

void run(Chunk* c) {
    for (size_t at = 0; at < c->used;) {
        auto* command = (Command*)(c->data + at);
        command->run(command + 1);
        at += command->size;
    }
    c->used = 0;
}

void thread() {
    SetThreadDescription(GetCurrentThread(), L"OpenGL");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);  // like the game thread
    if (SDL_GL_MakeCurrent(window, context)) die("The OpenGL thread cannot start: %s", SDL_GetError());
    std::vector<Chunk*> now;
    for (;;) {
        AcquireSRWLockExclusive(&lock);
        for (Chunk* c : now) spare.push_back(c);
        finished += now.size();
        if (!now.empty()) WakeConditionVariable(&done);
        idle = true;
        while (waiting.empty()) SleepConditionVariableSRW(&work, &lock, INFINITE, 0);
        idle = false;
        now.clear();
        std::swap(now, waiting);
        ReleaseSRWLockExclusive(&lock);
        for (Chunk* c : now) run(c);
    }
}

void submit() {
    if (!current->used) return;
    AcquireSRWLockExclusive(&lock);
    waiting.push_back(current);
    given++;
    if (spare.empty()) current = new Chunk;
    else current = spare.back(), spare.pop_back();
    ReleaseSRWLockExclusive(&lock);
    WakeConditionVariable(&work);
}

void wait_for(u64 chunks) {
    AcquireSRWLockExclusive(&lock);
    while (finished < chunks) SleepConditionVariableSRW(&done, &lock, INFINITE, 0);
    ReleaseSRWLockExclusive(&lock);
}

}

void* gl_queue::room(void (*f)(void*), size_t size) {
    size = (sizeof(Command) + size + 15) & ~(size_t)15;
    if (current->used + size > kChunk || (current->used > 16384 && idle.load(std::memory_order_relaxed))) submit();
    auto* command = (Command*)(current->data + current->used);
    current->used += size;
    *command = {f, size};
    return command + 1;
}

void gl_queue::note_large(size_t size) {
    large += size;
    if (large > 256 << 20) gl_finish();  // a page has up to 150 MB of pictures
}

void gl_start_frames(SDL_Window* w) {
    window = w;
    context = SDL_GL_GetCurrentContext();
    if (check_shortcuts) return;
    current = new Chunk;
    SDL_GL_MakeCurrent(window, nullptr);
    std::thread(thread).detach();
    gl_queue::threaded = true;
}

void gl_finish() {
    if (!gl_queue::threaded) return;
    submit();
    wait_for(given);
    large = 0;
}

double gl_shown() { return shown; }
double gl_drawing() { return drawing; }

// SDL skips MakeCurrent for the same pair. Detach first so the driver renews
// the window binding even if its size did not change while it was away.
static void rebind_window() {
    if (SDL_GL_MakeCurrent(window, nullptr)) logf("OpenGL detach: %s", SDL_GetError());
    if (SDL_GL_MakeCurrent(window, context)) {
        logf("OpenGL reattach: %s", SDL_GetError());
        SDL_Delay(50);
        if (SDL_GL_MakeCurrent(window, context)) die("Cannot resume OpenGL: %s", SDL_GetError());
    }
    SDL_GL_SetSwapInterval(0);
}

void gl_restore_window() {
    gl_do(rebind_window);
}

static void show_frame() {
    static double times[32];
    static unsigned frames;
    static double retry;
    SDL_ClearError();  // SDL2's SwapWindow returns void, including when SwapBuffers fails
    SDL_GL_SwapWindow(window);
    if (*SDL_GetError()) {
        if (seconds() >= retry) {
            logf("OpenGL swap failed: %s", SDL_GetError());
            rebind_window();
            retry = seconds() + 1;
        }
        return;
    }
    if (retry) logf("OpenGL swaps resumed"), retry = 0;
    shown = seconds();
    if (frames++ % 4) return;  // to wait for the graphics chip each time would cost speed in heavy battles
    real::glFinish();
    times[frames / 4 % 32] = seconds() - shown;
    double sorted[32];
    std::copy(std::begin(times), std::end(times), sorted);
    std::nth_element(sorted, sorted + 28, std::end(sorted));
    drawing = sorted[28];
}

void gl_end_frame(bool show) {
    if (show) gl_do(show_frame);
    if (!gl_queue::threaded) return;
    submit();
    wait_for(last_frame);
    last_frame = given;
    large = 0;  // only this frame still waits
}
