#include "jni.h"

#include <mimalloc.h>

#include <algorithm>
#include <map>
#include <mutex>

#include "host.h"
#include "libc.h"

static std::recursive_mutex java_lock, monitor_lock;
static std::unordered_map<std::string, JavaClass*> classes;
static std::unordered_map<std::string, JavaFunction> functions;  // "class.method" or "class.methodsignature"
static std::unordered_map<std::string, u64> statics;
static thread_local bool exception_pending;

Obj::~Obj() {
    for (Obj* o : items) release(o);
    for (auto& [n, o] : fields)
        if (o) release(o);
}

JavaClass* java_class(const std::string& name) {
    std::lock_guard l(java_lock);
    auto& c = classes[name];
    if (!c) {
        c = new JavaClass;
        c->refs = 1 << 30;
        c->name = name;
        c->cls = name == "java/lang/Class" ? c : java_class("java/lang/Class");
    }
    return c;
}

void java(const char* cls, const char* method, JavaFunction f, const char* signature) {
    functions[std::string(cls) + "." + method + signature] = f;
}
void java_field(const char* cls, const char* field, u64 value) { statics[std::string(cls) + "." + field] = value; }

Obj* retain(Obj* o) {
    if (o) o->refs++;
    return o;
}
void release(Obj* o) {
    if (o && --o->refs == 0) delete o;
}
Obj* local(Obj* o) {
    if (o) {
        o->refs++;
        cpu().locals.push_back(o);
    }
    return o;
}
LocalFrame::LocalFrame() : mark(cpu().locals.size()) {}
LocalFrame::~LocalFrame() {
    auto& l = cpu().locals;
    while (l.size() > mark) {
        Obj* o = (Obj*)l.back();
        l.pop_back();
        release(o);
    }
}

static void drop_local(Obj* o) {
    auto& l = cpu().locals;
    for (size_t i = l.size(); i--;)
        if (l[i] == o) {
            l.erase(l.begin() + (i64)i);
            release(o);
            return;
        }
}

Obj* new_object(const char* cls) {
    Obj* o = new Obj;
    o->cls = java_class(cls);
    return local(o);
}
Obj* new_string(const std::string& s) {
    static JavaClass* string = java_class("java/lang/String");
    Obj* o = new Obj;
    o->cls = string;
    o->text = s;
    return local(o);
}
Obj* new_bytes(const void* p, size_t n) {
    Obj* a = new_object("[B");
    a->width = 1;
    a->bytes.assign((u8*)p, (u8*)p + n);
    return a;
}
Obj* new_objects(const std::vector<Obj*>& items) {
    Obj* a = new_object("[Ljava/lang/Object;");
    for (Obj* o : items) a->items.push_back(retain(o));
    return a;
}

// ---- methods

static JavaMethod* find_method(JavaClass* cls, const char* name, const char* signature, bool is_static) {
    std::lock_guard l(java_lock);
    auto& m = cls->methods[std::string(name) + signature];
    if (m) return m;
    m = new JavaMethod{cls, name, signature, {}, 'V', is_static};
    const char* p = signature + 1;
    while (*p && *p != ')') {
        bool array = *p == '[';
        while (*p == '[') p++;
        m->arguments += array ? 'L' : *p;
        if (*p == 'L') p = strchr(p, ';');
        p++;
    }
    m->result = *p && p[1] ? (p[1] == '[' ? 'L' : p[1]) : 'V';
    std::string key = cls->name + "." + name;
    auto f = functions.find(key + signature);
    if (f == functions.end()) f = functions.find(key);
    if (f == functions.end()) f = functions.find("java/lang/Object." + std::string(name));
    if (f != functions.end()) m->run = f->second;
    return m;
}

template <class Reader> static u64 invoke(Cpu& c, Obj* self, JavaMethod* m, Reader& r, bool values) {
    if (!m->run) {
        if (!m->reported) logf("JAVA MISSING %s%s.%s%s", m->is_static ? "static " : "", m->cls->name.c_str(), m->name.c_str(), m->signature.c_str());
        m->reported = true;
        // Native code seldom expects a missing text.
        return m->signature.ends_with(")Ljava/lang/String;") ? (u64)new_string("") : 0;
    }
    Call call{c, self, m->name.c_str(), {}};
    call.args.reserve(m->arguments.size());
    for (char t : m->arguments) {
        if (t == 'F' || t == 'D') {
            if (values) {  // jvalue array: a float is stored as a float
                u64 w = r.word();
                if (t == 'F') { float f; memcpy(&f, &w, 4); w = from_float(f); }
                call.args.push_back(w);
            } else call.args.push_back(from_double(r.real()));
        } else {
            u64 w = r.word();
            if (t == 'I') w = (u64)(i64)(i32)w;
            else if (t == 'Z') w = (u8)w;
            call.args.push_back(w);
        }
    }
    return m->run(call);
}

