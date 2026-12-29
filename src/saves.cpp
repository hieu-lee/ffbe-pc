#include "saves.h"

#include <windows.h>
#include <commdlg.h>
#include <bcrypt.h>
#include <shlobj.h>
#include <zlib.h>

#include <json.hpp>
#include <deque>
#include <mutex>

#include "app.h"
#include "control.h"
#include "crypto.h"
#include "host.h"
#include "jni.h"
#include "libc.h"
#include "local.h"
#include "prefs.h"
#include "zip.h"

using nlohmann::json;
#define SLOTS "com/exvius/local/SaveSlots"

static constexpr int kSlots = 10, kNameLength = 14;
static int active = 1;

struct Failure { std::string text; };

// ---- files of a slot

static std::wstring state_dir() { return data_dir + L"\\files\\exvius\\state"; }
static std::wstring index_file() { return state_dir() + L"\\slots\\index.json"; }
static std::wstring import_journal() { return state_dir() + L"\\slots\\import\\journal.json"; }
static std::wstring delete_journal() { return state_dir() + L"\\slots\\delete.json"; }
static std::wstring staged(int entry) { return state_dir() + L"\\slots\\import\\prepared\\" + std::to_wstring(entry); }

static std::string number3(int slot) {
    char b[16];
    __mingw_snprintf(b, sizeof b, "%03d", slot);
    return b;
}
static std::string store_name(const std::string& name, int slot) { return slot == 1 ? name : name + "_slot_" + number3(slot); }
std::string slot_store(const std::string& name) { return store_name(name, active); }

static std::wstring campaign(int slot) { return state_dir() + (slot == 1 ? L"\\campaign.json" : L"\\slots\\" + wide(number3(slot)) + L"\\campaign.json"); }
std::wstring active_campaign() { return campaign(active); }

// The files that make up a save, and their names in an exported archive.
static const char* const kEntries[5] = {"campaign.json", "client/gamedata.xml", "client/Cocos2dxPrefsFile.xml", "client/auth.xml", "client/LKCBK.dat"};
static std::wstring target(int slot, int entry) {
    static const char* const stores[] = {"gamedata", "Cocos2dxPrefsFile", "auth"};
    if (entry == 0) return campaign(slot);
    if (entry == 4) return slot == 1 ? data_dir + L"\\files\\LKCBK.dat" : state_dir() + L"\\slots\\" + wide(number3(slot)) + L"\\LKCBK.dat";
    return data_dir + L"\\shared_prefs\\" + wide(store_name(stores[entry - 1], slot)) + L".xml";
}

static void write_checked(const std::wstring& path, const std::string& data) {
    make_parents(path);
    if (!write_file_atomic(path, data)) throw Failure{"Unable to write a save file."};
}

// ---- the list of slots

static json* row(json& catalogue, int slot) {
    for (json& s : catalogue["slots"])
        if (s["id"] == slot) return &s;
    return nullptr;
}

static bool valid_catalogue(json& c) {
    try {
        if (c.at("format") != 1 || c.at("slots").empty() || c["slots"].size() > kSlots) return false;
        std::vector<bool> seen(kSlots + 1);
        for (json& s : c["slots"]) {
            int id = s.at("id");
            if (id < 1 || id > kSlots || seen[id] || !s.at("label").is_string()) return false;
            seen[id] = true;
        }
        return row(c, c.at("active"));
    } catch (json::exception&) { return false; }
}

static json catalogue() {
    std::string text;
    for (const std::wstring& path : {index_file(), index_file() + L".bak"}) {
        if (!read_file(path, text)) continue;
        json c = json::parse(text, nullptr, false);
        if (!c.is_discarded() && valid_catalogue(c)) return c;
        logf("the list of save slots is damaged");
    }
    return {{"format", 1}, {"active", 1}, {"slots", {{{"id", 1}, {"label", ""}}}}};
}

static void store_catalogue(json c) {
    if (!valid_catalogue(c)) throw Failure{"The list of saves is not valid."};
    write_checked(index_file() + L".bak", c.dump());
    write_checked(index_file(), c.dump());
}

