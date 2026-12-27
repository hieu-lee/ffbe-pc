// What the player can choose: window, sound, frame limit, place of the data. Kept in settings.json
// beside the program.
#pragma once
#include <functional>
#include <string>

inline constexpr int kNoPlace = -1000000;  // the window has no remembered place

struct Settings {
    struct Window {
        int width = 0, height = 0;   // 0: chosen from the screen
        int x = kNoPlace, y = kNoPlace;
    };
    Window upright, wide_one;        // one for each picture
    bool fullscreen = false;
    bool wide = false;               // a picture of 16 to 9 (wide.h)
    int volume = 100;                // percent
    int frame_limit = 60;            // the game never draws faster than it wants itself
    bool update = true;              // look for a new version of the game and of this program at the start
    bool run_minimised = false;      // go on playing, with sound, while the window is minimised
    std::wstring data;               // folder of the game data; empty: data\ beside the program
};
extern Settings settings;
void load_settings();
void save_settings();
void show_settings();  // a small window; changes work at once

struct Installation;
// A window with a bar while `work` runs, or nothing in tests. The button stops the work. Gives what the work returned.
bool show_progress(const std::string& title, const std::string& button, const std::function<bool(Installation&)>& work, std::string& error);
void show_notice(const std::string& text);  // before the game; goes away by itself, because nobody may be there
bool prepare_data();   // first start: asks where the data go and downloads them. False: the player gave up
// Asks the player for a line of text and hands on what it is then, on another thread; the same as before when cancelled.
void ask_text(const std::string& title, const std::string& text, int longest, std::function<void(std::string)> done);
bool cancel_question();  // closes that window; false when there is none
