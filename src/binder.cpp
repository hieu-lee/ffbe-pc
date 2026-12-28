// Archives (.cpk) that a page binds. For the picture of one unit the game binds all 155 archives with units, looks for
// it in each, and lets them go again; a page does that two or three times. Here an archive waits until a file is asked
// for that is in it. The game names archives by a number, and a waiting one gets a number of ours.
#include <io.h>

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <unordered_map>

#include "faster.h"
#include "guest.h"
#include "host.h"
#include "libc.h"

namespace {

// ---- the table of contents of an archive

// A table of CRI, all numbers with the highest byte first: columns have a value for all rows or one in each.
struct Table {
    std::vector<u8> bytes;
    static constexpr size_t kColumns = 32;

    u32 number(size_t at, int size) const {
        u32 x = 0;
        for (int i = 0; i < size; i++) x = x << 8 | (at + (size_t)i < bytes.size() ? bytes[at + (size_t)i] : 0);
        return x;
    }
    const char* text(u32 at) const {  // the last byte is 0
        size_t place = 8 + (size_t)number(12, 4) + at;
        return (char*)&bytes[std::min(place, bytes.size() - 1)];
    }
    u32 rows() const { return number(28, 4); }

    struct Column { size_t at = 0, step = 0; };  // of its value in the first row, and from there to the next row
    Column column(const char* name) const {
        size_t at = kColumns, in_row = 8 + (size_t)number(10, 2), row = number(26, 2);
        for (u32 i = 0; i < number(24, 2); i++) {
            u32 kind = number(at, 1);
            const char* found = text(number(at + 1, 4));
            at += 5;
            static constexpr u8 sizes[16] = {1, 1, 2, 2, 4, 4, 8, 8, 4, 8, 4, 8};
            size_t size = sizes[kind & 15];
            bool same = !strcmp(found, name);
            if ((kind & 0xf0) == 0x30) {  // one for all
                if (same) return {at, 0};
                at += size;
            } else if ((kind & 0xf0) == 0x50) {
                if (same) return {in_row, row};
                in_row += size;
            } else if (same) break;
        }
        return {};
    }
};

// At this place of the file: a name of four letters, 4 bytes, the size, the table.
bool read_table(int file, u64 at, const char* name, Table& t) {
    u8 head[16];
    if (!fd_read_at(file, head, sizeof head, (i64)at) || memcmp(head, name, 4)) return false;
    u64 size;
    memcpy(&size, head + 8, 8);
    if (size < Table::kColumns || size > 64 << 20) return false;
    t.bytes.resize(size + 1);
    if (!fd_read_at(file, t.bytes.data(), size, (i64)at + 16)) return false;
    if (memcmp(t.bytes.data(), "@UTF", 4))
        for (u32 i = 0, key = 0x655f; i < size; i++, key = key * 0x4115 & 0xffff) t.bytes[i] ^= (u8)key;
    t.bytes[size] = 0;
    return !memcmp(t.bytes.data(), "@UTF", 4) && t.number(4, 4) + 8 <= size;
}

using Files = std::vector<u64>;  // the hashes of their paths, in order

// Null for an archive that we cannot read or that has no names.
std::shared_ptr<const Files> files_of(const std::string& path) {
    static std::unordered_map<std::string, std::shared_ptr<const Files>> known;
    static u32 round;
    static std::mutex lock;
    std::lock_guard l(lock);
    if (u32 now = data_files_round(); round != now) known.clear(), round = now;  // one may have been replaced
    auto [i, first] = known.try_emplace(path);
    if (!first) return i->second;
    Files files;
    int file = guest_open(path.c_str(), 0);
    if (file < 0) return nullptr;
    Table head, toc;
    if (read_table(file, 0, "CPK ", head)) {
        auto offset = head.column("TocOffset");
        u64 at = offset.at ? (u64)head.number(offset.at, 4) << 32 | head.number(offset.at + 4, 4) : 0;
        if (at && read_table(file, at, "TOC ", toc)) {
            auto folder = toc.column("DirName"), name = toc.column("FileName");
            if (name.at)
                for (u32 row = 0; row < toc.rows(); row++)
                    files.push_back(hash_of_path(folder.at ? toc.text(toc.number(folder.at + row * folder.step, 4)) : "", toc.text(toc.number(name.at + row * name.step, 4))));
        }
    }
    _close(file);
    std::sort(files.begin(), files.end());
    if (!files.empty()) i->second = std::make_shared<const Files>(std::move(files));
    return i->second;
}

// ---- the archives that wait

struct Archive {
    u64 binder, from;
    std::string path;
    std::shared_ptr<const Files> files;
    i32 priority = 0;
    u32 number = 0;  // of CRI, once it is bound
};
constexpr u32 kOurs = 0x70000000;
std::map<u32, Archive> archives;  // by our number, so in the order of the game
u32 next = kOurs;
std::mutex lock;

u64 bind_archive, end_binder, get_status, set_priority, unbind, unbind_later;
constexpr u32 kBusy = 1, kReady = 2;

void bind_now(u32 ours) {
    static const u64 work = game_symbol("criFs_ExecuteMain");
    std::unique_lock l(lock);
    auto i = archives.find(ours);
    if (i == archives.end() || i->second.number) return;
    Archive a = i->second;
    l.unlock();
    u32 state = kBusy;
    guest_call(bind_archive, a.binder, a.from, a.path.c_str(), 0, 0, &a.number);
    guest_call(set_priority, a.number, a.priority);
    while (a.number && state == kBusy) guest_call(work), guest_call(get_status, a.number, &state);
    l.lock();
    if (i = archives.find(ours); i != archives.end() && !i->second.number) i->second.number = a.number;
    else if (a.number) l.unlock(), guest_call(unbind, a.number);  // another thread was faster, or let it go meanwhile
}

template <class F> void bind_waiting(F wanted) {
    std::vector<u32> now;
    {
        std::lock_guard l(lock);
        for (auto& [ours, a] : archives)
            if (!a.number && wanted(a)) now.push_back(ours);
    }
    for (u32 ours : now) bind_now(ours);
}

// criFsBinder_BindCpk(binder, binder of the archive itself, path, memory, its size, &number)
i32 bind_later(u64 binder, u64 from, const char* path, u64 memory, i32 size, u32* number) {
    auto files = binder && path && !memory ? files_of(path) : nullptr;
    if (!files) return (i32)guest_call(bind_archive, binder, from, path, memory, size, number);
    std::lock_guard l(lock);
    archives[*number = ++next] = {binder, from, path, files};
    return 0;
}

// Our number stands for that of CRI, when it has one already.
u32 number_of(u32 number, bool forget) {
    std::lock_guard l(lock);
    auto i = archives.find(number);
    if (i == archives.end()) return number;
    number = i->second.number;
    if (forget) archives.erase(i);
    return number;
}

// The one with the higher priority wins when two have the same file. With the same priority the order counts.
i32 set_priority_of(u32 number, i32 priority) {
    if (u32 n = number_of(number, false)) return (i32)guest_call(set_priority, n, priority);
    u64 binder = 0;
    {
        std::lock_guard l(lock);
        Archive& archive = archives[number];
        archive.priority = priority;
        for (auto& [ours, a] : archives)
            if (ours != number && a.binder == archive.binder && a.priority == priority) binder = a.binder;
    }
    if (binder) bind_waiting([&](auto& a) { return a.binder == binder && a.priority == priority; });
    return 0;
}

i32 status_of(u32 number, u32* state) {
    if (u32 n = number_of(number, false)) return (i32)guest_call(get_status, n, state);
    *state = kReady;
    return 0;
}
template <u64& original> i32 let_go(u32 number) {
    u32 n = number_of(number, true);
    return n || !number ? (i32)guest_call(original, n) : 0;
}

i32 end_of_binder(u64 binder) {
    {
        std::lock_guard l(lock);
        std::erase_if(archives, [&](auto& a) { return a.second.binder == binder; });
    }
    return (i32)guest_call(end_binder, binder);
}

// The functions of CRI that look for a file: (binder, path, ...).
constexpr const char* kFinders[] = {"criFsBinder_Find", "criFsBinder_FindWithFullpathEx", "criFsBinder_GetFileSize", "criFsBinder_GetContentsFileInfo"};
template <int which> void look_for(Cpu& c) {
    static const u64 original = game_symbol(kFinders[which]);
    u64 binder = c.r[0];
    auto* path = (const char*)c.r[1];
    u64 args[8];
    std::copy(c.r, c.r + 8, args);
    if (binder && path) {
        u64 wanted = hash_of_path("", *path == '/' || *path == '\\' ? path + 1 : path);
        bool by_number = *path == '*';
        bind_waiting([&](auto& a) { return a.binder == binder && (by_number || std::binary_search(a.files->begin(), a.files->end(), wanted)); });
    }
    std::copy(args, args + 8, c.r);
    guest_run(c, original);
}
template <int which> void watch() { redirect(game_symbol(kFinders[which]), bind_raw(kFinders[which], look_for<which>, Runs::outside)); }

}

