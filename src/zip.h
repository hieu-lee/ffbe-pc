// The small part of ZIP that the port needs.
#pragma once
#include <map>
#include <string>
#include <string_view>

bool inflate_raw(std::string_view packed, std::string& out, size_t size);  // false when damaged or not exactly `size` long

struct ZipEntry { unsigned method, crc, packed, size, header; };
std::map<std::string, ZipEntry> zip_directory(std::string_view archive);  // empty when it is no ZIP file
std::string_view zip_packed(std::string_view archive, const ZipEntry& entry);

bool zip_read(std::string_view archive, std::map<std::string, std::string>& files);  // checks lengths and CRCs
std::string zip_write(const std::map<std::string, std::string>& files);
