#include "packs.h"

#include <windows.h>
#include <winhttp.h>
#include <zlib.h>

#include <json.hpp>
#include <algorithm>
#include <functional>
#include <numeric>
#include <set>
#include <thread>
#include <unordered_map>

#include "crypto.h"
#include "guest.h"
#include "host.h"
#include "zip.h"

using nlohmann::json;

static const char kLatest[] = "https://raw.githubusercontent.com/Elvlin/exvius-offline/main/data/latest.json";
// This port knows the inside of exactly this version of the game.
static const char kApp[] = "https://github.com/Elvlin/exvius-offline/releases/download/v0.2.13/exvius-offline-v0.2.13.apk";
static const char kAppSha256[] = "ecbe659322217f355ceb9417ba373626e68cdc31f894d670830f15a181ad8a09";
static constexpr int kAppVersionCode = 9147;

static struct { std::wstring address, user, password, header; } proxy;

bool packs_set_proxy(std::string url) {
    if (url.starts_with("http://")) url = url.substr(7);
    if (url.ends_with("/")) url.pop_back();
    size_t at = url.rfind('@');
    std::string address = url.substr(at + 1), who = at == url.npos ? "" : url.substr(0, at);
    if (address.empty() || url.find("://") != url.npos) return false;
    auto plain = [](std::string s) {  // %40 is @
        for (size_t i = 0; (i = s.find('%', i)) != s.npos; i++)
            if (i + 2 < s.size() && isxdigit((u8)s[i + 1]) && isxdigit((u8)s[i + 2])) s.replace(i, 3, 1, (char)std::stoi(s.substr(i + 1, 2), nullptr, 16));
        return s;
    };
    size_t colon = std::min(who.find(':'), who.size());
    std::string user = plain(who.substr(0, colon)), password = plain(who.substr(std::min(colon + 1, who.size())));
    proxy = {wide(address), wide(user), wide(password), user.empty() ? L"" : L"Proxy-Authorization: Basic " + wide(base64_encode(user + ":" + password))};
    return true;
}

static HINTERNET open_session() {
    const char* from_outside = getenv("HTTPS_PROXY");
    if (proxy.address.empty() && from_outside && *from_outside && !packs_set_proxy(from_outside)) logf("HTTPS_PROXY is not the address of an HTTP proxy");
    logf("downloads through %s", proxy.address.empty() ? "the proxy of Windows, if any" : narrow(proxy.address).c_str());
    return proxy.address.empty() ? WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0)
                                 : WinHttpOpen(L"Mozilla/5.0", WINHTTP_ACCESS_TYPE_NAMED_PROXY, proxy.address.c_str(), nullptr, 0);
}

