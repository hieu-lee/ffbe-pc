// Runs the ARM64 code of the game without this port, to have something to compare with: a small program for
// ARM64 Linux that loads libgame.so and the test library, calls formulas() and prints the results.
// tests/original.sh builds it and runs it in QEMU.
#include <elf.h>
#include <errno.h>
#include <link.h>
#include <math.h>
#include <pthread.h>
#include <setjmp.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <ucontext.h>
#include <unistd.h>

#include <map>
#include <string>
#include <vector>

struct Name { const char* name; void* address; };
extern const Name c_library[];  // written by original.sh: every function of the C library that the game needs and glibc has

static jmp_buf after_constructor;
static bool in_constructor;
extern "C" void missing(const char* name) {
    if (in_constructor) longjmp(after_constructor, 1);
    fprintf(stderr, "the game needs %s here\n", name);
    exit(2);
}

// One thread, so locks have nothing to do. The structures of the phone are smaller than those of glibc.
static int nothing() { return 0; }
static int once(int* done, void (*f)()) {
    if (!*done) *done = 1, f();
    return 0;
}
static void* thread_values[128];
static int key_create(int* key, void (*)(void*)) {
    static int count;
    *key = count++;
    return 0;
}
static void* get_value(int key) { return thread_values[key]; }
static int set_value(int key, const void* x) { return thread_values[key] = (void*)x, 0; }

struct Library { unsigned char* base; const Elf64_Phdr* headers; int count; std::map<std::string, void*> names; };
static std::vector<Library> libraries;
static int each_library(int (*f)(dl_phdr_info*, size_t, void*), void* data) {
    for (Library& l : libraries) {
        dl_phdr_info info{};
        info.dlpi_addr = (Elf64_Addr)l.base;
        info.dlpi_name = "";
        info.dlpi_phdr = l.headers;
        info.dlpi_phnum = (Elf64_Half)l.count;
        if (int r = f(&info, sizeof info, data)) return r;
    }
    return 0;
}
static long checked_length(const char* s, size_t) { return (long)strlen(s); }
static void* a_locale(...) { return (void*)"C"; }
static long double to_long_double(const char* s, char** end, void*) { return strtold(s, end); }
static long long to_long(const char* s, char** end, int base, void*) { return strtoll(s, end, base); }
static unsigned long long to_unsigned(const char* s, char** end, int base, void*) { return strtoull(s, end, base); }

// The buffer of the phone is smaller than that of glibc.
asm(".global own_setjmp, own_longjmp\n.type own_setjmp, %function\n.type own_longjmp, %function\nown_setjmp: stp x19, x20, [x0]; stp x21, x22, [x0, 16]; stp x23, x24, [x0, 32]; stp x25, x26, [x0, 48]; stp x27, x28, [x0, 64]; stp x29, x30, [x0, 80];"
    " mov x2, sp; str x2, [x0, 96]; stp d8, d9, [x0, 104]; stp d10, d11, [x0, 120]; stp d12, d13, [x0, 136]; stp d14, d15, [x0, 152]; mov w0, 0; ret\n"
    "own_longjmp: ldp x19, x20, [x0]; ldp x21, x22, [x0, 16]; ldp x23, x24, [x0, 32]; ldp x25, x26, [x0, 48]; ldp x27, x28, [x0, 64]; ldp x29, x30, [x0, 80];"
    " ldr x2, [x0, 96]; mov sp, x2; ldp d8, d9, [x0, 104]; ldp d10, d11, [x0, 120]; ldp d12, d13, [x0, 136]; ldp d14, d15, [x0, 152]; cmp w1, 0; csinc w0, w1, wzr, ne; ret\n");
extern "C" int own_setjmp(long*);
extern "C" void own_longjmp(long*, int);

static void* find(const std::string& name) {
    static const std::map<std::string, void*> own = {
        {"__errno", (void*)__errno_location}, {"pthread_once", (void*)once}, {"pthread_key_create", (void*)key_create}, {"pthread_getspecific", (void*)get_value},
        {"pthread_setspecific", (void*)set_value}, {"dl_iterate_phdr", (void*)each_library}, {"__strlen_chk", (void*)checked_length}, {"__cxa_atexit", (void*)nothing},
        {"setjmp", (void*)own_setjmp}, {"sigsetjmp", (void*)own_setjmp}, {"longjmp", (void*)own_longjmp}, {"siglongjmp", (void*)own_longjmp},
        {"newlocale", (void*)a_locale}, {"uselocale", (void*)a_locale}, {"freelocale", (void*)nothing}, {"strtold_l", (void*)to_long_double}, {"strtoll_l", (void*)to_long}, {"strtoull_l", (void*)to_unsigned}};
    if (auto i = own.find(name); i != own.end()) return i->second;
    if (name.starts_with("pthread_mutex") || name.starts_with("pthread_cond") || name.starts_with("pthread_rwlock")) return (void*)nothing;
    for (Library& l : libraries)
        if (auto i = l.names.find(name); i != l.names.end()) return i->second;
    for (const Name* n = c_library; n->name; n++)
        if (name == n->name) return n->address;
    return nullptr;
}

