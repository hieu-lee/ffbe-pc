// liblog and the asset functions of libandroid.
#include "android.h"
#include "exchange.h"

#include <windows.h>

#include <mutex>

#include "guest.h"
#include "host.h"
#include "insignia.h"
#include "libc.h"
#include "packs.h"
#include "wide.h"
#include "zip.h"

static std::string_view archive;
static std::map<std::string, ZipEntry> archive_entries;

static void open_archive() {
    static std::once_flag once;
    std::call_once(once, [] {
        std::string path = kGuestFiles + "/exvius/data/static/client/game-assets.apk";
        packs_fetch(path.c_str());
        HANDLE f = CreateFileW(host_path(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
        LARGE_INTEGER n{};
        if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &n) || n.QuadPart < 22) die("The game assets are missing. Install the game data again.");
        HANDLE m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr);
        archive = {(char*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0), (size_t)n.QuadPart};
        CloseHandle(m);
        CloseHandle(f);
        archive_entries = zip_directory(archive);
        if (archive_entries.empty()) die("The game assets are damaged. Install the game data again.");
    });
}

std::shared_ptr<Asset> open_asset(const std::string& name) {
    if (name.starts_with("wide/")) {
        auto a = std::make_shared<Asset>();
        if (!wide_file(name.substr(5), a->unpacked)) return nullptr;
        a->bytes = a->unpacked;
        return a;
    }
    open_archive();
    auto i = archive_entries.find("assets/" + name);
    if (i == archive_entries.end()) return nullptr;
    const ZipEntry& e = i->second;
    auto a = std::make_shared<Asset>();
    a->bytes = zip_packed(archive, e);
    if (e.method != 0) {
        if (!inflate_raw(a->bytes, a->unpacked, e.size)) { logf("asset %s is damaged", name.c_str()); return nullptr; }
        a->bytes = a->unpacked;
    }
    translate_loot(name, a->bytes, a->unpacked);
    return a;
}

struct OpenAsset { std::shared_ptr<Asset> asset; u64 at = 0; };
struct AssetDirectory { std::vector<std::string> names; size_t next = 0; };

std::string trace_after;

static void android_log(int priority, const char* tag, const std::string& text) {
    if (text.starts_with("OP_REQUEST ")) exchange_result(text);
    if (!trace_after.empty() && text.find(trace_after) != text.npos) trace_imports = true;
    static const char levels[] = "??VDIWEF";
    if (priority >= log_level) logf("%c/%s: %s", levels[priority & 7], tag ? tag : "", text.c_str());
}
int log_level = 3;

void init_android() {
    bind("__android_log_write", +[](int p, const char* tag, const char* text) { android_log(p, tag, text); return 1; });
    bind_raw("__android_log_print", [](Cpu& c) {
        if ((int)c.r[0] < log_level) return;
        Args a(c);
        int p = a.next<int>();
        auto tag = a.next<char*>(), f = a.next<char*>();
        android_log(p, tag, format_text(f, a));
        c.r[0] = 1;
    });
    bind("__android_log_vprint", +[](int p, const char* tag, const char* f, VaList* a) { if (p >= log_level) android_log(p, tag, format_text(f, *a)); return 1; });
    bind_raw("__android_log_assert", [](Cpu& c) {
        Args a(c);
        auto condition = a.next<char*>(), tag = a.next<char*>(), f = a.next<char*>();
        die("%s: %s", tag, f ? format_text(f, a).c_str() : condition);
    });

    bind("AAssetManager_fromJava", +[](void*, void*) { return (u64)1; });
    bind("AAssetManager_open", +[](void*, const char* name, int) -> OpenAsset* {
        auto a = open_asset(name);
        return a ? new OpenAsset{a} : nullptr;
    });
    bind("AAsset_close", +[](OpenAsset* a) { delete a; });
    bind("AAsset_getLength", +[](OpenAsset* a) -> i64 { return (i64)a->asset->bytes.size(); });
    bind("AAsset_getLength64", +[](OpenAsset* a) -> i64 { return (i64)a->asset->bytes.size(); });
    bind("AAsset_read", +[](OpenAsset* a, void* to, u64 n) -> int {
        n = std::min<u64>(n, a->asset->bytes.size() - a->at);
        memcpy(to, a->asset->bytes.data() + a->at, n);
        a->at += n;
        return (int)n;
    });
    bind("AAsset_seek", +[](OpenAsset* a, i64 o, int from) -> i64 {
        i64 at = o + (from == 1 ? (i64)a->at : from == 2 ? (i64)a->asset->bytes.size() : 0);
        if (at < 0 || at > (i64)a->asset->bytes.size()) return -1;
        return (i64)(a->at = at);
    });
    auto descriptor = +[](OpenAsset* a, i64* start, i64* length) -> int {
        if (!a->asset->unpacked.empty()) return -1;
        *start = a->asset->bytes.data() - archive.data();
        *length = (i64)a->asset->bytes.size();
        return guest_open((kGuestFiles + "/exvius/data/static/client/game-assets.apk").c_str(), 0);
    };
    bind("AAsset_openFileDescriptor", descriptor);
    bind("AAsset_openFileDescriptor64", descriptor);
    bind("AAssetManager_openDir", +[](void*, const char* name) {
        open_archive();
        auto* d = new AssetDirectory;
        std::string prefix = "assets/" + std::string(name) + (*name ? "/" : "");
        for (auto& [n, e] : archive_entries)
            if (n.starts_with(prefix) && n.find('/', prefix.size()) == n.npos) d->names.push_back(n.substr(prefix.size()));
        return d;
    });
    bind("AAssetDir_getNextFileName", +[](AssetDirectory* d) -> const char* { return d->next < d->names.size() ? d->names[d->next++].c_str() : nullptr; });
    bind("AAssetDir_close", +[](AssetDirectory* d) { delete d; });
}