static int unused(json& c) {
    for (int i = 1; i <= kSlots; i++)
        if (!row(c, i)) return i;
    return 0;
}

// ---- names

static std::string clean_name(const std::string& s) {
    std::wstring w;
    for (wchar_t c : wide(s))
        if (!iswcntrl(c)) w += c;
    while (!w.empty() && iswspace(w.front())) w.erase(0, 1);
    while (!w.empty() && iswspace(w.back())) w.pop_back();
    size_t end = 0;
    for (int n = 0; n < kNameLength && end < w.size(); n++) end += w[end] >= 0xd800 && w[end] < 0xdc00 ? 2 : 1;
    return narrow(w.substr(0, end));
}

static std::string player_name(const std::string& text) {
    json c = json::parse(text, nullptr, false);
    std::string name;
    if (c.is_object() && c.contains("identity") && c["identity"].is_object()) name = clean_name(c["identity"].value("handle_name", ""));
    return name.empty() ? "New save" : name;
}

// The game sets this switch when the player has chosen a name; before that everybody is Rain.
static bool has_player_name(const std::string& text) {
    json c = json::parse(text, nullptr, false);
    if (!c.is_object()) return false;
    json bits = c.value("/progress/switches/10"_json_pointer, json::array());
    return std::find(bits.begin(), bits.end(), 55) != bits.end();
}

static std::string profile_name(json& c, int slot) {
    json* s = row(c, slot);
    if (!s) throw Failure{"This save does not exist."};
    std::string label = clean_name(s->value("label", "")), text;
    if (!label.empty()) return label;
    read_file(campaign(slot), text);
    std::string name = player_name(text);
    return name == "Rain" && !has_player_name(text) ? "New save" : name;
}

// ---- safety of the save

// The old version stays as campaign.json.bak, and one version for each half hour of play goes
// to backups/. Both are links to the replaced file, so this costs no copy.
static void link_or_copy(const std::wstring& to, const std::wstring& from) {
    DeleteFileW(to.c_str());
    if (!CreateHardLinkW(to.c_str(), from.c_str(), nullptr)) CopyFileW(from.c_str(), to.c_str(), FALSE);  // exFAT has no links
}

void before_replacing(const std::wstring& path) {
    if (!path.ends_with(L"\\campaign.json") || !path.starts_with(state_dir()) || !file_exists(path)) return;
    link_or_copy(path + L".bak", path);
    static double next;
    if (seconds() < next) return;
    next = seconds() + 1800;
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[64];
    __mingw_snprintf(stamp, sizeof stamp, "slot%d-%04d%02d%02d-%02d%02d%02d.json", active, t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring folder = data_dir + L"\\backups\\";
    make_parents(folder);
    link_or_copy(folder + wide(stamp), path);
    std::vector<std::wstring> old;  // names sort by time
    WIN32_FIND_DATAW d;
    HANDLE h = FindFirstFileW((folder + L"slot" + std::to_wstring(active) + L"-*.json").c_str(), &d);
    if (h == INVALID_HANDLE_VALUE) return;
    do old.push_back(d.cFileName); while (FindNextFileW(h, &d));
    FindClose(h);
    std::sort(old.begin(), old.end());
    for (size_t i = 0; i + 30 < old.size(); i++) DeleteFileW((folder + old[i]).c_str());
}

static bool readable_campaign(const std::wstring& path) {
    std::string text;
    return read_file(path, text) && json::accept(text);
}

static void repair_campaign() {
    std::wstring path = campaign(active);
    if (readable_campaign(path) || !readable_campaign(path + L".bak")) return;
    logf("the save is missing or damaged, the version before it is used");
    CopyFileW(path.c_str(), (path + L".damaged").c_str(), FALSE);
    CopyFileW((path + L".bak").c_str(), path.c_str(), FALSE);
}

// Everything an import needs is on disk before the journal exists. Installing it again after
// an interruption gives the same result.
// The first slot shares its file with the settings of all slots, whose names begin with keyF_.
static void keep_shared_settings(const std::string& old_file) {
    auto& p = Preferences::store("gamedata");
    p.merge(old_file, [](const std::string& key) { return key.starts_with("keyF_"); });
    p.flush();
}

static void finish_import() {
    std::string text;
    if (!read_file(import_journal(), text)) return;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object() || !valid_catalogue(j["catalogue"])) { DeleteFileW(import_journal().c_str()); return; }
    int slot = j["slot"];
    std::wstring backup = data_dir + L"\\backups\\before-import-" + wide(j["id"].get<std::string>()) + L"\\";
    make_parents(backup);
    for (int i = 0; i < 5; i++) {
        std::wstring to = target(slot, i);
        std::string data, old;
        std::wstring kept = backup + std::to_wstring(i);
        // The first try kept the old file; a repeated one would find the new one here.
        if (file_exists(to) && !file_exists(kept) && (!read_file(to, old) || !write_file_atomic(kept, old))) throw Failure{"The old save cannot be copied to the backups."};
        if (j["present"][i] == true) {
            if (!read_file(staged(i), data)) throw Failure{"The import is incomplete."};
            write_checked(to, data);
        } else if (i == 0) throw Failure{"The import has no campaign."};
        else DeleteFileW(to.c_str());
        if (i == 1 && slot == 1 && read_file(kept, old)) keep_shared_settings(old);
    }
    store_catalogue(j["catalogue"]);
    DeleteFileW(import_journal().c_str());
    logf("import into slot %d finished", slot);
}

