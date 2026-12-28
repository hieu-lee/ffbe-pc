// The game in a wide picture: 1280 x 720 instead of the upright screen of a phone.
#pragma once
#include <string>

extern bool wide_screen;
extern std::wstring wide_folder;  // development: src\wide instead of the copy in the program
bool wide_file(const std::string& name, std::string& out);  // of our own pictures and tables; the game opens them as wide/NAME
void init_layouts();               // companion portraits in both modes, then the wide layouts if requested
void reload_wide_layouts();
bool wide_touch(const char* method, float& x, float& y, const std::string& scene);  // brings it to where the game has things; true when it was for us
void wide_view(bool on);  // for the time that somebody looks at the scene
void wide_show_scene(int id);  // for tools/scenes.py: the painted scene of a battle in front of the page that is open
