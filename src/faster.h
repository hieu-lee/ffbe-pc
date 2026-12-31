// Native versions of functions of the game that take much of its loading time. Each one does exactly
// what the game's own code does; --selftest compares the two.
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct Faster {
    const char* symbol;         // or @ and the place in version 0.2.14; there other versions have it somewhere else
    uint64_t address;           // of the native version, for guest_call
    uint64_t code;              // hash of the original: a version that has changed it keeps its own
    size_t size = 0;            // for a place: of the original in bytes, and its first two instructions
    uint64_t starts_with = 0;
    bool avx2 = false;          // only for processors that have it
};
uint64_t original(const Faster& f);  // its address, or 0 when the game has another one
const std::vector<Faster>& faster_functions();

std::string monster_name(const std::string& monster);  // of a monster that the tables do not name; or empty
bool plain_float(std::string_view text, float& x);  // false: the original has to do it

// For the test: strings and JSON values in the memory of the game.
void set_string(void* s, std::string_view text);  // 24 bytes without a string yet
std::string string_at(const void* s);
std::string json_text(const void* value);
std::string server_json_text(const void* value);  // the other kind, of the built-in server
bool read_table_row(std::string_view text, void* value);  // like the server when it reads a table that stays

// lists.cpp: searches in the lists of the game
std::vector<Faster> with_list_functions(std::vector<Faster> others);
std::vector<Faster> with_server_functions(std::vector<Faster> others);  // server_json.cpp
void watch_lists();

void redirect(uint64_t from, uint64_t to);  // every pointer to a function of the game now goes to another one
extern void (*const update_locator_of_particle)(void*);  // particles.cpp
uint64_t find_file_in_archive();             // archive.cpp
void forget_archive(const void* table);      // its memory holds another one now
uint64_t hash_of_path(const char* folder, const char* name);  // the same for small letters and both kinds of slash
void bind_archives_later();                  // binder.cpp
void watch_archives();                       // calls that whenever the game reads one
const void* paint_frost(void* fog, float seconds);  // frost.cpp
void use_fast_png();                         // png.cpp
void keep_sprite_lists();                    // sprites.cpp
std::vector<uint32_t> pack_points(const uint32_t* points, size_t n);
void unpack_points(const std::vector<uint32_t>& packed, uint32_t* to);
void find_lost_objects();                    // lost.cpp: memory that the game takes and never gives back
void give_back_lost_objects(uint64_t scene);  // between two frames
void use_faster_functions();  // before the game runs and before load_translations