static void finish_delete() {
    std::string text;
    if (!read_file(delete_journal(), text)) return;
    json j = json::parse(text, nullptr, false);
    if (j.is_object() && valid_catalogue(j["catalogue"]) && !row(j["catalogue"], j["slot"])) {
        int slot = j["slot"];
        for (int i = 0; i < 5; i++) {
            std::wstring path = target(slot, i);
            if (i == 1 && slot == 1) {  // also holds the settings that all slots share
                auto& p = Preferences::store("gamedata");
                p.remove_if([](const std::string& key) { return !key.starts_with("keyF_"); });
                p.flush();
            } else DeleteFileW(path.c_str());
            for (const wchar_t* end : {L".bak", L".new", L".tmp", L".damaged"}) DeleteFileW((path + end).c_str());
        }
        if (slot > 1) RemoveDirectoryW((state_dir() + L"\\slots\\" + wide(number3(slot))).c_str());
        store_catalogue(j["catalogue"]);
        logf("slot %d deleted", slot);
    }
    DeleteFileW(delete_journal().c_str());
}

void open_saves() {
    try {
        finish_delete();
        finish_import();
    } catch (Failure& f) { die("%s Your save files are kept in the data folder.", f.text.c_str()); }
    active = catalogue()["active"];
    logf("save slot %d", active);
    repair_campaign();
}

// ---- what the title screen asks for

static std::mutex event_lock;
static std::deque<std::string> events;
static std::atomic<bool> busy;
static struct { std::string name; std::array<std::string, 5> data; std::array<bool, 5> present; bool ready = false; } imported;
static std::wstring picked;
void saves_pick(const std::wstring& archive) { picked = archive; }

static void emit(const json& e) {
    std::lock_guard l(event_lock);
    events.push_back(e.dump());
}
static void message(const std::string& title, const std::string& text) { emit({{"kind", "message"}, {"title", title}, {"text", text}}); }

static json profiles(json& c) {
    json r = json::array();
    for (json& s : c["slots"]) r.push_back({{"id", s["id"]}, {"label", profile_name(c, s["id"])}});
    return r;
}

static std::string title_profiles() {
    json c = catalogue(), rows = json::array();
    for (json& p : profiles(c)) rows.push_back({{"action", "switch"}, {"id", p["id"]}, {"label", p["label"]}, {"active", p["id"] == active}});
    return json{{"name", profile_name(c, active)}, {"rows", rows}, {"new_id", unused(c)}}.dump();
}

static void select(int slot, bool create) {
    json c = catalogue();
    if (!row(c, slot)) {
        if (!create || slot != unused(c)) throw Failure{"This save does not exist."};
        make_parents(campaign(slot));
        c["slots"].push_back({{"id", slot}, {"label", ""}, {"awaiting_name", true}});
    }
    c["active"] = slot;
    store_catalogue(c);
}

