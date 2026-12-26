// A new version is loaded into data\update beside the installed one, which stays as it is and can be played until all of
// the new one is there. A new program is tried first: a hidden copy of this program starts it with a copy of the saves and goes on
// to the first page behind the title. Only what works is installed, by moving the files. Every step can be repeated,
// so it does not matter where the PC is switched off.
// A new version of this program comes first, because the game may need it. It is tried in the same way, from a folder beside
// this one, and then takes the place of this one, which stays there as Exvius.old.exe.
#include "update.h"

#include <windows.h>

#include <json.hpp>
#include <algorithm>
#include <atomic>
#include <thread>

#include "app.h"
#include "crypto.h"
#include "guest.h"
#include "host.h"
#include "packs.h"
#include "settings.h"
#include "zip.h"

using nlohmann::json;

static const std::atomic<bool> kNeverCancelled{false};
static std::wstring folder() { return data_dir + L"\\update"; }
static std::wstring ready_file() { return folder() + L"\\ready.json"; }    // everything is loaded, and tried: only to be moved
static std::wstring refused_file() { return data_dir + L"\\refused.txt"; }  // the new program that did not work

// ---- what to do

// A program that did not work gets another try with another version of this one.
static std::string refusal(const GameProgram& p) {
    extern IMAGE_DOS_HEADER ours __asm__("__ImageBase");
    return p.sha256 + " " + std::to_string(((IMAGE_NT_HEADERS*)((u64)&ours + ours.e_lfanew))->FileHeader.TimeDateStamp);
}
static bool refused(const GameProgram& p) {
    std::string text;
    return read_file(refused_file(), text) && text == refusal(p);
}

struct Plan {
    bool program, data;
    bool any() const { return program || data; }
};
static Plan plan_for(const Published& latest) {
    bool program = latest.program.code > installed.program.code && !refused(latest.program);
    bool usable = latest.oldest_program <= (program ? latest.program.code : installed.program.code);
    return {program && usable, usable && latest.revision > installed.revision};
}

// ---- the new program with a copy of the saves

// The picture at the end shows that the program came so far: it could also have ended by itself.
static std::string script(const std::wstring& picture) {
    return "wait title 240\nsleep 1\ntap 360 1100\nsleep 1\nwait play 240\nsleep 3\nshot \"" + narrow(picture) + "\"\n";
}

static void copy_saves(const std::wstring& to) {
    copy_tree(data_dir + L"\\files\\exvius\\state", to + L"\\files\\exvius\\state");
    copy_tree(data_dir + L"\\shared_prefs", to + L"\\shared_prefs");
    make_parents(to + L"\\files\\");
    CopyFileW((data_dir + L"\\files\\LKCBK.dat").c_str(), (to + L"\\files\\LKCBK.dat").c_str(), FALSE);
}

enum class Trial { works, fails, impossible };
static Trial try_once(Installation& state, const std::wstring& trial, const std::wstring& exe, const std::wstring& library) {
    state.say("Trying the new version");
    remove_tree(trial);
    copy_saves(trial);
    std::wstring picture = trial + L"\\works.png";
    if (!CopyFileW(library.c_str(), (trial + L"\\libgame.so").c_str(), FALSE) || !write_file(trial + L"\\script.txt", script(picture))) return Trial::impossible;
    std::wstring line = L"\"" + exe + L"\" --hidden --no-picture --volume 0 --trial --data \"" + trial + L"\" --script \"" + trial + L"\\script.txt\"";
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION p;
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_SUSPENDED, nullptr, nullptr, &start, &p)) return Trial::impossible;
    HANDLE job = CreateJobObjectW(nullptr, nullptr);  // it ends with this program, however that ends
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limit, sizeof limit);
    AssignProcessToJobObject(job, p.hProcess);
    ResumeThread(p.hThread);
    double begin = seconds();
    DWORD code = 1;
    while (WaitForSingleObject(p.hProcess, 100) == WAIT_TIMEOUT)
        if (state.cancel || seconds() - begin > 600) TerminateProcess(p.hProcess, 2);
    GetExitCodeProcess(p.hProcess, &code);
    for (HANDLE h : {p.hThread, p.hProcess, job}) CloseHandle(h);
    logf("the trial of the new version ended with %u after %.0f s", (unsigned)code, seconds() - begin);
    return !code && file_exists(picture) ? Trial::works : Trial::fails;
}
// `trial` is a folder beside a packs.json; the program looks there for the list of files (main.cpp).
static Trial try_program(Installation& state, const std::wstring& trial, const std::wstring& exe, const std::wstring& library) {
    Trial result = try_once(state, trial, exe, library);
    return result == Trial::fails && !state.cancel ? try_once(state, trial, exe, library) : result;  // the PC may have been busy
}

