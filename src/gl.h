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
bool gl_capture(std::vector<uint8_t>& rgb, int& width, int& height);  // what the window shows now, top row first
bool save_png(const std::wstring& path);
