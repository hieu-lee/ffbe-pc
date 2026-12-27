#include "zip.h"

#include <zlib.h>

#include <cstdint>
#include <cstring>

template <class T> static T field(std::string_view s, size_t at) {
    T v{};
    if (at + sizeof v <= s.size()) memcpy(&v, s.data() + at, sizeof v);
    return v;
}

bool inflate_raw(std::string_view packed, std::string& out, size_t size) {
    out.resize(size);
    z_stream z{};
    inflateInit2(&z, -15);
    z.next_in = (Bytef*)packed.data(), z.avail_in = (uInt)packed.size();
    z.next_out = (Bytef*)out.data(), z.avail_out = (uInt)size;
    int r = inflate(&z, Z_FINISH);
    inflateEnd(&z);
    return r == Z_STREAM_END && z.total_out == size;
}

std::map<std::string, ZipEntry> zip_directory(std::string_view a) {
    std::map<std::string, ZipEntry> r;
    size_t end = a.rfind(std::string_view("PK\5\6", 4));
    if (end == a.npos) return r;
    size_t p = field<uint32_t>(a, end + 16);
    for (int n = field<uint16_t>(a, end + 10); n-- && a.substr(p, 4) == std::string_view("PK\1\2", 4);) {
        uint16_t name = field<uint16_t>(a, p + 28);
        r[std::string(a.substr(p + 46, name))] = {field<uint16_t>(a, p + 10), field<uint32_t>(a, p + 16), field<uint32_t>(a, p + 20), field<uint32_t>(a, p + 24), field<uint32_t>(a, p + 42)};
        p += 46 + name + field<uint16_t>(a, p + 30) + field<uint16_t>(a, p + 32);
    }
    return r;
}

std::string_view zip_packed(std::string_view a, const ZipEntry& e) {
    size_t data = e.header + 30 + field<uint16_t>(a, e.header + 26) + field<uint16_t>(a, e.header + 28);
    return data <= a.size() ? a.substr(data, e.packed) : std::string_view();
}

bool zip_read(std::string_view a, std::map<std::string, std::string>& files) {
    auto directory = zip_directory(a);
    for (auto& [name, e] : directory) {
        if (e.size > 256 << 20) return false;
        std::string_view packed = zip_packed(a, e);
        std::string& out = files[name];
        if (e.method == 0) out = packed;
        else if (e.method != 8 || !inflate_raw(packed, out, e.size)) return false;
        if (out.size() != e.size || crc32(0, (Bytef*)out.data(), (uInt)out.size()) != e.crc) return false;
    }
    return !directory.empty();
}

std::string zip_write(const std::map<std::string, std::string>& files) {
    std::string out, directory;
    auto put = [](std::string& s, auto... v) { (s.append((const char*)&v, sizeof v), ...); };
    for (auto& [name, data] : files) {
        std::string packed(compressBound((uLong)data.size()) + 16, 0);
        z_stream z{};
        deflateInit2(&z, 9, Z_DEFLATED, -15, 9, Z_DEFAULT_STRATEGY);
        z.next_in = (Bytef*)data.data(), z.avail_in = (uInt)data.size();
        z.next_out = (Bytef*)packed.data(), z.avail_out = (uInt)packed.size();
        deflate(&z, Z_FINISH);
        packed.resize(z.total_out);
        deflateEnd(&z);
        uint32_t header = (uint32_t)out.size(), crc = crc32(0, (Bytef*)data.data(), (uInt)data.size());
        auto common = [&](std::string& s) {  // from "version needed" to the length of the extra field
            put(s, uint16_t(20), uint16_t(0x800), uint16_t(8), uint32_t(0x210000), crc, uint32_t(packed.size()), uint32_t(data.size()), uint16_t(name.size()), uint16_t(0));
        };
        put(out, uint32_t(0x04034b50));
        common(out);
        out += name + packed;
        put(directory, uint32_t(0x02014b50), uint16_t(20));
        common(directory);
        put(directory, uint16_t(0), uint16_t(0), uint16_t(0), uint32_t(0), header);
        directory += name;
    }
    uint32_t at = (uint32_t)out.size();
    uint16_t n = (uint16_t)files.size();
    out += directory;
    put(out, uint32_t(0x06054b50), uint16_t(0), uint16_t(0), n, n, uint32_t(directory.size()), at, uint16_t(0));
    return out;
}
