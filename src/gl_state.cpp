// Knows the state of OpenGL that the game asks for: the OpenGL thread would have to finish everything before it
// answers, and the particle effects of a battle ask some 30 questions for each effect.
#include <algorithm>
#include <map>
#include <unordered_map>
#include <vector>

#include "gl.h"
#include "gl_driver.h"
#include "guest.h"
#include "host.h"

static constexpr u32 kVertexArray = 0x85B5;  // GL_VERTEX_ARRAY_BINDING_OES

struct Attribute {
    int enabled = 0, size = 4, type = GL_FLOAT, normalized = 0, stride = 0, buffer = 0;
    const void* pointer = nullptr;
};
struct VertexArray {
    Attribute attributes[16];
    int elements = 0;  // GL_ELEMENT_ARRAY_BUFFER
    bool stale = false;  // that buffer was deleted while another array was in use; a new one may get its name
};

static std::map<u32, bool> enabled = {{GL_CULL_FACE, false}, {GL_BLEND, false}, {GL_DEPTH_TEST, false}, {GL_STENCIL_TEST, false}, {GL_SCISSOR_TEST, false}};
static std::map<u32, int> values = {
    {GL_CULL_FACE_MODE, GL_BACK}, {GL_FRONT_FACE, GL_CCW}, {GL_BLEND_EQUATION_RGB, GL_FUNC_ADD}, {GL_BLEND_EQUATION_ALPHA, GL_FUNC_ADD},
    {GL_BLEND_SRC_RGB, GL_ONE}, {GL_BLEND_DST_RGB, GL_ZERO}, {GL_BLEND_SRC_ALPHA, GL_ONE}, {GL_BLEND_DST_ALPHA, GL_ZERO},
    {GL_DEPTH_FUNC, GL_LESS}, {GL_DEPTH_WRITEMASK, 1}, {GL_CURRENT_PROGRAM, 0}, {GL_ACTIVE_TEXTURE, GL_TEXTURE0}, {GL_ARRAY_BUFFER_BINDING, 0}, {kVertexArray, 0}};
static int bound[32], unit;
static std::unordered_map<u32, VertexArray> arrays(8);
static VertexArray* array = &arrays[0];

static const int* value(u32 name) {
    if (name == GL_TEXTURE_BINDING_2D) return &bound[unit];
    if (name == GL_ELEMENT_ARRAY_BUFFER_BINDING) return &array->elements;
    auto i = values.find(name);
    return i == values.end() ? nullptr : &i->second;
}

static const int* value(const Attribute& a, u32 name) {
    switch (name) {
        case GL_VERTEX_ATTRIB_ARRAY_ENABLED: return &a.enabled;
        case GL_VERTEX_ATTRIB_ARRAY_SIZE: return &a.size;
        case GL_VERTEX_ATTRIB_ARRAY_TYPE: return &a.type;
        case GL_VERTEX_ATTRIB_ARRAY_NORMALIZED: return &a.normalized;
        case GL_VERTEX_ATTRIB_ARRAY_STRIDE: return &a.stride;
        case GL_VERTEX_ATTRIB_ARRAY_BUFFER_BINDING: return &a.buffer;
    }
    return nullptr;
}

static bool changes(u32 name, int x) {
    int& now = values[name];
    return now != x && (now = x, true);
}

// With --check: does the driver say the same?
static void check(const char* what, u32 name, i64 ours, i64 theirs) {
    if (ours != theirs) die("OpenGL state: %s %x is %lld, not %lld", what, name, (long long)theirs, (long long)ours);
}

bool gl_integer(u32 name, int* out) {
    const int* x = value(name);
    if (!x) return false;
    *out = *x;
    if (check_shortcuts) {
        int real = 0;
        driver::glGetIntegerv(name, &real);
        check("value", name, *x, real);
    }
    return true;
}

bool gl_enabled(u32 what) { return enabled[what]; }

static size_t size_of(int type) { return type == GL_FLOAT || type == GL_UNSIGNED_INT ? 4 : type == GL_UNSIGNED_SHORT || type == GL_SHORT || type == 0x8D61 /* half float */ ? 2 : 1; }

