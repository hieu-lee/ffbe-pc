// Test tools inside the program: reads what the screen shows from the scene graph of cocos,
// taps and waits. Commands come from a script file or, while playing, from a folder.
#pragma once
#include <string>

void control_script(const std::wstring& path);   // runs the commands, then ends the program; exit code 1 when one fails
void control_folder(const std::wstring& folder);  // runs what appears in cmd.txt, answers in reply.txt
void control_frame();                             // after every drawn frame, before it is shown
std::string screen_text();                        // scene, texts and buttons with their places
void type_text(const std::string& text);  // into the text field that is open; a line feed ends the entry
void title_is_ready();  // its save menu has been built
void renew_title();
void send_touch(const char* method, float x, float y);  // in pixels of the game's screen
