#include "gl.h"

#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#include <SDL_opengles2.h>

#include "app.h"
#include "gl_functions.h"
#include "guest.h"
#include "host.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBIW_WINDOWS_UTF8
#include <stb_image_write.h>

template <class F> static F driver(const char* name) {
    auto f = (F)SDL_GL_GetProcAddress(name);
    if (!f) logf("the OpenGL driver has no %s", name);
    return f;
}
template <class R, class... A> static void pass(const char* name, R(GL_APIENTRY*)(A...)) {
    void* f = driver<void*>(name);
    if (f) bind(name, (R(*)(A...))f);
}

View view;
static GLuint offscreen;  // stands for the window when that is hidden
static int framebuffer, viewport[4], scissor[4];
static decltype(&glBindFramebuffer) bind_framebuffer;
static decltype(&glViewport) set_viewport;
static decltype(&glScissor) set_scissor;
static decltype(&glGetIntegerv) get_integers;
static decltype(&glReadPixels) read_pixels;
static decltype(&glClear) clear;
static decltype(&glClearColor) clear_color;
static decltype(&glDisable) disable;
static decltype(&glEnable) enable;
static float background[4];  // glClearColor of the game
static decltype(&glPixelStorei) pixel_store;

// Rectangles on the screen go through the scale of the window, those of textures do not.
static void place(const int r[4], void(GL_APIENTRY* f)(int, int, int, int)) {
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
    if (set_viewport && !framebuffer) {
        place(viewport, set_viewport);
        place(scissor, set_scissor);
    }
}

void gl_begin_frame() {
    if (!view.x && !view.y) return;
    // The bars beside the picture.
    bool cut = gl_enabled(GL_SCISSOR_TEST);
    if (cut) disable(GL_SCISSOR_TEST);
    clear_color(0, 0, 0, 1);
    clear(GL_COLOR_BUFFER_BIT);
    clear_color(background[0], background[1], background[2], background[3]);
    if (cut) enable(GL_SCISSOR_TEST);
}

