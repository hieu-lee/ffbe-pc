// The program around the game: window, frame loop, work for the game thread.
#pragma once
#include <functional>
#include <string>

void post_to_game(std::function<void()> work);  // runs before the next frame on the game thread
void set_frame_interval(double seconds);
void set_text_entry(bool on);  // the keyboard types into the text field of the game
void set_fullscreen(bool on);
void request_quit();
[[noreturn]] void quit_with_error();  // a test failed
void set_clipboard(const std::string& s);
void lock_data_folder();  // ends this program when another one uses data_dir
extern bool wide_next;  // the picture that this gets then: wide or upright
void switch_picture(bool wide);  // starts the game again with that picture, and remembers it
void restart_program(const std::wstring& more = L" --no-update");  // ends the game and starts it again: for another save slot, or to update
struct HWND__* main_window();
void put_on_phone(struct HWND__* dialog);  // on the screen that the phone shows, if it is for one
void show_message(const std::string& title, const std::string& text);
extern int screen_width, screen_height;  // what the game believes the screen is
extern bool headless;                    // test mode: no dialogs
