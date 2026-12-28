// Searches in the lists of the game. It looks through a whole list each time, for every quest and every picture of a
// unit, which kept the pages with many units and Home waiting for a second and more. Here each list gets an index.
#include <mimalloc.h>

#include <algorithm>
#include <atomic>
#include <map>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

#include "faster.h"
#include "guest.h"
#include "host.h"

namespace {

std::atomic<u32> version;  // of all these lists; changes when the game reads one of them

struct Items { i64 count, room; u64* at; };  // cocos2d::__Array has a pointer to that at 0x30
i32 number_at(u64 object, int place) { return *(i32*)(object + place); }

// The rows of one list by a number in them, in their order.
struct Index {
    u32 of = 0;
    i64 count = -1;
    const void* rows = nullptr;
    std::unordered_map<i32, std::vector<u64>> by_number;
    std::mutex lock;

    template <class F> std::vector<u64> find(i32 number, i64 now_count, const void* now_rows, F each) {
        std::lock_guard l(lock);
        if (of != version || count != now_count || rows != now_rows) {
            of = version, count = now_count, rows = now_rows;
            by_number.clear();
            each([&](u64 row, i32 number) { by_number[number].push_back(row); });
        }
        auto i = by_number.find(number);
        return i == by_number.end() ? std::vector<u64>() : i->second;
    }
};

enum class List { events, groups };
template <List, int place> std::vector<u64> rows_with(u64 list, i32 number) {
    static Index index;
    auto& items = **(Items**)(list + 0x30);
    i64 count = (i32)items.count;
    return index.find(number, count, items.at, [&](auto add) {
        for (i64 i = 0; i < count; i++) add(items.at[i], number_at(items.at[i], place));
    });
}

// ---- SpDungeonCondMstList: which event an area, a dungeon, or a quest belongs to

template <int place> u64 first_event(u64 list, i32 number) {
    auto rows = rows_with<List::events, place>(list, number);
    return rows.empty() ? 0 : rows[0];
}

u64 new_array() {
    static const u64 make = game_symbol("_ZN7cocos2d7__ArrayC1Ev");
    u64 array = (u64)mi_malloc(0x38);
    guest_call(make, array);
    return array;
}
u64 filled(u64 array, const std::vector<u64>& rows) {
    static const u64 add = game_symbol("_ZN7cocos2d7__Array9addObjectEPNS_3RefE");
    for (u64 row : rows) guest_call(add, array, row);
    return array;
}

u64 events_of_dungeon(u64 list, i32 dungeon) { return filled(new_array(), rows_with<List::events, 0x2c>(list, dungeon)); }

// ---- SeasonEventGroupMstList

u64 groups_of_event(u64 list, i32 event) {
    static const u64 create = game_symbol("_ZN7cocos2d7__Array6createEv");
    u64 array = guest_call(create);
    return filled(array, rows_with<List::groups, 0x28>(list, event));
}

// ---- UnitMstList: a cocos2d::__Dictionary, whose elements know the next one

struct Element { u8 key[0x108]; u64 object; struct { u8 a[16]; u32 count; }* table; Element *before, *next; };
static_assert(offsetof(Element, next) == 0x120);

template <int place> std::vector<u64> units_with(u64 list, i32 number) {
    static Index index;
    auto* first = *(Element**)(list + 0x30);
    if (!first) return {};
    return index.find(number, first->table->count, first, [&](auto add) {
        for (auto* e = first; e; e = e->next) add(e->object, number_at(e->object, place));
    });
}

u64 units_of_series(u64 list, i32 series) {
    static const u64 autorelease = game_symbol("_ZN7cocos2d3Ref11autoreleaseEv");
    u64 array = new_array();
    guest_call(autorelease, array);
    return list ? filled(array, units_with<0xec>(list, series)) : array;
}

u64 shifted_unit(u64 list, i32 shift, i32 order) {
    static const u64 is_nvod = game_symbol("_ZN7UnitMst6isNvodEv");
    if (!list || !shift) return 0;
    for (u64 unit : units_with<0x1dc>(list, shift))
        if ((order <= 1 && guest_call(is_nvod, unit) & 1) || number_at(unit, 0x1e4) == order) return unit;
    return 0;
}

// ---- SeasonEventUtil::isSpEffectUnit: does an event of today make a unit stronger? The answers are kept.

struct Effect { bool any; i32 kinds, highest, sum; };
u64 look_up_effect;  // the original

// Which events run now. The time of the game counts seconds.
std::vector<bool> running_events() {
    static const u64 shared = game_symbol("_ZN26SeasonEventScheduleMstList6sharedEv"), time = game_symbol("_ZN11CommonUtils14getNowUnixTimeEv");
    auto& items = **(Items**)(guest_call(shared) + 0x30);
    i64 now = (i64)guest_call(time);
    std::vector<bool> r((size_t)std::max<i64>(0, (i32)items.count));
    for (size_t i = 0; i < r.size(); i++) r[i] = *(i64*)(items.at[i] + 0x50) <= now && now <= *(i64*)(items.at[i] + 0x58);
    return r;
}

bool is_new_vision(u64 unit) { return (u32)number_at(unit, 0x210) - 1 < 2; }

// SeasonEventGroupAbilityMst::isTargetUnit
bool is_target(u64 unit, i32 what, i32 number) {
    switch (what) {
    case 1: return number_at(unit, 0xec) == number;
    case 2: return number_at(unit, 0x134) == number;
    case 3: return number_at(unit, 0x80) == number;
    case 6: return *(u8*)(unit + 0x84) == number && !is_new_vision(unit);
    case 7: return number_at(unit, 0x1dc) == number;
    case 8: return std::find(*(i32**)(unit + 0x1f8), *(i32**)(unit + 0x200), number) != *(i32**)(unit + 0x200);
    case 9: return number_at(unit, 0x210) == number;
    default: return false;
    }
}

// What the running events make stronger: rows of SeasonEventGroupAbilityMstList. Outside of missions only some of them count.
struct Strengthened { u64 row; i32 group, first, first_number, second, second_number; bool both; };
std::vector<Strengthened> strengthened_by(const std::vector<bool>& running, bool in_mission) {
    static const u64 schedule = game_symbol("_ZN26SeasonEventScheduleMstList6sharedEv"), groups = game_symbol("_ZN23SeasonEventGroupMstList6sharedEv"),
                     abilities = game_symbol("_ZN30SeasonEventGroupAbilityMstList6sharedEv");
    std::unordered_set<i32> wanted;
    auto& events = **(Items**)(guest_call(schedule) + 0x30);
    u64 all_groups = guest_call(groups);
    for (size_t i = 0; i < running.size(); i++)
        if (running[i])
            for (u64 group : rows_with<List::groups, 0x28>(all_groups, number_at(events.at[i], 0x28))) wanted.insert(number_at(group, 0x24));
    std::vector<Strengthened> r;
    auto& rows = **(Items**)(guest_call(abilities) + 0x30);
    for (i64 i = 0; i < (i32)rows.count; i++) {
        u64 row = rows.at[i];
        if (wanted.count(number_at(row, 0x24)) && (in_mission || *(u8*)(row + 0x39)))
            r.push_back({row, number_at(row, 0x24), number_at(row, 0x28), number_at(row, 0x2c), number_at(row, 0x30), number_at(row, 0x34), *(bool*)(row + 0x38)});
    }
    return r;
}

bool is_named(const Strengthened& r, u64 unit, i32 level) {
    if (r.first == 5) return r.both && r.first_number == level && is_target(unit, r.second, r.second_number);
    if (r.both && r.second == 5) return r.second_number == level && is_target(unit, r.first, r.first_number);
    return is_target(unit, r.first, r.first_number) && (!r.both || is_target(unit, r.second, r.second_number));
}

// The original asks each of some 15000 rows, 10 ms for every unit. So it gets only those that name the unit.
thread_local const std::vector<Strengthened>* only;
u64 look_up_rows;  // the original of SeasonEventGroupAbilityMstList::getListWithGroupId
u64 rows_of_group(u64 list, i32 group) {
    if (!only) return guest_call(look_up_rows, list, group);
    std::vector<u64> rows;
    for (auto& r : *only)
        if (r.group == group) rows.push_back(r.row);
    return filled(new_array(), rows);
}

bool effect_of_unit(i32 unit, i32 level, i32* kinds, i32* highest, i32* sum, bool challenge) {
    auto original = [&] { return (bool)(guest_call(look_up_effect, unit, level, kinds, highest, sum, challenge) & 1); };
    if (challenge) return original();  // depends on the player, too
    static const u64 units = game_symbol("_ZN11UnitMstList6sharedEv"), find = game_symbol("_ZN7cocos2d12__Dictionary12objectForKeyEl");
    static std::map<std::pair<i32, i32>, std::unordered_map<u64, Effect>> known;
    static std::vector<bool> running;
    static std::map<bool, std::vector<Strengthened>> strengthened;  // in missions, and outside
    static double looked = -1;
    std::pair now{**(i32**)(game.base + 0x3974258), **(i32**)(game.base + 0x3974458)};  // the mission and the event
    u32 lists = version;
    static u32 of = 0;
    if (seconds() - looked > 1 || of != lists) {
        auto events = running_events();
        if (events != running || of != lists) known.clear(), strengthened.clear(), running = events;
        looked = seconds(), of = lists;
    }
    if (known.size() > 1000) known.clear();
    auto [i, first] = known[now].try_emplace((u64)unit << 32 | (u32)level);
    Effect& e = i->second;
    if (first) {
        bool in_mission = (now.first & now.second) != -1;
        auto [rows, is_new] = strengthened.try_emplace(in_mission);
        if (is_new) rows->second = strengthened_by(running, in_mission);
        u64 list = guest_call(units), u = guest_call(find, list, (i64)unit);
        if (u && is_new_vision(u)) u = shifted_unit(list, number_at(u, 0x1dc), 0);
        std::vector<Strengthened> named;
        if (u) std::copy_if(rows->second.begin(), rows->second.end(), std::back_inserter(named), [&](auto& r) { return is_named(r, u, level); });
        if (!named.empty()) {
            only = &named;
            bool any = original();
            only = nullptr;
            e = {any, *kinds, *highest, *sum};
        }
    }
    if (check_shortcuts && (original() != e.any || *kinds != e.kinds || *highest != e.highest || *sum != e.sum)) die("the effect of unit %d has changed", unit);
    *kinds = e.kinds, *highest = e.highest, *sum = e.sum;
    return e.any;
}

// Counts whenever the game begins to read one of the lists, whoever does it.
template <int> void watch(const char* begin) {
    static u64 original;
    original = game_symbol(begin);
    redirect(original, bind("onReadStarted", +[](u64 response) {
        version++;
        guest_call(original, response);
    }, Runs::outside));
}

}

