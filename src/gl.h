#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <SDL.h>

// The game draws a screen of a fixed size. The window shows it scaled, with bars when the shape differs.
// Turned, its top is at the left side of the window: for a phone that shows wide pictures only, held upright.
struct View {
    int x, y, width, height;  // where the game draws: in the window, or in a picture of its own when that is turned
    bool turned;
};
extern View view;
void gl_set_window(int width, int height, bool turned = false);
extern bool gl_no_picture;  // draw on the screen only when somebody wants to see it, for a PC without a graphics chip
bool gl_has_picture();      // is this frame drawn? If not, the next one is
bool gl_draws();            // do drawing commands count now?
void gl_begin_frame();
void gl_turn();  // the end of a frame: puts the picture into the window when it is turned
SDL_FPoint gl_place(int x, int y);  // the point of the game's screen at a pixel of the window, counted from the top
SDL_FPoint gl_window_place(float x, float y);  // the other way round

void init_gl_state();                      // gl_state.cpp: the functions that change, use or ask for state
bool gl_integer(uint32_t name, int* out);  // what glGetIntegerv gives, when that is known
bool gl_enabled(uint32_t what);
void init_gl_programs(void* (*find)(const char* name));  // gl_programs.cpp: the functions for shaders

bool gl_capture(std::vector<uint8_t>& rgb, int& width, int& height);  // what the window shows now, top row first
bool save_png(const std::wstring& path);
