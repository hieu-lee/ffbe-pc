// What the player can choose: window, sound, frame limit, place of the data. Kept in settings.json
// beside the program.
#pragma once
#include <functional>
#include <string>

inline constexpr int kNoPlace = -1000000;  // the window has no remembered place

struct Settings {
    int width = 0, height = 0;       // of the window; 0: chosen from the screen
    int x = kNoPlace, y = kNoPlace;
    bool fullscreen = false;
    int volume = 100;                // percent
    int frame_limit = 60;            // the game never draws faster than it wants itself
    bool run_minimised = false;      // go on playing, with sound, while the window is minimised
    std::wstring data;               // folder of the game data; empty: data\ beside the program
};
extern Settings settings;
void load_settings();
void save_settings();
void show_settings();  // a small window; changes work at once

bool prepare_data();   // first start: asks where the data go and downloads them. False: the player gave up
// Asks the player for a line of text and hands on what it is then, on another thread; the same as before when cancelled.
void ask_text(const std::string& title, const std::string& text, int longest, std::function<void(std::string)> done);
bool cancel_question();  // closes that window; false when there is none