struct JValues {
    u64* at;
    u64 word() { return *at++; }
    double real() { double d; memcpy(&d, at++, 8); return d; }
};

static void answer(Cpu& c, const JavaMethod* m, u64 r) {
    double d;
    memcpy(&d, &r, 8);
    if (m->result == 'F') c.s(0, (float)d);
    else if (m->result == 'D') c.d(0, d);
    else c.r[0] = r;
}

// The three call forms: variable arguments, va_list, jvalue array. The method is x2, or x3
// for the "nonvirtual" calls.
template <int Form, int MethodAt> static void call_method(Cpu& c) {
    Obj* self = (Obj*)c.r[1];
    auto* m = (JavaMethod*)c.r[MethodAt];
    u64 result = 0;
    if (!self || !m) { logf("JNI call without %s", self ? "method" : "object"); c.r[0] = 0; return; }
    if (Form == 0) {
        Args a(c);
        a.gp = MethodAt + 1;
        result = invoke(c, self, m, a, false);
    } else if (Form == 1) {
        VaList a = *(VaList*)c.r[MethodAt + 1];
        result = invoke(c, self, m, a, false);
    } else {
        JValues a{(u64*)c.r[MethodAt + 1]};
        result = invoke(c, self, m, a, true);
    }
    answer(c, m, result);
}

template <int Form> static void new_java_object(Cpu& c) {
    auto* cls = (JavaClass*)c.r[1];
    auto* m = (JavaMethod*)c.r[2];
    Obj* o = new Obj;
    o->cls = cls;
    local(o);
    if (m) {
        m->result = 'V';
        if (Form == 0) { Args a(c); a.gp = 3; invoke(c, o, m, a, false); }
        else if (Form == 1) { VaList a = *(VaList*)c.r[3]; invoke(c, o, m, a, false); }
        else { JValues a{(u64*)c.r[3]}; invoke(c, o, m, a, true); }
    }
    c.r[0] = (u64)o;
}

// ---- fields

static JavaField* find_field(JavaClass* cls, const char* name, const char* signature, bool is_static) {
    std::lock_guard l(java_lock);
    auto& f = (is_static ? cls->static_fields : cls->object_fields)[name];
    if (!f) f = new JavaField{cls, name, signature};
    return f;
}

static u64 static_value(JavaField* f) {
    std::lock_guard l(java_lock);
    auto i = statics.find(f->cls->name + "." + f->name);
    if (i != statics.end()) return i->second;
    logf("JAVA MISSING field %s.%s %s", f->cls->name.c_str(), f->name.c_str(), f->signature.c_str());
    return statics[f->cls->name + "." + f->name] = 0;
}

static u64 object_value(Obj* o, JavaField* f) {
    if (f->signature[0] == 'L' || f->signature[0] == '[') {
        auto i = o->fields.find(f->name);
        return i == o->fields.end() ? 0 : (u64)local(i->second);
    }
    auto i = o->fields.find(f->name);
    return i == o->fields.end() ? 0 : i->second->value;
}

static void set_object_value(Obj* o, JavaField* f, u64 v) {
    Obj*& slot = o->fields[f->name];
    if (f->signature[0] == 'L' || f->signature[0] == '[') {
        retain((Obj*)v);
        if (slot) release(slot);
        slot = (Obj*)v;
    } else {
        if (!slot) { slot = new Obj; slot->refs = 1; }
        slot->value = v;
    }
}

// ---- strings

static std::u16string utf16(const std::string& s) {
    std::wstring w = wide(s);
    return {w.begin(), w.end()};
}
static std::string utf8(const u16* s, size_t n) { return narrow(std::wstring((const wchar_t*)s, n)); }

// ---- the table

static u64 table[233], vm_table[8];
static u64* env = table;
static u64* vm = vm_table;
u64 java_vm = (u64)&vm;
u64 jni_env() { return (u64)&env; }

static void missing(Cpu&, void* n) { die("JNI function %d is not written yet", (int)(u64)n); }

template <class R, class... A> static void set(int at, R (*f)(A...)) { table[at] = bind("jni", f, Runs::outside); }
static void set_raw(int at, void (*f)(Cpu&)) { table[at] = bind_raw("jni", f, Runs::outside); }

