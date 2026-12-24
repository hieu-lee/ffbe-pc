#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include <SDL.h>

// The game draws a screen of a fixed size. The window shows it scaled, with bars when the shape differs.
struct View { int x, y, width, height; };
extern View view;
void gl_set_window(int width, int height);
void gl_begin_frame();

void init_gl_state();                      // gl_state.cpp: the functions that change, use or ask for state
bool gl_integer(uint32_t name, int* out);  // what glGetIntegerv gives, when that is known
bool gl_enabled(uint32_t what);
void init_gl_programs(void* (*find)(const char* name));  // gl_programs.cpp: the functions for shaders

bool gl_capture(std::vector<uint8_t>& rgb, int& width, int& height);  // what the window shows now, top row first
bool save_png(const std::wstring& path);