// Wine 11 uses an open connection through a proxy for other servers, too, and does not answer when the proxy asks for
// a password. So each request gets a connection of its own, and the password is among its headers until the proxy has it.
static void help_wine(HINTERNET request) {
    static const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version");
    if (!wine) return;
    DWORD off = WINHTTP_DISABLE_KEEP_ALIVE;
    WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &off, sizeof off);
    if (proxy.header.empty()) return;
    WinHttpSetStatusCallback(request, +[](HINTERNET r, DWORD_PTR, DWORD status, void*, DWORD) {
        if (status == WINHTTP_CALLBACK_STATUS_CONNECTING_TO_SERVER) WinHttpAddRequestHeaders(r, proxy.header.c_str(), (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
        else WinHttpAddRequestHeaders(r, L"Proxy-Authorization:", (DWORD)-1, WINHTTP_ADDREQ_FLAG_REPLACE);
    }, WINHTTP_CALLBACK_FLAG_CONNECT_TO_SERVER, 0);
}

// GET of a file, or of the bytes [from, to] of it. `part` gets the data as it arrives and may stop the transfer.
static bool http_get(const std::string& url, u64 from, u64 to, const std::function<bool(const char*, size_t)>& part) {
    static HINTERNET session = open_session();
    std::wstring w = wide(url);
    URL_COMPONENTS u{};
    u.dwStructSize = sizeof u;
    u.dwHostNameLength = u.dwUrlPathLength = u.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(w.c_str(), 0, 0, &u)) return false;
    std::wstring host(u.lpszHostName, u.dwHostNameLength), path(u.lpszUrlPath, u.dwUrlPathLength + u.dwExtraInfoLength);
    HINTERNET c = WinHttpConnect(session, host.c_str(), u.nPort, 0);
    HINTERNET r = WinHttpOpenRequest(c, L"GET", path.c_str(), nullptr, nullptr, nullptr, WINHTTP_FLAG_SECURE);
    if (to) WinHttpAddRequestHeaders(r, (L"Range: bytes=" + std::to_wstring(from) + L"-" + std::to_wstring(to)).c_str(), (DWORD)-1, WINHTTP_ADDREQ_FLAG_ADD);
    help_wine(r);
    DWORD status = 0, n = sizeof status;
    bool ok;
    for (int passwords = 0;; passwords++) {
        ok = WinHttpSendRequest(r, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(r, nullptr) &&
             WinHttpQueryHeaders(r, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &n, nullptr);
        // The proxy asks again for the server that GitHub sends us to.
        if (!ok || status != HTTP_STATUS_PROXY_AUTH_REQ || proxy.user.empty() || passwords == 2) break;
        WinHttpSetCredentials(r, WINHTTP_AUTH_TARGET_PROXY, WINHTTP_AUTH_SCHEME_BASIC, proxy.user.c_str(), proxy.password.c_str(), nullptr);
    }
    if (!ok) logf("no answer from %s: error %u", narrow(host).c_str(), (unsigned)GetLastError());
    else if (status != (to ? 206 : 200)) ok = false, logf("%s answers %u", narrow(host).c_str(), (unsigned)status);
    u64 got = 0;
    std::vector<char> b(256 << 10);
    while (ok) {
        ok = WinHttpReadData(r, b.data(), (DWORD)b.size(), &n);
        if (!ok || !n) break;
        got += n;
        ok = part(b.data(), n);
    }
    WinHttpCloseHandle(r);
    WinHttpCloseHandle(c);
    return ok && (!to || got == to - from + 1);
}

static const std::atomic<bool> kNeverCancelled{false};

// Waits before another try; false when cancelled.
static bool pause(int attempt, const std::atomic<bool>& cancel) {
    for (int i = 0; attempt && i < 5 << attempt && !cancel; i++) Sleep(100);
    return !cancel;
}

static bool http_get(const std::string& url, u64 from, u64 to, std::string& out, const std::atomic<bool>& cancel = kNeverCancelled) {
    for (int attempt = 0; attempt < 4 && pause(attempt, cancel); attempt++) {
        out.clear();
        if (http_get(url, from, to, [&](const char* p, size_t n) { out.append(p, n); return !cancel.load(); })) return true;
    }
    return false;
}

struct Entry { int pack, method; u64 offset, packed, size; u32 crc; std::string name; };
static std::vector<std::string> urls;
static std::unordered_map<std::string, Entry> entries;  // by path below files/, in lower case

static std::string lower(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c += 32;
    return s;
}

static std::string destination(const std::string& name) {
    if (name.find("..") != name.npos || name.find('\\') != name.npos) return {};
    if (name.starts_with("static/")) return "exvius/data/" + name;
    if (name.starts_with("native/")) return name.substr(7);
    if (name == "metadata/registry.json") return "exvius/data/registry.json";
    return {};
}

bool packs_load_index(const std::wstring& path) {
    std::string text;
    if (!read_file(path, text)) return false;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !j.contains("files")) return false;
    urls = j["urls"].get<std::vector<std::string>>();
    entries.clear();
    for (auto& [name, e] : j["files"].items())
        if (std::string to = destination(name); !to.empty()) entries[lower(to)] = {e[0], e[1], e[2], e[3], e[4], e[5], name};
    return true;
}

