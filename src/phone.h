// The game on a phone: Sunshine streams a screen of this PC to the app Moonlight, which shows only wide pictures. So
// while a phone is connected, the game covers that screen, turned, and the player holds the phone upright.
#pragma once
#include <SDL_rect.h>

#include <string>

// The screen with this name (\\.\DISPLAY1) or whose monitor has this text in its name ("HPN36AC"), else the main one.
std::wstring find_phone_screen(const std::wstring& monitor);
SDL_Rect place_of_screen(const std::wstring& screen);
bool phone_connected();  // Sunshine sends a picture to somebody

// A picture of the game has 1280 x 720 points. With that mode of the screen each program on the way to the phone has to move
// less than half as many as with 1920 x 1080, and Sunshine still sends the size that the phone wants.
SDL_Rect use_phone_mode(const std::wstring& screen);  // gives the place of the screen after that
void use_own_mode(const std::wstring& screen);
