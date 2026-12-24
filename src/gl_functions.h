// The OpenGL ES functions the game uses that go to the driver unchanged.
#define GL_FUNCTIONS(X) \
    X(glGetVertexAttribPointerv) X(glUniform2fv) X(glGenerateMipmap) X(glClearColor) X(glEnableVertexAttribArray) X(glGenBuffers) X(glGetShaderiv) \
    X(glUseProgram) X(glDepthFunc) X(glDrawElements) X(glFrontFace) X(glDetachShader) X(glClear) X(glTexParameterf) X(glEnable) X(glUniform4iv) \
    X(glUniform3i) X(glGetBooleanv) X(glGetActiveAttrib) X(glUniform4i) X(glStencilMask) X(glBlendEquation) X(glActiveTexture) \
    X(glBlendEquationSeparate) X(glTexParameteri) X(glFramebufferRenderbuffer) X(glStencilOp) X(glBindBuffer) X(glUniform2i) X(glUniform4fv) \
    X(glGenRenderbuffers) X(glIsBuffer) X(glGetProgramiv) X(glIsRenderbuffer) X(glDeleteRenderbuffers) X(glGetAttribLocation) X(glPixelStorei) \
    X(glRenderbufferStorage) X(glVertexAttribPointer) X(glBindAttribLocation) X(glDeleteTextures) X(glGetError) X(glDeleteShader) X(glClearDepthf) \
    X(glBlendFunc) X(glUniformMatrix4fv) X(glDrawArrays) X(glUniform4f) X(glGetProgramInfoLog) X(glUniform1fv) X(glCompileShader) X(glLineWidth) \
    X(glUniform1f) X(glBufferData) X(glUniform3f) X(glGetActiveUniform) X(glGetShaderInfoLog) X(glCreateShader) X(glColorMask) \
    X(glDeleteFramebuffers) X(glIsEnabled) X(glGetUniformLocation) X(glGenTextures) X(glGetString) X(glCompressedTexImage2D) X(glDepthMask) \
    X(glCheckFramebufferStatus) X(glGenFramebuffers) X(glUniformMatrix2fv) X(glBindRenderbuffer) X(glFramebufferTexture2D) X(glStencilFunc) \
    X(glAttachShader) X(glUniform2iv) X(glTexSubImage2D) X(glGetVertexAttribiv) X(glBufferSubData) X(glUniform3iv) X(glUniform3fv) \
    X(glClearStencil) X(glDisableVertexAttribArray) X(glDeleteProgram) X(glBlendFuncSeparate) X(glUniform1i) X(glDisable) X(glUniform2f) \
    X(glCreateProgram) X(glTexImage2D) X(glLinkProgram) X(glDeleteBuffers) X(glUniformMatrix3fv) X(glBindTexture) X(glGetShaderSource) X(glCullFace)
