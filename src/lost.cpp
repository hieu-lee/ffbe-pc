// Objects that the game never gives back. It makes some with one reference too many, so they stay for ever with all that
// they hold: after 18 hours of battles these were 5 GB, most of all the units that it makes to work out what a companion
// can do. Here such objects are written down when they are made. Once only the reference that nobody knows of is left, and
// three pages later still, it is given back.
#include <array>
#include <atomic>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <utility>
#include <vector>

#include "faster.h"
#include "guest.h"
#include "host.h"

namespace {

std::unordered_map<u64, u32> written_down;  // on which page each was first seen with one reference, or 0
std::array<std::atomic<u16>, 4096> how_many;  // of those by a part of the address: tells at once that an object is none of them
std::mutex lock;                             // for both
std::deque<u64> lost;
u32 pages = 1;
constexpr u32 kPagesLater = 3;

std::atomic<u16>& like(u64 object) { return how_many[object >> 4 & 4095]; }
u32 references(u64 object) { return *(u32*)(object + 8); }  // of a cocos2d::Ref
void write_down(u64 object) {
    std::lock_guard l(lock);
    if (object && written_down.try_emplace(object, 0).second) like(object)++;
}

bool forget(u64 object) {  // with the lock
    bool known = written_down.erase(object);
    if (known) like(object)--;
    return known;
}

// cocos2d::Ref::~Ref(). The game has no script engine to tell about it.
void end_object(u64 object) {
    static const u64 functions = game_symbol("_ZTVN7cocos2d3RefE") + 16;
    *(u64*)object = functions;
    if (!like(object)) return;
    std::lock_guard l(lock);
    forget(object);
}

// UnitInfoBase::updatePlayerUnit(): new, then retain. The place for it gives back one of the two.
u64 update_unit;
void make_unit_of_info(u64 info) {
    guest_call(update_unit, info);
    write_down(*(u64*)(info + 0x328));
}

// BattleParty::addBattleUnit(BattleUnit*): the list of the party takes a reference. These callers keep the one of `new`.
u64 add_unit;
std::vector<std::pair<u64, u64>> forgetful;  // from, to
void add_unit_to_party(Cpu& c) {
    u64 caller = c.r[30], unit = c.r[1];
    guest_call(add_unit, c.r[0], unit);
    for (auto [from, to] : forgetful)
        if (caller >= from && caller < to) write_down(unit);
}

// BattleUnitBuff::~BattleUnitBuff(). Its two pictures got a reference from `new` and one from the buff, which now goes.
// Some have lost the other one, too, while they were shown.
u64 end_buff;
void end_buff_and_icons(u64 buff) {
    u64 icon = *(u64*)(buff + 0x78), panel_icon = *(u64*)(buff + 0x80);
    write_down(icon);
    write_down(panel_icon);
    guest_call(end_buff, buff);
}

// GameScene::setMapSubHeader: the page before a battle writes its title twice, and the first one is forgotten.
u64 set_title;
void set_title_of_page(Cpu& c) {
    u64 *title = (u64*)(c.r[0] + 0x5d0), old = *title;
    guest_run(c, set_title);  // the arguments are still in their registers
    if (old != *title) write_down(old);
}

// The page before a battle makes the picture of the companion with `new` and never gives it back.
u64 end_page;
void end_page_and_companion(u64 page) {
    static const u64 release = game_symbol("_ZN7cocos2d3Ref7releaseEv");
    if (u64 companion = std::exchange(*(u64*)(page + 0x878), 0)) guest_call(release, companion);
    guest_call(end_page, page);
}

}

void find_lost_objects() {
    u64 end = known_function("_ZN7cocos2d3RefD2Ev", 0x23be313dd2815fcf);
    if (!end) return;
    memcpy((void*)end, (void*)bind("~Ref", end_object), 8);  // two instructions: call the import, return
    // Only for functions that forget in this way: a version of the game that does no longer has another code.
    update_unit = known_function("_ZN12UnitInfoBase16updatePlayerUnitEv", 0xa3b5160c334774a0);
    redirect(update_unit, bind("updatePlayerUnit", make_unit_of_info, Runs::outside));
    struct { const char* symbol; u64 size, code; } parties[] = {{"_ZN11PlayerParty5entryEv", 0xcb0, 0x7b1563438f32a9ae}, {"_ZN11PlayerParty15fixedPartyEntryEv", 0x2fc, 0x2af90130dbd69ec9}};
    for (auto& party : parties)
        if (u64 from = known_function(party.symbol, party.code)) forgetful.push_back({from, from + party.size});
    add_unit = game_symbol("_ZN11BattleParty13addBattleUnitEP10BattleUnit");
    redirect(add_unit, bind_raw("addBattleUnit", add_unit_to_party, Runs::outside));
    end_buff = known_function("_ZN14BattleUnitBuffD2Ev", 0xd138436daef931e6);
    redirect(end_buff, bind("~BattleUnitBuff", end_buff_and_icons, Runs::outside));
    set_title = known_function("_ZN9GameScene15setMapSubHeaderENSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEffiibb", 0xe7da0579d10ae969);
    redirect(set_title, bind_raw("setMapSubHeader", set_title_of_page, Runs::outside));
    end_page = known_function("_ZN20ReadyForMissionSceneD2Ev", 0x62dd1a9cfb753cf6);
    redirect(end_page, bind("~ReadyForMissionScene", end_page_and_companion, Runs::outside));
}

// Between two frames.
void give_back_lost_objects(u64 scene) {
    static u64 last;
    if (scene != last) {
        last = scene, pages++;
        std::lock_guard l(lock);
        for (auto& [object, alone] : written_down) {
            if (references(object) != 1) alone = 0;
            else if (!alone) alone = pages;
            else if (pages - alone == kPagesLater) lost.push_back(object);
        }
    }
    static const u64 release = game_symbol("_ZN7cocos2d3Ref7releaseEv");
    for (double end = seconds() + 0.001; !lost.empty() && seconds() < end;) {
        u64 object = lost.front();
        lost.pop_front();
        bool still = [&] { std::lock_guard l(lock); return written_down.contains(object) && references(object) == 1 && forget(object); }();
        if (still) guest_call(release, object);
    }
}
