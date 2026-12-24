// The Java code of the app, written again. The decompiled classes are the specification.
#include <windows.h>
#include <bcrypt.h>
#include <zlib.h>

#include <algorithm>
#include <cmath>
#include <mutex>

#include "android.h"
#include "app.h"
#include "crypto.h"
#include "host.h"
#include "jni.h"
#include "libc.h"
#include "local.h"
#include "packs.h"
#include "prefs.h"
#include "saves.h"
#include "settings.h"
#include "text.h"
#include "web.h"

#define HELPER "org/cocos2dx/lib/Cocos2dxHelper"
#define LAPIS "com/square_enix/android_googleplay/FFBEWW/"
#define LOCAL "com/exvius/local/"

static u64 nothing(Call&) { return 0; }
static u64 yes(Call&) { return 1; }
static u64 minus_one(Call&) { return (u64)-1; }
static u64 empty_text(Call&) { return (u64)new_string(""); }
static Obj* bytes_of(const std::string& s) { return new_bytes(s.data(), s.size()); }
static std::string text_of(Obj* bytes) { return bytes ? std::string((char*)bytes->bytes.data(), bytes->bytes.size()) : std::string(); }

// ---- crypto

static std::string digest(const wchar_t* algorithm, const std::string& data) {
    BCRYPT_ALG_HANDLE a;
    u8 out[64];
    DWORD size = 0, n;
    BCryptOpenAlgorithmProvider(&a, algorithm, nullptr, 0);
    BCryptGetProperty(a, BCRYPT_HASH_LENGTH, (u8*)&size, 4, &n, 0);
    BCryptHash(a, nullptr, 0, (u8*)data.data(), (ULONG)data.size(), out, size);
    BCryptCloseAlgorithmProvider(a, 0);
    std::string r;
    for (DWORD i = 0; i < size; i++) { char b[3]; snprintf(b, sizeof b, "%02x", out[i]); r += b; }
    return r;
}

std::string sha256(const std::string& data) { return digest(BCRYPT_SHA256_ALGORITHM, data); }
std::string md5(const std::string& data) { return digest(BCRYPT_MD5_ALGORITHM, data); }

// AES-128 with the key text cut or filled with zeros to 16 bytes. CBC when `iv` is given.
class Aes {
public:
    Aes(const std::string& key, const std::string& iv) : iv_(iv) {
        u8 k[16] = {};
        memcpy(k, key.data(), std::min<size_t>(16, key.size()));
        BCryptOpenAlgorithmProvider(&algorithm_, BCRYPT_AES_ALGORITHM, nullptr, 0);
        const wchar_t* mode = iv.empty() ? BCRYPT_CHAIN_MODE_ECB : BCRYPT_CHAIN_MODE_CBC;
        BCryptSetProperty(algorithm_, BCRYPT_CHAINING_MODE, (u8*)mode, (ULONG)(wcslen(mode) + 1) * 2, 0);
        BCryptGenerateSymmetricKey(algorithm_, &key_, nullptr, 0, k, 16, 0);
    }
    ~Aes() {
        BCryptDestroyKey(key_);
        BCryptCloseAlgorithmProvider(algorithm_, 0);
    }
    // PKCS#5 padding on both sides, as the Java cipher does it.
    bool decrypt(const std::string& in, std::string& out) {
        if (in.empty() || in.size() % 16) return false;
        out.resize(in.size());
        ULONG n;
        std::string iv = iv_;
        if (BCryptDecrypt(key_, (u8*)in.data(), (ULONG)in.size(), nullptr, iv.empty() ? nullptr : (u8*)iv.data(), (ULONG)iv.size(), (u8*)out.data(), (ULONG)out.size(), &n, 0)) return false;
        u8 pad = (u8)out.back();
        if (pad < 1 || pad > 16) return false;
        out.resize(out.size() - pad);
        return true;
    }
    std::string encrypt(std::string in) {
        size_t pad = 16 - in.size() % 16;
        in.append(pad, (char)pad);
        std::string out(in.size(), 0), iv = iv_;
        ULONG n;
        BCryptEncrypt(key_, (u8*)in.data(), (ULONG)in.size(), nullptr, iv.empty() ? nullptr : (u8*)iv.data(), (ULONG)iv.size(), (u8*)out.data(), (ULONG)out.size(), &n, 0);
        return out;
    }

private:
    BCRYPT_ALG_HANDLE algorithm_;
    BCRYPT_KEY_HANDLE key_;
    std::string iv_;
};

