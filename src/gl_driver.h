// The functions of OpenGL ES that the game uses: `real` ones, for the OpenGL thread, and `driver` ones, for the
// game thread, which do the same there later.
#pragma once
#include <string>
#include <type_traits>

#include "gl_queue.h"

#define SDL_USE_BUILTIN_OPENGL_DEFINITIONS
#define GL_GLEXT_PROTOTYPES
#include <SDL_opengles2.h>

#define GL_FUNCTIONS(X) \
    X(glActiveTexture) X(glAttachShader) X(glBindAttribLocation) X(glBindBuffer) X(glBindFramebuffer) X(glBindRenderbuffer) X(glBindTexture) \
    X(glBlendEquation) X(glBlendEquationSeparate) X(glBlendFunc) X(glBlendFuncSeparate) X(glBufferData) X(glBufferSubData) \
    X(glCheckFramebufferStatus) X(glClear) X(glClearColor) X(glClearDepthf) X(glClearStencil) X(glColorMask) X(glCompileShader) \
    X(glCompressedTexImage2D) X(glCreateProgram) X(glCreateShader) X(glCullFace) X(glDeleteBuffers) X(glDeleteFramebuffers) X(glDeleteProgram) \
    X(glDeleteRenderbuffers) X(glDeleteShader) X(glDeleteTextures) X(glDepthFunc) X(glDepthMask) X(glDetachShader) X(glDisable) \
    X(glDisableVertexAttribArray) X(glDrawArrays) X(glDrawElements) X(glEnable) X(glEnableVertexAttribArray) X(glFinish) X(glFramebufferRenderbuffer) \
    X(glFramebufferTexture2D) X(glFrontFace) X(glGenBuffers) X(glGenFramebuffers) X(glGenRenderbuffers) X(glGenTextures) X(glGenerateMipmap) \
    X(glGetActiveAttrib) X(glGetActiveUniform) X(glGetAttribLocation) X(glGetBooleanv) X(glGetError) X(glGetFloatv) X(glGetIntegerv) \
    X(glGetProgramInfoLog) X(glGetProgramiv) X(glGetShaderInfoLog) X(glGetShaderSource) X(glGetShaderiv) X(glGetString) X(glGetUniformLocation) \
    X(glGetVertexAttribPointerv) X(glGetVertexAttribiv) X(glIsBuffer) X(glIsEnabled) X(glIsRenderbuffer) X(glLineWidth) X(glLinkProgram) \
    X(glPixelStorei) X(glReadPixels) X(glRenderbufferStorage) X(glScissor) X(glShaderSource) X(glStencilFunc) X(glStencilMask) X(glStencilOp) \
    X(glTexImage2D) X(glTexParameterf) X(glTexParameteri) X(glTexSubImage2D) X(glUniform1f) X(glUniform1fv) X(glUniform1i) X(glUniform2f) \
    X(glUniform2fv) X(glUniform2i) X(glUniform2iv) X(glUniform3f) X(glUniform3fv) X(glUniform3i) X(glUniform3iv) X(glUniform4f) X(glUniform4fv) \
    X(glUniform4i) X(glUniform4iv) X(glUniformMatrix2fv) X(glUniformMatrix3fv) X(glUniformMatrix4fv) X(glUseProgram) X(glVertexAttribPointer) \
    X(glViewport) X(glBindVertexArrayOES) X(glDeleteVertexArraysOES) X(glGenVertexArraysOES)

namespace real {
#define X(name) inline decltype(&::name) name;
GL_FUNCTIONS(X)
#undef X
}

// How the game thread calls a function: numbers can wait in the queue. With pointers the game waits;
// where that would be often, gl.cpp has a function of its own.
template <auto* F> struct GlCall;
template <class R, class... A, R(GL_APIENTRY** F)(A...)> struct GlCall<F> {
    static R call(A... a) {
        if constexpr (std::is_void_v<R> && (std::is_arithmetic_v<A> && ...)) gl_do([=] { (*F)(a...); });
        else return gl_ask([=] { return (*F)(a...); });
    }
};
// Names to delete.
template <void(GL_APIENTRY** F)(int, const GLuint*)> struct GlCall<F> {
    static void call(int n, const GLuint* names) {
        gl_do_with(names, (size_t)n * 4, [=](const void* copy) { (*F)(n, (const GLuint*)copy); });
    }
};

// Of a shader. Everything here is written for OpenGL ES 2; a desktop driver has to be told.
void gl_shader_source(GLuint shader, const std::string& text);
extern bool desktop_gl;  // there is only OpenGL, not ES (Wine)

namespace driver {
#define X(name) constexpr auto name = GlCall<&real::name>::call;
GL_FUNCTIONS(X)
#undef X
}
