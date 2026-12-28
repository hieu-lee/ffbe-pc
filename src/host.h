// The Windows side: time, files, errors.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

double seconds();        // since the start of the program
uint64_t nanoseconds();  // monotonic
uint64_t unix_nanoseconds();

extern uint64_t stack_guard;
extern int log_level;  // of Android messages: 2 verbose .. 6 error
extern bool check_shortcuts;      // debugging: compare our knowledge of OpenGL, our PNG reader, the index of archives and the kept bonuses of units with the originals
extern bool trace_imports;        // debugging: log every import call
extern std::string timed_imports; // the same: measure the time of all imports whose names begin so
std::string import_time_report();
extern std::string trace_after;   // switches that on when a message contains this
void open_log(const std::wstring& path);
void fatal_message(const std::string& text);
void install_crash_handler();
const char* import_name_at(uint64_t address);

std::wstring wide(const std::string& utf8);
std::string narrow(const std::wstring& utf16);

// Every path the game uses is a path of the phone. This gives the Windows path, or an empty
// string when nothing of ours is there.
std::wstring host_path(const std::string& guest);
extern std::wstring data_dir;    // holds files/ and shared_prefs/ of the app. A long_path, because the game has names of 200 letters
std::wstring long_path(const std::wstring& path);   // the form that Windows takes with more than 260 letters
std::wstring plain_path(const std::wstring& path);  // the usual one, to show and for other programs
extern std::wstring program_dir; // holds the .exe and fonts/
extern const std::string kGuestHome;   // /data/data/<package>
extern const std::string kGuestFiles;  // kGuestHome + "/files"

std::vector<std::string> lines_of(const std::string& text);
uint64_t hash(const void* data, size_t n, uint64_t seed);
bool file_exists(const std::wstring& path);
bool read_file(const std::wstring& path, std::string& out);
bool write_file(const std::wstring& path, const std::string& data);         // plain
bool write_file_atomic(const std::wstring& path, const std::string& data);  // temporary file, flush, rename
void make_parents(const std::wstring& path);
void remove_tree(const std::wstring& path);
void copy_tree(const std::wstring& from, const std::wstring& to);
void close_data_files();  // stdio.cpp: before a file that the game may keep open is replaced or removed
uint32_t data_files_round();  // changes with each call of that

// Called before a file is replaced by a finished new version. Saves are flushed and the old
// version is kept as a backup.
void before_replacing(const std::wstring& path);
