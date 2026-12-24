// Keeps the translated code of the main thread for the next start of the program.
// Other threads run little code and translate it again.
#pragma once
#include <cstddef>
#include <cstdint>

constexpr size_t kCodeCacheSize = 512 << 20;  // of each thread; only reserved, committed as it fills

uint8_t* translation_memory();  // the code cache of the main thread, or nullptr when its address is taken
void load_translations();       // before the first guest call, once the library is ready
void save_translations();       // at the end; now and then it happens by itself
