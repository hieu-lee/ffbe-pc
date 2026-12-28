#include "host.h"

#include <windows.h>
#include <dbghelp.h>
#include <io.h>

#include <cstdio>
#include <mutex>

#include "app.h"
#include "guest.h"
#include "lazy.h"
#include "libc.h"
#include "tables.h"

static const i64 kFrequency = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f.QuadPart; }();
static i64 ticks() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return t.QuadPart; }
static const i64 kStart = ticks();

u64 nanoseconds() {
    u64 t = (u64)ticks();
    return t / kFrequency * 1000000000 + t % kFrequency * 1000000000 / kFrequency;
}
double seconds() { return (double)(ticks() - kStart) / (double)kFrequency; }
u64 unix_nanoseconds() {
    FILETIME t;
    GetSystemTimePreciseAsFileTime(&t);
    return (((u64)t.dwHighDateTime << 32 | t.dwLowDateTime) - 116444736000000000) * 100;
}

u64 stack_guard = [] { u64 x; random_bytes(&x, 8); return x & ~0xffull; }();

std::wstring wide(const std::string& s) {
    std::wstring r(MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0), 0);
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size());
    return r;
}
std::string narrow(const std::wstring& s) {
    std::string r(WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr), 0);
    WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), r.data(), (int)r.size(), nullptr, nullptr);
    return r;
}

std::wstring data_dir, program_dir;
const std::string kGuestHome = "/data/data/com.exvius.offline.test";
const std::string kGuestFiles = kGuestHome + "/files";

std::wstring plain_path(const std::wstring& p) {
    return p.starts_with(L"\\\\?\\UNC\\") ? L"\\\\" + p.substr(8) : p.starts_with(L"\\\\?\\") ? p.substr(4) : p;
}
std::wstring long_path(const std::wstring& path) {
    std::wstring p = plain_path(path), full(GetFullPathNameW(p.c_str(), 0, nullptr, nullptr), 0);
    full.resize(GetFullPathNameW(p.c_str(), (DWORD)full.size(), full.data(), nullptr));
    while (full.ends_with(L"\\")) full.pop_back();
    return full.starts_with(L"\\\\") ? L"\\\\?\\UNC\\" + full.substr(2) : L"\\\\?\\" + full;
}

std::wstring host_path(const std::string& guest) {
    static const std::string user = "/data/user/0/com.exvius.offline.test", fonts = "/system/fonts";
    auto below = [&](const std::string& root) { return guest.compare(0, root.size(), root) == 0 && (guest.size() == root.size() || guest[root.size()] == '/'); };
    std::wstring r;
    std::string rest;
    if (below(kGuestHome)) r = data_dir, rest = guest.substr(kGuestHome.size());
    else if (below(user)) r = data_dir, rest = guest.substr(user.size());
    else if (below("/proc")) r = data_dir + L"\\proc", rest = guest.substr(5);  // written at the start by main
    else if (below(fonts)) r = program_dir + L"\\fonts", rest = guest.substr(fonts.size());
    else return {};
    size_t root = r.size();
    for (size_t i = 0; i < rest.size();) {
        size_t e = rest.find('/', i);
        if (e == rest.npos) e = rest.size();
        std::string part = rest.substr(i, e - i);
        i = e + 1;
        if (part.empty() || part == ".") continue;
        if (part == "..") {
            size_t b = r.rfind(L'\\');
            if (b == r.npos || b < root) return {};
            r.resize(b);
            continue;
        }
        r += L'\\';
        for (wchar_t c : wide(part)) r += c < 32 || wcschr(L"<>:\"|?*\\", c) ? L'_' : c;
    }
    return r;
}

std::vector<std::string> lines_of(const std::string& text) {
    std::vector<std::string> r;
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        r.push_back(text.substr(at, end - at));
        at = end + 1;
    }
    return r;
}

bool file_exists(const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; }

bool read_file(const std::wstring& path, std::string& out) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER n;
    bool ok = GetFileSizeEx(h, &n);
    if (ok) {
        out.resize((size_t)n.QuadPart);
        for (size_t done = 0; ok && done < out.size();) {
            DWORD got = 0;
            ok = ReadFile(h, out.data() + done, (DWORD)std::min<size_t>(out.size() - done, 1 << 30), &got, nullptr) && got;
            done += got;
        }
    }
    CloseHandle(h);
    return ok;
}