bool gl_capture(std::vector<uint8_t>& rgb, int& width, int& height) {
    width = view.width;
    height = view.height;
    std::vector<uint8_t> p((size_t)width * height * 4);
    if (framebuffer) bind_framebuffer(GL_FRAMEBUFFER, offscreen);
    pixel_store(GL_PACK_ALIGNMENT, 4);
    read_pixels(view.x, view.y, width, height, GL_RGBA, GL_UNSIGNED_BYTE, p.data());
    if (framebuffer) bind_framebuffer(GL_FRAMEBUFFER, (GLuint)framebuffer);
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
    driver<decltype(&glGenTextures)>("glGenTextures")(1, &texture);
    driver<decltype(&glBindTexture)>("glBindTexture")(GL_TEXTURE_2D, texture);
    driver<decltype(&glTexImage2D)>("glTexImage2D")(GL_TEXTURE_2D, 0, GL_RGBA, screen_width, screen_height, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    driver<decltype(&glTexParameteri)>("glTexParameteri")(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    driver<decltype(&glGenRenderbuffers)>("glGenRenderbuffers")(1, &depth);
    driver<decltype(&glBindRenderbuffer)>("glBindRenderbuffer")(GL_RENDERBUFFER, depth);
    driver<decltype(&glRenderbufferStorage)>("glRenderbufferStorage")(GL_RENDERBUFFER, 0x88F0 /* DEPTH24_STENCIL8 */, screen_width, screen_height);
    driver<decltype(&glGenFramebuffers)>("glGenFramebuffers")(1, &offscreen);
    bind_framebuffer(GL_FRAMEBUFFER, offscreen);
    driver<decltype(&glFramebufferTexture2D)>("glFramebufferTexture2D")(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    auto attach = driver<decltype(&glFramebufferRenderbuffer)>("glFramebufferRenderbuffer");
    attach(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, depth);
    attach(GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, depth);
    u32 status = driver<decltype(&glCheckFramebufferStatus)>("glCheckFramebufferStatus")(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) die("The hidden screen cannot be made (%x)", status);
}

void init_gl() {
#define X(name) pass(#name, (decltype(&name))nullptr);
    GL_FUNCTIONS(X)
#undef X
    init_gl_state(+[](const char* name) { return driver<void*>(name); });
    bind_framebuffer = driver<decltype(bind_framebuffer)>("glBindFramebuffer");
    set_viewport = driver<decltype(set_viewport)>("glViewport");
    set_scissor = driver<decltype(set_scissor)>("glScissor");
    get_integers = driver<decltype(get_integers)>("glGetIntegerv");
    read_pixels = driver<decltype(read_pixels)>("glReadPixels");
    clear = driver<decltype(clear)>("glClear");
    clear_color = driver<decltype(clear_color)>("glClearColor");
    disable = driver<decltype(disable)>("glDisable");
    enable = driver<decltype(enable)>("glEnable");
    pixel_store = driver<decltype(pixel_store)>("glPixelStorei");

    if (headless) make_offscreen();

    bind("glBindFramebuffer", +[](u32 target, u32 f) {
        bind_framebuffer(target, f ? f : offscreen);
        bool changed = !f != !framebuffer;
        framebuffer = (int)f;
        if (changed) place(viewport, set_viewport), place(scissor, set_scissor);
    });
    bind("glClearColor", +[](float r, float g, float b, float a) {
        clear_color(r, g, b, a);
        float x[4] = {r, g, b, a};
        memcpy(background, x, sizeof x);
    });
    bind("glViewport", +[](int x, int y, int w, int h) { int r[4] = {x, y, w, h}; memcpy(viewport, r, sizeof r); place(r, set_viewport); });
    bind("glScissor", +[](int x, int y, int w, int h) { int r[4] = {x, y, w, h}; memcpy(scissor, r, sizeof r); place(r, set_scissor); });
    bind("glGetIntegerv", +[](u32 name, int* out) {
        if (name == GL_VIEWPORT) memcpy(out, viewport, sizeof viewport);
        else if (name == GL_SCISSOR_BOX) memcpy(out, scissor, sizeof scissor);
        else if (name == GL_FRAMEBUFFER_BINDING) *out = framebuffer;
        else if (!gl_integer(name, out)) get_integers(name, out);
    });
    static auto get_floats = driver<decltype(&glGetFloatv)>("glGetFloatv");
    bind("glGetFloatv", +[](u32 name, float* out) {
        const int* r = name == GL_VIEWPORT ? viewport : name == GL_SCISSOR_BOX ? scissor : nullptr;
        if (r) std::copy(r, r + 4, out);
        else get_floats(name, out);
    });
    bind("glReadPixels", +[](int x, int y, int w, int h, u32 format, u32 type, void* p) {
        if (!framebuffer && (view.width != screen_width || view.height != screen_height)) logf("glReadPixels from the scaled screen");
        read_pixels(x + (framebuffer ? 0 : view.x), y + (framebuffer ? 0 : view.y), w, h, format, type, p);
    });
    static auto shader_source = driver<void(GL_APIENTRY*)(GLuint, GLsizei, const GLchar* const*, const GLint*)>("glShaderSource");
    bind("glShaderSource", +[](u32 shader, int n, const char* const* parts, const int* lengths) {
        std::string s;
        for (int i = 0; i < n; i++) lengths && lengths[i] >= 0 ? s.append(parts[i], lengths[i]) : s.append(parts[i]);
        // Movie frames of a hardware decoder. Here they are normal textures.
        auto swap = [&](const std::string& from, const std::string& to) { for (size_t at; (at = s.find(from)) != s.npos;) s.replace(at, from.size(), to); };
        swap("#extension GL_OES_EGL_image_external : require", "");
        swap("samplerExternalOES", "sampler2D");
        const char* text = s.c_str();
        shader_source(shader, 1, &text, nullptr);
    });
    // cocos makes its vertex buffer empty and maps it for every batch. The driver waits for the graphics
    // chip then, instead of taking other memory. Here the game writes into our memory, which becomes the new buffer.
    static auto buffer_data = driver<decltype(&glBufferData)>("glBufferData");
    static struct { std::vector<u8> room; i64 size = 0; u32 usage; } mapped;
    bind("glBufferData", +[](u32 target, i64 size, const void* data, u32 usage) {
        if (target == GL_ARRAY_BUFFER) mapped.size = data ? 0 : size, mapped.usage = usage;
        if (data || target != GL_ARRAY_BUFFER) buffer_data(target, size, data, usage);
    });
    bind("glMapBufferOES", +[](u32 target, u32) -> void* {
        if (target != GL_ARRAY_BUFFER || !mapped.size) die("glMapBuffer of a buffer that is not empty");
        if ((i64)mapped.room.size() < mapped.size) mapped.room.resize(mapped.size);
        return mapped.room.data();
    });
    bind("glUnmapBufferOES", +[](u32 target) -> u32 {
        buffer_data(target, mapped.size, mapped.room.data(), mapped.usage);
        return 1;
    });
    pass("glGenVertexArraysOES", (void(GL_APIENTRY*)(GLsizei, GLuint*))nullptr);
    bind("eglGetProcAddress", +[](const char* n) { u64 a = find_import(n); logf("eglGetProcAddress %s%s", n, a ? "" : ": not found"); return a; });
}
