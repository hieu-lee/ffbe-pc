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

// The version that this port was tested with, program and data, as it was published in this commit. A newer one would fit into the
// layouts and hooks of this program only by chance, so it comes with a release of this program, which names a later commit.
std::string packs_latest = "https://raw.githubusercontent.com/Elvlin/exvius-offline-beta/ecf0b54b7ef356ea5c76a61472b863414d470d2f/data/latest.json";
static const GameProgram kTested = {"0.2.14", "https://github.com/Elvlin/exvius-offline-beta/releases/download/v0.2.14/exvius-offline-v0.2.14-beta.apk",
                                    "9495df259923c7abf285c5f524ff2384b08b84149d2e2259a4bc80f1c6cfbe18", 9148};
// What the first releases of this program installed, without writing it down.
static const GameProgram kFirst = {"0.2.13", "https://github.com/Elvlin/exvius-offline/releases/download/v0.2.13/exvius-offline-v0.2.13.apk",
                                   "ecbe659322217f355ceb9417ba373626e68cdc31f894d670830f15a181ad8a09", 9147};
Installed installed = {0, kTested};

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
static bool http_get(const std::string& url, u64 from, u64 to, const std::function<bool(const char*, size_t)>& part, bool quick = false) {
    if (!url.starts_with("https://")) {  // a file, for tests
        std::string all;
        return read_file(wide(url), all) && to < std::max<u64>(1, all.size()) && part(all.data() + from, to ? to - from + 1 : all.size());
    }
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
    if (quick) WinHttpSetTimeouts(r, 4000, 4000, 4000, 4000);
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

static bool http_get(const std::string& url, u64 from, u64 to, std::string& out, const std::atomic<bool>& cancel) {
    for (int attempt = 0; attempt < 4 && pause(attempt, cancel); attempt++) {
        out.clear();
        if (http_get(url, from, to, [&](const char* p, size_t n) { out.append(p, n); return !cancel.load(); })) return true;
    }
    return false;
}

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
std::wstring packs_place(const PackFile& f) {
    std::wstring p = wide(destination(f.name));
    std::replace(p.begin(), p.end(), L'/', L'\\');
    return p;
}

// ---- the list of files

static json as_json(const GameProgram& p) { return {{"version", p.version}, {"versionCode", p.code}, {"url", p.url}, {"sha256", p.sha256}}; }
static GameProgram program_from(const json& j) { return {j.at("version"), j.at("url"), j.at("sha256"), j.at("versionCode")}; }

bool packs_read_index(const std::wstring& path, PackIndex& index) {
    std::string text;
    if (!read_file(path, text)) return false;
    try {
        json j = json::parse(text);
        index = {j.at("urls").get<std::vector<std::string>>(), {}, j.value("revision", i64(0)), j.contains("app") ? program_from(j["app"]) : kFirst};
        for (auto& [name, e] : j.at("files").items())
            if (std::string to = destination(name); !to.empty()) index.files[lower(to)] = {e.at(0), e.at(1), e.at(2), e.at(3), e.at(4), e.at(5), name};
        return true;
    } catch (json::exception&) { return false; }
}

bool packs_write_index(const std::wstring& path, const PackIndex& index) {
    json files = json::object();
    for (auto& [place, f] : index.files) files[f.name] = {f.pack, f.method, f.offset, f.packed, f.size, f.crc};
    return write_file_atomic(path, json{{"urls", index.urls}, {"files", files}, {"revision", index.revision}, {"app", as_json(index.program)}}.dump());
}

bool packs_get(const std::string& url, std::string& out, const std::atomic<bool>& cancel, bool quick) {
    if (!quick) return http_get(url, 0, 0, out, cancel);
    return http_get(url, 0, 0, [&](const char* p, size_t n) { out.append(p, n); return !cancel; }, true);
}

bool packs_look(Published& latest, const std::atomic<bool>& cancel, bool quick) {
    std::string text;
    if (!packs_get(packs_latest, text, cancel, quick)) return false;
    try {
        json j = json::parse(text);
        latest = {text, j.at("revision"), j.value("minAppVersionCode", 0), program_from(j.at("app"))};
        for (const json& p : j.at("packs")) p.at("url").get<std::string>(), p.at("size").get<u64>();
        return true;
    } catch (json::exception& e) {
        logf("latest.json: %s", e.what());
        return false;
    }
}

bool packs_make_index(const Published& latest, PackIndex& index, const std::atomic<bool>& cancel) {
    struct Pack { std::string url; u64 size; };
    std::vector<Pack> packs;
    const json j = json::parse(latest.text);
    for (const json& p : j.at("packs")) packs.push_back({p.at("url"), p.at("size")});
    std::vector<std::vector<PackFile>> lists(packs.size());
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    auto read = [&] {
        for (size_t i; (i = next++) < packs.size() && !failed;) {
            std::string url = packs[i].url, tail, directory;
            u64 size = packs[i].size, count, at, length;
            if (!http_get(url, size > 65557 ? size - 65557 : 0, size - 1, tail, cancel)) { failed = true; return; }
            size_t e = tail.rfind(std::string("PK\5\6", 4)), e64 = tail.rfind(std::string("PK\6\6", 4));
            if (e == tail.npos) { failed = true; return; }
            count = *(u16*)&tail[e + 10], length = *(u32*)&tail[e + 12], at = *(u32*)&tail[e + 16];
            if (e64 != tail.npos) count = *(u64*)&tail[e64 + 32], length = *(u64*)&tail[e64 + 40], at = *(u64*)&tail[e64 + 48];
            if (!http_get(url, at, at + length - 1, directory, cancel)) { failed = true; return; }
            const char* p = directory.data();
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
                if (!n.ends_with("/")) lists[i].push_back({(int)i, *(u16*)(p + 10), offset, packed, plain, *(u32*)(p + 16), n});
                p += 46 + name + extra + comment;
            }
        }
    };
    std::vector<std::thread> threads;
    for (int i = 0; i < 6; i++) threads.emplace_back(read);
    for (auto& t : threads) t.join();
    if (failed || cancel) return false;
    index = {{}, {}, latest.revision, latest.program};
    for (size_t i = 0; i < packs.size(); i++) {
        index.urls.push_back(packs[i].url);
        for (PackFile& f : lists[i])  // a later pack replaces files of an earlier one
            if (std::string to = destination(f.name); !to.empty()) index.files[lower(to)] = f;
    }
    return !index.files.empty();
}

