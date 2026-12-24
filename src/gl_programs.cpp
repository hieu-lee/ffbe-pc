// Shader programs. The game makes the same few again for every effect of a battle, and the driver takes some
// 20 ms to make one. So the driver's result is kept, in memory and in data\shaders.bin.
#include <io.h>
#include <windows.h>

#include <algorithm>
#include <map>
#include <unordered_map>
#include <utility>

#include "gl.h"
#include "gl_driver.h"
#include "guest.h"
#include "host.h"

static void(GL_APIENTRY* get_program_binary)(GLuint, GLsizei, GLsizei*, GLenum*, void*);
static void(GL_APIENTRY* program_binary)(GLuint, GLenum, const void*, GLint);

static constexpr u32 kBinaryLength = 0x8741, kBinaryFormats = 0x87FE;

struct Shader {
    u32 name, type;
    std::string source;
};
struct Program {
    std::vector<Shader> shaders;
    std::map<std::string, u32> attributes;
    u64 key = 0;  // when it is linked: equal ones are the same program
};
static std::unordered_map<u32, Shader> shaders;
static std::unordered_map<u32, Program> programs;
static u64 driver_key;

// ---- what only the OpenGL thread uses

struct Binary {  // in the file, before the data
    u64 key, check;
    u32 format, size;
};
static std::unordered_map<u64, std::pair<u32, std::string>> binaries;  // format and data
static FILE* file;

static bool linked(u32 program) {
    int ok = 0;
    real::glGetProgramiv(program, GL_LINK_STATUS, &ok);
    return ok;
}

static void link(u32 name, const Program& p) {
    auto known = binaries.find(p.key);
    if (known != binaries.end()) {
        program_binary(name, known->second.first, known->second.second.data(), (int)known->second.second.size());
        if (linked(name)) return;
        logf("the driver does not take a shader program back");
        binaries.erase(known);
    }
    for (auto& s : p.shaders) {
        const char* text = s.source.c_str();
        real::glShaderSource(s.name, 1, &text, nullptr);
        real::glCompileShader(s.name);
    }
    real::glLinkProgram(name);
    if (!linked(name)) {
        char why[1000] = "";
        real::glGetProgramInfoLog(name, sizeof why, nullptr, why);
        logf("a shader program is wrong: %s", why);
        return;
    }
    if (!program_binary) return;
    int size = 0;
    real::glGetProgramiv(name, kBinaryLength, &size);
    if (size <= 0) return;
    std::string data((size_t)size, 0);
    GLenum format = 0;
    get_program_binary(name, size, &size, &format, data.data());
    if (size <= 0) return;
    data.resize((size_t)size);
    if (file) {
        Binary b{p.key, hash(data.data(), data.size(), p.key), format, (u32)size};
        fwrite(&b, sizeof b, 1, file);
        fwrite(data.data(), 1, data.size(), file);
        fflush(file);
    }
    binaries[p.key] = {format, std::move(data)};
}

// ----

static u64 key_of(const Program& p) {
    u64 h = driver_key;
    for (auto& s : p.shaders) h = hash(s.source.data(), s.source.size(), h ^ s.type);
    for (auto& [name, place] : p.attributes) h = hash(name.data(), name.size(), h ^ place);
    return h;
}

// Asks the driver only once for all programs that are the same.
template <class T, class F> static T remember(const char* question, u32 program, const std::string& about, F ask) {
    static std::unordered_map<std::string, T> answers;
    auto p = programs.find(program);
    if (p == programs.end() || !p->second.key) return gl_ask(ask);
    auto [i, first] = answers.try_emplace(question + std::to_string(p->second.key) + about);
    if (first) i->second = gl_ask(ask);
    return i->second;
}

struct Variable {  // of a program
    int length = 0, size = 0;
    GLenum type = 0;
    char name[256] = "";
};
template <auto* F> static void get_variable(u32 program, u32 i, int room, int* length, int* size, GLenum* type, char* name) {
    Variable v = remember<Variable>(F == &real::glGetActiveUniform ? "uniform" : "attribute", program, " " + std::to_string(i), [=] {
        Variable v;
        (*F)(program, i, sizeof v.name, &v.length, &v.size, &v.type, v.name);
        return v;
    });
    int n = std::clamp(v.length, 0, std::max(0, room - 1));
    if (length) *length = n;
    *size = v.size;
    *type = v.type;
    if (room > 0) memcpy(name, v.name, (size_t)n), name[n] = 0;
}