static bool profile_action(const std::string& action, int slot) {
    try {
        json c = catalogue();
        if (action == "new" ? slot != unused(c) : action != "switch" || !row(c, slot)) return false;
        if (action == "switch" && slot == active) return true;
        select(slot, action == "new");
        restart_program();
        return true;
    } catch (Failure& f) {
        message("Save management", f.text);
        return false;
    }
}

static void check_campaign(const std::string& text) {
    json c = json::parse(text, nullptr, false);
    bool ok = c.is_object() && c.contains("version") && c["version"].is_number() && c.contains("roster") && c["roster"].is_array();
    for (const char* part : {"meta", "identity", "rank", "currencies", "inventory", "party", "progress"}) ok = ok && c.contains(part) && c[part].is_object();
    if (!ok) throw Failure{"This is not a save of the game."};
}

static std::string without_shared_keys(const std::string& xml) {
    std::string r;
    for (size_t at = 0; at < xml.size();) {
        size_t end = std::min(xml.find('\n', at), xml.size() - 1) + 1;
        std::string line = xml.substr(at, end - at);
        if (line.find(" name=\"keyF_") == line.npos) r += line;
        at = end;
    }
    return r;
}

static void export_save(int slot) {
    json c = catalogue();
    std::string name = profile_name(c, slot);
    std::map<std::string, std::string> files;
    json entries = json::object();
    LocalFrame frame;
    Obj* live = nullptr;
    if (slot == active) {  // the running game knows more than the disk
        Preferences::flush_all();
        live = (Obj*)guest_call(native_method(SLOTS, "capture"), jni_env(), (Obj*)java_class(SLOTS));
        if (!live || live->items.size() != 5) throw Failure{"The game did not give its save."};
    }
    for (int i = 0; i < 5; i++) {
        std::string data;
        bool there = live ? live->items[i] != nullptr : read_file(target(slot, i), data);
        if (live && there) data.assign((char*)live->items[i]->bytes.data(), live->items[i]->bytes.size());
        if (i == 0) check_campaign(data);
        if (i == 1) data = without_shared_keys(data);
        entries[kEntries[i]] = there ? json{{"length", data.size()}, {"sha256", sha256(data)}} : json(nullptr);
        if (there) files[kEntries[i]] = data;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    char stamp[64];
    __mingw_snprintf(stamp, sizeof stamp, "%04d-%02d-%02d_%02d%02d%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    files["manifest.json"] = json{{"game", "exvius.offline"}, {"format", "exvius-save-1"}, {"source_slot", name}, {"profile_name", name}, {"exported_at", stamp}, {"entries", entries}}.dump();
    std::wstring folder, file;
    PWSTR downloads = nullptr;
    if (!headless && SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &downloads) == S_OK) folder = downloads;
    CoTaskMemFree(downloads);
    if (folder.empty()) folder = data_dir;
    folder += L"\\Exvius Saves\\";
    for (wchar_t x : wide(name)) file += wcschr(L"<>:\"/\\|?*", x) ? L'_' : x;
    file += L"_" + wide(stamp) + L".zip";
    make_parents(folder);
    if (!write_file_atomic(folder + file, zip_write(files))) throw Failure{"Unable to write the export."};
    logf("SAVE_EXPORTED %s", narrow(folder + file).c_str());
    message("Save exported", "Exported to Downloads/Exvius Saves/" + narrow(file));
}

static void read_import(const std::wstring& path) {
    std::string bytes;
    std::map<std::string, std::string> files;
    if (!read_file(path, bytes) || bytes.size() > 128 << 20 || !zip_read(bytes, files)) throw Failure{"This file is damaged or no save export."};
    json m = json::parse(files["manifest.json"], nullptr, false);
    if (!m.is_object() || m.value("game", "") != "exvius.offline" || m.value("format", "") != "exvius-save-1") throw Failure{"This is no save export of the game."};
    json entries = m.value("entries", json::object());
    imported = {};
    for (int i = 0; i < 5; i++) {
        auto f = files.find(kEntries[i]);
        imported.present[i] = f != files.end();
        if (imported.present[i]) imported.data[i] = f->second;
        if (!entries.contains(kEntries[i])) continue;
        json& e = entries[kEntries[i]];
        if (e.is_null() == imported.present[i] || (e.is_object() && e.contains("sha256") && e["sha256"] != sha256(imported.data[i]))) throw Failure{"The export is damaged."};
    }
    check_campaign(imported.data[0]);
    imported.name = clean_name(m.value("profile_name", ""));
    if (imported.name.empty()) imported.name = player_name(imported.data[0]);
    imported.ready = true;
}

static bool choose_file(std::wstring& path) {
    if (!picked.empty()) { path = std::exchange(picked, L""); return true; }
    if (headless) return false;
    wchar_t file[1024] = L"";
    OPENFILENAMEW o{};
    o.lStructSize = sizeof o;
    o.hwndOwner = main_window();
    o.lpstrFilter = L"Exvius save (*.zip)\0*.zip\0";
    o.lpstrFile = file;
    o.nMaxFile = 1024;
    o.Flags = OFN_FILEMUSTEXIST | OFN_HIDEREADONLY | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&o)) return false;
    path = file;
    return true;
}