static const char kBase64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
std::string base64_decode(std::string_view s) {
    static const auto table = [] { std::array<signed char, 256> t; t.fill(-1); for (int i = 0; i < 64; i++) t[(u8)kBase64[i]] = (signed char)i; return t; }();
    std::string r;
    r.reserve(s.size() * 3 / 4);
    u32 bits = 0;
    int n = 0;
    for (char c : s) {
        int v = table[(u8)c];
        if (v < 0) continue;
        bits = bits << 6 | v;
        if ((n += 6) >= 8) r += (char)(bits >> (n -= 8));
    }
    return r;
}
std::string base64_encode(const std::string& s) {
    std::string r;
    for (size_t i = 0; i < s.size(); i += 3) {
        u32 b = (u8)s[i] << 16 | (i + 1 < s.size() ? (u8)s[i + 1] << 8 : 0) | (i + 2 < s.size() ? (u8)s[i + 2] : 0);
        r += kBase64[b >> 18];
        r += kBase64[b >> 12 & 63];
        r += i + 1 < s.size() ? kBase64[b >> 6 & 63] : '=';
        r += i + 2 < s.size() ? kBase64[b & 63] : '=';
    }
    return r;
}

// The second padding that the game puts below the one of the cipher.
static std::string unpad_inner(std::string s) {
    if (s.empty()) return s;
    int pad = (signed char)s.back(), n = (int)s.size();
    if (pad > 0 && pad != 16 - (n - pad) % 16) return std::string(1, 0);
    s.resize(std::min(n, n - pad));
    return s;
}

// ---- game tables

// A table that is already plain text. Encrypted ones start with a line of base64.
static bool plain_table(const std::string& t) {
    size_t i = 0;
    while (i < t.size() && (t[i] == '\r' || t[i] == '\n')) i++;
    for (; i < t.size() && t[i] != '\r' && t[i] != '\n'; i++)
        if (!isalnum((u8)t[i]) && t[i] != '+' && t[i] != '/' && t[i] != '=') return true;
    return false;
}

static bool prepared_table(const std::string& guest, const std::string& raw, const std::string& key, const std::string& iv, std::string& out) {
    size_t slash = guest.rfind('/');
    std::string name = guest.substr(slash + 1) + "." + std::to_string(raw.size()) + "." + sha256(raw) + "." +
                       sha256(key + std::string(1, 0) + iv) + ".utf8";
    std::string path = kGuestFiles + "/exvius/data/static/prepared_tables/" + name;
    packs_fetch(path.c_str());
    return read_file(host_path(path), out);
}

static Obj* decode_table(const std::string& guest, const std::string& key, const std::string& iv) {
    std::string raw, out;
    packs_fetch(guest.c_str());
    if (!read_file(host_path(guest), raw)) { logf("table %s is missing", guest.c_str()); return nullptr; }
    if (raw.empty()) return new_string("");
    if (plain_table(raw)) return new_string(raw);
    if (prepared_table(guest, raw, key, iv.empty() ? "ECB" : iv, out)) return new_string(out);
    logf("table %s has no prepared form", guest.c_str());
    Aes aes(key, iv);
    bool first = true;
    for (size_t at = 0; at < raw.size();) {
        size_t end = std::min(raw.find('\n', at), raw.size());
        std::string line;
        if (!aes.decrypt(base64_decode(std::string_view(raw).substr(at, end - at)), line)) { logf("table %s cannot be decoded", guest.c_str()); return nullptr; }
        if (!iv.empty()) line = unpad_inner(line);
        if (!first) out += '\n';
        out += line;
        first = false;
        at = end + 1;
    }
    return new_string(out);
}

static std::string random_uuid() {
    u8 b[16];
    random_bytes(b, 16);
    b[6] = (b[6] & 15) | 64, b[8] = (b[8] & 63) | 128;
    std::string id;
    for (int i = 0; i < 16; i++) { char t[4]; snprintf(t, sizeof t, "%s%02x", i == 4 || i == 6 || i == 8 || i == 10 ? "-" : "", b[i]); id += t; }
    return id;
}

// ---- preferences

static Preferences& cocos() { return Preferences::store(slot_store("Cocos2dxPrefsFile")); }
static Preferences& account() { return Preferences::store(slot_store("auth")); }
static Preferences& game_data(const std::string& key) { return Preferences::store(key.starts_with("keyF_") ? "gamedata" : slot_store("gamedata")); }

