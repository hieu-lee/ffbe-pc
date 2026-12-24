#include "gl.h"

#include <map>
#include <set>

#include "app.h"
#include "gl_driver.h"
#include "guest.h"
#include "host.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_WINDOWS_UTF8
#include <stb_image_write.h>

View view;
static GLuint offscreen;  // stands for the window when that is hidden
static int framebuffer, viewport[4], scissor[4];
static float background[4];  // glClearColor of the game

// Rectangles on the screen go through the scale of the window, those of textures do not.
static void place(const int r[4], void (*f)(int, int, int, int)) {
    if (framebuffer) { f(r[0], r[1], r[2], r[3]); return; }
    auto x = [](int v) { return (int)((int64_t)v * view.width / screen_width); };
    auto y = [](int v) { return (int)((int64_t)v * view.height / screen_height); };
    f(view.x + x(r[0]), view.y + y(r[1]), x(r[0] + r[2]) - x(r[0]), y(r[1] + r[3]) - y(r[1]));
}

void gl_set_window(int width, int height) {
    int w = width, h = (int)((int64_t)width * screen_height / screen_width);
    if (h > height) h = height, w = (int)((int64_t)height * screen_width / screen_height);
    view = {(width - w) / 2, (height - h) / 2, w, h};
    logf("window %d x %d, picture %d x %d", width, height, w, h);
    if (!framebuffer) {
        place(viewport, driver::glViewport);
        place(scissor, driver::glScissor);
    }
}

void gl_begin_frame() {
    if (!view.x && !view.y) return;
    // The bars beside the picture.
    bool cut = gl_enabled(GL_SCISSOR_TEST);
    if (cut) driver::glDisable(GL_SCISSOR_TEST);
    driver::glClearColor(0, 0, 0, 1);
    driver::glClear(GL_COLOR_BUFFER_BIT);
    driver::glClearColor(background[0], background[1], background[2], background[3]);
    if (cut) driver::glEnable(GL_SCISSOR_TEST);
}

bool gl_capture(std::vector<uint8_t>& rgb, int& width, int& height) {
    width = view.width;
    height = view.height;
    std::vector<uint8_t> p((size_t)width * height * 4);
    gl_ask([&] {
        if (framebuffer) real::glBindFramebuffer(GL_FRAMEBUFFER, offscreen);
        real::glPixelStorei(GL_PACK_ALIGNMENT, 4);
        real::glReadPixels(view.x, view.y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
        if (framebuffer) real::glBindFramebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer);
    });
    rgb.resize((size_t)width * height * 3);
    for (int y = 0; y < height; y++)
        for (int x = 0; x < width; x++) memcpy(&rgb[((size_t)y * width + x) * 3], &p[((size_t)(height - 1 - y) * width + x) * 4], 3);
    return true;
}

bool save_png(const std::wstring& path) {
    std::vector<uint8_t> rgb;
    int w, h;
    gl_capture(rgb, w, h);
    stbi_write_png_compression_level = 4;
    return stbi_write_png(narrow(path).c_str(), w, h, 3, rgb.data(), w * 3) != 0;
}

// Hidden windows have no pixels of their own, so the picture goes to a framebuffer object.
static void make_offscreen() {
    GLuint texture, depth;
    real::glGenTextures(1, &texture);
    real::glBindTexture(GL_TEXTURE_2D, texture);
    real::glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, screen_width, screen_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    real::glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    real::glGenRenderbuffers(1, &depth);
    real::glBindRenderbuffer(GL_RENDERBUFFER, depth);
    real::glRenderbufferStorage(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8 */, screen_width, screen_height);
    real::glGenFramebuffers(1, &offscreen);
    real::glBindFramebuffer(GL_FRAMEBUFFER, offscreen);
    real::glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    real::glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    real::glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    u32 status = real::glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) die("The hidden screen cannot be made (%x)", status);
    real::glBindTexture(GL_TEXTURE_2D, 0);  // as gl_state.cpp believes
}

// New names, some of them in advance.
template <auto* F> static void new_names(int n, GLuint* out) {
    static GLuint names[256];
    static int left;
    for (int i = 0; i < n; i++) {
        if (!left) gl_ask([] { (*F)(256, names); }), left = 256;
        out[i] = names[--left];
    }
}

// glUniform4fv and others: count times so many numbers.
template <int size, class T, void(GL_APIENTRY** F)(int, int, const T*)> static void numbers(int place, int count, const T* x) {
    gl_do_with(x, (size_t)(count * size) * 4, [=](const void* copy) { (*F)(place, count, (const T*)copy); });
}
template <int size, void(GL_APIENTRY** F)(int, int, u8, const float*)> static void matrices(int place, int count, u8 turned, const float* x) {
    gl_do_with(x, (size_t)(count * size) * 4, [=](const void* copy) { (*F)(place, count, turned, (const float*)copy); });
}

