// OpenSL ES for the game: players with buffer queues, mixed here and played through SDL.
#pragma once
#include <cstdint>
#include <vector>

void init_audio();
void audio_set_volume(float volume);  // of the whole program, 0..1
void audio_pause(bool paused);        // while the program is in the background
float audio_level();                  // loudest sample since the last call, for tests
bool audio_record(const wchar_t* path);  // tests: everything played also goes to a WAV file
void audio_finish_record();
