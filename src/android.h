#pragma once
#include <memory>
#include <string>
#include <string_view>

// A file of the game's APK. The bytes stay valid as long as the pointer lives.
struct Asset {
    std::string_view bytes;
    std::string unpacked;
};
std::shared_ptr<Asset> open_asset(const std::string& name);