static int row_step = 4;  // GL_UNPACK_ALIGNMENT
// In bytes, or 0 when we do not know the format.
static size_t picture_size(int width, int height, u32 format, u32 type) {
    int pixel = type != GL_UNSIGNED_BYTE       ? 2
                : format == GL_RGBA            ? 4
                : format == GL_RGB             ? 3
                : format == GL_LUMINANCE_ALPHA ? 2
                                             : 1;
    if ((type != GL_UNSIGNED_BYTE && type != GL_UNSIGNED_SHORT_5_6_5 && type != GL_UNSIGNED_SHORT_4_4_4_4 && type != GL_UNSIGNED_SHORT_5_5_5_1) ||
        (pixel == 1 && format != GL_ALPHA && format != GL_LUMINANCE))
        return 0;
    if (width <= 0 || height <= 0) return 0;
    size_t row = (size_t)width * (size_t)pixel;
    return (row + (size_t)row_step - 1) / (size_t)row_step * (size_t)row_step * (size_t)(height - 1) + row;
}

static void init_uniforms() {
    bind("glUniform1fv", numbers<1, float, &real::glUniform1fv>);
    bind("glUniform2fv", numbers<2, float, &real::glUniform2fv>);
    bind("glUniform3fv", numbers<3, float, &real::glUniform3fv>);
    bind("glUniform4fv", numbers<4, float, &real::glUniform4fv>);
    bind("glUniform2iv", numbers<2, int, &real::glUniform2iv>);
    bind("glUniform3iv", numbers<3, int, &real::glUniform3iv>);
    bind("glUniform4iv", numbers<4, int, &real::glUniform4iv>);
    bind("glUniformMatrix2fv", matrices<4, &real::glUniformMatrix2fv>);
    bind("glUniformMatrix3fv", matrices<9, &real::glUniformMatrix3fv>);
    bind("glUniformMatrix4fv", matrices<16, &real::glUniformMatrix4fv>);
}

static void init_framebuffers() {
    static std::set<int> complete;  // framebuffers, since something of them was changed
    bind("glBindFramebuffer", +[](u32 target, u32 f) {
        if (f == (u32)framebuffer) return;
        driver::glBindFramebuffer(target, f ? f : offscreen);
        bool changed = !f != !framebuffer;
        framebuffer = (int)f;
        if (changed) place(viewport, driver::glViewport), place(scissor, driver::glScissor);
    });
    bind("glDeleteFramebuffers", +[](int n, const GLuint* names) {
        driver::glDeleteFramebuffers(n, names);
        for (int i = 0; i < n; i++) {
            complete.erase((int)names[i]);
            if (names[i] && (int)names[i] == framebuffer) driver::glBindFramebuffer(GL_FRAMEBUFFER, offscreen), framebuffer = 0;
        }
    });
    bind("glFramebufferTexture2D", +[](u32 target, u32 part, u32 kind, u32 texture, int level) {
        complete.erase(framebuffer);
        driver::glFramebufferTexture2D(target, part, kind, texture, level);
    });
    bind("glFramebufferRenderbuffer", +[](u32 target, u32 part, u32 kind, u32 name) {
        complete.erase(framebuffer);
        driver::glFramebufferRenderbuffer(target, part, kind, name);
    });
    bind("glCheckFramebufferStatus", +[](u32 target) -> u32 {
        if (complete.contains(framebuffer)) return GL_FRAMEBUFFER_COMPLETE;
        u32 status = driver::glCheckFramebufferStatus(target);
        if (status == GL_FRAMEBUFFER_COMPLETE) complete.insert(framebuffer);
        return status;
    });
    bind("glClearColor", +[](float r, float g, float b, float a) {
        driver::glClearColor(r, g, b, a);
        float x[4] = {r, g, b, a};
        memcpy(background, x, sizeof x);
    });
    bind("glViewport", +[](int x, int y, int w, int h) { int r[4] = {x, y, w, h}; memcpy(viewport, r, sizeof r); place(r, driver::glViewport); });
    bind("glScissor", +[](int x, int y, int w, int h) { int r[4] = {x, y, w, h}; memcpy(scissor, r, sizeof r); place(r, driver::glScissor); });
    bind("glGetIntegerv", +[](u32 name, int* out) {
        if (name == GL_VIEWPORT) memcpy(out, viewport, sizeof viewport);
        else if (name == GL_SCISSOR_BOX) memcpy(out, scissor, sizeof scissor);
        else if (name == GL_FRAMEBUFFER_BINDING) *out = framebuffer;
        else if (!gl_integer(name, out)) driver::glGetIntegerv(name, out);
    });
    bind("glGetFloatv", +[](u32 name, float* out) {
        const int* r = name == GL_VIEWPORT ? viewport : name == GL_SCISSOR_BOX ? scissor : nullptr;
        if (r) std::copy(r, r + 4, out);
        else driver::glGetFloatv(name, out);
    });
    bind("glReadPixels", +[](int x, int y, int w, int h, u32 format, u32 type, void* p) {
        if (!framebuffer && (view.width != screen_width || view.height != screen_height)) logf("glReadPixels from the scaled screen");
        driver::glReadPixels(x + (framebuffer ? 0 : view.x), y + (framebuffer ? 0 : view.y), w, h, format, type, p);
    });
}

