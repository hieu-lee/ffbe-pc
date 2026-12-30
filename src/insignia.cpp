// Brave Insignias pay for the last steps of abilities. The recipes of units that came from the Japanese version ask for the two
// that only that version uses: here no shop has them, only two trials, some objectives of old events and one event reward give them.
// This version has its own for the same two groups, and its other units use them. So these take the place of the others in costs, rewards and loot.
#include "insignia.h"

#include "faster.h"
#include "guest.h"
#include "guest_string.h"

namespace {

// Items are written as type:id:count.
constexpr struct { std::string_view theirs, ours; } kInsignias[] = {
    {"20:260000100:", "20:1209001294:"},  // units of other games: Joined Forces
    {"20:260000270:", "20:1209001274:"},  // units first made for the global version: Transcendent Heroes
};

bool translate(std::string_view text, std::string& to) {
    bool changed = false;
    for (auto& [theirs, ours] : kInsignias)
        for (size_t at = 0; (at = (changed ? std::string_view(to) : text).find(theirs, at)) != text.npos; at += ours.size()) {
            if (!changed) to = text, changed = true;
            to.replace(at, theirs.size(), ours);
        }
    return changed;
}

// The game shows costs and rewards from tables of its own, which it reads apart from the server.
template <int which> struct Table {
    static inline u64 parse, items;  // the originals: parseObject(row, columns) of the list, and the getter of the items of a row
    static void read(u64 list, u64 row, u64 columns) {
        guest_call(parse, list, row, columns);
        auto* text = (String*)guest_call(items, row);
        std::string changed;
        if (translate(text->view(), changed)) text->replace(changed);
    }
    static void watch(const char* parse_name, const char* items_name) {
        parse = game_symbol(parse_name), items = game_symbol(items_name);
        redirect(parse, bind(parse_name, read, Runs::outside));
    }
};

// The rewards of events come from an older kind of table, which is read column by column.
u64 read_event_reward;  // the original: bool SeasonEventRewardMstResponse::readParam(...)
u64 event_reward_column(u64 table, int row, int column, const char* name, const char* value, bool last) {
    std::string changed;
    return guest_call(read_event_reward, table, row, column, name, translate(value, changed) ? changed.c_str() : value, last);
}

}

std::string_view with_our_insignias(std::string_view row) {
    // the first columns of recipes for abilities, goals of quests and rewards of events
    if (!row.starts_with(R"({"SJ56uhz2")") && !row.starts_with(R"({"qo3PECw6")") && !row.starts_with(R"({"rYGk3Q7t")")) return row;
    static thread_local std::string changed;
    return translate(row, changed) ? changed : row;
}

void translate_loot(const std::string& asset, std::string_view& bytes, std::string& memory) {
    std::string changed;
    if (asset == "rules/content/battle/F_MONSTER_PARTS_MST.tsv" && translate(bytes, changed)) bytes = memory = std::move(changed);
}

void watch_insignias() {
#define COLUMNS "RKNSt6__ndk13mapINS2_12basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEEN8picojson5valueENS2_4lessIS9_EENS7_INS2_4pairIKS9_SB_EEEEEE"
    Table<0>::watch("_ZN18SublimationMstList11parseObjectEP14SublimationMst" COLUMNS, "_ZNK14SublimationMst15getMaterialInfoEv");
    Table<1>::watch("_ZN16ChallengeMstList11parseObjectEP12ChallengeMst" COLUMNS, "_ZNK12ChallengeMst13getRewardInfoEv");
#undef COLUMNS
    read_event_reward = game_symbol("_ZN28SeasonEventRewardMstResponse9readParamEiiPKcS1_b");
    redirect(read_event_reward, bind("SeasonEventRewardMstResponse::readParam", event_reward_column, Runs::outside));
}
