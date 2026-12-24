#include "local.h"

#include <windows.h>

#include <array>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

#include "host.h"
#include "jni.h"
#include "packs.h"

static u32 big_endian(const std::vector<u8>& b, size_t at) { return (u32)b[at] << 24 | b[at + 1] << 16 | b[at + 2] << 8 | b[at + 3]; }

LocalReply server_request(const std::string& method, const std::string& path, const std::string& body, const std::string& content_type) {
    LocalReply r;
    u64 fn = native_method("com/exvius/local/NativeRules", "request");
    if (!fn) { logf("the game server is not ready"); return r; }
    double start = seconds();
    LocalFrame frame;
    Obj* o = (Obj*)guest_call(fn, jni_env(), (Obj*)java_class("com/exvius/local/NativeRules"), new_string(method), new_string(path),
                              new_bytes(body.data(), body.size()), new_string(content_type));
    if (!o || o->bytes.size() < 8) { logf("the game server gave no answer to %s %s", method.c_str(), path.c_str()); return r; }
    r.status = (int)big_endian(o->bytes, 0);
    if (r.status == -1) { logf("the game server failed on %s %s", method.c_str(), path.c_str()); return r; }
    size_t type = big_endian(o->bytes, 4);
    const char* p = (char*)o->bytes.data() + 8;
    if (type) r.headers.push_back({"Content-Type", std::string(p, type)});
    r.body.assign(p + type, o->bytes.size() - 8 - type);
    r.headers.push_back({"Content-Length", std::to_string(r.body.size())});
    logf("server %d %s %s (%d bytes, %.0f ms)", r.status, method.c_str(), path.substr(0, path.find('?')).c_str(), (int)r.body.size(), (seconds() - start) * 1000);
    return r;
}

std::string url_path(const std::string& url, bool with_query) {
    size_t a = url.find("://");
    a = a == url.npos ? 0 : url.find('/', a + 3);
    if (a == url.npos) return "/";
    std::string p = url.substr(a, url.find('#', a) - a);
    return with_query ? p : p.substr(0, p.find('?'));
}

std::string url_decode(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i] == '%' && i + 2 < s.size() && isxdigit((u8)s[i + 1]) && isxdigit((u8)s[i + 2])) {
            r += (char)strtol(s.substr(i + 1, 2).c_str(), nullptr, 16);
            i += 2;
        } else r += s[i];
    }
    return r;
}

std::string mime_type(const std::string& p) {
    static const std::pair<const char*, const char*> types[] = {
        {".html", "text/html"}, {".htm", "text/html"}, {".txt", "text/plain"}, {".png", "image/png"}, {".jpg", "image/jpeg"}, {".jpeg", "image/jpeg"},
        {".gif", "image/gif"}, {".css", "text/css"}, {".js", "application/javascript"}, {".json", "application/json"}, {".zip", "application/zip"}};
    for (auto& [end, type] : types)
        if (p.ends_with(end)) return type;
    return "application/octet-stream";
}

static bool is_file(const std::string& guest) {
    std::wstring w = host_path(guest);
    if (w.empty()) return false;
    DWORD a = GetFileAttributesW(w.c_str());
    if (a == INVALID_FILE_ATTRIBUTES && packs_fetch(guest.c_str())) a = GetFileAttributesW(w.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

std::string local_file(const std::string& path) {
    std::string p = url_decode(path);
    p.erase(0, std::min(p.find_first_not_of('/'), p.size()));
    if (p.starts_with("banner/")) p.erase(0, 7);
    std::string at = kGuestFiles + "/" + p;
    if (p.empty()) return {};
    if (is_file(at)) return at;
    if (p.starts_with("en/sd/static_banner/marquee/")) {
        at = kGuestFiles + "/homeMarquee/" + p.substr(p.rfind('/') + 1);
        if (is_file(at)) return at;
    }
    return {};
}

LocalReply local_request(const std::string& method, const std::string& url, const std::string& body, const std::string& type) {
    if (method == "GET" || method == "HEAD") {
        std::string file = local_file(url_path(url));
        LocalReply r;
        if (!file.empty() && read_file(host_path(file), r.body)) {
            r.status = 200;
            r.headers = {{"Accept-Ranges", "bytes"}, {"Content-Type", mime_type(file)}, {"Content-Length", std::to_string(r.body.size())}};
            if (method == "HEAD") r.body.clear();
            return r;
        }
    }
    return server_request(method, url_path(url, true), body, type);
}

bool materialize(const std::string& path, const std::string& destination) {
    LocalReply r = server_request("GET", path, "", "");
    if (r.status != 200 || r.body.empty()) return false;
    std::wstring to = host_path(destination);
    if (to.empty()) return false;
    make_parents(to);
    close_data_files();
    return write_file(to + L".local", r.body) && MoveFileExW((to + L".local").c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
}

void run_in_background(Queue which, std::function<void()> work) {
    struct Worker {
        std::mutex lock;
        std::condition_variable ready;
        std::deque<std::function<void()>> jobs;
        void run() {
            std::unique_lock l(lock);
            for (;;) {
                ready.wait(l, [&] { return !jobs.empty(); });
                auto job = std::move(jobs.front());
                jobs.pop_front();
                l.unlock();
                job();
                l.lock();
            }
        }
    };
    static std::array<Worker*, 3> workers = [] {
        std::array<Worker*, 3> all;
        for (Worker*& w : all) {
            w = new Worker;
            std::thread(&Worker::run, w).detach();
        }
        return all;
    }();
    Worker& w = *workers[(size_t)which];
    std::lock_guard l(w.lock);
    w.jobs.push_back(std::move(work));
    w.ready.notify_one();
}