template <class T> static void array_functions(int k, const char* cls) {
    static const char* name;
    name = cls;
    set(175 + k, +[](void*, int n) { return new_array<T>(name, std::vector<T>((size_t)n)); });
    set(183 + k, +[](void*, Obj* a, u8* copy) { if (copy) *copy = 0; return a->bytes.data(); });
    set(191 + k, +[](void*, Obj*, void*, int) {});
    set(199 + k, +[](void*, Obj* a, int at, int n, void* to) {
        if (at < 0 || n < 0 || (u64)(at + n) * sizeof(T) > a->bytes.size()) { logf("JNI array read outside the array"); return; }
        memcpy(to, a->bytes.data() + at * sizeof(T), n * sizeof(T));
    });
    set(207 + k, +[](void*, Obj* a, int at, int n, const void* from) {
        if (at < 0 || n < 0 || (u64)(at + n) * sizeof(T) > a->bytes.size()) { logf("JNI array write outside the array"); return; }
        memcpy(a->bytes.data() + at * sizeof(T), from, n * sizeof(T));
    });
}

u64 native_method(const std::string& cls, const std::string& method) {
    static std::mutex lock;
    static std::map<std::pair<std::string, std::string>, u64> found;
    std::lock_guard l(lock);
    u64& at = found[{cls, method}];
    if (at) return at;
    JavaClass* c = java_class(cls);
    auto i = c->natives.find(method);
    if (i != c->natives.end()) return at = i->second;
    std::string symbol = "Java_";
    for (const std::string& part : {cls, method}) {
        for (char x : part) symbol += x == '/' ? "_" : x == '_' ? "_1" : x == '$' ? "_00024" : std::string(1, x);
        symbol += '_';
    }
    symbol.pop_back();
    return at = game_symbol(symbol.c_str());
}