// ldr x0, name; ldr x16, missing; br x16
static void* stub_for(const char* name) {
    static unsigned* at;
    static int left;
    if (!left) at = (unsigned*)mmap(nullptr, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0), left = 2048;
    unsigned* s = at;
    s[0] = 0x58000080, s[1] = 0x580000b0, s[2] = 0xd61f0200, s[3] = 0;
    *(const char**)(s + 4) = strdup(name);
    *(void**)(s + 6) = (void*)missing;
    at += 8, left--;
    return s;
}

static void load(const char* path) {
    FILE* f = fopen(path, "rb");
    if (!f) exit(fprintf(stderr, "cannot open %s\n", path));
    fseek(f, 0, SEEK_END);
    std::vector<char> file((size_t)ftell(f));
    rewind(f);
    if (fread(file.data(), 1, file.size(), f) != file.size()) exit(3);
    fclose(f);
    auto* header = (Elf64_Ehdr*)file.data();
    auto* ph = (Elf64_Phdr*)(file.data() + header->e_phoff);
    size_t size = 0;
    for (int i = 0; i < header->e_phnum; i++)
        if (ph[i].p_type == PT_LOAD) size = std::max<size_t>(size, ph[i].p_vaddr + ph[i].p_memsz);
    auto* base = (unsigned char*)mmap(nullptr, size + 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    Elf64_Dyn* dynamic = nullptr;
    for (int i = 0; i < header->e_phnum; i++) {
        if (ph[i].p_type == PT_LOAD) memcpy(base + ph[i].p_vaddr, file.data() + ph[i].p_offset, ph[i].p_filesz);
        if (ph[i].p_type == PT_DYNAMIC) dynamic = (Elf64_Dyn*)(base + ph[i].p_vaddr);
    }
    std::map<long, unsigned long> tag;
    for (; dynamic->d_tag; dynamic++) tag[dynamic->d_tag] = dynamic->d_un.d_val;
    auto* symbols = (Elf64_Sym*)(base + tag[DT_SYMTAB]);
    auto* strings = (char*)(base + tag[DT_STRTAB]);
    size_t count = ((unsigned*)(base + tag[DT_HASH]))[1];
    libraries.push_back({base, (Elf64_Phdr*)(base + header->e_phoff), header->e_phnum, {}});
    for (size_t i = 1; i < count; i++)
        if (symbols[i].st_shndx) libraries.back().names.emplace(strings + symbols[i].st_name, base + symbols[i].st_value);
    auto relocate = [&](Elf64_Rela* r, size_t n) {
        for (Elf64_Rela* end = r + n; r < end; r++) {
            auto* where = (unsigned long*)(base + r->r_offset);
            if (ELF64_R_TYPE(r->r_info) == R_AARCH64_RELATIVE) {
                *where = (unsigned long)base + r->r_addend;
                continue;
            }
            const Elf64_Sym& s = symbols[ELF64_R_SYM(r->r_info)];
            void* a = s.st_shndx ? base + s.st_value : find(strings + s.st_name);
            if (!a && ELF64_ST_BIND(s.st_info) != STB_WEAK) a = stub_for(strings + s.st_name);
            *where = (unsigned long)a + (a ? r->r_addend : 0);
        }
    };
    relocate((Elf64_Rela*)(base + tag[DT_RELA]), tag[DT_RELASZ] / sizeof(Elf64_Rela));
    relocate((Elf64_Rela*)(base + tag[DT_JMPREL]), tag[DT_PLTRELSZ] / sizeof(Elf64_Rela));
    __builtin___clear_cache((char*)base, (char*)base + size);
    auto* constructors = (void (**)())(base + tag[DT_INIT_ARRAY]);
    volatile int skipped = 0;
    for (volatile unsigned long i = 0; i < tag[DT_INIT_ARRAYSZ] / 8; i = i + 1) {
        in_constructor = true;
        if (setjmp(after_constructor)) skipped = skipped + 1;
        else if (constructors[i] && constructors[i] != (void (*)()) - 1) constructors[i]();
        in_constructor = false;
    }
    fprintf(stderr, "%s: %zu names, %d constructors need more of the phone\n", path, count, skipped);
}

static void crashed(int, siginfo_t* info, void* context) {
    auto& registers = ((ucontext_t*)context)->uc_mcontext;
    for (Library& l : libraries) fprintf(stderr, "library at %p\n", l.base);
    fprintf(stderr, "crash at %llx, called from %llx, address %p\n", registers.pc, registers.regs[30], info->si_addr);
    for (int i = 0; i < 31; i++) fprintf(stderr, "x%d %llx%s", i, registers.regs[i], i % 6 == 5 ? "\n" : "  ");
    fprintf(stderr, "sp %llx\n", registers.sp);
    _exit(4);
}

int main(int, char** argv) {
    struct sigaction action{};
    action.sa_sigaction = crashed;
    action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, nullptr);
    setenv("OPENSSL_armcap", "0x3d", 1);
    load(argv[1]);
    load(argv[2]);
    fputs(((const char* (*)())libraries[1].names["formulas"])(), stdout);
}
