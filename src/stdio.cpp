// Formatted text, files and directories of the phone's C library.
#include "guest.h"

#include <fcntl.h>
#include <io.h>
#include <windows.h>

#include <mimalloc.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <list>
#include <mutex>
#include <optional>
#include <string_view>
#include <unordered_map>

#include "host.h"
#include "libc.h"
#include "packs.h"
#include "tables.h"

// ---- printf

template <class Reader> static void format_into(std::string& out, const char* f, Reader& a) {
    char spec[48], b[512];
    while (*f) {
        const char* p = strchr(f, '%');
        if (!p) { out += f; return; }
        out.append(f, p - f);
        f = p + 1;
        if (*f == '%') { out += '%'; f++; continue; }
        std::string flags;
        while (*f && strchr("-+ #0'", *f)) { if (*f != '\'') flags += *f; f++; }
        int width = -1, precision = -1;
        if (*f == '*') { width = (i32)a.word(); f++; if (width < 0) { flags += '-'; width = -width; } }
        else if (*f >= '0' && *f <= '9') { width = 0; while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0'; }
        if (*f == '.') {
            f++;
            precision = 0;
            if (*f == '*') { precision = (i32)a.word(); f++; }
            else while (*f >= '0' && *f <= '9') precision = precision * 10 + *f++ - '0';
        }
        int size = 4;
        bool quad = false;
        for (;; f++) {
            if (*f == 'h') size = size == 2 ? 1 : 2;
            else if (*f == 'l' || *f == 'j' || *f == 'z' || *f == 't' || *f == 'q') size = 8;
            else if (*f == 'L') quad = true, size = 8;
            else break;
        }
        char type = *f ? *f++ : 0;
        auto number = [&](const char* modifier, auto value) {
            int n = __mingw_snprintf(spec, sizeof spec, "%%%s", flags.c_str());
            if (width >= 0) n += __mingw_snprintf(spec + n, sizeof spec - n, "%d", width);
            if (precision >= 0) n += __mingw_snprintf(spec + n, sizeof spec - n, ".%d", precision);
            __mingw_snprintf(spec + n, sizeof spec - n, "%s%c", modifier, type);
            int l = __mingw_snprintf(b, sizeof b, spec, value);
            if (l < (int)sizeof b) { out.append(b, l); return; }
            std::string big(l + 1, 0);
            __mingw_snprintf(big.data(), big.size(), spec, value);
            out.append(big, 0, l);
        };
        auto text = [&](const char* s, u64 n) {
            u64 pad = width > (i64)n ? width - n : 0;
            bool left = flags.find('-') != flags.npos;
            if (!left) out.append(pad, ' ');
            out.append(s, n);
            if (left) out.append(pad, ' ');
        };
        switch (type) {
        case 'd': case 'i': {
            i64 x = (i64)a.word();
            x = size == 1 ? (signed char)x : size == 2 ? (i16)x : size == 4 ? (i32)x : x;
            number("ll", (long long)x);
            break;
        }
        case 'u': case 'x': case 'X': case 'o': {
            u64 x = a.word();
            x = size == 1 ? (u8)x : size == 2 ? (u16)x : size == 4 ? (u32)x : x;
            number("ll", (unsigned long long)x);
            break;
        }
        case 'e': case 'E': case 'f': case 'F': case 'g': case 'G': case 'a': case 'A':
            if (quad) number("L", (long double)a.quad());
            else number("", a.real());
            break;
        case 'c': case 'C': {
            u32 c = (u32)a.word();
            char u[4];
            if (type == 'C' || size == 8) { int n = encode_utf8(c, u); text(u, n > 0 ? n : 0); }
            else { u[0] = (char)c; text(u, 1); }
            break;
        }
        case 's': case 'S': {
            u64 s = a.word();
            if (!s) { text("(null)", 6); break; }
            if (type == 'S' || size == 8) { std::string t = from_wide32((u32*)s, precision >= 0 ? precision : ~0ull); text(t.c_str(), t.size()); break; }
            text((char*)s, precision >= 0 ? strnlen((char*)s, precision) : strlen((char*)s));
            break;
        }
        case 'p': {
            int n = __mingw_snprintf(b, sizeof b, "0x%llx", (unsigned long long)a.word());
            text(b, n);
            break;
        }
        case 'm': text("error", 5); break;
        case 'n': *(i32*)a.word() = (i32)out.size(); break;
        default: logf("printf type '%c' is not supported", type);
        }
    }
}

std::string format_text(const char* f, VaList& a) { std::string s; format_into(s, f, a); return s; }
std::string format_text(const char* f, Args& a) { std::string s; format_into(s, f, a); return s; }

static i32 deliver(char* to, u64 size, const std::string& s) {
    if (size) {
        u64 n = std::min<u64>(s.size(), size - 1);
        memcpy(to, s.data(), n);
        to[n] = 0;
    }
    return (i32)s.size();
}

// ---- scanf

static int scan(const char* s, const char* f, VaList* va, Args* args) {
    auto pointer = [&] { return va ? va->word() : args->word(); };
    const char* start = s;
    int done = 0;
    auto skip = [&] { while (*s == ' ' || (*s >= 9 && *s <= 13)) s++; };
    for (; *f; f++) {
        if (*f == ' ' || (*f >= 9 && *f <= 13)) { skip(); continue; }
        if (*f != '%') { if (*s != *f) return *s || done ? done : -1; s++; continue; }
        if (*++f == '%') { skip(); if (*s != '%') return done; s++; continue; }
        bool store = true;
        if (*f == '*') store = false, f++;
        int width = 0;
        while (*f >= '0' && *f <= '9') width = width * 10 + *f++ - '0';
        int size = 4;
        for (;; f++) {
            if (*f == 'h') size = size == 2 ? 1 : 2;
            else if (*f == 'l' || *f == 'j' || *f == 'z' || *f == 't' || *f == 'q') size = 8;
            else if (*f == 'L') size = 16;
            else break;
        }
        char type = *f;
        if (type == 'n') { if (store) *(i32*)pointer() = (i32)(s - start); continue; }
        if (type != 'c' && type != '[') skip();
        if (!*s) return done ? done : -1;
        if (type == 'c') {
            char* to = store ? (char*)pointer() : nullptr;
            for (int i = 0, n = width ? width : 1; i < n; i++) { if (!*s) return done; if (to) to[i] = *s; s++; }
        } else if (type == 's' || type == '[') {
            bool set[256] = {}, negate = false;
            if (type == '[') {
                f++;
                if (*f == '^') negate = true, f++;
                bool first = true;
                for (; *f && (*f != ']' || first); f++, first = false) {
                    if (f[1] == '-' && f[2] && f[2] != ']') { for (int c = (u8)*f; c <= (u8)f[2]; c++) set[c] = true; f += 2; }
                    else set[(u8)*f] = true;
                }
            } else {
                negate = true;
                for (int c : {9, 10, 11, 12, 13, 32}) set[c] = true;
            }
            char* to = store ? (char*)pointer() : nullptr;
            int n = 0;
            for (; *s && set[(u8)*s] != negate && (!width || n < width); n++, s++) if (to) to[n] = *s;
            if (!n) return done;
            if (to) to[n] = 0;
        } else {
            char b[512];
            int n = 0, limit = width ? std::min(width, 511) : 511;
            for (; n < limit && s[n] && s[n] != ' '; n++) b[n] = s[n];
            b[n] = 0;
            char* e = b;
            bool real = strchr("aefgAEFG", type);
            double d = 0;
            u64 x = 0;
            if (real) d = strtod(b, &e);
            else {
                int base = type == 'd' || type == 'u' ? 10 : type == 'x' || type == 'X' || type == 'p' ? 16 : type == 'o' ? 8 : 0;
                x = type == 'd' || type == 'i' ? (u64)strtoll(b, &e, base) : strtoull(b, &e, base);
            }
            if (e == b) return done;
            s += e - b;
            if (store) {
                u64 to = pointer();
                if (real) {
                    if (size == 16) { __float128 q = d; memcpy((void*)to, &q, 16); }
                    else if (size == 8) *(double*)to = d;
                    else *(float*)to = strtof(b, nullptr);
                } else memcpy((void*)to, &x, type == 'p' ? 8 : size);
            }
        }
        if (store) done++;
    }
    return done;
}

// ---- files

static HANDLE open_handle(const std::wstring& path, int flags) {
    DWORD access = (flags & 3) == 0 ? GENERIC_READ : (flags & 3) == 1 ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
    DWORD how = flags & 0100 ? (flags & 0200 ? CREATE_NEW : flags & 01000 ? CREATE_ALWAYS : OPEN_ALWAYS) : flags & 01000 ? TRUNCATE_EXISTING : OPEN_EXISTING;
    return CreateFileW(path.c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, how, FILE_ATTRIBUTE_NORMAL, nullptr);
}

static int windows_error() {
    switch (GetLastError()) {
    case ERROR_FILE_NOT_FOUND: case ERROR_PATH_NOT_FOUND: case ERROR_INVALID_NAME: return kENOENT;
    case ERROR_FILE_EXISTS: case ERROR_ALREADY_EXISTS: return kEEXIST;
    case ERROR_DIR_NOT_EMPTY: return kENOTEMPTY;
    case ERROR_DISK_FULL: case ERROR_HANDLE_DISK_FULL: return kENOSPC;
    case ERROR_DIRECTORY: return kENOTDIR;
    }
    return kEACCES;
}

// The file, or an empty text. During development it may still come from the published packs.
static std::wstring existing(const char* path) {
    std::wstring w = host_path(path);
    return !w.empty() && (file_exists(w) || packs_fetch(path)) ? w : L"";
}

static void trace(const char* what, const char* path, i64 result) {
    if (log_level <= 2) logf("%s %s: %d", what, path, (int)result);
}

static std::atomic<int> random_file{-1};  // the open /dev/urandom, if any

int guest_open(const char* path, int flags) {
    if (!strcmp(path, "/dev/urandom") || !strcmp(path, "/dev/random")) {
        if (random_file < 0) random_file = _open("NUL", _O_RDONLY | _O_BINARY);
        return random_file;
    }
    std::wstring w = host_path(path);
    if (w.empty()) return fail(kENOENT);
    if (flags & 3) packs_before_writing(w);
    else table_opened(path);
    HANDLE h = open_handle(w, flags);
    if (h == INVALID_HANDLE_VALUE && (flags & 3) == 0 && packs_fetch(path)) h = open_handle(w, flags);
    trace(flags & 3 ? "open for writing" : "open", path, h == INVALID_HANDLE_VALUE ? -1 : 0);
    if (h == INVALID_HANDLE_VALUE) return fail(windows_error());
    return _open_osfhandle((intptr_t)h, _O_BINARY | (flags & 02000 ? _O_APPEND : 0));
}

bool fd_read_at(int fd, void* to, u64 size, i64 offset) {
    HANDLE h = (HANDLE)_get_osfhandle(fd);
    if (h == INVALID_HANDLE_VALUE) return false;
    for (u64 done = 0; done < size;) {
        OVERLAPPED o{};
        o.Offset = (DWORD)(offset + done);
        o.OffsetHigh = (DWORD)((offset + done) >> 32);
        DWORD n = 0;
        if (!ReadFile(h, (u8*)to + done, (DWORD)std::min<u64>(size - done, 1 << 30), &n, &o) || !n) break;
        done += n;
    }
    return true;
}

static u8 standard[3][152];  // stdin, stdout, stderr
static FILE* host_file(void* f) { return (FILE*)f; }
static bool is_standard(const void* f) { return f >= (void*)standard && f < (void*)(standard + 3); }

static void console(const char* s, u64 n) {
    static std::mutex lock;
    static std::string line;
    std::lock_guard l(lock);
    for (; n--; s++) {
        if (*s != '\n') { line += *s; continue; }
        logf("game: %s", line.c_str());
        line.clear();
    }
}

static u64 write_text(void* f, const char* s, u64 n) {
    if (is_standard(f)) { console(s, n); return n; }
    return fwrite(s, 1, n, host_file(f));
}

struct Stat {
    u64 dev, ino; u32 mode, nlink, uid, gid; u64 rdev, pad; i64 size; i32 blksize, pad2; i64 blocks;
    i64 atime, atime_ns, mtime, mtime_ns, ctime, ctime_ns; u32 unused[2];
};

// The game opens a table again for each of its rows, 3000 times for one visit to Home, and Windows takes some 50
// microseconds for that. So closed files of the game's data wait here to be opened again.
static struct {
    std::mutex lock;
    std::list<std::pair<std::string, FILE*>> closed;     // the last one first
    std::unordered_map<FILE*, std::string> open;
    std::unordered_map<std::string, std::optional<Stat>> stats;  // of archives, which the game asks for by the hundred before it binds them
    u32 round = 0;                                               // how often all was closed, so that nothing old is written down
} data_files;
static bool is_archive(const char* path) { return std::string_view(path).ends_with(".cpk"); }
static bool is_data(const char* path) { return strstr(path, "/files/mst/") || is_archive(path); }

static FILE* open_again(const char* path) {
    std::lock_guard l(data_files.lock);
    for (auto i = data_files.closed.begin(); i != data_files.closed.end(); ++i) {
        if (i->first != path) continue;
        FILE* f = i->second;
        data_files.open[f] = i->first;
        data_files.closed.erase(i);
        rewind(f);
        return f;
    }
    return nullptr;
}
static int guest_fclose(void* file) {
    if (is_standard(file)) return 0;
    FILE *f = host_file(file), *oldest = nullptr;
    {
        std::lock_guard l(data_files.lock);
        auto i = data_files.open.find(f);
        if (i == data_files.open.end()) oldest = f;
        else {
            data_files.closed.emplace_front(std::move(i->second), f);
            data_files.open.erase(i);
            if (data_files.closed.size() <= 64) return 0;
            oldest = data_files.closed.back().second;
            data_files.closed.pop_back();
        }
    }
    int result = fclose(oldest);
    return oldest == f ? result : 0;
}
void close_data_files() {
    std::lock_guard l(data_files.lock);
    for (auto& [path, f] : data_files.closed) fclose(f);
    data_files.closed.clear();
    data_files.stats.clear();
    data_files.round++;
    data_files.open.clear();  // guest_fclose really closes these, a file in use may be the old one
}

u32 data_files_round() {
    std::lock_guard l(data_files.lock);
    return data_files.round;
}

static void* guest_fopen(const char* path, const char* mode) {
    bool data = (!strcmp(mode, "rb") || !strcmp(mode, "r")) && is_data(path);
    if (FILE* f = data ? open_again(path) : nullptr) return f;
    int flags = mode[0] == 'r' ? 0 : mode[0] == 'w' ? 01101 : 02101;
    if (strchr(mode, '+')) flags = (flags & ~3) | 2;
    if (strchr(mode, 'x')) flags |= 0200;
    int fd = guest_open(path, flags);
    if (fd < 0) return nullptr;
    if (mode[0] == 'a') _lseeki64(fd, 0, SEEK_END);
    FILE* f = _fdopen(fd, mode[0] == 'r' ? (flags & 2 ? "r+b" : "rb") : mode[0] == 'w' ? (flags & 2 ? "w+b" : "wb") : (flags & 2 ? "a+b" : "ab"));
    if (!f || !data) return f;
    std::lock_guard l(data_files.lock);
    data_files.open[f] = path;
    return f;
}

static void set_time(i64& s, i64& ns, FILETIME t) {
    i64 x = (i64)((u64)t.dwHighDateTime << 32 | t.dwLowDateTime) - 116444736000000000;
    s = x / 10000000;
    ns = x % 10000000 * 100;
}

static int fill_stat(Stat* s, DWORD attributes, u64 size, FILETIME a, FILETIME m, FILETIME c, u64 id) {
    *s = {};
    bool dir = attributes & FILE_ATTRIBUTE_DIRECTORY;
    s->dev = 1;
    s->ino = id;
    s->mode = dir ? 040771 : 0100660;
    s->nlink = 1;
    s->uid = s->gid = 10100;
    s->size = dir ? 4096 : (i64)size;
    s->blksize = 4096;
    s->blocks = (i64)(size + 511) / 512;
    set_time(s->atime, s->atime_ns, a);
    set_time(s->mtime, s->mtime_ns, m);
    set_time(s->ctime, s->ctime_ns, c);
    return 0;
}

static bool read_stat(const char* path, Stat* s) {
    std::wstring w = host_path(path);
    WIN32_FILE_ATTRIBUTE_DATA d;
    auto read = [&] { return GetFileAttributesExW(w.c_str(), GetFileExInfoStandard, &d); };
    if (w.empty() || !(read() || (packs_fetch(path) && read()))) return false;
    u64 id = 1469598103934665603ull;
    for (wchar_t c : w) id = (id ^ c) * 1099511628211ull;
    fill_stat(s, d.dwFileAttributes, (u64)d.nFileSizeHigh << 32 | d.nFileSizeLow, d.ftLastAccessTime, d.ftLastWriteTime, d.ftCreationTime, id);
    return true;
}
static int guest_stat(const char* path, Stat* s) {
    if (!is_archive(path)) return read_stat(path, s) ? 0 : fail(kENOENT);
    std::optional<Stat> now;
    u32 round;
    {
        std::lock_guard l(data_files.lock);
        if (auto i = data_files.stats.find(path); i != data_files.stats.end()) {
            if (!i->second) return fail(kENOENT);
            *s = *i->second;
            return 0;
        }
        round = data_files.round;
    }
    bool there = read_stat(path, s);  // may load the file first, which closes all
    if (there) now = *s;
    std::lock_guard l(data_files.lock);
    if (round == data_files.round) data_files.stats[path] = now;
    return there ? 0 : fail(kENOENT);
}

static int guest_fstat(int fd, Stat* s) {
    BY_HANDLE_FILE_INFORMATION d;
    if (!GetFileInformationByHandle((HANDLE)_get_osfhandle(fd), &d)) return fail(kEBADF);
    return fill_stat(s, d.dwFileAttributes, (u64)d.nFileSizeHigh << 32 | d.nFileSizeLow, d.ftLastAccessTime, d.ftLastWriteTime, d.ftCreationTime,
                     (u64)d.nFileIndexHigh << 32 | d.nFileIndexLow);
}

static int guest_rename(const char* from, const char* to) {
    if (is_data(from) || is_data(to)) close_data_files();
    std::wstring a = host_path(from), b = host_path(to);
    if (a.empty() || b.empty()) return fail(kENOENT);
    before_replacing(b);
    // Another program (virus scanner, indexer) may hold the file for a moment.
    for (int i = 0;; i++) {
        if (MoveFileExW(a.c_str(), b.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) { trace("rename to", to, 0); return 0; }
        DWORD e = GetLastError();
        if (i == 20 || (e != ERROR_ACCESS_DENIED && e != ERROR_SHARING_VIOLATION)) break;
        Sleep(10);
    }
    int e = windows_error();
    logf("rename %s to %s failed", from, to);
    return fail(e);
}

static int guest_remove(const char* path) {
    if (is_data(path)) close_data_files();
    std::wstring w = host_path(path);
    if (w.empty()) return fail(kENOENT);
    DWORD a = GetFileAttributesW(w.c_str());
    if (a == INVALID_FILE_ATTRIBUTES) return fail(kENOENT);
    if (a & FILE_ATTRIBUTE_DIRECTORY ? RemoveDirectoryW(w.c_str()) : DeleteFileW(w.c_str())) return 0;
    return fail(windows_error());
}

struct Dirent { u64 ino; i64 off; u16 reclen; u8 type; char name[256]; };

static std::vector<Dirent> list_directory(const std::wstring& w) {
    std::vector<Dirent> r;
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileExW((w + L"\\*").c_str(), FindExInfoBasic, &d, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
    if (h == INVALID_HANDLE_VALUE) return r;
    do {
        Dirent e{r.size() + 1, (i64)r.size() + 1, sizeof(Dirent), (u8)(d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY ? 4 : 8), {}};
        strncpy(e.name, narrow(d.cFileName).c_str(), 255);
        r.push_back(e);
    } while (FindNextFileW(h, &d));
    FindClose(h);
    return r;
}

struct Directory { std::vector<Dirent> entries; size_t next = 0; };

void init_stdio() {
    make_data("__sF", standard);

    bind_raw("printf", [](Cpu& c) { Args a(c); auto f = a.next<char*>(); std::string s = format_text(f, a); console(s.data(), s.size()); c.r[0] = s.size(); });
    bind_raw("fprintf", [](Cpu& c) { Args a(c); auto o = a.next<void*>(); auto f = a.next<char*>(); std::string s = format_text(f, a); c.r[0] = write_text(o, s.data(), s.size()); });
    bind_raw("sprintf", [](Cpu& c) { Args a(c); auto d = a.next<char*>(); auto f = a.next<char*>(); c.r[0] = (u32)deliver(d, ~0ull, format_text(f, a)); });
    bind_raw("snprintf", [](Cpu& c) { Args a(c); auto d = a.next<char*>(); u64 n = a.word(); auto f = a.next<char*>(); c.r[0] = (u32)deliver(d, n, format_text(f, a)); });
    bind("vfprintf", +[](void* o, const char* f, VaList* a) { std::string s = format_text(f, *a); return (int)write_text(o, s.data(), s.size()); });
    bind("vsprintf", +[](char* d, const char* f, VaList* a) { return deliver(d, ~0ull, format_text(f, *a)); });
    bind("vsnprintf", +[](char* d, u64 n, const char* f, VaList* a) { return deliver(d, n, format_text(f, *a)); });
    bind("__vsprintf_chk", +[](char* d, int, u64, const char* f, VaList* a) { return deliver(d, ~0ull, format_text(f, *a)); });
    bind("__vsnprintf_chk", +[](char* d, u64 n, int, u64, const char* f, VaList* a) { return deliver(d, n, format_text(f, *a)); });
    bind("vasprintf", +[](char** d, const char* f, VaList* a) { std::string s = format_text(f, *a); *d = (char*)mi_malloc(s.size() + 1); return deliver(*d, s.size() + 1, s); });
    bind_raw("swprintf", [](Cpu& c) {
        Args a(c);
        auto d = a.next<u32*>();
        u64 n = a.word();
        std::string s = format_text(from_wide32(a.next<u32*>(), ~0ull).c_str(), a);
        std::wstring w = wide(s);
        if (w.size() >= n) { c.r[0] = (u64)-1; return; }
        for (size_t i = 0; i <= w.size(); i++) d[i] = i < w.size() ? w[i] : 0;
        c.r[0] = w.size();
    });
    bind_raw("sscanf", [](Cpu& c) { Args a(c); auto s = a.next<char*>(); auto f = a.next<char*>(); c.r[0] = (u32)scan(s, f, nullptr, &a); });
    bind("vsscanf", +[](const char* s, const char* f, VaList* a) { return scan(s, f, a, nullptr); });

    bind("fopen", guest_fopen);
    bind("fdopen", +[](int fd, const char* mode) { return (void*)_fdopen(fd, mode[0] == 'r' ? "rb" : mode[0] == 'w' ? "wb" : "ab"); });
    bind("fclose", guest_fclose);
    bind("fread", +[](void* b, u64 size, u64 n, void* f) -> u64 { return is_standard(f) ? 0 : fread(b, size, n, host_file(f)); });
    bind("fwrite", +[](const char* b, u64 size, u64 n, void* f) -> u64 { return size ? write_text(f, b, size * n) / size : 0; });
    bind("fputs", +[](const char* s, void* f) { return write_text(f, s, strlen(s)) ? 1 : 0; });
    bind("fputc", +[](int c, void* f) { char x = (char)c; write_text(f, &x, 1); return c; });
    bind("puts", +[](const char* s) { logf("game: %s", s); return 1; });
    bind("putchar", +[](int c) { char x = (char)c; console(&x, 1); return c; });
    bind("perror", +[](const char* s) { logf("game: %s: error %d", s, cpu().error); });
    bind("fgets", +[](char* b, int n, void* f) { return is_standard(f) ? nullptr : fgets(b, n, host_file(f)); });
    bind("getc", +[](void* f) { return is_standard(f) ? -1 : getc(host_file(f)); });
    bind("ungetc", +[](int c, void* f) { return is_standard(f) ? -1 : ungetc(c, host_file(f)); });
    auto seek = +[](void* f, i64 o, int from) { return is_standard(f) ? -1 : _fseeki64(host_file(f), o, from); };
    auto tell = +[](void* f) -> i64 { return is_standard(f) ? -1 : _ftelli64(host_file(f)); };
    bind("fseek", seek); bind("fseeko", seek); bind("ftell", tell); bind("ftello", tell);
    bind("feof", +[](void* f) { return is_standard(f) ? 1 : feof(host_file(f)); });
    bind("ferror", +[](void* f) { return is_standard(f) ? 0 : ferror(host_file(f)); });
    bind("clearerr", +[](void* f) { if (!is_standard(f)) clearerr(host_file(f)); });
    bind("fflush", +[](void* f) { return !f || is_standard(f) ? 0 : fflush(host_file(f)); });
    bind("fileno", +[](void* f) -> int { return is_standard(f) ? (int)((u8*)f - standard[0]) / 152 : _fileno(host_file(f)); });
    bind("setbuf", +[](void*, void*) {});

    bind("open", guest_open);
    bind("__open_2", guest_open);
    auto read_fd = +[](int fd, void* b, u64 n) -> i64 {
        if (fd == random_file) { random_bytes(b, n); return (i64)n; }
        int r = _read(fd, b, (unsigned)std::min<u64>(n, 1 << 30)); return r < 0 ? fail(kEBADF) : r;
    };
    bind("read", read_fd);
    bind("__read_chk", read_fd);
    bind("write", +[](int fd, const char* b, u64 n) -> i64 {
        if (fd == 1 || fd == 2) { console(b, n); return (i64)n; }
        int r = _write(fd, b, (unsigned)std::min<u64>(n, 1 << 30));
        return r < 0 ? fail(errno == ENOSPC ? kENOSPC : kEBADF) : r;
    });
    bind("close", +[](int fd) { return fd > 2 && fd != random_file ? _close(fd) : 0; });
    bind("lseek", +[](int fd, i64 o, int from) -> i64 { i64 r = _lseeki64(fd, o, from); return r < 0 ? fail(kEBADF) : r; });
    bind("dup2", +[](int, int) { return fail(kENOSYS); });
    bind("fcntl", +[](int, int command, u64) { if (command > 4) logf("fcntl %d", command); return 0; });
    bind("flock", +[](int, int) { return 0; });
    bind("ioctl", +[](int, u64) { return fail(kENOSYS); });
    bind("stat", guest_stat);
    bind("fstat", guest_fstat);
    bind("access", +[](const char* p, int) { return existing(p).empty() ? fail(kENOENT) : 0; });
    bind("chmod", +[](const char*, u32) { return 0; });
    bind("__umask_chk", +[](u32) { return 077; });
    bind("mkdir", +[](const char* p, u32) { std::wstring w = host_path(p); return w.empty() ? fail(kENOENT) : CreateDirectoryW(w.c_str(), nullptr) ? 0 : fail(windows_error()); });
    bind("rename", guest_rename);
    bind("remove", guest_remove);
    bind("realpath", +[](const char* p, char* out) -> char* {
        if (existing(p).empty()) { fail(kENOENT); return nullptr; }
        if (!out) out = (char*)mi_malloc(4096);
        return strcpy(out, p);
    });

    bind("opendir", +[](const char* p) -> Directory* {
        std::wstring w = host_path(p);
        DWORD a = w.empty() ? INVALID_FILE_ATTRIBUTES : GetFileAttributesW(w.c_str());
        if (a == INVALID_FILE_ATTRIBUTES || !(a & FILE_ATTRIBUTE_DIRECTORY)) { fail(kENOENT); return nullptr; }
        return new Directory{list_directory(w)};
    });
    bind("readdir", +[](Directory* d) -> Dirent* { return d->next < d->entries.size() ? &d->entries[d->next++] : nullptr; });
    bind("closedir", +[](Directory* d) { delete d; return 0; });
    bind_raw("scandir", [](Cpu& c) {
        std::wstring w = host_path((char*)c.r[0]);
        Dirent*** out = (Dirent***)c.r[1];
        u64 filter = c.r[2], compare = c.r[3];
        if (w.empty() || !file_exists(w)) { c.r[0] = (u64)fail(kENOENT); return; }
        std::vector<Dirent*> kept;
        for (auto& e : list_directory(w)) {
            Dirent* copy = (Dirent*)mi_malloc(sizeof e);
            *copy = e;
            if (filter && !(i32)guest_call(filter, copy)) mi_free(copy);
            else kept.push_back(copy);
        }
        if (compare) std::sort(kept.begin(), kept.end(), [](Dirent* a, Dirent* b) { return strcmp(a->name, b->name) < 0; });
        *out = (Dirent**)mi_malloc((kept.size() + 1) * 8);
        memcpy(*out, kept.data(), kept.size() * 8);
        c.r[0] = kept.size();
    }, Runs::outside);
    bind("alphasort", +[](Dirent** a, Dirent** b) { return strcmp((*a)->name, (*b)->name); });
}
