// The published data packs: ZIP files on the web, read with range requests. Single files during
// development, everything for the first start.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

bool packs_load_index(const std::wstring& path);   // list of all files, made by packs_make_index
// Reads the directories of all packs (about 3 MB). Returns what went wrong, or nothing.
std::string packs_make_index(const std::wstring& path, const std::atomic<bool>& cancel);
bool packs_fetch(const char* guest_path);          // development: loads a missing file when an index is loaded

struct Installation {
    std::atomic<uint64_t> done{0}, total{0};  // bytes on disk
    std::atomic<uint64_t> loaded{0};          // bytes that came over the net this time
    std::atomic<bool> cancel{false};
    std::mutex lock;
    std::string doing, error;
    void say(const std::string& s) { std::lock_guard l(lock); doing = s; }
    std::string saying() { std::lock_guard l(lock); return doing; }
};
bool packs_set_proxy(std::string url);  // [http://][user:password@]host[:port]; without it HTTPS_PROXY counts, then Windows
bool packs_installed();                 // everything was loaded and checked once
bool packs_install(Installation& i);    // continues where the last try ended; false when cancelled or failed