void init_jni() {
    for (int i = 4; i < 233; i++) table[i] = make_import("jni", missing, (void*)(u64)i, Runs::inside);
    set(4, +[](void*) { return 0x10006; });
    set(6, +[](void*, const char* n) { return java_class(n); });
    set(10, +[](void*, void*) { return java_class("java/lang/Object"); });
    set(11, +[](void*, void*, void*) { return 1; });
    set(13, +[](void*, Obj* e) { logf("JNI Throw %s", e ? e->cls->name.c_str() : ""); exception_pending = true; return 0; });
    set(14, +[](void*, JavaClass* c, const char* text) { logf("JNI ThrowNew %s: %s", c->name.c_str(), text); exception_pending = true; return 0; });
    set(15, +[](void*) { return exception_pending ? new_object("java/lang/Throwable") : nullptr; });
    set(16, +[](void*) {});
    set(17, +[](void*) { exception_pending = false; });
    set(18, +[](void*, const char* text) { die("JNI FatalError: %s", text); });
    set(19, +[](void*, int) { cpu().locals.push_back(nullptr); return 0; });
    set(20, +[](void*, Obj* keep) {
        retain(keep);
        auto& l = cpu().locals;
        while (!l.empty()) {
            Obj* o = (Obj*)l.back();
            l.pop_back();
            if (!o) break;
            release(o);
        }
        if (keep) l.push_back(keep);
        return keep;
    });
    set(21, +[](void*, Obj* o) { return retain(o); });
    set(22, +[](void*, Obj* o) { release(o); });
    set(23, +[](void*, Obj* o) { if (o) drop_local(o); });
    set(24, +[](void*, Obj* a, Obj* b) -> int { return a == b; });
    set(25, +[](void*, Obj* o) { return local(o); });
    set(26, +[](void*, int) { return 0; });
    set(27, +[](void*, JavaClass* c) { return new_object(c->name.c_str()); });
    set_raw(28, new_java_object<0>);
    set_raw(29, new_java_object<1>);
    set_raw(30, new_java_object<2>);
    set(31, +[](void*, Obj* o) { return (Obj*)(o ? o->cls : nullptr); });
    set(32, +[](void*, Obj* o, JavaClass* c) -> int { return !o || o->cls == c || c->name == "java/lang/Object"; });
    set(33, +[](void*, JavaClass* c, const char* n, const char* s) { return find_method(c, n, s, false); });
    set(113, +[](void*, JavaClass* c, const char* n, const char* s) { return find_method(c, n, s, true); });
    for (int t = 0; t < 10; t++) {
        set_raw(34 + t * 3, call_method<0, 2>), set_raw(35 + t * 3, call_method<1, 2>), set_raw(36 + t * 3, call_method<2, 2>);
        set_raw(64 + t * 3, call_method<0, 3>), set_raw(65 + t * 3, call_method<1, 3>), set_raw(66 + t * 3, call_method<2, 3>);
        set_raw(114 + t * 3, call_method<0, 2>), set_raw(115 + t * 3, call_method<1, 2>), set_raw(116 + t * 3, call_method<2, 2>);
    }
    set(94, +[](void*, JavaClass* c, const char* n, const char* s) { return find_field(c, n, s, false); });
    set(144, +[](void*, JavaClass* c, const char* n, const char* s) { return find_field(c, n, s, true); });
    for (int t = 0; t < 7; t++) {
        set(95 + t, +[](void*, Obj* o, JavaField* f) { return object_value(o, f); });
        set(145 + t, +[](void*, void*, JavaField* f) { u64 v = static_value(f); return f->signature[0] == 'L' || f->signature[0] == '[' ? (u64)local((Obj*)v) : v; });
        set(104 + t, +[](void*, Obj* o, JavaField* f, u64 v) { set_object_value(o, f, v); });
        set(154 + t, +[](void*, void*, JavaField* f, u64 v) { java_field(f->cls->name.c_str(), f->name.c_str(), v); });
    }
    set(163, +[](void*, const u16* s, int n) { return new_string(utf8(s, n)); });
    set(164, +[](void*, Obj* s) { return (int)utf16(s->text).size(); });
    set(165, +[](void*, Obj* s, u8* copy) {
        std::u16string u = utf16(s->text);
        u16* r = (u16*)mi_calloc(u.size() + 1, 2);
        memcpy(r, u.data(), u.size() * 2);
        if (copy) *copy = 1;
        return r;
    });
    set(166, +[](void*, void*, void* p) { mi_free(p); });
    set(167, +[](void*, const char* s) { return s ? new_string(s) : nullptr; });
    set(168, +[](void*, Obj* s) { return (int)s->text.size(); });
    set(169, +[](void*, Obj* s, u8* copy) -> char* {
        if (!s) return nullptr;
        if (copy) *copy = 1;
        char* r = (char*)mi_malloc(s->text.size() + 1);
        memcpy(r, s->text.c_str(), s->text.size() + 1);
        return r;
    });
    set(170, +[](void*, void*, void* p) { mi_free(p); });
    set(171, +[](void*, Obj* a) { return (int)(a->width ? a->bytes.size() / a->width : a->items.size()); });
    set(172, +[](void*, int n, JavaClass* c, Obj* fill) {
        Obj* a = new_object(("[L" + c->name + ";").c_str());
        for (; n--;) a->items.push_back(retain(fill));
        return a;
    });
    set(173, +[](void*, Obj* a, u32 i) { return i < a->items.size() ? local(a->items[i]) : nullptr; });
    set(174, +[](void*, Obj* a, u32 i, Obj* o) { if (i < a->items.size()) { retain(o); release(a->items[i]); a->items[i] = o; } });
    array_functions<u8>(0, "[Z");
    array_functions<signed char>(1, "[B");
    array_functions<u16>(2, "[C");
    array_functions<i16>(3, "[S");
    array_functions<i32>(4, "[I");
    array_functions<i64>(5, "[J");
    array_functions<float>(6, "[F");
    array_functions<double>(7, "[D");
    set(215, +[](void*, JavaClass* c, const u64* m, int n) {
        for (; n--; m += 3) {
            logf("native %s.%s%s", c->name.c_str(), (char*)m[0], (char*)m[1]);
            c->natives[(char*)m[0]] = m[2];
        }
        return 0;
    });
    set(216, +[](void*, void*) { return 0; });
    set(217, +[](void*, void*) { monitor_lock.lock(); return 0; });
    set(218, +[](void*, void*) { monitor_lock.unlock(); return 0; });
    set(219, +[](void*, u64* out) { *out = java_vm; return 0; });
    set(221, +[](void*, Obj* s, int at, int n, char* to) { memcpy(to, s->text.data() + at, n); to[n] = 0; });
    table[222] = table[183];
    table[223] = table[191];
    table[224] = table[165];
    table[225] = table[166];
    table[226] = table[21];
    table[227] = table[22];
    set(228, +[](void*) -> int { return exception_pending; });
    set(229, +[](void*, void* p, i64 n) { Obj* o = new_object("java/nio/ByteBuffer"); o->value = (u64)p; (void)n; return o; });
    set(230, +[](void*, Obj* o) { return o ? o->value : 0; });
    set(232, +[](void*, Obj* o) { return o ? 2 : 0; });

    vm_table[3] = bind("jvm", +[](void*) { return 0; });
    auto attach = +[](void*, u64* out, void*) { *out = jni_env(); return 0; };
    vm_table[4] = bind("jvm", attach);
    vm_table[5] = bind("jvm", +[](void*) { return 0; });
    vm_table[6] = bind("jvm", +[](void*, u64* out, int) { *out = jni_env(); return 0; });
    vm_table[7] = bind("jvm", attach);
    init_java();
}