// The file only grows, by one program each time. It starts again with another driver, or where it is damaged.
static void read_binaries(const std::string& driver_name) {
    driver_key = hash(driver_name.data(), driver_name.size(), 1);
    std::wstring path = data_dir + L"\\shaders.bin";
    std::string all;
    read_file(path, all);
    size_t at = sizeof driver_key;
    if (all.size() >= at && !memcmp(all.data(), &driver_key, at)) {
        for (Binary b; at + sizeof b <= all.size(); at += sizeof b + b.size) {
            memcpy(&b, all.data() + at, sizeof b);
            if (b.size > all.size() - at - sizeof b || hash(all.data() + at + sizeof b, b.size, b.key) != b.check) break;
            binaries[b.key] = {b.format, all.substr(at + sizeof b, b.size)};
        }
    } else at = 0;
    file = _wfopen(path.c_str(), at ? L"r+b" : L"wb");
    if (!file) return;
    if (!at) fwrite(&driver_key, sizeof driver_key, 1, file), fflush(file);
    else if (_chsize_s(_fileno(file), (i64)at) || fseek(file, 0, SEEK_END)) fclose(std::exchange(file, nullptr));
    logf("%zu shader programs known", binaries.size());
}

// The next of some that were made in advance, because the game waits for the OpenGL thread each time.
template <class F> static u32 take(std::vector<u32>& spare, F make) {
    if (spare.empty())
        gl_ask([&] {
            for (int i = 0; i < 32; i++) spare.push_back(make());
        });
    u32 name = spare.back();
    spare.pop_back();
    return name;
}

void init_gl_programs(void* (*find)(const char*)) {
    int formats = 0;
    if (strstr((const char*)real::glGetString(GL_EXTENSIONS), "GL_OES_get_program_binary")) real::glGetIntegerv(kBinaryFormats, &formats);
    if (formats) {
        get_program_binary = (decltype(get_program_binary))find("glGetProgramBinaryOES");
        program_binary = (decltype(program_binary))find("glProgramBinaryOES");
        read_binaries(std::string((const char*)real::glGetString(GL_RENDERER)) + (const char*)real::glGetString(GL_VERSION));
    } else logf("the driver does not give shader programs out");

    bind("glCreateShader", +[](u32 type) -> u32 {
        static std::map<u32, std::vector<u32>> spare;
        u32 name = take(spare[type], [=] { return real::glCreateShader(type); });
        shaders[name] = {name, type, ""};
        return name;
    });
    bind("glCreateProgram", +[]() -> u32 {
        static std::vector<u32> spare;
        return take(spare, [] { return real::glCreateProgram(); });
    });
    bind("glShaderSource", +[](u32 shader, int n, const char* const* parts, const int* lengths) {
        std::string s;
        for (int i = 0; i < n; i++) lengths && lengths[i] >= 0 ? s.append(parts[i], (size_t)lengths[i]) : s.append(parts[i]);
        // Movie frames of a hardware decoder. Here they are normal textures.
        auto swap = [&](const std::string& from, const std::string& to) { for (size_t at; (at = s.find(from)) != s.npos;) s.replace(at, from.size(), to); };
        swap("#extension GL_OES_EGL_image_external : require", "");
        swap("samplerExternalOES", "sampler2D");
        shaders[shader].source = s;
    });
    bind("glCompileShader", +[](u32) {});  // only when no program like it is known
    bind("glGetShaderiv", +[](u32, u32 name, int* out) { *out = name == GL_COMPILE_STATUS; });  // a wrong one is found when it is linked
    bind("glDeleteShader", +[](u32 shader) {
        driver::glDeleteShader(shader);
        shaders.erase(shader);
    });
    bind("glAttachShader", +[](u32 program, u32 shader) {
        driver::glAttachShader(program, shader);
        programs[program].shaders.push_back(shaders[shader]);
    });
    bind("glDetachShader", +[](u32 program, u32 shader) {
        driver::glDetachShader(program, shader);
        std::erase_if(programs[program].shaders, [&](auto& s) { return s.name == shader; });
    });
    bind("glBindAttribLocation", +[](u32 program, u32 place, const char* name) {
        gl_do_with(name, strlen(name) + 1, [=](const void* copy) { real::glBindAttribLocation(program, place, (const char*)copy); });
        programs[program].attributes[name] = place;
    });
    bind("glLinkProgram", +[](u32 program) {
        Program& p = programs[program];
        for (auto& s : p.shaders)
            if (auto now = shaders.find(s.name); now != shaders.end()) s.source = now->second.source;
        p.key = key_of(p);
        auto* copy = new Program(p);
        gl_do([=] { link(program, *copy), delete copy; });
    });
    bind("glDeleteProgram", +[](u32 program) {
        driver::glDeleteProgram(program);
        programs.erase(program);
    });

    bind("glGetProgramiv", +[](u32 program, u32 name, int* out) {
        *out = remember<int>("value", program, " " + std::to_string(name), [=] {
            int x = 0;
            real::glGetProgramiv(program, name, &x);
            return x;
        });
    });
    bind("glGetUniformLocation", +[](u32 program, const char* name) -> int {
        return remember<int>("uniform", program, std::string("@") + name, [=] { return real::glGetUniformLocation(program, name); });
    });
    bind("glGetAttribLocation", +[](u32 program, const char* name) -> int {
        return remember<int>("attribute", program, std::string("@") + name, [=] { return real::glGetAttribLocation(program, name); });
    });
    bind("glGetActiveUniform", get_variable<&real::glGetActiveUniform>);
    bind("glGetActiveAttrib", get_variable<&real::glGetActiveAttrib>);
}