std::string packs_make_index(const std::wstring& path, const std::atomic<bool>& cancel) {
    static const std::string offline = "The list of files cannot be downloaded. Is this PC online?";
    std::string text;
    if (!http_get(kLatest, 0, 0, text, cancel)) return offline;
    json latest = json::parse(text, nullptr, false);
    if (!latest.is_object()) return offline;
    if (latest.value("minAppVersionCode", 0) > kAppVersionCode) return "The published game data need a newer version of the game than this program can run.";
    json& packs = latest["packs"];
    std::vector<json> lists(packs.size());
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    auto read = [&] {
        for (size_t i; (i = next++) < packs.size() && !failed;) {
            std::string url = packs[i]["url"], tail, directory;
            u64 size = packs[i]["size"], count, at, length;
            if (!http_get(url, size > 65557 ? size - 65557 : 0, size - 1, tail, cancel)) { failed = true; return; }
            size_t e = tail.rfind(std::string("PK\5\6", 4)), e64 = tail.rfind(std::string("PK\6\6", 4));
            if (e == tail.npos) { failed = true; return; }
            count = *(u16*)&tail[e + 10], length = *(u32*)&tail[e + 12], at = *(u32*)&tail[e + 16];
            if (e64 != tail.npos) count = *(u64*)&tail[e64 + 32], length = *(u64*)&tail[e64 + 40], at = *(u64*)&tail[e64 + 48];
            if (!http_get(url, at, at + length - 1, directory, cancel)) { failed = true; return; }
            const char* p = directory.data();
            json& list = lists[i] = json::array();
            for (; count--;) {
                u64 packed = *(u32*)(p + 20), plain = *(u32*)(p + 24), offset = *(u32*)(p + 42);
                u16 name = *(u16*)(p + 28), extra = *(u16*)(p + 30), comment = *(u16*)(p + 32);
                for (const char* x = p + 46 + name; x < p + 46 + name + extra; x += 4 + *(u16*)(x + 2)) {
                    if (*(u16*)x != 1) continue;  // sizes above 4 GB
                    const char* q = x + 4;
                    for (u64* v : {&plain, &packed, &offset})
                        if (*v == 0xffffffff) *v = *(u64*)q, q += 8;
                }
                std::string n(p + 46, name);
                if (!n.ends_with("/")) list.push_back({n, {i, *(u16*)(p + 10), offset, packed, plain, *(u32*)(p + 16)}});
                p += 46 + name + extra + comment;
            }
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; i++) threads.emplace_back(read);
    for (auto& t : threads) t.join();
    if (failed) return offline;
    json files = json::object(), addresses = json::array();
    for (size_t i = 0; i < packs.size(); i++) {
        addresses.push_back(packs[i]["url"]);
        for (json& e : lists[i]) files[e[0].get<std::string>()] = e[1];  // a later pack replaces files of an earlier one
    }
    json index = {{"urls", addresses}, {"files", files}, {"revision", latest["revision"]}};
    return write_file_atomic(path, index.dump()) ? "" : "The data folder cannot be written.";
}

// Unpacks and checks one file. `raw` starts with its local header.
static bool store(const Entry& e, std::string_view raw, const std::wstring& to) {
    if (raw.size() < 30) return false;
    size_t data = 30 + *(u16*)&raw[26] + *(u16*)&raw[28];
    if (raw.size() < data + e.packed) return false;
    raw = raw.substr(data, e.packed);
    std::string body;
    if (e.method == 8 && !inflate_raw(raw, body, e.size)) return false;
    if (e.method == 0) body = raw;
    if (body.size() != e.size || crc32(0, (Bytef*)body.data(), (uInt)body.size()) != e.crc) return false;
    make_parents(to);
    return write_file_atomic(to, body);
}

// The local header repeats the name and may have another extra field than the directory.
static u64 end_of(const Entry& e) { return e.offset + 30 + e.name.size() + 64 + e.packed; }

bool packs_fetch(const char* guest) {
    if (entries.empty() || strncmp(guest, kGuestFiles.c_str(), kGuestFiles.size())) return false;
    std::string rest = guest + kGuestFiles.size(), name;
    for (char c : rest) if (c != '/' || (!name.empty() && name.back() != '/')) name += c;
    auto i = entries.find(lower(name));
    if (i == entries.end()) return false;
    static std::mutex lock;
    std::lock_guard l(lock);
    std::wstring to = host_path(guest);
    if (file_exists(to)) return true;
    double t = seconds();
    const Entry& e = i->second;
    std::string raw;
    bool ok = http_get(urls[e.pack], e.offset, end_of(e), raw) && store(e, raw, to);
    logf("%s %s (%d KB, %.1f s)", ok ? "fetched" : "CANNOT FETCH", e.name.c_str(), (int)(e.size / 1024), seconds() - t);
    return ok;
}

// ---- first start

static std::wstring complete_mark() { return data_dir + L"\\installed.txt"; }
static std::wstring library_file() { return data_dir + L"\\libgame.so"; }

bool packs_installed() { return file_exists(complete_mark()) && file_exists(library_file()); }

static bool intact(const Entry& e, const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d) || ((u64)d.nFileSizeHigh << 32 | d.nFileSizeLow) != e.size) return false;
    std::string body;
    return read_file(path, body) && crc32(0, (Bytef*)body.data(), (uInt)body.size()) == e.crc;
}

static bool install_library(Installation& state) {
    if (file_exists(library_file())) return true;
    state.say("Downloading the game program");
    std::string apk;
    if (!http_get(kApp, 0, 0, apk, state.cancel)) {
        if (!state.cancel) state.error = "The game program cannot be downloaded.";
        return false;
    }
    auto directory = zip_directory(apk);
    auto lib = directory.find("lib/arm64-v8a/libgame.so");
    std::string so;
    if (sha256(apk) != kAppSha256 || lib == directory.end() ||
        !(lib->second.method ? inflate_raw(zip_packed(apk, lib->second), so, lib->second.size) : (so = zip_packed(apk, lib->second), true)) || !write_file_atomic(library_file(), so)) {
        state.error = "The game program is damaged.";
        return false;
    }
    return true;
}

