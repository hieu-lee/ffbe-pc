// The lists of the pictures in a large one (.plist), which each page reads again. The game takes them apart as XML and
// makes a dictionary of dictionaries, which took a tenth of the time to open a page. Here the last dictionaries are kept.
#include <mimalloc.h>

#include <list>
#include <utility>

#include "faster.h"
#include "guest.h"
#include "host.h"

namespace {

struct Node {  // of std::unordered_map<std::string, cocos2d::Value> in the game
    Node* next;
    u64 hash, key[3], value[2];
};
struct Dictionary { void* places; u64 room; Node* first; u64 count; float most; };
static_assert(offsetof(Node, value) == 0x28 && sizeof(Dictionary) == 40);

struct Kept {
    u64 key;
    size_t size;  // of the text
    Dictionary* all;
};
constexpr size_t kMostText = 3 << 20;  // the dictionaries take some three times as much

void free_dictionary(Dictionary* d) {
    static const u64 end_value = game_symbol("_ZN7cocos2d5ValueD1Ev"), end_string = game_symbol("_ZNSt6__ndk112basic_stringIcNS_11char_traitsIcEENS_9allocatorIcEEED1Ev");
    for (Node *n = d->first, *next; n; n = next) {
        next = n->next;
        guest_call(end_value, n->value);
        guest_call(end_string, n->key);
        mi_free(n);
    }
    mi_free(d->places);
    mi_free(d);
}

// SpriteFrameCache::addSpriteFramesWithFileContent(const std::string& text, Texture2D*)
void add_sprites(Cpu& c) {
    static const u64 files = game_symbol("_ZN7cocos2d9FileUtils11getInstanceEv"), add = game_symbol(
        "_ZN7cocos2d16SpriteFrameCache29addSpriteFramesWithDictionaryERNSt6__ndk113unordered_mapINS1_12basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEENS_5ValueENS1_4hashIS8_EENS1_8equal_toIS8_EENS6_INS1_4pairIKS8_S9_EEEEEEPNS_9Texture2DE");
    static std::list<Kept> kept;  // the last used one first
    static size_t used;
    u64 cache = c.r[0], picture = c.r[2];
    std::string text = string_at((void*)c.r[1]);
    u64 key = hash(text.data(), text.size(), 3);
    auto i = std::find_if(kept.begin(), kept.end(), [&](auto& k) { return k.key == key && k.size == text.size(); });
    if (i != kept.end()) kept.splice(kept.begin(), kept, i);
    else {
        auto* all = (Dictionary*)mi_zalloc(sizeof(Dictionary));
        u64 reader = guest_call(files);
        c.r[0] = reader, c.r[1] = (u64)text.c_str(), c.r[2] = text.size(), c.r[8] = (u64)all;
        guest_run(c, ((u64*)*(u64*)reader)[0xc8 / 8]);  // getValueMapFromData
        kept.push_front({key, text.size(), all});
        for (used += text.size(); used > kMostText && kept.size() > 1; kept.pop_back()) used -= kept.back().size, free_dictionary(kept.back().all);
    }
    guest_call(add, cache, kept.front().all, picture);
}

}

void keep_sprite_lists() {
    redirect(known_function("_ZN7cocos2d16SpriteFrameCache30addSpriteFramesWithFileContentERKNSt6__ndk112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEEPNS_9Texture2DE", 0xf95273df46c651cd),
             bind_raw("addSpriteFramesWithFileContent", add_sprites, Runs::outside));
}