static std::wstring own_path() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    return exe;
}

// ---- the update

// Loads everything into the folder. False when that is not finished, or nothing is left to do.
static bool prepare(Installation& state, const Published& latest) {
    std::wstring index_file = folder() + L"\\packs.json", journal = folder() + L"\\installing.txt";
    PackIndex have, next;
    if (!packs_read_index(data_dir + L"\\packs.json", have)) return false;
    make_parents(folder() + L"\\");
    if (!packs_read_index(index_file, next) || next.revision != latest.revision) {
        DeleteFileW(journal.c_str());
        state.say("Reading the list of files");
        if (!packs_make_index(latest, next, state.cancel)) {
            if (!state.cancel) state.error = "The list of files cannot be downloaded.";
            return false;
        }
        if (!packs_write_index(index_file, next)) return state.error = "The data folder cannot be written.", false;
    }
    if (next.files.size() < have.files.size() / 2) return state.error = "The published list of files is not complete.", false;  // the others would be removed
    std::vector<const PackFile*> files;
    json ready = {{"files", json::array()}, {"old", json::array()}};
    for (auto& [place, f] : next.files) {
        auto old = have.files.find(place);
        if (old != have.files.end() && old->second.crc == f.crc && old->second.size == f.size) continue;
        files.push_back(&f);
        ready["files"].push_back(narrow(packs_place(f)));
    }
    for (auto& [place, f] : have.files)
        if (!next.files.contains(place)) ready["old"].push_back(narrow(packs_place(f)));
    logf("update to %s, data %d: %d files", latest.program.version.c_str(), (int)latest.revision, (int)files.size());
    if (!packs_download(state, next, files, folder() + L"\\files\\", journal)) return false;

    next.program = installed.program;
    if (plan_for(latest).program) {
        std::string name = "libgame-" + std::to_string(latest.program.code) + ".so";
        std::wstring library = folder() + L"\\" + wide(name);
        next.program = latest.program;
        if (!packs_download_program(state, latest.program, library) || !packs_write_index(index_file, next)) return false;
        Trial result = try_program(state, folder() + L"\\trial", own_path(), library);
        if (state.cancel) return false;
        if (result == Trial::impossible) return state.error = "The new version cannot be tried.", false;
        if (result == Trial::works) ready["program"] = name;
        else {
            write_file_atomic(refused_file(), refusal(latest.program));
            CopyFileW((folder() + L"\\trial\\log.txt").c_str(), (data_dir + L"\\refused-log.txt").c_str(), FALSE);
            state.error = "This program cannot run version " + latest.program.version + " of the game yet, so you go on with " + installed.program.version +
                          ". A newer version of this program may be at github.com/hieu-lee/ffbe-pc.";
            if (!plan_for(latest).data) return false;
            next.program = installed.program;  // the new data are for the old program, too
        }
    }
    return packs_write_index(index_file, next) && write_file_atomic(ready_file(), ready.dump());
}

static bool move_file(const std::wstring& from, const std::wstring& to) {
    if (!file_exists(from)) return true;  // done already
    make_parents(to);
    for (int i = 0; i < 50; i++) {  // another program may read the old file for a moment
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
        Sleep(100);
    }
    return false;
}
static void move_over(const std::wstring& from, const std::wstring& to) {
    if (!move_file(from, to)) die("The update cannot replace %s. Please start the game again.", narrow(to).c_str());
}

static void install() {
    std::string text;
    if (!read_file(ready_file(), text)) return;
    json ready = json::parse(text, nullptr, false);
    if (!ready.is_object()) return remove_tree(folder());
    std::wstring files = data_dir + L"\\files\\";
    for (std::string f : ready["files"]) move_over(folder() + L"\\files\\" + wide(f), files + wide(f));
    for (std::string f : ready["old"]) DeleteFileW((files + wide(f)).c_str());
    if (ready.contains("program")) {
        std::wstring saves = data_dir + L"\\backups\\before-update-from-" + wide(installed.program.version);
        if (!file_exists(saves)) {
            remove_tree(saves + L".new");
            copy_saves(saves + L".new");
            MoveFileExW((saves + L".new").c_str(), saves.c_str(), 0);
        }
        move_over(folder() + L"\\" + wide(ready["program"]), data_dir + L"\\libgame.so");
        for (const wchar_t* f : {L"\\translations0.bin", L"\\translations1.bin"}) move_over(folder() + L"\\trial" + f, data_dir + f);
    }
    move_over(folder() + L"\\packs.json", data_dir + L"\\packs.json");
    if (!packs_note_installed()) die("The update cannot be finished. Please start the game again.");
    logf("the game is version %s now, data %d", installed.program.version.c_str(), (int)installed.revision);
    DeleteFileW(ready_file().c_str());
    remove_tree(folder());
}

