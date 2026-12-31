// Keeps this program the same as its latest release, and the game the same as the version of the Exvius Offline project that packs.cpp names.
#pragma once
#include <string>

// At each start, before anything of the game is open. It costs no time: a thread asks for the newest version. When
// there is one, the program starts again with --update, before the player can do anything.
void look_for_update(bool allowed);
bool update_open();   // it may still find one, or has
bool update_found();
void update_game();  // with --update: loads and installs it, with a window that shows how far it is. For a new version of this program it starts again
extern const std::string program_version;
extern std::string program_latest;  // address of the latest.json of our releases; tests: a file