// Vertices that are in no buffer but in the memory of the game, which may be used for something else later.
static bool draw_from_memory(u32 mode, int first, int count, int type, const void* indices) {
    if (!gl_queue::threaded) return false;  // it is drawn at once
    struct Piece { u32 i; Attribute a; size_t at; };
    struct { Piece pieces[16]; int count = 0; } from;
    static std::vector<u8> copy;
    copy.clear();
    auto add = [](const void* data, size_t size) {
        size_t at = copy.size();
        copy.resize((at + size + 15) & ~(size_t)15);
        memcpy(copy.data() + at, data, size);
        return at;
    };
    int begin = first, end = first + count;
    for (u32 i = 0; i < 16; i++) {
        const Attribute& a = array->attributes[i];
        if (!a.enabled || a.buffer) continue;
        if (!from.count && type) {  // which ones?
            if (array->elements) {
                gl_ask([=] { real::glDrawElements(mode, count, (u32)type, indices); });
                return true;
            }
            begin = 0, end = 0;
            for (int k = 0; k < count; k++) end = std::max(end, 1 + (int)(size_of(type) == 1 ? ((u8*)indices)[k] : size_of(type) == 2 ? ((u16*)indices)[k] : ((u32*)indices)[k]));
            add(indices, (size_t)count * size_of(type));
        }
        size_t one = (size_t)a.size * size_of(a.type), step = a.stride ? (size_t)a.stride : one;
        if (end <= begin) return true;
        from.pieces[from.count++] = {i, a, add((const u8*)a.pointer + (size_t)begin * step, (size_t)(end - begin - 1) * step + one) - (size_t)begin * step};
    }
    if (!from.count) return false;
    u32 buffer = (u32)values[GL_ARRAY_BUFFER_BINDING];
    gl_do_with(copy.data(), copy.size(), [=](const void* data) {
        if (buffer) real::glBindBuffer(GL_ARRAY_BUFFER, 0);
        for (int i = 0; i < from.count; i++) {
            const Piece& p = from.pieces[i];
            real::glVertexAttribPointer(p.i, p.a.size, (u32)p.a.type, (u8)p.a.normalized, p.a.stride, (const u8*)data + p.at);
        }
        if (type) real::glDrawElements(mode, count, (u32)type, data);
        else real::glDrawArrays(mode, first, count);
        if (buffer) real::glBindBuffer(GL_ARRAY_BUFFER, buffer);
    });
    return true;
}