std::vector<Faster> with_list_functions(std::vector<Faster> all) {
    all.insert(all.end(), {
        {"_ZN20SpDungeonCondMstList16getMstWithAreaIdEi", bind("getMstWithAreaId", first_event<0x28>), 0x3d9e54d808aeb857},
        {"_ZN20SpDungeonCondMstList19getMstWithMissionIdEi", bind("getMstWithMissionId", first_event<0x30>), 0x80352c13c264f857},
        {"_ZN20SpDungeonCondMstList23getMstListWithDungeonIdEi", bind("getMstListWithDungeonId", events_of_dungeon, Runs::outside), 0x2f30aa5ca606e54b},
        {"_ZN23SeasonEventGroupMstList24getListWithSeasonEventIdEi", bind("getListWithSeasonEventId", groups_of_event, Runs::outside), 0xce651409587ba120},
        {"_ZN11UnitMstList17getSeriesUnitListEi", bind("getSeriesUnitList", units_of_series, Runs::outside), 0xc49a7ffb09d08f52},
        {"_ZN11UnitMstList21getNeoVisionShiftUnitEii", bind("getNeoVisionShiftUnit", shifted_unit, Runs::outside), 0xcab648bf5b7d862e},
    });
    return all;
}

void watch_lists() {
    watch<0>("_ZN24SpDungeonCondMstResponse13onReadStartedEv");
    watch<1>("_ZN27SeasonEventGroupMstResponse13onReadStartedEv");
    watch<2>("_ZN34SeasonEventGroupAbilityMstResponse13onReadStartedEv");
    watch<3>("_ZN30SeasonEventScheduleMstResponse13onReadStartedEv");
    watch<4>("_ZN15UnitMstResponse13onReadStartedEv");
    look_up_effect = known_function("_ZN15SeasonEventUtil14isSpEffectUnitEiiRiS0_S0_b", 0x8341ed0f6c69dc96);
    redirect(look_up_effect, bind("isSpEffectUnit", effect_of_unit, Runs::outside));
    look_up_rows = game_symbol("_ZN30SeasonEventGroupAbilityMstList18getListWithGroupIdEi");
    redirect(look_up_rows, bind("getListWithGroupId", rows_of_group, Runs::outside));
}