static void prepare_import(int slot, bool create, bool confirmed) {
    if (!imported.ready) throw Failure{"Choose a file first."};
    LocalFrame frame;
    if (!(guest_call(native_method(SLOTS, "recognize"), jni_env(), (Obj*)java_class(SLOTS), new_bytes(imported.data[0].data(), imported.data[0].size())) & 0xff))
        throw Failure{"The game cannot read this save."};
    json c = catalogue();
    if (create ? slot != unused(c) : !confirmed || !row(c, slot)) throw Failure{"The destination was not confirmed."};
    if (create) c["slots"].push_back({{"id", slot}});
    json& s = *row(c, slot);
    s["label"] = imported.name;
    s["renamed"] = true;
    s.erase("awaiting_name");
    c["active"] = slot;
    json present = json::array();
    for (int i = 0; i < 5; i++) {
        present.push_back(imported.present[i]);
        if (!imported.present[i]) continue;
        // Settings that all slots share are not part of a save.
        write_checked(staged(i), i == 1 ? without_shared_keys(imported.data[1]) : imported.data[i]);
    }
    char id[32];
    __mingw_snprintf(id, sizeof id, "%llu", (unsigned long long)(unix_nanoseconds() / 1000000000));
    write_checked(import_journal(), json{{"slot", slot}, {"catalogue", c}, {"present", present}, {"id", id}}.dump());
}

static void list(const std::string& title, const char* action, json rows) {
    if (action)
        for (json& r : rows) r["action"] = action;
    emit({{"kind", "list"}, {"title", title}, {"rows", rows}});
}

