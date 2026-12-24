// Knows the state of OpenGL that the game asks for. The driver works in a thread of its own and has to
// finish everything before it answers, and the particle effects of a battle ask some 30 questions for each effect.
#include <map>
#include <unordered_map>

#include "app.h"
#include "gl.h"
#include "guest.h"
#include "host.h"

#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#include <SDL_opengles2.h>

#define FUNCTIONS(X) \
    X(glEnable) X(glDisable) X(glIsEnabled) X(glCullFace) X(glFrontFace) X(glBlendEquation) X(glBlendEquationSeparate) X(glBlendFunc) X(glBlendFuncSeparate) \
    X(glDepthFunc) X(glDepthMask) X(glUseProgram) X(glActiveTexture) X(glBindTexture) X(glDeleteTextures) X(glBindBuffer) X(glDeleteBuffers) \
    X(glEnableVertexAttribArray) X(glDisableVertexAttribArray) X(glVertexAttribPointer) X(glGetVertexAttribiv) X(glGetVertexAttribPointerv) \
    X(glGetIntegerv) X(glGetBooleanv)

namespace driver {
#define X(name) static decltype(&::name) name;
FUNCTIONS(X)
#undef X
static void(GL_APIENTRY* glBindVertexArrayOES)(GLuint);
static void(GL_APIENTRY* glDeleteVertexArraysOES)(GLsizei, const GLuint*);
}

static constexpr u32 kVertexArray = 0x85B5;  // GL_VERTEX_ARRAY_BINDING_OES

struct Attribute {
    int enabled = 0, size = 4, type = GL_FLOAT, normalized = 0, stride = 0, buffer = 0;
    const void* pointer = nullptr;
};
struct VertexArray {
    Attribute attributes[16];
    int elements = 0;  // GL_ELEMENT_ARRAY_BUFFER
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

void init_gl_state(void* (*find)(const char*)) {
#define X(name) driver::name = (decltype(driver::name))find(#name);
    FUNCTIONS(X)
    X(glBindVertexArrayOES)
    X(glDeleteVertexArraysOES)
#undef X
    bind("glEnable", +[](u32 what) { driver::glEnable(what), enabled[what] = true; });
    bind("glDisable", +[](u32 what) { driver::glDisable(what), enabled[what] = false; });
    bind("glIsEnabled", +[](u32 what) -> u32 {
        auto i = enabled.find(what);
        if (i == enabled.end()) return driver::glIsEnabled(what);
        if (check_shortcuts) check("switch", what, i->second, driver::glIsEnabled(what));
        return i->second;
    });
    bind("glCullFace", +[](u32 x) { driver::glCullFace(x), values[GL_CULL_FACE_MODE] = (int)x; });
    bind("glFrontFace", +[](u32 x) { driver::glFrontFace(x), values[GL_FRONT_FACE] = (int)x; });
    static auto equation = +[](u32 rgb, u32 alpha) {
        driver::glBlendEquationSeparate(rgb, alpha);
        values[GL_BLEND_EQUATION_RGB] = (int)rgb;
        values[GL_BLEND_EQUATION_ALPHA] = (int)alpha;
    };
    bind("glBlendEquationSeparate", equation);
    bind("glBlendEquation", +[](u32 x) { equation(x, x); });
    static auto blend = +[](u32 from, u32 to, u32 from_alpha, u32 to_alpha) {
        driver::glBlendFuncSeparate(from, to, from_alpha, to_alpha);
        values[GL_BLEND_SRC_RGB] = (int)from;
        values[GL_BLEND_DST_RGB] = (int)to;
        values[GL_BLEND_SRC_ALPHA] = (int)from_alpha;
        values[GL_BLEND_DST_ALPHA] = (int)to_alpha;
    };
    bind("glBlendFuncSeparate", blend);
    bind("glBlendFunc", +[](u32 from, u32 to) { blend(from, to, from, to); });
    bind("glDepthFunc", +[](u32 x) { driver::glDepthFunc(x), values[GL_DEPTH_FUNC] = (int)x; });
    bind("glDepthMask", +[](u8 on) { driver::glDepthMask(on), values[GL_DEPTH_WRITEMASK] = on != 0; });
    bind("glUseProgram", +[](u32 x) { driver::glUseProgram(x), values[GL_CURRENT_PROGRAM] = (int)x; });

    bind("glActiveTexture", +[](u32 x) { driver::glActiveTexture(x), values[GL_ACTIVE_TEXTURE] = (int)x, unit = (x - GL_TEXTURE0) & 31; });
    bind("glBindTexture", +[](u32 target, u32 x) {
        driver::glBindTexture(target, x);
        if (target == GL_TEXTURE_2D) bound[unit] = (int)x;
    });
    bind("glDeleteTextures", +[](int n, const u32* names) {
        driver::glDeleteTextures(n, names);
        for (int i = 0; i < n; i++) std::replace(bound, bound + 32, (int)names[i], 0);
    });

    bind("glBindBuffer", +[](u32 target, u32 x) {
        driver::glBindBuffer(target, x);
        (target == GL_ARRAY_BUFFER ? values[GL_ARRAY_BUFFER_BINDING] : array->elements) = (int)x;
    });
    bind("glDeleteBuffers", +[](int n, const u32* names) {
        driver::glDeleteBuffers(n, names);
        for (int i = 0; i < n; i++) {
            if (values[GL_ARRAY_BUFFER_BINDING] == (int)names[i]) values[GL_ARRAY_BUFFER_BINDING] = 0;
            if (array->elements == (int)names[i]) array->elements = 0;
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
        driver::glVertexAttribPointer(i, size, type, normalized, stride, pointer);
        array->attributes[i & 15] = {array->attributes[i & 15].enabled, size, (int)type, normalized != 0, stride, values[GL_ARRAY_BUFFER_BINDING], pointer};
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
