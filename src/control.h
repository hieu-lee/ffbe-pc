// Test tools inside the program: reads what the screen shows from the scene graph of cocos,
// taps and waits. Commands come from a script file or, while playing, from a folder.
#pragma once
#include <string>

enum Result { kDone, kAgain, kFailed };  // of a command in this frame

void control_script(const std::wstring& path);   // runs the commands, then ends the program; exit code 1 when one fails
void control_folder(const std::wstring& folder);  // runs what appears in cmd.txt, answers in reply.txt
void control_frame();                             // after every drawn frame, before it is shown
bool game_is_loading();  // on a page without anything to do, where the game does one step in each frame
std::string screen_text();                        // scene, texts and buttons with their places
void type_text(const std::string& text);  // into the text field that is open; a line feed ends the entry
void title_is_ready();  // its save menu has been built
bool title_seen();      // since the start
void renew_title();
void send_touch(const char* method, float x, float y);  // in pixels of the game's screen
void press_unit(int unit);  // 1 to 6: taps its panel, in a battle