static void manage(const std::string& action, json args) {
    json c = catalogue();
    if (action == "open") {
        json rows = json::array();
        for (auto& [label, a] : {std::pair{"New save", "new"}, {"Export save", "exports"}, {"Import save", "pick"}, {"Rename save", "renames"}, {"Delete save", "deletes"}})
            rows.push_back({{"label", label}, {"action", a}});
        list("Manage saves", nullptr, rows);
    } else if (action == "new") profile_action("new", unused(c));
    else if (action == "exports") list("Export save", "export", profiles(c));
    else if (action == "renames") list("Rename save", "renameInput", profiles(c));
    else if (action == "deletes") {
        json rows = json::array();
        for (json& p : profiles(c))
            if (p["id"] != active) rows.push_back(p);
        list("Delete save", "deleteChoice", rows);
    } else if (action == "pick") {
        std::wstring path;
        if (!choose_file(path)) { manage("open", {}); return; }
        read_import(path);
        json rows = json::array();
        if (int free = unused(c)) rows.push_back({{"id", free}, {"label", "New profile: " + imported.name}, {"create", true}});
        for (json& p : profiles(c)) { p["create"] = false; rows.push_back(p); }
        list("Import " + imported.name, "importChoice", rows);
    } else if (action == "export") export_save(args.at("id"));
    else if (action == "renameInput") emit({{"kind", "rename"}, {"id", args.at("id")}, {"label", profile_name(c, args.at("id"))}});
    else if (action == "rename") {
        std::string name = clean_name(args.at("name"));
        json* s = row(c, args.at("id"));
        if (name.empty() || !s) throw Failure{"Enter a profile name."};
        (*s)["label"] = name;
        (*s)["renamed"] = true;
        store_catalogue(c);
        message("Save renamed", "Renamed to " + name);
    } else if (action == "deleteChoice" || (action == "importChoice" && !args.at("create").get<bool>())) {
        bool remove = action == "deleteChoice";
        std::string name = profile_name(c, args.at("id"));
        args["action"] = remove ? "delete" : "import";
        args["confirmed"] = true;
        emit({{"kind", "confirm"}, {"title", (remove ? "Delete " : "Replace ") + name + "?"}, {"row", args},
              {"text", remove ? "Permanently delete " + name + " and its client data?" : "Replace " + name + " with " + imported.name + "? A recovery copy will be kept."}});
    } else if (action == "import" || action == "importChoice") {
        prepare_import(args.at("id"), args.at("create"), args.value("confirmed", false));
        restart_program();
    } else if (action == "delete") {
        int slot = args.at("id");
        if (slot == active || !row(c, slot) || !args.value("confirmed", false)) throw Failure{"The loaded save cannot be deleted."};
        json& slots = c["slots"];
        slots.erase(std::find_if(slots.begin(), slots.end(), [&](json& s) { return s["id"] == slot; }));
        write_checked(delete_journal(), json{{"slot", slot}, {"catalogue", c}}.dump());
        restart_program();
    } else if (action == "cancel") imported = {};
    else throw Failure{"Unknown save action."};
}

static bool start_management(const std::string& action, const std::string& text) {
    logf("save management: %s", action.c_str());
    if (action == "cancel") post_to_game(renew_title);
    if (busy.exchange(true)) return false;
    run_in_background(Queue::saves, [=] {
        try {
            manage(action, json::parse(text.empty() ? "{}" : text));
        } catch (Failure& f) {
            message("Save transfer", f.text + " Your save has not changed.");
        } catch (std::exception& e) {
            logf("save management %s: %s", action.c_str(), e.what());
            message("Save transfer", "Unable to finish save management. Your save has not changed.");
        }
        busy = false;
    });
    return true;
}

void init_saves() {
    const char* bridge = "com/exvius/local/LocalGameBridge";
    for (const char* cls : {bridge, SLOTS}) {
        java(cls, "titleProfiles", [](Call&) { title_is_ready(); return (u64)new_string(title_profiles()); });
        java(cls, "profileAction", [](Call& c) -> u64 { return profile_action(c.s(0), atoi(c.s(1).c_str())); });
        java(cls, "titleInsets", [](Call&) { return (u64)new_string(json{{"top", 0}, {"bottom", 0}, {"height", screen_height}}.dump()); });
        java(cls, "uiTestSurfaceBounds", [](Call&) { return (u64)new_string("0,0," + std::to_string(screen_width) + "," + std::to_string(screen_height)); });
    }
    java(bridge, "openSaveTransfer", [](Call&) -> u64 { return start_management("open", "{}"); });
    java(bridge, "managementAction", [](Call& c) -> u64 { return start_management(c.s(0), c.s(1)); });
    java(bridge, "managementPoll", [](Call&) {
        std::lock_guard l(event_lock);
        std::string e;
        if (!events.empty()) e = events.front(), events.pop_front();
        return (u64)new_string(e);
    });
    java(SLOTS, "captureClient", [](Call&) {
        Preferences::flush_all();
        std::vector<Obj*> parts = {nullptr};
        for (int i = 1; i < 5; i++) {
            std::string data;
            parts.push_back(read_file(target(active, i), data) ? new_bytes(data.data(), data.size()) : nullptr);
        }
        return (u64)new_objects(parts);
    });
}