static bool write(const std::wstring& path, const std::string& data, bool flush) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
    if (flush) ok = FlushFileBuffers(h) && ok;
    CloseHandle(h);
    return ok;
}

bool write_file(const std::wstring& path, const std::string& data) { return write(path, data, false); }

bool write_file_atomic(const std::wstring& path, const std::string& data) {
    std::wstring temporary = path + L".new";
    if (!write(temporary, data, true)) return false;
    if (path.ends_with(L".cpk") || path.find(L"\\mst\\") != path.npos) close_data_files();
    for (int i = 0; i < 20; i++) {
        if (MoveFileExW(temporary.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
        Sleep(10);
    }
    return false;
}

void make_parents(const std::wstring& path) {
    for (size_t i = path.find(L'\\', 3); i != path.npos; i = path.find(L'\\', i + 1)) CreateDirectoryW(path.substr(0, i).c_str(), nullptr);
}

void remove_tree(const std::wstring& w) {
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW((w + L"\\*").c_str(), &d);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
            std::wstring f = w + L"\\" + d.cFileName;
            if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(f);
            else DeleteFileW(f.c_str());
        } while (FindNextFileW(h, &d));
        FindClose(h);
    }
    RemoveDirectoryW(w.c_str());
}

void copy_tree(const std::wstring& from, const std::wstring& to) {
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW((from + L"\\*").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    make_parents(to + L"\\");
    do {
        if (!wcscmp(d.cFileName, L".") || !wcscmp(d.cFileName, L"..")) continue;
        std::wstring a = from + L"\\" + d.cFileName, b = to + L"\\" + d.cFileName;
        if (d.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) copy_tree(a, b);
        else CopyFileW(a.c_str(), b.c_str(), FALSE);
    } while (FindNextFileW(h, &d));
    FindClose(h);
}

void fatal_message(const std::string& text) {
    if (!headless) MessageBoxW(nullptr, wide("The game has stopped.\n\n" + text + "\n\nThe log file has the details.").c_str(), L"Exvius", MB_ICONERROR | MB_SETFOREGROUND);
}

// A crash in our own code.
static LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
    auto* r = e->ExceptionRecord;
    u64 at = (u64)r->ExceptionAddress, base = (u64)GetModuleHandleW(nullptr);
    logf("CRASH: exception %lx at %llx (exe+%llx), address %llx", (unsigned long)r->ExceptionCode, (unsigned long long)at, (unsigned long long)(at - base),
         (unsigned long long)(r->NumberParameters > 1 ? r->ExceptionInformation[1] : 0));
    void* stack[40];
    int n = CaptureStackBackTrace(0, 40, stack, nullptr);
    std::string line = "  host stack:";
    for (int i = 0; i < n; i++) {
        char b[32];
        snprintf(b, sizeof b, " %llx", (unsigned long long)((u64)stack[i] - base));
        line += b;
    }
    logf("%s", line.c_str());
    die("The program crashed (error %lx).", (unsigned long)r->ExceptionCode);
}

// Every fault ends the program here, before the unwinder walks through frames of translated code
// that it cannot read.
static LONG WINAPI first_look(EXCEPTION_POINTERS* e) {
    auto* r = e->ExceptionRecord;
    DWORD code = r->ExceptionCode;
    if (code == EXCEPTION_ACCESS_VIOLATION && (lazy_fault(r->ExceptionInformation[1]) || table_fault(r->ExceptionInformation[1], r->ExceptionInformation[0] == 1))) return EXCEPTION_CONTINUE_EXECUTION;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION && code != EXCEPTION_STACK_OVERFLOW && code != EXCEPTION_INT_DIVIDE_BY_ZERO)
        return EXCEPTION_CONTINUE_SEARCH;
    if (u64 pc = guest_address((u64)r->ExceptionAddress))
        die("The game code used the address %llx (error %lx) in the block at %s", (unsigned long long)(r->NumberParameters > 1 ? r->ExceptionInformation[1] : 0),
            (unsigned long)code, describe(pc).c_str());
    return crashed(e);
}

void install_crash_handler() {
    AddVectoredExceptionHandler(1, first_look);
    SetUnhandledExceptionFilter(crashed);
}