// Unpacks and checks one file. `raw` starts with its local header.
static bool store(const PackFile& e, std::string_view raw, const std::wstring& to) {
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
static u64 end_of(const PackFile& e) { return e.offset + 30 + e.name.size() + 64 + e.packed; }

// ---- files that are missing

static PackIndex known;                    // the files that packs_fetch may give
static std::vector<std::wstring> folders;  // that have them; none: from the web

static constexpr char kOffline[] = "The list of files cannot be downloaded. Is this PC online?";

std::string packs_use_index(const std::wstring& path) {
    Published latest;
    if (!packs_read_index(path, known) && (!packs_look(latest, kNeverCancelled, false) || !packs_make_index(latest, known, kNeverCancelled))) return kOffline;
    if (!file_exists(path) && !packs_write_index(path, known)) return "The list of files cannot be written.";
    installed = {known.revision, known.program};
    return {};
}

void packs_use_folders(const std::wstring& index, std::vector<std::wstring> from) {
    if (!packs_read_index(index, known)) die("%s cannot be read", narrow(index).c_str());
    folders = std::move(from);
    installed = {known.revision, known.program};
}

void packs_before_writing(const std::wstring& path) {
    if (folders.empty()) return;
    std::string data;
    if (read_file(path, data)) write_file_atomic(path, data);  // a file of its own
}

bool packs_fetch(const char* guest) {
    if (known.files.empty() || strncmp(guest, kGuestFiles.c_str(), kGuestFiles.size())) return false;
    std::string rest = guest + kGuestFiles.size(), name;
    for (char c : rest) if (c != '/' || (!name.empty() && name.back() != '/')) name += c;
    auto i = known.files.find(lower(name));
    if (i == known.files.end()) return false;
    static std::mutex lock;
    std::lock_guard l(lock);
    std::wstring to = host_path(guest);
    if (file_exists(to)) return true;
    const PackFile& e = i->second;
    for (const std::wstring& folder : folders) {
        std::wstring from = folder + packs_place(e);
        if (!file_exists(from)) continue;
        make_parents(to);
        return CreateHardLinkW(to.c_str(), from.c_str(), nullptr) || CopyFileW(from.c_str(), to.c_str(), TRUE);  // exFAT has no links
    }
    if (!folders.empty()) return false;
    double t = seconds();
    std::string raw;
    bool ok = http_get(known.urls[(size_t)e.pack], e.offset, end_of(e), raw, kNeverCancelled) && store(e, raw, to);
    logf("%s %s (%d KB, %.1f s)", ok ? "fetched" : "CANNOT FETCH", e.name.c_str(), (int)(e.size / 1024), seconds() - t);
    return ok;
}

// ---- downloads

static bool intact(const PackFile& e, const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &d) || ((u64)d.nFileSizeHigh << 32 | d.nFileSizeLow) != e.size) return false;
    std::string body;
    return read_file(path, body) && crc32(0, (Bytef*)body.data(), (uInt)body.size()) == e.crc;
}

