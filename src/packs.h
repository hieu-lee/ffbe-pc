// The published game: the program of the Exvius Offline project (an APK with libgame.so) and its data packs, ZIP
// files on the web that are read with range requests. Everything for the first start and for updates, single files
// during development.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct GameProgram { std::string version, url, sha256; int code = 0; };  // code: the number that grows with each version

struct PackFile { int pack, method; uint64_t offset, packed, size; uint32_t crc; std::string name; };
struct PackIndex {  // all files of one state of the data, and the program they are used with
    std::vector<std::string> urls;
    std::unordered_map<std::string, PackFile> files;  // by path below files/, in lower case
    int64_t revision = 0;
    GameProgram program;
};
bool packs_read_index(const std::wstring& path, PackIndex& index);
bool packs_write_index(const std::wstring& path, const PackIndex& index);
std::wstring packs_place(const PackFile& f);  // below files\ of the data folder

struct Published {
    std::string text;  // latest.json
    int64_t revision = 0;
    int oldest_program = 0;  // that can use these data
    GameProgram program;
};
extern std::string packs_latest;    // address of latest.json; tests: another one, or a file
bool packs_look(Published& latest, const std::atomic<bool>& cancel, bool quick);  // quick: gives up after some seconds
bool packs_get(const std::string& url, std::string& out, const std::atomic<bool>& cancel, bool quick);  // a whole file from the web
// Reads the directories of all packs (about 3 MB).
bool packs_make_index(const Published& latest, PackIndex& index, const std::atomic<bool>& cancel);

struct Installation {
    std::atomic<uint64_t> done{0}, total{0};  // bytes on disk
    std::atomic<uint64_t> loaded{0};          // bytes that came over the net this time
    std::atomic<bool> cancel{false};
    std::mutex lock;
    std::string doing, error;
    void say(const std::string& s) { std::lock_guard l(lock); doing = s; }
    std::string saying() { std::lock_guard l(lock); return doing; }
};
// Both continue where the last try ended; false when cancelled or failed.
bool packs_download(Installation& i, const PackIndex& index, std::vector<const PackFile*> files, const std::wstring& folder, const std::wstring& journal);
bool packs_download_program(Installation& i, const GameProgram& program, const std::wstring& library);
bool packs_set_proxy(std::string url);  // [http://][user:password@]host[:port]; without it HTTPS_PROXY counts, then Windows

// The installed game.
struct Installed { int64_t revision = 0; GameProgram program; };
extern Installed installed;
bool packs_installed();               // everything was loaded and checked once; fills `installed`
bool packs_install(Installation& i);  // the first start
bool packs_note_installed();          // writes down that the files of packs.json are complete

// Files that are missing when the game asks for them.
std::string packs_use_index(const std::wstring& path);  // development: they come from the web. Makes the index when there is none; returns what went wrong
void packs_use_folders(const std::wstring& index, std::vector<std::wstring> folders);  // they come from these folders, the first one that has them
bool packs_fetch(const char* guest_path);
void packs_before_writing(const std::wstring& path);  // the file may still be the same as in one of those folders
