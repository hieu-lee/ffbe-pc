#pragma once
#include <string>
#include <string_view>
std::string sha256(const std::string& data);  // in hexadecimal
std::string md5(const std::string& data);
std::string base64_decode(std::string_view s);
std::string base64_encode(const std::string& s);