bool packs_download_program(Installation& state, const GameProgram& program, const std::wstring& library) {
    if (file_exists(library)) return true;
    state.say("Downloading the game program");
    std::string apk;
    if (!http_get(program.url, 0, 0, apk, state.cancel)) {
        if (!state.cancel) state.error = "The game program cannot be downloaded.";
        return false;
    }
    auto directory = zip_directory(apk);
    auto lib = directory.find("lib/arm64-v8a/libgame.so");
    std::string so;
    if (sha256(apk) != program.sha256 || lib == directory.end() ||
        !(lib->second.method ? inflate_raw(zip_packed(apk, lib->second), so, lib->second.size) : (so = zip_packed(apk, lib->second), true)) || !write_file_atomic(library, so)) {
        state.error = "The game program is damaged.";
        return false;
    }
    return true;
}

bool packs_download(Installation& state, const PackIndex& index, std::vector<const PackFile*> order, const std::wstring& folder, const std::wstring& journal) {
    // Files that lie next to each other in a pack come in one request.
    struct Batch { std::vector<const PackFile*> files; u64 from, to; };
    for (auto* e : order) state.total += e->size;
    std::sort(order.begin(), order.end(), [](auto* a, auto* b) { return std::pair(a->pack, a->offset) < std::pair(b->pack, b->offset); });
    auto place = [&](const PackFile& e) { return folder + packs_place(e); };

    // What an earlier try has finished and checked.
    std::set<std::string> known;
    std::string text;
    if (read_file(journal, text))
        for (const std::string& line : lines_of(text)) known.insert(line);
    FILE* log = _wfopen(journal.c_str(), L"ab");
    std::mutex log_lock;
    auto finished = [&](const PackFile& e) {
        std::lock_guard l(log_lock);
        if (log) fprintf(log, "%s\n", e.name.c_str()), fflush(log);
        state.done += e.size;
    };

    state.say("Checking files");
    std::vector<Batch> batches;
    u64 missing = 0;
    for (const PackFile* e : order) {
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
        state.error = "There is not enough space: " + std::to_string((missing >> 30) + 2) + " GB are needed in " + narrow(plain_path(data_dir)) + ".";
        state.cancel = true;
    }

    logf("%d files are missing (%d MB)", (int)std::accumulate(batches.begin(), batches.end(), size_t(0), [](size_t n, auto& b) { return n + b.files.size(); }), (int)(missing >> 20));

    std::atomic<size_t> next{0};
    auto work = [&] {
        for (size_t i; !state.cancel && (i = next++) < batches.size();) {
            const Batch& b = batches[i];
            state.say(b.files[0]->name);
            std::vector<const PackFile*> left = b.files;
            for (int attempt = 0; attempt < 5 && !left.empty() && pause(attempt, state.cancel); attempt++) {
                std::string raw;
                http_get(index.urls[(size_t)b.files[0]->pack], b.from, b.to, [&](const char* p, size_t n) {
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
    DeleteFileW(journal.c_str());
    return true;
}

// ---- the installed game

static std::wstring index_file() { return data_dir + L"\\packs.json"; }
static std::wstring library_file() { return data_dir + L"\\libgame.so"; }
static std::wstring complete_mark() { return data_dir + L"\\installed.txt"; }  // what is installed, when that is complete

bool packs_note_installed() {
    PackIndex index;
    if (!packs_read_index(index_file(), index)) return false;
    installed = {index.revision, index.program};
    return write_file_atomic(complete_mark(), json{{"revision", index.revision}, {"app", as_json(index.program)}}.dump());
}

bool packs_installed() {
    std::string text;
    if (!file_exists(library_file()) || !read_file(complete_mark(), text)) return false;
    try {
        json j = json::parse(text);
        installed = {j.at("revision"), program_from(j.at("app"))};
        return true;
    } catch (json::exception&) { return packs_note_installed(); }  // it held only the number of files before
}

bool packs_install(Installation& state) {
    make_parents(index_file());
    PackIndex index;
    if (!packs_read_index(index_file(), index)) {
        state.say("Reading the list of files");
        Published latest;
        if (!packs_look(latest, state.cancel, false) || !packs_make_index(latest, index, state.cancel)) {
            if (!state.cancel) state.error = kOffline;
            return false;
        }
        if (latest.oldest_program <= kTested.code) index.program = kTested;
        if (!packs_write_index(index_file(), index)) {
            state.error = "The data folder cannot be written.";
            return false;
        }
    }
    std::vector<const PackFile*> files;
    for (auto& [path, f] : index.files) files.push_back(&f);
    return packs_download_program(state, index.program, library_file()) &&
           packs_download(state, index, files, data_dir + L"\\files\\", data_dir + L"\\installing.txt") && packs_note_installed();
}
