#pragma once
#include <string>
#include <string_view>

// A row of the server's tables as it is, or a copy with the insignias of this version. The copy lasts until the next call.
std::string_view with_our_insignias(std::string_view row);
void translate_loot(const std::string& asset, std::string_view& bytes, std::string& memory);  // of battles, when this file has it
void watch_insignias();