void init_gl_state() {
    // What is so already is not told to the driver.
    bind("glEnable", +[](u32 what) {
        auto [i, first] = enabled.try_emplace(what);
        if (first || !i->second) driver::glEnable(what), i->second = true;
    });
    bind("glDisable", +[](u32 what) {
        auto [i, first] = enabled.try_emplace(what);
        if (first || i->second) driver::glDisable(what), i->second = false;
    });
    bind("glIsEnabled", +[](u32 what) -> u32 {
        auto i = enabled.find(what);
        if (i == enabled.end()) return driver::glIsEnabled(what);
        if (check_shortcuts) check("switch", what, i->second, driver::glIsEnabled(what));
        return i->second;
    });
    bind("glCullFace", +[](u32 x) { if (changes(GL_CULL_FACE_MODE, (int)x)) driver::glCullFace(x); });
    bind("glFrontFace", +[](u32 x) { if (changes(GL_FRONT_FACE, (int)x)) driver::glFrontFace(x); });
    static auto equation = +[](u32 rgb, u32 alpha) {
        if (changes(GL_BLEND_EQUATION_RGB, (int)rgb) | changes(GL_BLEND_EQUATION_ALPHA, (int)alpha)) driver::glBlendEquationSeparate(rgb, alpha);
    };
    bind("glBlendEquationSeparate", equation);
    bind("glBlendEquation", +[](u32 x) { equation(x, x); });
    static auto blend = +[](u32 from, u32 to, u32 from_alpha, u32 to_alpha) {
        if (changes(GL_BLEND_SRC_RGB, (int)from) | changes(GL_BLEND_DST_RGB, (int)to) | changes(GL_BLEND_SRC_ALPHA, (int)from_alpha) | changes(GL_BLEND_DST_ALPHA, (int)to_alpha))
            driver::glBlendFuncSeparate(from, to, from_alpha, to_alpha);
    };
    bind("glBlendFuncSeparate", blend);
    bind("glBlendFunc", +[](u32 from, u32 to) { blend(from, to, from, to); });
    bind("glDepthFunc", +[](u32 x) { if (changes(GL_DEPTH_FUNC, (int)x)) driver::glDepthFunc(x); });
    bind("glDepthMask", +[](u8 on) { if (changes(GL_DEPTH_WRITEMASK, on != 0)) driver::glDepthMask(on); });
    bind("glUseProgram", +[](u32 x) { if (changes(GL_CURRENT_PROGRAM, (int)x)) driver::glUseProgram(x); });

    bind("glActiveTexture", +[](u32 x) {
        if (changes(GL_ACTIVE_TEXTURE, (int)x)) driver::glActiveTexture(x), unit = (x - GL_TEXTURE0) & 31;
    });
    bind("glBindTexture", +[](u32 target, u32 x) {
        if (target != GL_TEXTURE_2D || bound[unit] != (int)x) driver::glBindTexture(target, x);
        if (target == GL_TEXTURE_2D) bound[unit] = (int)x;
    });
    bind("glDeleteTextures", +[](int n, const u32* names) {
        driver::glDeleteTextures(n, names);
        for (int i = 0; i < n; i++) std::replace(bound, bound + 32, (int)names[i], 0);
    });

    bind("glBindBuffer", +[](u32 target, u32 x) {
        if (target == GL_ARRAY_BUFFER) {
            if (changes(GL_ARRAY_BUFFER_BINDING, (int)x)) driver::glBindBuffer(target, x);
        } else if (array->elements != (int)x || array->stale) {
            driver::glBindBuffer(target, x);
            array->elements = (int)x, array->stale = false;
        }
    });
    bind("glDeleteBuffers", +[](int n, const u32* names) {
        driver::glDeleteBuffers(n, names);
        for (int i = 0; i < n; i++) {
            if (values[GL_ARRAY_BUFFER_BINDING] == (int)names[i]) values[GL_ARRAY_BUFFER_BINDING] = 0;
            if (array->elements == (int)names[i]) array->elements = 0;
            for (auto& [name, a] : arrays) a.stale |= names[i] && a.elements == (int)names[i];
            for (Attribute& a : array->attributes)
                if (a.buffer == (int)names[i]) a.buffer = 0;
        }
    });
    bind("glBindVertexArrayOES", +[](u32 x) {
        driver::glBindVertexArrayOES(x);
        values[kVertexArray] = (int)x;
        array = &arrays[x];
    });
    bind("glDeleteVertexArraysOES", +[](int n, const u32* names) {
        driver::glDeleteVertexArraysOES(n, names);
        for (int i = 0; i < n; i++) {
            if (!names[i]) continue;
            if (values[kVertexArray] == (int)names[i]) values[kVertexArray] = 0, array = &arrays[0];
            arrays.erase(names[i]);
        }
    });
    bind("glEnableVertexAttribArray", +[](u32 i) { driver::glEnableVertexAttribArray(i), array->attributes[i & 15].enabled = 1; });
    bind("glDisableVertexAttribArray", +[](u32 i) { driver::glDisableVertexAttribArray(i), array->attributes[i & 15].enabled = 0; });
    bind("glVertexAttribPointer", +[](u32 i, int size, u32 type, u8 normalized, int stride, const void* pointer) {
        gl_do([=] { real::glVertexAttribPointer(i, size, type, normalized, stride, pointer); });
        array->attributes[i & 15] = {array->attributes[i & 15].enabled, size, (int)type, normalized != 0, stride, values[GL_ARRAY_BUFFER_BINDING], pointer};
    });
    bind("glDrawArrays", +[](u32 mode, int first, int count) {
        if (!gl_draws()) return;
        if (!draw_from_memory(mode, first, count, 0, nullptr)) driver::glDrawArrays(mode, first, count);
    });
    bind("glDrawElements", +[](u32 mode, int count, u32 type, const void* indices) {
        if (!gl_draws()) return;
        if (draw_from_memory(mode, 0, count, (int)type, indices)) return;
        if (array->elements) gl_do([=] { real::glDrawElements(mode, count, type, indices); });
        else gl_do_with(indices, (size_t)count * size_of((int)type), [=](const void* copy) { real::glDrawElements(mode, count, type, copy); });
    });
    bind("glGetVertexAttribiv", +[](u32 i, u32 name, int* out) {
        const int* x = value(array->attributes[i & 15], name);
        if (!x) return driver::glGetVertexAttribiv(i, name, out);
        *out = *x;
        if (check_shortcuts) {
            int real = 0;
            driver::glGetVertexAttribiv(i, name, &real);
            check("attribute", name, *x, real);
        }
    });
    bind("glGetVertexAttribPointerv", +[](u32 i, u32 name, const void** out) {
        *out = array->attributes[i & 15].pointer;
        if (check_shortcuts) {
            void* real = nullptr;
            driver::glGetVertexAttribPointerv(i, name, &real);
            check("pointer", i, (i64)*out, (i64)real);
        }
    });
    bind("glGetBooleanv", +[](u32 name, u8* out) {
        int x;
        if (gl_integer(name, &x)) *out = x != 0;
        else driver::glGetBooleanv(name, out);
    });
}