// Should an update ever end the program, the game can still be played: after three such tries it waits for the next version.
static std::wstring tries_file() { return data_dir + L"\\update-tries.txt"; }
static std::string tries_of(const Published& latest) { return refusal(latest.program) + " " + std::to_string(latest.revision) + " "; }
static int tries(const Published& latest) {
    std::string text, begin = tries_of(latest);
    return read_file(tries_file(), text) && text.starts_with(begin) ? atoi(text.c_str() + begin.size()) : 0;
}

// ---- a new version of this program

std::string program_latest = "https://github.com/hieu-lee/ffbe-pc/releases/latest/download/latest.json";

static std::wstring staged() { return program_dir + L"\\new-version"; }  // the release, unpacked. On the same disk as this program, so that it only has to be moved
static std::wstring staged_exe() { return staged() + L"\\Exvius.exe"; }
static std::wstring staged_list() { return staged() + L"\\ready.txt"; }  // it works: the names of its other files
static std::wstring program_trial() { return data_dir + L"\\update-program\\trial"; }
static std::wstring program_tries_file() { return data_dir + L"\\program-tries.txt"; }
static std::wstring main_exe() {  // also when this is Exvius.old.exe
    std::wstring own = own_path();
    return own.ends_with(L".old.exe") ? own.substr(0, own.size() - 8) + L".exe" : own;
}
static bool is_old_exe() { return own_path() != main_exe(); }  // the player wants the version of before, or the PC was switched off when there was no other
static void remove_staged() { remove_tree(staged()), remove_tree(data_dir + L"\\update-program"); }

static u64 version_number(const std::string& text) {  // of "0.2.13-9"
    unsigned a, b, c, d;
    return sscanf(text.c_str(), "%u.%u.%u-%u", &a, &b, &c, &d) == 4 ? (u64)a << 48 | (u64)b << 32 | c << 16 | d : 0;
}
static u64 version_of(const std::wstring& exe) {  // see exvius.rc
    std::string info(GetFileVersionInfoSizeW(exe.c_str(), nullptr), 0);
    VS_FIXEDFILEINFO* v;
    UINT n;
    if (!GetFileVersionInfoW(exe.c_str(), 0, (DWORD)info.size(), info.data()) || !VerQueryValueW(info.data(), L"\\", (void**)&v, &n)) return 0;
    return (u64)v->dwFileVersionMS << 32 | v->dwFileVersionLS;
}
static const u64 own_version = version_of(own_path());
const std::string program_version = [](u64 v) {
    return std::to_string(v >> 48) + "." + std::to_string(v >> 32 & 0xffff) + "." + std::to_string(v >> 16 & 0xffff) + "-" + std::to_string(v & 0xffff);
}(own_version);

struct Release { std::string version, url, sha256; };

// How often its installation has begun and never ended.
static constexpr int kRefused = 100;  // instead of that: it does not work here
static int program_tries(const Release& r) {
    std::string text;
    return read_file(program_tries_file(), text) && text.starts_with(r.version + " ") ? atoi(text.c_str() + r.version.size()) : 0;
}
static void note_program_tries(const Release& r, int n) { write_file(program_tries_file(), r.version + " " + std::to_string(n)); }

static bool look_for_program(Release& r) {
    if (is_old_exe()) return false;
    std::string text;
    if (!packs_get(program_latest, text, kNeverCancelled, true)) return logf("no answer about new versions of this program"), false;
    try {
        json j = json::parse(text);
        r = {j.at("version"), j.at("url"), j.at("sha256")};
    } catch (json::exception& e) { return logf("latest.json of this program: %s", e.what()), false; }
    logf("published: version %s of this program", r.version.c_str());
    if (version_number(r.version) <= own_version) return false;
    if (program_tries(r) >= 3) return logf("it does not work here or its installation never ended, so it is left alone"), false;
    if (!CreateDirectoryW(staged().c_str(), nullptr)) return logf("the folder of this program cannot be written, so it stays as it is"), false;
    RemoveDirectoryW(staged().c_str());
    return true;
}