void bind_archives_later() {
    bind_archive = game_symbol("criFsBinder_BindCpk"), end_binder = game_symbol("criFsBinder_Destroy"), get_status = game_symbol("criFsBinder_GetStatus");
    set_priority = game_symbol("criFsBinder_SetPriority"), unbind = game_symbol("criFsBinder_Unbind"), unbind_later = game_symbol("criFsBinder_UnbindAsync");
    redirect(bind_archive, bind("criFsBinder_BindCpk", bind_later, Runs::outside));
    redirect(end_binder, bind("criFsBinder_Destroy", end_of_binder, Runs::outside));
    redirect(get_status, bind("criFsBinder_GetStatus", status_of, Runs::outside));
    redirect(set_priority, bind("criFsBinder_SetPriority", set_priority_of, Runs::outside));
    redirect(unbind, bind("criFsBinder_Unbind", let_go<unbind>, Runs::outside));
    redirect(unbind_later, bind("criFsBinder_UnbindAsync", let_go<unbind_later>, Runs::outside));
    // The game thread sleeps for 10 ms until another thread has closed a file, which takes much less.
    redirect(game_symbol("criThread_Sleep"), bind("criThread_Sleep", +[](u32 ms) { sleep_ns(cpu().id ? ms * 1000000LL : 50000); }));
    watch<0>(), watch<1>(), watch<2>(), watch<3>();
}
