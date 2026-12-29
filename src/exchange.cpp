#include "exchange.h"

#include <atomic>
#include <charconv>
#include <json.hpp>

#include "faster.h"
#include "guest.h"
#include "guest_string.h"
#include "host.h"
#include "saves.h"

namespace {

u64 set_store, store_list, result_message, show_store;
std::atomic<bool> rejected;
bool refresh_rows;

// The Dark Matter Weapons banner points to the older Abyss inventory. The
// Guard Captain carries all 14 of its offers with the same IDs, plus four more.
void set_exchange_store(u64 scene, u64 store, int menu, int option) {
    static const u64 id = game_symbol("_ZNK12TownStoreMst10getStoreIdEv");
    static const u64 stores = game_symbol("_ZN16TownStoreMstList6sharedEv");
    static const u64 find = game_symbol("_ZN20SeekableMstCacheListIi12TownStoreMstE12objectForKeyERKi");
    if (store && id && stores && find && guest_call(id, store) == 900224) {
        const int captain = 900225;
        if (u64 replacement = guest_call(find, guest_call(stores), &captain)) store = replacement;
    }
    guest_call(set_store, scene, store, menu, option);
}

// The client can lose its UserMedalExchangeInfo between login and the next shop.
// Restore missing purchases in the dictionary used by both rows and quantity sliders.
void restore_stock() {
    std::string text;
    if (!read_file(active_campaign(), text)) return;
    auto save = nlohmann::json::parse(text, nullptr, false);
    auto medal = save.find("exvius_medal_exchange");
    if (medal == save.end()) return;
    auto counts = medal->find("counts");
    if (counts == medal->end() || !counts->is_object()) return;

    static const u64 shared = game_symbol("_ZN21UserMedalExchangeInfo6sharedEv");
    static const u64 get = game_symbol("_ZN21UserMedalExchangeInfo14getExchangeCntEi");
    static const u64 integer = game_symbol("_ZN4alim7Integer6createEi");
    static const u64 put = game_symbol("_ZN7cocos2d12__Dictionary9setObjectEPNS_3RefEl");
    if (!shared || !get || !integer || !put) return;
    u64 info = guest_call(shared);
    for (auto& [key, value] : counts->items()) {
        int id;
        auto end = key.data() + key.size();
        auto [p, error] = std::from_chars(key.data(), end, id);
        if (error != std::errc() || p != end || id <= 0 || !value.is_number_integer() || value <= 0 || value > INT32_MAX) continue;
        int bought = value.get<int>();
        if ((int)guest_call(get, info, id) < bought) guest_call(put, info, guest_call(integer, bought), id);
    }
}

u64 open_store(u64 scene, u64 rows) {
    restore_stock();
    return guest_call(store_list, scene, rows);
}

void trade_result(Cpu& c) {
    if (!rejected.exchange(false)) {
        guest_call(result_message);
        return;
    }
    refresh_rows = true;
    // ARM64 returns the message string in caller-provided storage.
    ((String*)c.r[8])->set("Exchange declined. Check the remaining stock and your balance.");
}

void on_visible(u64 scene) {
    rejected = false;  // discard any interrupted exchange when back at the list
    // AbstractStoreScene skips rebuilding the rows if the balance has not
    // changed. A refusal returns fresh counts without spending any currency.
    if (refresh_rows) {
        *(i32*)(scene + 0x634) = -1;  // previous balance used only for comparison
        refresh_rows = false;
    }
    guest_call(show_store, scene);
}

}

// The offline rules report the outcome before the client parses the reply.
// A parsed reply alone also includes rejected MedalExchangeRequests.
void exchange_result(std::string_view event) {
    constexpr std::string_view medal = "OP_REQUEST LiM9Had2 ";
    if (event.starts_with(medal)) rejected = event.substr(medal.size()).starts_with("rejected ");
}

void watch_exchanges() {
    set_store = game_symbol("_ZN30sgSummonCoinStoreItemListScene8setParamEP12TownStoreMstii");
    redirect(set_store, bind("setExchangeStore", set_exchange_store, Runs::outside));
    store_list = game_symbol("_ZN23MedalStoreItemListScene16getStoreItemListEP12GenericArrayIP12StoreItemMstE");
    result_message = game_symbol("_ZN16StoreCommonScene21getTradeResultMessageEP17StoreExchangeItemiii");
    show_store = known_function("_ZN18AbstractStoreScene14onSceneVisibleEv", 0x84410a8fd3692601);
    redirect(store_list, bind("getStoreItemList", open_store, Runs::outside));
    redirect(result_message, bind_raw("getTradeResultMessage", trade_result, Runs::outside));
    redirect(show_store, bind("onSceneVisible", on_visible, Runs::outside));
}