bool packs_install(Installation& state) {
    std::wstring index = data_dir + L"\\packs.json";
    make_parents(index);
    if (!packs_load_index(index)) {
        state.say("Reading the list of files");
        std::string error = packs_make_index(index, state.cancel);
        if (!error.empty() || !packs_load_index(index)) {
            if (!state.cancel) state.error = error;
            return false;
        }
    }
    if (!install_library(state)) return false;

    // Files that lie next to each other in a pack come in one request.
    struct Batch { std::vector<const Entry*> files; u64 from, to; };
    std::vector<const Entry*> order;
    for (auto& [path, e] : entries) order.push_back(&e), state.total += e.size;
    std::sort(order.begin(), order.end(), [](auto* a, auto* b) { return std::pair(a->pack, a->offset) < std::pair(b->pack, b->offset); });
    std::wstring files = data_dir + L"\\files\\";
    auto place = [&](const Entry& e) { std::wstring p = files + wide(destination(e.name)); std::replace(p.begin(), p.end(), L'/', L'\\'); return p; };

    // What an earlier try has finished and checked.
    std::wstring journal = data_dir + L"\\installing.txt";
    std::set<std::string> known;
    std::string text;
    if (read_file(journal, text))
        for (const std::string& line : lines_of(text)) known.insert(line);
    FILE* log = _wfopen(journal.c_str(), L"ab");
    std::mutex log_lock;
    auto finished = [&](const Entry& e) {
        std::lock_guard l(log_lock);
        if (log) fprintf(log, "%s\n", e.name.c_str()), fflush(log);
        state.done += e.size;
    };

    state.say("Checking files");
    std::vector<Batch> batches;
    u64 missing = 0;
    for (const Entry* e : order) {
        if (state.cancel) break;
        if (known.contains(e->name) && file_exists(place(*e))) { state.done += e->size; continue; }
        if (intact(*e, place(*e))) { finished(*e); continue; }
        missing += e->size;
        u64 end = end_of(*e);
        if (batches.empty() || batches.back().files.back()->pack != e->pack || e->offset > batches.back().to + 65536 || end - batches.back().from > 24 << 20) batches.push_back({{}, e->offset, 0});
        batches.back().files.push_back(e);
        batches.back().to = end;
    }
    ULARGE_INTEGER free{};
    GetDiskFreeSpaceExW(data_dir.c_str(), &free, nullptr, nullptr);
    if (!state.cancel && free.QuadPart < missing + (1ull << 30)) {
        state.error = "There is not enough space: " + std::to_string((missing >> 30) + 2) + " GB are needed in " + narrow(data_dir) + ".";
        state.cancel = true;
    }

    logf("%d files are missing (%d MB)", (int)std::accumulate(batches.begin(), batches.end(), size_t(0), [](size_t n, auto& b) { return n + b.files.size(); }), (int)(missing >> 20));

    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; !state.cancel && (i = next++) < batches.size();) {
            const Batch& b = batches[i];
            state.say(b.files[0]->name);
            std::vector<const Entry*> left = b.files;
            for (int attempt = 0; attempt < 5 && !left.empty() && pause(attempt, state.cancel); attempt++) {
                std::string raw;
                http_get(urls[b.files[0]->pack], b.from, b.to, [&](const char* p, size_t n) {
                    raw.append(p, n);
                    state.loaded += n;
                    while (!left.empty() && raw.size() + b.from >= end_of(*left[0])) {
                        if (!store(*left[0], std::string_view(raw).substr(left[0]->offset - b.from), place(*left[0]))) return false;
                        finished(*left[0]);
                        left.erase(left.begin());
                    }
                    return !state.cancel.load();
                });
            }
            if (!left.empty() && !state.cancel) {
                std::lock_guard l(state.lock);
                state.error = "Cannot load " + left[0]->name + ". Start again to continue.";
                state.cancel = true;
            }
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < 4; i++) threads.emplace_back(work);
    for (auto& t : threads) t.join();
    if (log) fclose(log);
    if (state.cancel) return false;
    if (!write_file_atomic(complete_mark(), std::to_string(entries.size()) + " files\n")) return false;
    DeleteFileW(journal.c_str());
    return true;
}
