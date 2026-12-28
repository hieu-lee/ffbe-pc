// Finds a file in the table of an archive (.cpk). The game compares the path with every entry, for each picture
// and sound of an effect, so one spell cost it tens of milliseconds. Here every table gets an index.
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include "faster.h"
#include "guest.h"
#include "host.h"

namespace {

struct Column {
    u64 a[2];
    u8 has_default, in_rows;
    u16 offset;
    u8 b[12];
    const char* text;  // the default
    u64 c;
};
struct Table {  // CriUtfRtv
    u8 a[0x38];
    const char* texts;
    u64 b;
    const u8* rows;
    u8 c[0xa];
    u16 row_size;
    u32 row_count;
    const Column* columns;

    const char* text(u32 row, int column) const {
        const Column& c = columns[column];
        if (!c.in_rows || row >= row_count) return c.has_default ? c.text : nullptr;
        u32 at;
        memcpy(&at, rows + (u32)(row_size * row) + c.offset, 4);
        return at ? texts + __builtin_bswap32(at) : nullptr;
    }
};
static_assert(sizeof(Column) == 0x30 && offsetof(Column, text) == 0x20 && offsetof(Table, columns) == 0x60);
struct Archive {  // CriCpkTocInfo
    const Table* table;
    int count;
};

char plain(char c) { return c == '\\' ? '/' : c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }

// Paths are equal without regard to small letters and to the kind of slash.
struct Hash {
    u64 h = 14695981039346656037ull;
    void add(char c) { h = (h ^ (u8)plain(c)) * 1099511628211ull; }
    void add(const char* s) { while (*s) add(*s++); }
};
const char* without_slash(const char* folder) { return folder && *folder == '/' ? folder + 1 : folder; }

}

u64 hash_of_path(const char* folder, const char* name) {
    Hash h;
    if (folder = without_slash(folder); folder && *folder) h.add(folder), h.add('/');
    h.add(name);
    return h.h;
}

namespace {

bool same(const char* path, const char* folder, const char* name) {
    auto starts = [&](const char* s) {
        while (*s && plain(*path) == plain(*s)) path++, s++;
        return !*s;
    };
    if (folder = without_slash(folder); folder && *folder && !(starts(folder) && plain(*path++) == '/')) return false;
    return starts(name) && !*path;
}

std::unordered_map<const Table*, std::unordered_map<u64, int>> indexes;  // the first file with each hash
std::mutex busy;

int find(const Table& t, int count, const char* path) {
    if (plain(*path) == '/') path++;
    Hash h;
    h.add(path);
    std::lock_guard lock(busy);
    auto [index, first] = indexes.try_emplace(&t);
    auto& files = index->second;
    if (first) {
        files.reserve((size_t)count);
        for (int i = 0; i < count; i++)
            if (const char* name = t.text((u32)i, 1)) files.try_emplace(hash_of_path(t.text((u32)i, 0), name), i);
    }
    auto fits = [&](int i) {
        const char* name = t.text((u32)i, 1);
        return name && same(path, t.text((u32)i, 0), name);
    };
    auto found = files.find(h.h);
    int result = found != files.end() && fits(found->second) ? found->second : -1;
    if (check_shortcuts) {
        int i = 0;
        while (i < count && !fits(i)) i++;
        if (result != (i < count ? i : -1)) die("archive: %s is file %d, not %d", path, i, result);
    }
    return result;
}

// int criCpkTocInfo_GetFileInfoLinearSearch(CriCpkTocInfo*, CriCpkFileInfo*, const char* path), and ...BinarySearch
u32 find_file(const Archive* archive, const char** info, const char* path) {
    static const u64 get_info = game_symbol("criCpkTocInfo_GetFileInfo");
    if (!archive->table || archive->count <= 0 || !path) return 0;
    int i = find(*archive->table, archive->count, path);
    if (i < 0) return 0;
    info[0] = archive->table->text((u32)i, 0);
    info[1] = archive->table->text((u32)i, 1);
    return (u32)guest_call(get_info, archive, info, i);
}

}

u64 find_file_in_archive() { static const u64 f = bind("find file in archive", find_file, Runs::outside); return f; }

void forget_archive(const void* table) {
    std::lock_guard lock(busy);
    indexes.erase((const Table*)table);
}

// Another archive may be read into the memory of one that is no longer needed.
void watch_archives() {
    static u64 original = game_symbol("criCpkTocInfo_Create");
    redirect(original, bind("criCpkTocInfo_Create", +[](Archive* archive, u64 data, u64 header, u64 heap) -> u32 {
        u32 ok = (u32)guest_call(original, archive, data, header, heap);
        forget_archive(archive->table);
        return ok;
    }, Runs::outside));
}