static void init_buffers() {
    // cocos makes its vertex buffer empty and maps it for every batch. Here the game writes into our memory,
    // and that is what the new buffer gets.
    static struct { std::vector<u8> room; i64 size = 0; u32 usage; } mapped;
    bind("glBufferData", +[](u32 target, i64 size, const void* data, u32 usage) {
        if (target == GL_ARRAY_BUFFER) mapped.size = data ? 0 : size, mapped.usage = usage;
        if (data || target != GL_ARRAY_BUFFER) gl_do_with(data, (size_t)size, [=](const void* copy) { real::glBufferData(target, size, copy, usage); });
    });
    bind("glBufferSubData", +[](u32 target, i64 at, i64 size, const void* data) {
        gl_do_with(data, (size_t)size, [=](const void* copy) { real::glBufferSubData(target, at, size, copy); });
    });
    bind("glMapBufferOES", +[](u32 target, u32) -> void* {
        if (target != GL_ARRAY_BUFFER || !mapped.size) die("glMapBuffer of a buffer that is not empty");
        if ((i64)mapped.room.size() < mapped.size) mapped.room.resize((size_t)mapped.size);
        return mapped.room.data();
    });
    bind("glUnmapBufferOES", +[](u32 target) -> u32 {
        i64 size = mapped.size;
        u32 usage = mapped.usage;
        gl_do_with(mapped.room.data(), (size_t)size, [=](const void* copy) { real::glBufferData(target, size, copy, usage); });
        return 1;
    });
}

template <class F> static void with_picture(const void* data, size_t size, F f) {
    if (data && !size) gl_ask([=] { f(data); });
    else gl_do_with(data, size, f);
}

static void init_textures() {
    bind("glPixelStorei", +[](u32 name, int x) {
        if (name == GL_UNPACK_ALIGNMENT) row_step = x;
        driver::glPixelStorei(name, x);
    });
    bind("glTexImage2D", +[](u32 target, int level, int inside, int width, int height, int border, u32 format, u32 type, const void* data) {
        with_picture(data, picture_size(width, height, format, type), [=](const void* copy) { real::glTexImage2D(target, level, inside, width, height, border, format, type, copy); });
    });
    bind("glTexSubImage2D", +[](u32 target, int level, int x, int y, int width, int height, u32 format, u32 type, const void* data) {
        with_picture(data, picture_size(width, height, format, type), [=](const void* copy) { real::glTexSubImage2D(target, level, x, y, width, height, format, type, copy); });
    });
    bind("glCompressedTexImage2D", +[](u32 target, int level, u32 format, int width, int height, int border, int size, const void* data) {
        gl_do_with(data, (size_t)size, [=](const void* copy) { real::glCompressedTexImage2D(target, level, format, width, height, border, size, copy); });
    });
}

void init_gl() {
    auto find = +[](const char* name) {
        void* f = SDL_GL_GetProcAddress(name);
        if (!f) logf("the OpenGL driver has no %s", name);
        return f;
    };
#define X(name) \
    real::name = (decltype(real::name))find(#name); \
    bind(#name, driver::name);
    GL_FUNCTIONS(X)
#undef X
    if (headless) make_offscreen();
    init_uniforms();
    init_framebuffers();
    init_buffers();
    init_textures();
    bind("glGenBuffers", new_names<&real::glGenBuffers>);
    bind("glGenTextures", new_names<&real::glGenTextures>);
    bind("glGenVertexArraysOES", new_names<&real::glGenVertexArraysOES>);
    bind("glGetError", +[]() -> u32 { return gl_queue::threaded ? 0 : real::glGetError(); });
    bind("glGetString", +[](u32 name) -> const u8* {
        static std::map<u32, const u8*> known;
        auto [i, first] = known.try_emplace(name);
        if (first) i->second = driver::glGetString(name);
        return i->second;
    });
    init_gl_state();
    init_gl_programs(find);
    bind("eglGetProcAddress", +[](const char* n) { u64 a = find_import(n); logf("eglGetProcAddress %s%s", n, a ? "" : ": not found"); return a; });
}
