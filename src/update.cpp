// A new version is loaded into data\update beside the installed one, which stays as it is and can be played until all of
// the new one is there. A new program is tried first: a hidden copy of this program starts it with a copy of the saves and goes on
// to the first page behind the title. Only what works is installed, by moving the files. Every step can be repeated,
// so it does not matter where the PC is switched off.
#include "update.h"

#include <windows.h>

#include <json.hpp>
#include <atomic>
#include <thread>

#include "app.h"
#include "guest.h"
#include "host.h"
#include "packs.h"
#include "settings.h"

using nlohmann::json;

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
static Trial try_program(Installation& state, const std::wstring& library) {
    state.say("Trying the new version");
    std::wstring trial = folder() + L"\\trial";
    remove_tree(trial);
    copy_saves(trial);
    std::wstring picture = trial + L"\\works.png";
    if (!CopyFileW(library.c_str(), (trial + L"\\libgame.so").c_str(), FALSE) || !write_file(trial + L"\\script.txt", script(picture))) return Trial::impossible;
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring line = L"\"" + std::wstring(exe) + L"\" --hidden --no-picture --volume 0 --trial --data \"" + trial + L"\" --script \"" + trial + L"\\script.txt\"";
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
        Trial result = try_program(state, library);
        if (result == Trial::fails && !state.cancel) result = try_program(state, library);  // the PC may have been busy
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

static void move_over(const std::wstring& from, const std::wstring& to) {
    if (!file_exists(from)) return;  // done already
    make_parents(to);
    for (int i = 0; i < 50; i++) {  // another program may read the old file for a moment
        if (MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING)) return;
        Sleep(100);
    }
    die("The update cannot replace %s. Please start the game again.", narrow(to).c_str());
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

static const std::atomic<bool> kNeverCancelled{false};
// Should an update ever end the program, the game can still be played: after three such tries it waits for the next version.
static std::wstring tries_file() { return data_dir + L"\\update-tries.txt"; }
static std::string tries_of(const Published& latest) { return refusal(latest.program) + " " + std::to_string(latest.revision) + " "; }
static int tries(const Published& latest) {
    std::string text, begin = tries_of(latest);
    return read_file(tries_file(), text) && text.starts_with(begin) ? atoi(text.c_str() + begin.size()) : 0;
}

static std::atomic<bool> looking, found;
bool update_open() { return looking || found; }
bool update_found() { return found; }

void look_for_update(bool allowed) {
    install();
    if (!allowed || !settings.update) return;
    looking = true;
    std::thread([] {
        Published latest;
        double start = seconds();
        if (packs_look(latest, kNeverCancelled, true)) {
            logf("published: version %s, data %d (%.2f s)", latest.program.version.c_str(), (int)latest.revision, seconds() - start);
            bool wanted = plan_for(latest).any(), hopeless = tries(latest) >= 3;
            if (wanted && hopeless) logf("three updates to that never ended, so it is left alone");
            found = wanted && !hopeless;
        } else logf("no answer about new versions");
        looking = false;
    }).detach();
}

void update_game() {
    install();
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