static bool prepare_program(Installation& state, const Release& r) {
    state.say("Downloading");
    std::string zip, names;
    if (!packs_get(r.url, zip, state.cancel, false)) {
        if (!state.cancel) state.error = "The new version of this program cannot be downloaded.";
        return false;
    }
    std::map<std::string, std::string> files;
    if (sha256(zip) != r.sha256 || !zip_read(zip, files)) return state.error = "The new version of this program is damaged.", false;
    remove_staged();
    for (auto& [name, data] : files) {
        std::string rest = name.substr(name.find('/') + 1);  // all are in the folder Exvius
        std::replace(rest.begin(), rest.end(), '/', '\\');
        std::wstring to = staged() + L"\\" + wide(rest);
        make_parents(to);
        if (!write_file_atomic(to, data)) return state.error = "The folder of this program cannot be written.", false;
        if (to != staged_exe()) names += rest + "\n";
    }
    if (version_of(staged_exe()) != version_number(r.version)) return state.error = "The new version of this program is damaged.", false;
    make_parents(program_trial());
    CopyFileW((data_dir + L"\\packs.json").c_str(), (data_dir + L"\\update-program\\packs.json").c_str(), FALSE);
    Trial result = try_program(state, program_trial(), staged_exe(), data_dir + L"\\libgame.so");
    if (state.cancel) return false;
    if (result == Trial::impossible) return state.error = "The new version of this program cannot be tried.", false;
    if (result == Trial::works) return write_file_atomic(staged_list(), names) || (state.error = "The folder of this program cannot be written.", false);
    note_program_tries(r, kRefused);
    CopyFileW((program_trial() + L"\\log.txt").c_str(), (data_dir + L"\\refused-log.txt").c_str(), FALSE);
    state.error = "Version " + r.version + " of this program does not work on this PC, so you go on with " + program_version + ".";
    return false;
}

// Puts the release that was tried in the place of this program and starts it. Comes back when there is none, or when it cannot.
static void install_program() {
    const bool from_old = is_old_exe();
    if (!file_exists(staged()) || (from_old && file_exists(main_exe()))) return;
    std::string names;
    if (read_file(staged_list(), names) && version_of(staged_exe()) > own_version) {
        std::wstring exe = main_exe(), old = exe.substr(0, exe.rfind(L'.')) + L".old.exe";
        bool ok = true;
        for (const std::string& name : lines_of(names)) ok = ok && move_file(staged() + L"\\" + wide(name), program_dir + L"\\" + wide(name));
        if (ok && move_file(exe, old)) {  // Windows lets a program that runs be moved, but not replaced
            if (move_file(staged_exe(), exe)) {
                for (const wchar_t* f : {L"\\translations0.bin", L"\\translations1.bin"}) move_file(program_trial() + f, data_dir + f);
                DeleteFileW(program_tries_file().c_str());
                remove_staged();
                if (from_old) return;  // the next start has it
                restart_program(L" --update");
                ExitProcess(0);
            }
            if (!from_old) move_file(old, exe);
        }
        show_notice("The new version of this program cannot be put into its folder. Is another copy of the game open?");
    }
    remove_staged();
}

// False when the player wants to play now.
static bool update_program() {
    install_program();
    Release r;
    if (!look_for_program(r)) return true;
    note_program_tries(r, program_tries(r) + 1);
    std::string error;
    if (show_progress("Updating this program to version " + r.version, "Play now, update later", [&](Installation& state) { return prepare_program(state, r); }, error)) {
        install_program();
        return true;
    }
    if (program_tries(r) < kRefused) DeleteFileW(program_tries_file().c_str());
    remove_staged();
    if (!error.empty()) show_notice(error);
    return !error.empty();
}

// ----

static std::atomic<bool> looking, found;
bool update_open() { return looking || found; }
bool update_found() { return found; }

void look_for_update(bool allowed) {
    install_program();
    install();
    if (!allowed || !settings.update) return;
    looking = true;
    std::thread([] {
        std::thread program([] {
            if (Release r; look_for_program(r)) found = true;
        });
        Published latest;
        double start = seconds();
        if (packs_look(latest, kNeverCancelled, true)) {
            logf("published: version %s, data %d (%.2f s)", latest.program.version.c_str(), (int)latest.revision, seconds() - start);
            bool wanted = plan_for(latest).any(), hopeless = tries(latest) >= 3;
            if (wanted && hopeless) logf("three updates to that never ended, so it is left alone");
            if (wanted && !hopeless) found = true;
        } else logf("no answer about new versions");
        program.join();
        looking = false;
    }).detach();
}

void update_game() {
    install();
    if (!update_program()) return;
    Published latest;
    if (!packs_look(latest, kNeverCancelled, true)) return;
    Plan plan = plan_for(latest);
    if (!plan.any()) return;
    write_file(tries_file(), tries_of(latest) + std::to_string(tries(latest) + 1));
    std::string error;
    std::string title = "Updating the game to version " + (plan.program ? latest.program.version : installed.program.version) + ", data " + std::to_string(latest.revision);
    if (show_progress(title, "Play now, update later", [&](Installation& state) { return prepare(state, latest); }, error)) install();
    if (!plan_for(latest).any()) remove_tree(folder());
    if (!error.empty()) show_notice(error);
    DeleteFileW(tries_file().c_str());
}
