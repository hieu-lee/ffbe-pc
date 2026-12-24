// The Java side of the game: objects, classes and the JNI functions the library calls.
#pragma once
#include <atomic>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "guest.h"

struct JavaClass;

struct Obj {
    std::atomic<int> refs{0};
    JavaClass* cls = nullptr;
    std::string text;         // String: UTF-8
    std::vector<u8> bytes;    // primitive arrays
    int width = 0;            // of one element
    std::vector<Obj*> items;  // object arrays, collections; holds references
    std::unordered_map<std::string, Obj*> fields;
    u64 value = 0;            // boxed numbers
    std::shared_ptr<void> host;
    virtual ~Obj();
};

struct Call {
    Cpu& c;
    Obj* self;  // the class for static methods
    const char* name;
    std::vector<u64> args;  // float and double as the bits of a double
    int i(int n) const { return (i32)args[n]; }
    i64 l(int n) const { return (i64)args[n]; }
    double d(int n) const { double x; memcpy(&x, &args[n], 8); return x; }
    float f(int n) const { return (float)d(n); }
    Obj* o(int n) const { return (Obj*)args[n]; }
    const std::string& s(int n) const { static const std::string none; return args[n] ? o(n)->text : none; }
};
using JavaFunction = u64 (*)(Call&);

struct JavaMethod {
    JavaClass* cls;
    std::string name, signature;
    std::string arguments;  // one letter each: Z B C S I J F D L
    char result;
    bool is_static;
    JavaFunction run = nullptr;
    bool reported = false;
};
struct JavaField { JavaClass* cls; std::string name, signature; };

struct JavaClass : Obj {
    std::string name;
    std::unordered_map<std::string, JavaMethod*> methods;  // by name + signature
    std::unordered_map<std::string, JavaField*> static_fields, object_fields;
    std::unordered_map<std::string, u64> natives;
};

JavaClass* java_class(const std::string& name);

// Registers Java code written here. `signature` may be left out when the name is enough.
void java(const char* cls, const char* method, JavaFunction f, const char* signature = "");
// Sets a static field: numbers as they are, objects with one reference kept.
void java_field(const char* cls, const char* field, u64 value);

// New objects belong to the local references of the running native call.
Obj* local(Obj* o);
Obj* retain(Obj* o);
void release(Obj* o);
Obj* new_object(const char* cls);
Obj* new_string(const std::string& s);
Obj* new_bytes(const void* p, size_t n);
template <class T> Obj* new_array(const char* cls, const std::vector<T>& v) {
    Obj* a = new_object(cls);
    a->width = sizeof(T);
    a->bytes.assign((u8*)v.data(), (u8*)(v.data() + v.size()));
    return a;
}
Obj* new_objects(const std::vector<Obj*>& items);
inline u64 from_float(float x) { double d = x; u64 r; memcpy(&r, &d, 8); return r; }
inline u64 from_double(double d) { u64 r; memcpy(&r, &d, 8); return r; }

u64 jni_env();
extern u64 java_vm;
u64 native_method(const std::string& cls, const std::string& method);  // 0 when missing

struct LocalFrame {  // releases the local references made while it lives
    size_t mark;
    LocalFrame();
    ~LocalFrame();
};

// Calls a native method of a Java class as Java would.
template <class... A> u64 call_native(const std::string& cls, const std::string& method, A... a) {
    u64 fn = native_method(cls, method);
    if (!fn) { logf("native method %s.%s is missing", cls.c_str(), method.c_str()); return 0; }
    LocalFrame frame;
    return guest_call(fn, jni_env(), (Obj*)java_class(cls), a...);
}

void init_java();  // the classes, in java.cpp