static std::string number_text(double d) {
    char b[64];
    __mingw_snprintf(b, sizeof b, "%.9g", d);
    return b;
}

static void init_preferences() {
    java(HELPER, "getBoolForKey", [](Call& c) -> u64 { return cocos().number(c.s(0), c.args[1] != 0) != 0; });
    java(HELPER, "getIntegerForKey", [](Call& c) -> u64 { return (u64)(i64)cocos().number(c.s(0), c.i(1)); });
    java(HELPER, "getFloatForKey", [](Call& c) { return from_float((float)cocos().number(c.s(0), c.f(1))); });
    java(HELPER, "getDoubleForKey", [](Call& c) { return from_double((float)cocos().number(c.s(0), c.d(1))); });
    java(HELPER, "getStringForKey", [](Call& c) { return (u64)new_string(cocos().text(c.s(0), c.s(1))); });
    java(HELPER, "setBoolForKey", [](Call& c) -> u64 { cocos().set(c.s(0), 'b', c.args[1] ? "true" : "false"); return 0; });
    java(HELPER, "setIntegerForKey", [](Call& c) -> u64 { cocos().set(c.s(0), 'i', std::to_string(c.i(1))); return 0; });
    java(HELPER, "setFloatForKey", [](Call& c) -> u64 { cocos().set(c.s(0), 'f', number_text(c.f(1))); return 0; });
    java(HELPER, "setDoubleForKey", [](Call& c) -> u64 { cocos().set(c.s(0), 'f', number_text((float)c.d(1))); return 0; });
    java(HELPER, "setStringForKey", [](Call& c) -> u64 { cocos().set(c.s(0), 's', c.s(1)); return 0; });
    java(HELPER, "deleteValueForKey", [](Call& c) -> u64 { cocos().remove(c.s(0)); return 0; });
    java(LAPIS "LapisJNI", "getSharedPrefString", [](Call& c) { return (u64)new_string(game_data(c.s(0)).text(c.s(0), "")); });
    java(LAPIS "LapisJNI", "setSharedPrefString", [](Call& c) -> u64 { auto& p = game_data(c.s(0)); p.set(c.s(0), 's', c.s(1)); p.flush(); return 0; });
    java(LAPIS "LapisJNI", "getNameFromAccount", [](Call&) { return (u64)new_string(account().text("name", "")); });
    java(LAPIS "LapisJNI", "getPasswordFromAccount", [](Call&) { return (u64)new_string(account().text("password", "")); });
    java(LAPIS "LapisJNI", "saveToAccount", [](Call& c) -> u64 { account().set("name", 's', c.s(0)); account().set("password", 's', c.s(1)); account().flush(); return 0; });
    java(LAPIS "LapisJNI", "getUUID", [](Call&) {
        auto& p = game_data("UUID");
        std::string id = p.text("UUID", "");
        if (id.empty()) {
            id = random_uuid();
            p.set("UUID", 's', id);
            p.flush();
        }
        return (u64)new_string(id);
    });
    java(LAPIS "LapisJNI", "setUUID", [](Call& c) -> u64 { game_data("UUID").set("UUID", 's', c.s(0)); return 0; });
    java(LAPIS "LapisJNI", "resetUUID", [](Call&) -> u64 { game_data("UUID").set("UUID", 's', ""); return 0; });
}

// ---- files

