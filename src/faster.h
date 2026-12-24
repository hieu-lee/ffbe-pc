// Native versions of functions of the game that take much of its loading time. Each one does exactly
// what the game's own code does; --selftest compares the two.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct Faster {
    const char* symbol;         // or @ and the place in the library
    uint64_t address;           // of the native version, for guest_call
    uint64_t starts_with = 0;   // for a place: the first two instructions there
};
uint64_t original(const Faster& f);  // its address, or 0
const std::vector<Faster>& faster_functions();
uint64_t count_event_tables();  // stands for SpDungeonCondMstResponse::onReadStarted

// For the test: strings and JSON values in the memory of the game.
void set_string(void* s, std::string_view text);  // 24 bytes without a string yet
std::string string_at(const void* s);
std::string json_text(const void* value);
std::string server_json_text(const void* value);  // the other kind, of the built-in server

void redirect(uint64_t from, uint64_t to);  // every pointer to a function of the game now goes to another one
extern void (*const update_locator_of_particle)(void*);  // particles.cpp
uint64_t find_file_in_archive();             // archive.cpp
void forget_archive(const void* table);      // its memory holds another one now
void watch_archives();                       // calls that whenever the game reads one
void use_fast_png();                         // png.cpp
void use_faster_functions();  // before the game runs and before load_translations
