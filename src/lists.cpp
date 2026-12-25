// Searches in the lists of the game. It looks through a whole list each time, for every quest and every picture of a
// unit, which kept the pages with many units and Home waiting for a second and more. Here each list gets an index.
#include <mimalloc.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <tuple>
#include <unordered_map>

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

bool effect_of_unit(i32 unit, i32 level, i32* kinds, i32* highest, i32* sum, bool challenge) {
    auto original = [&] { return (bool)(guest_call(look_up_effect, unit, level, kinds, highest, sum, challenge) & 1); };
    if (challenge) return original();  // depends on the player, too
    static std::unordered_map<u64, Effect> known;
    static std::vector<bool> running;
    static std::tuple<u32, i32, i32> place;
    static double looked = -1;
    std::tuple now{version.load(), **(i32**)(game.base + 0x3974258), **(i32**)(game.base + 0x3974458)};  // the mission and the event
    if (now != place) known.clear(), place = now;
    if (seconds() - looked > 1) {
        auto events = running_events();
        if (events != running) known.clear(), running = events;
        looked = seconds();
    }
    auto [i, first] = known.try_emplace((u64)unit << 32 | (u32)level);
    Effect& e = i->second;
    if (first) e = {original(), *kinds, *highest, *sum};
    else if (check_shortcuts && (original() != e.any || *kinds != e.kinds || *highest != e.highest || *sum != e.sum)) die("the effect of unit %d has changed", unit);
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
}