static void remove_tree(const std::wstring& w) {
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

// Only below the app's own files. The game data itself is never removed.
static bool remove_guest_tree(const std::string& guest) {
    std::wstring w = host_path(guest);
    if (w.empty() || w == data_dir || w == data_dir + L"\\files" || !file_exists(w)) return false;
    logf("removing %s", guest.c_str());
    close_data_files();
    if (GetFileAttributesW(w.c_str()) & FILE_ATTRIBUTE_DIRECTORY) remove_tree(w);
    else DeleteFileW(w.c_str());
    return true;
}

// Cocos2dxDownloader: loads a local resource into memory or a file and reports on the game thread.
static void load_resource(Obj* owner, int downloader, int task, std::string url, std::string destination) {
    retain(owner);
    run_in_background(Queue::resources, [=] {
        LocalReply r = local_request("GET", url, "", "");
        bool ok = r.status >= 0 && r.status < 400;
        std::string error = ok ? "" : "Local resource status " + std::to_string(r.status);
        if (ok && !destination.empty()) {
            std::wstring to = host_path(destination);
            make_parents(to);
            if (local_file(url_path(url)) != destination) ok = write_file_atomic(to, r.body);
            if (!ok) error = "Unable to store the local resource";
        }
        post_to_game([=] {
            i64 n = (i64)r.body.size();
            LocalFrame frame;
            const char* cls = "org/cocos2dx/lib/Cocos2dxDownloader";
            if (ok) guest_call(native_method(cls, "nativeOnProgress"), jni_env(), owner, downloader, task, n, n, n);
            guest_call(native_method(cls, "nativeOnFinish"), jni_env(), owner, downloader, task, ok ? 0 : -1, new_string(error),
                       ok && destination.empty() ? bytes_of(r.body) : nullptr);
            release(owner);
        });
    });
}

// DirectFiles.download: copies a local file for the game and reports from another thread.
static u64 download_file(Call& c) {
    i64 handle = c.l(0);
    std::string url = c.s(1), to = c.s(2);
    run_in_background(Queue::files, [=] {
        std::string file = local_file(url_path(url)), data;
        const char* cls = LAPIS "FileDownloader";
        LocalFrame frame;
        if (file.empty() || !read_file(host_path(file), data)) {
            call_native(cls, "onDownloadFailed", handle, 404, new_string("Unable to load local file " + url + ". Server replied HTTP code: 404"));
            return;
        }
        if (file != to) {
            std::wstring w = host_path(to);
            make_parents(w);
            if (!write_file_atomic(w, data)) {
                call_native(cls, "onDownloadFailed", handle, 500, new_string("Unable to load local file " + url));
                return;
            }
        }
        call_native(cls, "onDownloadUpdated", handle, (int)data.size(), (int)data.size());
        call_native(cls, "onDownloadComplete", handle);
    });
    return 0;
}

static void init_files() {
    java(HELPER, "getCocos2dxWritablePath", [](Call&) { return (u64)new_string(kGuestFiles); });
    java(HELPER, "getCocos2dxPackageName", [](Call&) { return (u64)new_string("com.exvius.offline.test"); });
    java(HELPER, "getAssetsPath", [](Call&) { return (u64)new_string(kGuestFiles + "/exvius/data/static/client/game-assets.apk"); });
    java(HELPER, "getObbAssetFileDescriptor", [](Call&) { return (u64)new_array<i64>("[J", {0, 0, 0}); });
    java(LAPIS "LapisJNI", "getWritablePath", [](Call&) { return (u64)new_string(kGuestFiles); });
    java(LAPIS "LapisJNI", "makeDirectory", [](Call& c) -> u64 { std::wstring w = host_path(c.s(0)); if (w.empty()) return 0; make_parents(w + L"\\"); return file_exists(w); });
    java(LAPIS "LapisJNI", "removeDirectory", [](Call& c) -> u64 { return remove_guest_tree(c.s(0)); });
    java(LAPIS "LapisJNI", "deleteFileOrDirectory", [](Call& c) -> u64 { remove_guest_tree(c.s(0)); return 0; });
    java(LAPIS "FileDownloader", "deleteFile", [](Call& c) -> u64 { close_data_files(); DeleteFileW(host_path(c.s(0)).c_str()); return 0; });
    java(LAPIS "LapisJNI", "getCheckSum", [](Call& c) -> u64 { std::string b; packs_fetch(c.s(0).c_str()); return read_file(host_path(c.s(0)), b) ? (u64)new_string(md5(b)) : 0; });
    java(LAPIS "LapisJNI", "getCheckSumForString", [](Call& c) { return (u64)new_string(md5(c.s(0))); });
    auto free_space = [](Call& c) -> u64 { ULARGE_INTEGER avail{}, total{}; GetDiskFreeSpaceExW(data_dir.c_str(), &avail, &total, nullptr); return !strcmp(c.name, "getDeviceStorageSize") ? total.QuadPart : avail.QuadPart; };
    java(LAPIS "LapisJNI", "getDeviceStorageFreeSize", free_space);
    java(LAPIS "LapisJNI", "getDeviceStorageSize", free_space);

    java(LAPIS "LapisJNI", "decodeFileForBase64", [](Call& c) { return (u64)decode_table(c.s(0), c.s(1), ""); });
    java(LAPIS "LapisJNI", "decodeFileForBase64WithNewCrypto", [](Call& c) { return (u64)decode_table(c.s(0), c.s(1), c.s(2)); });
    java(LOCAL "LocalGameBridge", "decodeGameTable", [](Call& c) { return (u64)decode_table(c.s(0), c.s(1), c.s(2)); });
    java(LAPIS "LapisJNI", "decodeCStringForBase64", [](Call& c) -> u64 { std::string r; return Aes(c.s(1), "").decrypt(base64_decode(c.s(0)), r) ? (u64)new_string(r) : 0; });
    java(LAPIS "LapisJNI", "decodeCStringForBase64WithNewCrypto", [](Call& c) -> u64 { std::string r; return Aes(c.s(1), c.s(2)).decrypt(base64_decode(c.s(0)), r) ? (u64)new_string(unpad_inner(r)) : 0; });
    java(LAPIS "LapisJNI", "encodeCStringForBase64", [](Call& c) { return (u64)new_string(base64_encode(Aes(c.s(1), "").encrypt(c.s(0)))); });
    java(LAPIS "LapisJNI", "encodeCStringForBase64WithNewCrypto", [](Call& c) {
        std::string s = c.s(0);
        size_t pad = 16 - s.size() % 16;
        s.append(pad, (char)pad);
        return (u64)new_string(base64_encode(Aes(c.s(1), c.s(2)).encrypt(s)));
    });

    java(LOCAL "DirectRules", "call", [](Call& c) -> u64 {
        std::string type;
        if (c.o(3))
            for (Obj* h : c.o(3)->items) {
                std::string line = h ? h->text : "";
                size_t colon = line.find(':');
                std::string name = line.substr(0, colon);
                for (char& x : name) x = (char)tolower((u8)x);
                if (name == "content-type" && colon != line.npos) type = line.substr(std::min(line.size(), line.find_first_not_of(' ', colon + 1)));
            }
        LocalReply r = local_request(c.s(0), c.s(1), text_of(c.o(2)), type);
        const char* reason = r.status == 200 ? "OK" : r.status == 206 ? "Partial Content" : r.status == 416 ? "Range Not Satisfiable" : "Local game error";
        std::string head, out;
        if (r.status != -1) {
            head = "HTTP/1.1 " + std::to_string(r.status) + " " + reason + "\n";
            for (auto& [k, v] : r.headers) head += k + ":" + v + "\n";
        }
        auto put = [&](u32 v) { for (int s = 24; s >= 0; s -= 8) out += (char)(v >> s); };
        put((u32)r.status);
        put((u32)strlen(reason));
        out += reason;
        put((u32)head.size());
        out += head;
        out += r.body;
        return (u64)bytes_of(out);
    });
    java(LOCAL "DirectFiles", "download", download_file);
    java(LAPIS "FileDownloader", "downloadFile", download_file);
    for (const char* cls : {LOCAL "DirectFiles", LOCAL "LocalGameBridge"}) {
        java(cls, "materializeFile", [](Call& c) -> u64 { return materialize(url_path(c.s(0)), c.s(1)); });
        java(cls, "materializedPath", [](Call& c) -> u64 {
            std::string f = local_file(c.s(0));
            if (!f.empty()) return (u64)new_string(f);
            std::string p = c.s(0);
            p.erase(0, std::min(p.find_first_not_of('/'), p.size()));
            return (u64)new_string(materialize("/" + p, kGuestFiles + "/" + p) ? kGuestFiles + "/" + p : "");
        });
    }
    java(LOCAL "LocalGameBridge", "existingFile", [](Call& c) -> u64 { return local_file(url_path(c.s(0))) == c.s(1); });

    const char* loader = "org/cocos2dx/lib/Cocos2dxDownloader";
    java(loader, "createDownloader", [](Call& c) { Obj* o = new_object("org/cocos2dx/lib/Cocos2dxDownloader"); o->value = (u64)c.i(0); return (u64)o; });
    java(loader, "createTask", [](Call& c) -> u64 { load_resource(c.o(0), (int)c.o(0)->value, c.i(1), c.s(2), c.s(3)); return 0; });
    java(loader, "cancelAllRequests", nothing);
}

// ---- device and program

static void init_device() {
    java_field("android/os/Build$VERSION", "SDK_INT", 30);
    java(HELPER, "getSDKVersion", [](Call&) -> u64 { return 30; });
    java(HELPER, "getDeviceModel", [](Call&) { return (u64)new_string("PC"); });
    java(HELPER, "getCurrentLanguage", [](Call&) { return (u64)new_string("en"); });
    java(HELPER, "getVersion", [](Call&) { return (u64)new_string("0.2.13"); });
    java(HELPER, "getDPI", [](Call&) -> u64 { return 320; });
    java(HELPER, "getActivity", [](Call&) { return (u64)new_object("android/app/Activity"); });
    java(HELPER, "getAssetManager", [](Call&) { return (u64)new_object("android/content/res/AssetManager"); });
    java(HELPER, "terminateProcess", [](Call&) -> u64 { quit_process(0); });
    java(HELPER, "conversionEncoding", [](Call& c) -> u64 { logf("conversionEncoding %s to %s", c.s(1).c_str(), c.s(2).c_str()); return (u64)new_bytes(c.o(0)->bytes.data(), c.o(0)->bytes.size()); });
    for (const char* n : {"setKeepScreenOn", "vibrate", "enableAccelerometer", "disableAccelerometer", "setAccelerometerInterval", "enableCompass"}) java(HELPER, n, nothing);
    for (const char* n : {"fastLoading", "getTemperature", "setFPS", "setLowPowerMode", "setResolutionPercent"}) java(HELPER, n, minus_one);
    java(HELPER, "showDialog", [](Call& c) -> u64 { show_message(c.s(0), c.s(1)); return 0; });
    // The game takes no touches until it has the answer.
    java(HELPER, "showEditTextDialog", [](Call& c) -> u64 {
        ask_text(c.s(0), c.s(1), c.i(5), [](std::string text) {
            post_to_game([text] {
                LocalFrame frame;
                call_native(HELPER, "nativeSetEditTextDialogResult", new_bytes(text.data(), text.size()));
            });
        });
        return 0;
    });
    java("org/cocos2dx/lib/Cocos2dxRenderer", "setAnimationInterval", [](Call& c) -> u64 { set_frame_interval(c.f(0)); return 0; });
    java("org/cocos2dx/lib/Cocos2dxGLSurfaceView", "openIMEKeyboard", [](Call&) -> u64 { set_text_entry(true); return 0; });
    java("org/cocos2dx/lib/Cocos2dxGLSurfaceView", "closeIMEKeyboard", [](Call&) -> u64 { set_text_entry(false); return 0; });
    java("org/cocos2dx/lib/Cocos2dxActivity", "getContext", [](Call&) { return (u64)new_object("android/app/Activity"); });

    const char* jni = LAPIS "LapisJNI";
    java(jni, "getABI", [](Call&) { return (u64)new_string("ARM64-V8A"); });
    java(jni, "getAppID", [](Call&) { return (u64)new_string("com.exvius.offline.test"); });
    java(jni, "getAppVersion", [](Call&) { return (u64)new_string("0.2.13"); });
    java(jni, "getDeviceModel", [](Call&) { return (u64)new_string("PC_android11"); });
    java(jni, "getDeviceManufacturer", [](Call&) { return (u64)new_string("PC"); });
    java(jni, "getDeviceVersion", [](Call&) { return (u64)new_string("11"); });
    java(jni, "getCountryCode", empty_text);
    for (const char* n : {"getDeviceID", "getAndroidId", "getSession"}) java(jni, n, empty_text);
    java(jni, "getAdTrackingEnabled", nothing);
    java(jni, "getBinaryCrc", nothing);
    java(jni, "getElapsedRealtimeSeconds", [](Call&) -> u64 { return nanoseconds() / 1000000000; });
    java(jni, "getApplicationContext", [](Call&) { return (u64)new_object("android/content/Context"); });
    java(jni, "getTimeZone", [](Call&) {
        int minutes = (int)(local_offset((i64)(unix_nanoseconds() / 1000000000)) / 60);
        char b[16];
        snprintf(b, sizeof b, "%c%02d:%02d", minutes < 0 ? '-' : '+', abs(minutes) / 60, abs(minutes) % 60);
        return (u64)new_string(b);
    });
    java(jni, "killProcess", [](Call&) -> u64 { quit_process(0); });
    java(jni, "copyToClipboard", [](Call& c) -> u64 { set_clipboard(c.s(0)); return 0; });
    java(jni, "showNativePopup", [](Call& c) -> u64 { show_message(c.s(1), c.s(0)); return 0; });
    java(jni, "showToasts", [](Call& c) -> u64 { logf("toast: %s", c.s(0).c_str()); return 0; });
    for (const char* n : {"addInputKey", "addLocalNotification", "cancelAllLocalNotifications", "cancelLocalNotifications", "cancelNotification", "checkMacroToolRunning",
                          "clearInputLists", "createLocalNotification", "disableDim", "enableDim", "hideNavigationBar", "launchBuyPoint", "launchOffcialSite",
                          "oneStoreIapRequest", "oneStoreIapSyncAllPrice", "requestNotificationPermission", "resumeCheckMacroToolRunning", "saveNotificationIds",
                          "setActionGroupTitle", "setAppGuardUserId", "shareImage", "shareUrl", "startInputManager", "stopCheckMacroToolRunning", "stopInputManager",
                          "dispApplicationDetailsSetting", "dispRequestPermissionPopup", "CheckAppInstalled", "tjSetUserId", "SendInvite", "checkAccessibility",
                          "getMacroToolRunningStatus", "isNotificationIdAlreadyAdded"})
        java(jni, n, nothing);

    java(LAPIS "Lapis", "getActivity", [](Call&) { return (u64)new_object("android/app/Activity"); });
    java(LAPIS "Lapis", "getNetworkState", yes);
    java(LAPIS "Lapis", "getLoginState", yes);
    java(LAPIS "Lapis", "isInForeground", yes);
    java(LAPIS "Lapis", "isBatteryCharging", yes);
    java(LAPIS "Lapis", "getBatteryLevel", [](Call&) { return from_float(1); });
    java(LAPIS "Lapis", "getScreenWidth", [](Call&) { return from_float((float)screen_width); });
    java(LAPIS "Lapis", "getScreenHeight", [](Call&) { return from_float((float)screen_height); });
    for (const char* n : {"login", "logBacktrace", "sendBacktrace", "addBacktraceBreadcrumb", "isBacktraceEnabled"}) java(LAPIS "Lapis", n, nothing);
    for (const char* n : {"jni_createInstance", "jni_init", "jni_getSDKVersion", "jni_getGraphAPIVersion"}) java(LAPIS "FbWrap", n, empty_text);
    java(LOCAL "LocalGameBridge", "localDataState", yes);
    java(LOCAL "LocalGameBridge", "handles", yes);

    java(LAPIS "FbWrap", "jni_isLoggedIn", nothing);
    java(LAPIS "GoogleLogin", "isLoggedIn", nothing);
    java(LAPIS "PlayGamesLogin", "isSignedIn", nothing);
    for (const char* n : {"googlePlayInitialized", "googlePlayReportScore"}) java(LAPIS "GooglePlayLapis", n, nothing);
    for (const char* n : {"init", "setConsent"}) java(LAPIS "SgIronSrcManager", n, nothing);
    for (const char* n : {"loadPlacement", "setConsent"}) java(LAPIS "sgTapjoyAd", n, nothing);
    java(LAPIS "HelpshiftBridge", "login", nothing);
    for (const char* n : {"enableDebugLogging", "setCustomProperties", "setUserId", "trackEvent"}) java(LAPIS "AppsFlyerWrapper", n, nothing);
    for (const char* n : {"setCustomProperties", "setUserId", "trackEvent"}) java(LAPIS "FirebaseWrapper", n, nothing);
    for (const char* n : {"syncItemPrices", "syncItemPricesAndPurchases"}) java("com/soomla/store/StoreController", n, nothing);
    java("java/util/HashMap", "put", nothing);  // only filled for the statistics services
    java("java/lang/Object", "getAssets", [](Call&) { return (u64)new_object("android/content/res/AssetManager"); });
    java("java/lang/Object", "getApplicationContext", [](Call&) { return (u64)new_object("android/content/Context"); });
    java("java/lang/Object", "<init>", nothing);
    java("java/lang/Object", "getClass", [](Call& c) { return (u64)c.self->cls; });
    java("java/lang/Object", "toString", [](Call& c) { return (u64)new_string(c.self->text); });
    java("java/lang/Object", "hashCode", [](Call& c) -> u64 { return (u32)(u64)c.self; });
    java("java/lang/Class", "getName", [](Call& c) { std::string n = ((JavaClass*)c.self)->name; std::replace(n.begin(), n.end(), '/', '.'); return (u64)new_string(n); });
    java("java/lang/Object", "getClassLoader", [](Call&) { return (u64)new_object("java/lang/ClassLoader"); });
    auto load_class = [](Call& c) { std::string n = c.s(0); std::replace(n.begin(), n.end(), '.', '/'); return (u64)java_class(n); };
    java("java/lang/ClassLoader", "loadClass", load_class);
    java("java/lang/ClassLoader", "findClass", load_class);
    java("java/lang/Class", "forName", load_class);
}

// ---- text

static void init_text_calls() {
    const char* bitmap = "org/cocos2dx/lib/Cocos2dxBitmap";
    java(bitmap, "createTextBitmapShadowStroke", [](Call& c) -> u64 {
        TextRequest t;
        t.text = text_of(c.o(0));
        t.font = c.s(1);
        t.size = c.i(2);
        t.line_spacing = c.f(3);
        t.color = {(u8)c.i(4), (u8)c.i(5), (u8)c.i(6), (u8)c.i(7)};
        t.align = c.i(8);
        t.width = c.i(9);
        t.height = c.i(10);
        t.stroke = c.args[16] != 0;
        t.stroke_color = {(u8)c.i(17), (u8)c.i(18), (u8)c.i(19), (u8)c.i(20)};
        t.stroke_size = c.f(21);
        t.wrap = c.args[22] != 0;
        t.overflow = c.i(23);
        TextBitmap b;
        if (t.text.empty() || !draw_text(t, b)) return 0;
        call_native("org/cocos2dx/lib/Cocos2dxBitmap", "nativeInitBitmapDC", b.width, b.height, new_bytes(b.pixels.data(), b.pixels.size()));
        return 1;
    });
    java(bitmap, "getFontSizeAccordingHeight", [](Call& c) -> u64 { return (u64)font_size_for_height(c.i(0)); });
    java(bitmap, "computeLabelSize", [](Call& c) -> u64 {
        float w, h;
        measure_text(c.s(0), c.s(1), c.i(2), w, h);
        call_native("org/cocos2dx/lib/Cocos2dxBitmap", "onComputeLabelSizeFinished", w, h);
        return 0;
    });
}

// ---- raid ranking: the online boards of the app. The port has no network, so they answer as on a
// phone without one, and finished matches stay on this PC.

static std::string gzip(const std::string& s) {
    std::string out(compressBound((uLong)s.size()) + 32, 0);
    z_stream z{};
    deflateInit2(&z, 9, Z_DEFLATED, 31, 9, Z_DEFAULT_STRATEGY);
    z.next_in = (Bytef*)s.data(), z.avail_in = (uInt)s.size();
    z.next_out = (Bytef*)out.data(), z.avail_out = (uInt)out.size();
    deflate(&z, Z_FINISH);
    out.resize(z.total_out);
    deflateEnd(&z);
    return out;
}

static void init_raid() {
    for (const char* cls : {LOCAL "SaveSlots", LOCAL "LocalGameBridge"}) {
        java(cls, "raidMatchId", [](Call&) { return (u64)new_string(random_uuid()); });
        for (const char* n : {"raidRunLabel", "raidGift", "raidBoard"}) java(cls, n, empty_text);
        for (const char* n : {"raidSubmitRun", "raidSubmitted", "raidClaimReward", "raidAcknowledged", "raidFinished"}) java(cls, n, nothing);
        for (const char* n : {"raidRefresh", "raidUpload"}) java(cls, n, yes);
        java(cls, "raidRefreshResult", [](Call&) { return (u64)new_string("failed"); });
        java(cls, "raidClaimState", [](Call&) { return (u64)new_string("unavailable"); });
        java(cls, "raidDeviceMetadata", [](Call&) {
            return (u64)new_string("{\"package\":\"com.exvius.offline.test\",\"version\":\"0.2.13\",\"version_code\":9147,\"manufacturer\":\"PC\",\"model\":\"PC\",\"android\":\"11\",\"sdk\":30,\"created_utc_ms\":" +
                                   std::to_string(unix_nanoseconds() / 1000000) + "}");
        });
        java(cls, "raidBattleReplay", [](Call& c) {
            std::string packed = gzip(c.s(0));
            write_file_atomic(host_path(kGuestFiles + "/exvius/state/last-fused-battle.json.gz"), packed);
            return (u64)new_string(base64_encode(packed));
        });
    }
}

void init_java() {
    init_preferences();
    init_files();
    init_device();
    init_text_calls();
    init_raid();
    init_saves();
    init_web();
}
