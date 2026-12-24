// The OpenGL ES functions the game uses that go to the driver unchanged.
#define GL_FUNCTIONS(X) \
    X(glUniform2fv) X(glGenerateMipmap) X(glGenBuffers) X(glGetShaderiv) \
    X(glDrawElements) X(glDetachShader) X(glClear) X(glTexParameterf) X(glUniform4iv) \
    X(glUniform3i) X(glGetActiveAttrib) X(glUniform4i) X(glStencilMask) \
    X(glTexParameteri) X(glFramebufferRenderbuffer) X(glStencilOp) X(glUniform2i) X(glUniform4fv) \
    X(glGenRenderbuffers) X(glIsBuffer) X(glGetProgramiv) X(glIsRenderbuffer) X(glDeleteRenderbuffers) X(glGetAttribLocation) X(glPixelStorei) \
    X(glRenderbufferStorage) X(glBindAttribLocation) X(glGetError) X(glDeleteShader) X(glClearDepthf) \
    X(glUniformMatrix4fv) X(glDrawArrays) X(glUniform4f) X(glGetProgramInfoLog) X(glUniform1fv) X(glCompileShader) X(glLineWidth) \
    X(glUniform1f) X(glUniform3f) X(glGetActiveUniform) X(glGetShaderInfoLog) X(glCreateShader) X(glColorMask) \
    X(glDeleteFramebuffers) X(glGetUniformLocation) X(glGenTextures) X(glGetString) X(glCompressedTexImage2D) \
    X(glCheckFramebufferStatus) X(glGenFramebuffers) X(glUniformMatrix2fv) X(glBindRenderbuffer) X(glFramebufferTexture2D) X(glStencilFunc) \
    X(glAttachShader) X(glUniform2iv) X(glTexSubImage2D) X(glBufferSubData) X(glUniform3iv) X(glUniform3fv) \
    X(glClearStencil) X(glDeleteProgram) X(glUniform1i) X(glUniform2f) \
    X(glCreateProgram) X(glTexImage2D) X(glLinkProgram) X(glUniformMatrix3fv) X(glGetShaderSource)
