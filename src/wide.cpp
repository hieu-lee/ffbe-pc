#include "wide.h"

#include <windows.h>

#include <mimalloc.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <string>
#include <unordered_map>
#include <vector>

#include "app.h"
#include "faster.h"
#include "guest.h"
#include "guest_string.h"
#include "host.h"
#include "zip.h"

bool wide_screen;
std::wstring wide_folder;
static constexpr float kWidth = 1280, kHeight = 720;

bool wide_file(const std::string& name, std::string& out) {
    if (!wide_folder.empty()) return read_file(wide_folder + L"\\" + wide(name), out);
    static const std::string_view archive = [] {
        HRSRC r = FindResourceW(nullptr, L"WIDE", RT_RCDATA);
        return std::string_view((const char*)LockResource(LoadResource(nullptr, r)), SizeofResource(nullptr, r));
    }();
    static const auto entries = zip_directory(archive);
    auto i = entries.find(name);
    if (i == entries.end()) return false;
    std::string_view packed = zip_packed(archive, i->second);
    if (i->second.method) return inflate_raw(packed, out, i->second.size);
    out = packed;
    return true;
}

// The page of memory whose address this instruction puts into a register.
static u64 page_at(const u32* adrp) {
    i64 pages = (i64)((u64)(*adrp >> 5 & 0x7ffff) << 45) >> 43 | (*adrp >> 29 & 3);
    return ((u64)adrp & ~0xfffull) + (u64)pages * 4096;
}

// The offline project measures an upright picture and fits the things that it added into that. A wide one it does not measure, and
// leaves them out. So it gets measures here: those of this picture, or for lists those of a phone, as our tables do. Its row of places
// on Home gets next to nothing: arrange_home puts that into ours, and it would else take the touches of the bar below.
struct Measures { double width, height; };
static struct { Measures *screen, *page; } measured;
static constexpr Measures kPicture = {1280, 720}, kPhone = {640, 1136}, kNothing = {1, 2};
static void find_measures() {
    auto* code = (const u32*)moved_function(0x427080c, 0x540003ac1e212000, 0x84, 0x3f9c3ad4f0ad00a8);  // it writes them down when a picture is upright
    if (!code) return logf("the measures of the added part are not found: menus of seasons and places of Home are missing");
    auto address = [](const u32* at) { return page_at(at) + (at[1] >> 10 & 0xfff); };  // adrp and add
    // The function writes the screen to the first pair and the page of a phone to the second. The third, right behind that, is the page
    // as it is shown now: a copy of the screen, which others make, and what the added part goes by.
    measured = {(Measures*)address(code + 5), (Measures*)address(code + 26) + 1};
    *measured.screen = *measured.page = kPicture;
}

// These functions get other measures while they run.
struct Measured { u64 function; Measures screen, page; };
static Measured with_measures[6];
template <int which> static void run_measured(Cpu& c) {
    auto& m = with_measures[which];
    if (!measured.screen) return (void)guest_run(c, m.function);
    Measures screen = std::exchange(*measured.screen, m.screen), page = std::exchange(*measured.page, m.page);
    guest_run(c, m.function);
    *measured.screen = screen, *measured.page = page;
}
template <int which> static void measure_for(const char* name, Measures screen, Measures page) {
    with_measures[which] = {game_symbol(name), screen, page};
    redirect(with_measures[which].function, bind_raw(name, run_measured<which>, Runs::outside));
}

// Where two things are that the offline project puts between those of a page: it draws them there and looks for touches there.
struct Placed { double x, y, width, height; u8 valid; };  // from the middle
static void place_menu(Cpu& c) {  // of seasons, or for exchanges also of rewards
    auto* menus = (const u8*)c.r[0];
    bool two = menus[0x41], fragments = menus[0x44], vortex = menus[0x40];
    *(Placed*)c.r[8] = two ? Placed{c.r[1] & 1 ? 1178. : 972., 126, 188, 37, 1} : fragments ? Placed{560, 108, 188, 37, 1} : vortex ? Placed{1088, 78, 150, 30, 1} : Placed{1166, 204, 196, 37, 1};
}
static void place_refresh_button(Cpu& c) { *(Placed*)c.r[8] = {1193, 113, 141, 47, 1}; }  // Refresh Stock of a shop
static void place_battle_buttons(Cpu& c) {  // beside the units instead of over them
    struct Box { double x, y, width, height; };
    auto* old = (const Box*)c.r[0];
    struct { double start, scale; Box automatic, repeat, reload, menu, speed; } placed = {
        0, old->width > 0 ? 102 / old->width : 1, {974, 507, 102, 80}, {1076, 507, 102, 80}, {1178, 507, 102, 80}, {1108, 611, 166, 100}, {974, 621, 102, 80}};
    memcpy((void*)c.r[8], &placed, sizeof placed);
}
static void replace_moved(const char* name, void (*f)(Cpu&), u64 place, u64 starts_with, size_t size, u64 code) {
    if (u64 at = moved_function(place, starts_with, size, code)) memcpy((void*)at, (void*)bind_raw(name, f), 8);  // two instructions: call it, return
    else logf("the added part has another %s", name);
}

static u64 choose_resolution;  // AppDelegate::initResolution of the last official version
static void wide_resolution(u64 app) {
    guest_call(choose_resolution, app);
    u64 view = *(u64*)(guest_call(game_symbol("_ZN7cocos2d8Director11getInstanceEv")) + 0x110);
    guest_call(game.base + 0x2aadf70, view, 2, kWidth, kHeight);  // GLView::setDesignResolutionSize of the last official version: later ones know upright pictures only
    u64 state = guest_call(game_symbol("_ZN9UserState6sharedEv"));
    *(i32*)(state + 0x198) = 3;
    float rect[] = {0, 0, kWidth, kHeight};
    memcpy((void*)(state + 0x19c), rect, sizeof rect);
    find_measures();
}

// ---- things on the screen (cocos2d::Node and what the game derives from it)

static std::string class_name(u64 object) {
    const char* name = *(const char**)(*(u64*)(*(u64*)object - 8) + 8);
    while (*name >= '0' && *name <= '9') name++;
    return name;
}

// Its class and those that it comes from, by their type information; of several bases only the first.
static std::vector<std::string> class_names(u64 object) {
    static const u64 single = game_symbol("_ZTVN10__cxxabiv120__si_class_type_infoE") + 16, several = game_symbol("_ZTVN10__cxxabiv121__vmi_class_type_infoE") + 16;
    std::vector<std::string> names;
    for (u64 type = *(u64*)(*(u64*)object - 8);;) {
        const char* name = *(const char**)(type + 8);
        while (*name >= '0' && *name <= '9') name++;
        names.push_back(name);
        if (*(u64*)type != single && *(u64*)type != several) return names;
        type = *(u64*)(type + (*(u64*)type == single ? 16 : 24));
    }
}

static u64 director() { return *(u64*)(game.base + 0x3efd320); }
static std::vector<u64> open_scenes() { return {*(u64**)(director() + 0x178), *(u64**)(director() + 0x180)}; }  // the one in front is the last

// The place of a virtual function in the tables of all classes that have it.
static u64 slot_of(const char* table, const char* name) {
    u64 *t = (u64*)game_symbol(table) + 2, function = game_symbol(name);
    for (u64 i = 0; i < 400; i++)
        if (t[i] == function) return i;
    die("The game has no virtual function %s", name);
}
template <class... A> static u64 call_slot(u64 object, u64 slot, A... args) { return guest_call(((u64*)*(u64*)object)[slot], object, args...); }

static void scale(u64 node, float x, float y) {
    static u64 slot = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node8setScaleEff");
    call_slot(node, slot, x, y);
}
static void rotate(u64 node, float degrees) {
    static u64 slot = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node11setRotationEf");
    call_slot(node, slot, degrees);
}
struct Size { float width, height; };
struct Point { float x, y; };
static Size size_of(u64 node) { return *(Size*)(node + 0x80); }

// The cloth behind all pages is upright. It has no up and down, so it lies on its side here.
static void lay_ground(u64 scene, i32 kind) {
    guest_call(game.base + 0x1e8596c, scene, kind);  // GameScene::setBaseLayer of the last official version
    u64 ground = *(u64*)(scene + 0x4b8);
    if (!ground) return;
    Size s = size_of(ground);
    float k = std::max(kWidth / s.height, kHeight / s.width);
    rotate(ground, 90);
    scale(ground, k, k);
}

// The line with an ornament at both ends, above and below each page, is as wide as an upright page.
static u64 make_sprite;  // LayoutUtils::createGameSpriteBySpriteFrameName(name, layer, x, y, z)
static u64 make_wider_sprite(void* name, i32 layer, float x, float y, i32 z) {
    if (string_at(name) != "header_DecoFrame.png") return guest_call(make_sprite, name, layer, x, y, z);
    static const float ends[] = {80, 2, 480, 30};
    return guest_call(game_symbol("_ZN11LayoutUtils39createGameScale9SpriteBySpriteFrameNameERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKN7cocos2d4RectEiffffiRKNS9_4Vec2E"),
                      name, ends, layer, z, game_symbol("_ZN7cocos2d4Vec215ANCHOR_TOP_LEFTE"), x, y, kWidth, 34.0f);
}

// The large buttons of the hub pages are drawn with ends that leave no middle, so they only had the size of their picture.
static u64 make_frame;  // GameScale9Sprite::createWithSpriteFrameName(name, middle)
static u64 make_wider_frame(void* name, const float* middle) {
    static const float medium[] = {24, 40, 102, 46}, large[] = {30, 50, 140, 70};
    std::string s = string_at(name);
    if (s == "commonR_btnSquare-M.png") middle = medium;
    if (s == "commonR_btnSquare-L.png") middle = large;
    return guest_call(make_frame, name, middle);
}

// The stars of a unit stand on the lower edge of its picture, and below them its level. In a larger picture only the level gets larger,
// so it would lie on the stars.
struct Picture { float x, y, width, height; };
static Picture above_level(Picture p) {
    if (p.height > 200) p.y -= 14;
    return p;
}
static u64 make_stars, make_ex_stars;  // UnitUI::setThumUnitRarity(layer, order, picture, most, stars, kind), setThumNvExLv(unit, layer, order, picture, level, most, scale)
static void make_stars_above_level(u64 ui, i32 layer, i32 order, const Picture* p, i32 most, i32 stars, i32 kind) {
    Picture higher = above_level(*p);
    guest_call(make_stars, ui, layer, order, &higher, most, stars, kind);
}
static void make_ex_stars_above_level(u64 ui, u64 unit, i32 layer, i32 order, const Picture* p, i32 level, i32 most, float size) {
    Picture higher = above_level(*p);
    guest_call(make_ex_stars, ui, unit, layer, order, &higher, level, most, size);
}

// An instruction in the official part of the library, which is the same in every version.
static void patch(u64 address, u32 old, u32 now) {
    u32& at = *(u32*)(game.base + address);
    if (at != old) die("The game library is not the known one at %llx", (unsigned long long)address);
    at = now;
}

// ---- painted scenes
//
// The scenes behind battles and Home are upright. wings_NAME holds what a wide picture shows on both sides of one: the left part and
// the right part beside each other. They were painted to go on from the middle, and each has a strip that lies over it.

struct Image {  // cocos2d::Image, see png.cpp
    u8 before[0x28];
    u8* data;
    i64 size;
    i32 width, height;
};
static constexpr int kStrip = 80;
static constexpr int kWingsFrom = 168;  // the row of the scene that the wings begin at; a battle shows none above it, and those below them only under its panels

// The part of a scene that is painted: some have black margins.
static std::pair<int, int> painted(const Image& image, int step) {
    auto dark = [&](int x) {
        i64 sum = 0;
        for (int y = image.height / 4; y < image.height; y += 4) {
            const u8* p = image.data + ((i64)y * image.width + x) * step;
            sum += p[0] + p[1] + p[2];
        }
        return sum < image.height / 4 * 3 * 3 / 2;
    };
    // Some have a bright line at the edge of the margin.
    auto margin = [&](bool right) {
        int last = 0;
        for (int i = 0, found = 0; i < image.width / 3; i++)
            if (dark(right ? image.width - 1 - i : i) && ++found * 10 >= (i + 1) * 9) last = i + 1;
        return last;
    };
    int from = margin(false), after = margin(true);
    if (from == image.width / 3 || after == image.width / 3 || (!from && !after)) return {0, image.width};  // a dark scene, or no margins
    return {from + 2, image.width - after - 2};
}

static std::vector<u8> decode_webp(const std::string& file, int& width, int& height) {
    alignas(16) u8 room[0x400] = {};
    auto& image = *(Image*)room;
    guest_call(game_symbol("_ZN7cocos2d5ImageC1Ev"), room);
    std::vector<u8> r;
    if (guest_call(game_symbol("_ZN7cocos2d5Image16initWithWebpDataEPKhl"), room, file.data(), file.size()) & 1) {
        width = image.width, height = image.height;
        if (image.size == (i64)width * height * 3) r.assign(image.data, image.data + image.size);
    }
    guest_call(game_symbol("_ZN7cocos2d5ImageD1Ev"), room);
    return r;
}

static void widen_scene(Image& image, const std::string& name) {
    int step = (int)(image.size / ((i64)image.width * image.height));
    if (step != 3 && step != 4) return;
    auto [from, to] = painted(image, step);
    int middle = to - from, side = ((int)kWidth - middle + 1) / 2, wing_width = 0, wing_height = 0;
    std::vector<u8> wings;
    std::string file;
    if (wide_file("wings_" + name.substr(0, name.rfind('.')) + ".webp", file)) wings = decode_webp(file, wing_width, wing_height);
    if (!wings.empty()) side = wing_width / 2 - kStrip;
    else if (side <= 0) return;
    int width = middle + 2 * side;
    auto* out = (u8*)mi_malloc((size_t)width * (size_t)image.height * (size_t)step);
    for (int y = 0; y < image.height; y++) {
        const u8* row = image.data + (i64)y * image.width * step;
        u8* to_row = out + (i64)y * width * step;
        memcpy(to_row + side * step, row + from * step, (size_t)(middle * step));
        for (int x = 0; x < width; x++) {
            bool left = x < width / 2;
            int beside = left ? side - x : x - (side + middle) + 1;  // how far from the middle; 1 is the first point
            u8* p = to_row + x * step;
            if (!wings.empty()) {
                if (beside <= -kStrip) continue;
                const u8* w = &wings[(size_t)(((i64)std::clamp(y - (wing_height == image.height ? 0 : kWingsFrom), 0, wing_height - 1) * wing_width + (left ? x : wing_width - width + x)) * 3)];
                int part = std::min(kStrip, beside + kStrip);
                for (int k = 0; k < 3; k++) p[k] = (u8)((p[k] * (kStrip - part) + w[k] * part) / kStrip);
            } else if (beside > 0) {  // no wings: the mirrored scene, darker to the outside
                int at = left ? from + beside - 1 : to - beside;
                const u8* q = row + std::clamp(at, 0, image.width - 1) * step;
                for (int k = 0; k < 3; k++) p[k] = (u8)(q[k] * (side * 5 - beside * 4) / (side * 5));
            }
            if (step == 4 && beside > 0) p[3] = 255;
        }
    }
    guest_free(image.data);
    image.data = out;
    image.size = (i64)width * image.height * step;
    image.width = width;
}

static u64 read_image;  // Image::initWithImageData(data, size, name)
static void read_wide_image(Cpu& c) {
    auto* image = (Image*)c.r[0];
    u64 path = c.r[3], from = c.r[30] - game.base;
    bool good = guest_call(read_image, image, c.r[1], c.r[2], path) & 1;
    // Most callers leave out the name.
    if (good && (from == 0x1f0ef08 || from == 0x2aaf148)) {
        std::string name = string_at(from == 0x1f0ef08 ? (u8*)path : (u8*)image + 0x158);  // out of an archive, or a file of its own
        name.erase(0, name.rfind('/') + 1);
        if (((name.starts_with("battle_bg_") || name.starts_with("sg_battle_bg_") || name == "rankingbattle_bg.jpg") && name.ends_with(".jpg")) || (name.starts_with("region_map_") && image->width == 640) || (name == "christmas.png" && image->width == 960)) widen_scene(*image, name);
    }
    c.r[0] = good;
}

// ---- layouts
//
// The game places nearly everything by tables: layout/unit/layout_unitTop_640x1136.csv and so on, with a line
// "x,y,width,height,font size,name,picture" for each thing. layouts.txt says how these change:
//
//     [unit/layout_unitTop@]            @ stands for _640x1136; * and ? for any letters; A|B for either
//     party_bg_offset  320 90 . .       new x, y, width, height and font size: a number, . for the same as before,
//     btn_*            +640 +-300       +12 or +-12 to add, x1.5 to multiply; what is missing stays, too
//     >=600 *          +640 +-400       only what is at y = 600 or below; <600 only what is above
//     btn_old          -                takes the thing out of sight
//     full                              first as for a page without rules (put_in_middle), but in the whole width
//     upright                           stays as it is, because the code places the rest; find_view brings such a window to the middle
//     small                             first as a column in the middle that gets smaller until it fits: a page made for the whole height
//
// The rules of a table count one after the other, each on what the one before gave.
//
//     map 92002_2.png 92002_2 at  370 417  930 417          a map of an event that was painted anew, as map_92002_2.webp, and where its
//                                                           places are now, in their order
//     map dungeon_95701_1.png 95701 box  192 768 288 202    what is written on the original there is at the bottom of the new one, too
//
// Every page is spread over some of the 186 layers of the game, which can be moved:
//
//     {UnitTopScene}                    the class of the page, or several: {A|B|*C}
//                                       (a page without rules has those of the class that it comes from)
//     12  640 -20                       layer 12: moves by 640, -20
//
//     cut 4 640 [left]                  show a strip 640 wide in layer 4, optionally setting its left edge
//     columns 5 -8 180 [640 [168]]            a list with rows of 180, the first 8 above its first frame: every second one goes beside the one
//                                       before, 640 to the right; -180 for rows of up to 180; the areas for the list in the table must be as
//                                       high as both columns together; what is above the rows goes to the middle.
//                                       An optional touch height anchors rows whose portraits can extend above their frames.
//     move 19  1310 530 120 84  -354 88  things that the code puts there: what has its middle in 1310, 530, 120 x 84 moves by -354, 88
//     fit 7 700 596 [720]               what is wider than 700 (and up to 720) becomes 596 wide: the code made it as wide as the screen
//     shorten 7 440                     layer 7 scrolls less far by 440: what was below other things was moved beside them
//     hide 1 600                        parts of the animations in layer 1 that are at least 600 wide are not to be seen
//     base 3                            the numbers of layers are for a page that begins at layer 3; the same page may begin elsewhere
//                                       (100 to 107, the bars and the ribbon, are always the same)
//     alone                             what we added to the page below it is not to be seen
//
// and get more things: `KIND LAYER ORDER ... X Y WIDTH HEIGHT`, where ORDER is the place among the things of the layer. With a + before
// the layer they are there only together with other things of it.
//
//     picture 1 1 FILE 0 0 1280 720 [SX SY SWIDTH SHEIGHT [STRENGTH [COLOUR]]]   a picture, or a part of it; wide/NAME is one of ours
//     piece 2 0 NAME.png 10 10 48 48                           a picture out of the sheets of the game
//     frame 2 0 NAME.png 20 12 400 24 37 12 1160 48            the same, with ends that keep their size: 20, 12, 400 x 24 is the middle
//     fill 2 0 0 459 1280 261 000B22 80                        a colour, 0 to 255 strong
//     fade 2 0 0 398 1280 238 000B22 0 245                     the same, from above to below

struct Change { char kind = '.'; float number = 0; };  // . the same, = new, + added, x multiplied
struct Rule { std::string name; char side = 0; float y = 0; bool away = false; Change changes[5]; };
struct Table { std::string name; std::vector<Rule> rules; };
struct LayerRule { int layer; float x, y; };
struct Extra { std::string kind, name; int layer, order; bool together; float at[4], part[4]; u32 colour; int above, below; };
struct Columns { int layer; float top, row, width = 640; bool uneven = false; float anchor_height = 0; bool banners = false, framed = false; };
struct Fit { int layer; float wider, width, most = 1e6f; };
struct Cut { int layer; float width, left; };
struct Hide { int layer; float wider; };
struct Shorten { int layer; float by; };
struct Move { int layer; float x, y, width, height, right, down; };
struct EventMap { std::string name, painting; std::vector<Point> places; std::vector<Picture> boxes; };
struct Page { std::string name; std::vector<LayerRule> layers; std::vector<Extra> extras; std::vector<Columns> columns; std::vector<Move> moves; std::vector<Fit> fits; std::vector<Shorten> shortens; std::vector<Hide> hides; std::vector<Cut> cuts; bool alone = false; int base = -1; };

static bool like(const char* pattern, const char* text) {  // capitals or not: the game itself does not care
    for (; *pattern; pattern++, text++) {
        if (*pattern == '*') {
            do if (like(pattern + 1, text)) return true;
            while (*text++);
            return false;
        }
        if (!*text || (*pattern != '?' && tolower((u8)*pattern) != tolower((u8)*text))) return false;
    }
    return !*text;
}

static bool like_one(const std::string& patterns, const std::string& text) {  // A|B|C
    for (size_t at = 0; at <= patterns.size();) {
        size_t end = std::min(patterns.find('|', at), patterns.size());
        if (like(patterns.substr(at, end - at).c_str(), text.c_str())) return true;
        at = end + 1;
    }
    return false;
}

static std::vector<std::string> words_of(const std::string& line) {
    std::vector<std::string> r;
    for (size_t at = 0; (at = line.find_first_not_of(" \t\r", at)) != line.npos && line[at] != '#';) {
        size_t end = std::min(line.find_first_of(" \t\r", at), line.size());
        r.push_back(line.substr(at, end - at));
        at = end;
    }
    return r;
}

static std::vector<Table> tables;
static std::vector<Page> pages;
static std::vector<EventMap> event_maps;
static const EventMap* event_map(const std::string& name) {
    auto i = std::find_if(event_maps.begin(), event_maps.end(), [&](const EventMap& m) { return m.name == name; });
    return i == event_maps.end() ? nullptr : &*i;
}

static u32 rules_read;  // how often

static void read_rules(const std::string& text) {
    bool page = false;
    tables.clear(), pages.clear(), event_maps.clear(), rules_read++;
    for (const std::string& line : lines_of(text)) {
        std::vector<std::string> w = words_of(line);
        if (w.empty()) continue;
        if (w[0] == "map" && w.size() > 2) {
            EventMap map{w[1], w[2], {}, {}};
            size_t i = 3;
            auto numbers = [&](const char* what) {
                std::vector<float> r;
                if (i < w.size() && w[i] == what)
                    for (i++; i < w.size() && isdigit((u8)w[i][0]); i++) r.push_back((float)atof(w[i].c_str()));
                return r;
            };
            std::vector<float> at = numbers("at"), box = numbers("box");
            if (i < w.size() || at.size() % 2 || box.size() % 4) die("layouts: %s", line.c_str());
            for (size_t k = 0; k < at.size(); k += 2) map.places.push_back({at[k], at[k + 1]});
            for (size_t k = 0; k < box.size(); k += 4) map.boxes.push_back({box[k], box[k + 1], box[k + 2], box[k + 3]});
            event_maps.push_back(map);
            continue;
        }
        if (w[0][0] == '{') pages.push_back({w[0].substr(1, w[0].size() - 2), {}});
        if (w[0][0] == '{' || w[0][0] == '[') page = w[0][0] == '{';
        if (page) {
            if (w[0][0] == '{') continue;
            auto number = [&](size_t i) { return i < w.size() ? (float)atof(w[i].c_str()) : 0.0f; };
            if (w[0] == "columns") {
                Columns c{(int)number(1), number(2), number(3)};
                if (w.size() > 4) c.width = number(4);
                c.anchor_height = number(5);
                if (c.row < 0) c.row = -c.row, c.uneven = true;
                if (c.row < 1) die("layouts: %s", line.c_str());
                pages.back().columns.push_back(c);
                continue;
            }
            if (w[0] == "base") { pages.back().base = (int)number(1); continue; }
            if (w[0] == "alone") { pages.back().alone = true; continue; }
            if (w[0] == "cut") { pages.back().cuts.push_back({(int)number(1), number(2), w.size() > 3 ? number(3) : -1.0f}); continue; }
            if (w[0] == "hide") { pages.back().hides.push_back({(int)number(1), number(2)}); continue; }
            if (w[0] == "shorten") { pages.back().shortens.push_back({(int)number(1), number(2)}); continue; }
            if (w[0] == "fit") { pages.back().fits.push_back({(int)number(1), number(2), number(3), w.size() > 4 ? number(4) : 1e6f}); continue; }
            if (w[0] == "move") {
                pages.back().moves.push_back({(int)number(1), number(2), number(3), number(4), number(5), number(6), number(7)});
                continue;
            }
            if (!isdigit((u8)w[0][0])) {
                if (w.size() < 7) die("layouts: %s", line.c_str());
                Extra e{w[0], "", atoi(w[1].c_str()), atoi(w[2].c_str()), w[1][0] == '+', {}, {}, 0xffffff, 255, 255};
                size_t i = 3;
                if (e.kind != "fill" && e.kind != "fade") e.name = w[i++];
                if (e.kind == "frame") for (float& x : e.part) x = number(i++);
                for (float& x : e.at) x = number(i++);
                if (e.kind == "picture") for (float& x : e.part) x = number(i++);
                if (e.name.empty()) {
                    e.colour = (u32)strtoul(i < w.size() ? w[i].c_str() : "", nullptr, 16);
                    e.above = e.below = (int)number(i + 1);
                    if (e.kind == "fade") e.below = (int)number(i + 2);
                } else {
                    if (i < w.size()) e.above = e.below = (int)number(i);
                    if (i + 1 < w.size()) e.colour = (u32)strtoul(w[i + 1].c_str(), nullptr, 16);
                }
                pages.back().extras.push_back(e);
                continue;
            }
            pages.back().layers.push_back({atoi(w[0].c_str()), number(1), number(2)});
            continue;
        }
        if (w[0][0] == '[') {
            tables.push_back({w[0].substr(1, w[0].size() - 2), {}});
            continue;
        }
        Rule rule;
        size_t i = 0;
        if (w[0].starts_with(">=") || w[0][0] == '<') {
            rule.side = w[0][0];
            rule.y = (float)atof(w[0].c_str() + (rule.side == '>' ? 2 : 1));
            i++;
        }
        if (i >= w.size() || tables.empty()) die("layouts: %s", line.c_str());
        rule.name = w[i++];
        for (int k = 0; i < w.size() && k < 5; i++, k++) {
            if (w[i] == ".") continue;
            if (w[i] == "-") { rule.away = true; break; }
            bool sign = w[i][0] == '+' || w[i][0] == 'x';
            rule.changes[k] = {sign ? w[i][0] : '=', (float)atof(w[i].c_str() + sign)};
        }
        tables.back().rules.push_back(rule);
    }
}

static void load_tables() {
    std::string text;
    if (!wide_file("layouts.txt", text)) die("layouts.txt is missing");
    read_rules(text);
}

// A page without rules of its own becomes a column in the middle. What is at the top or the bottom of an upright page stays there,
// and a list between them gets shorter; a window without a list moves to the middle of the screen as it is. A page
// with the word `small` for its table gets smaller as a whole.
static constexpr float kTall = 1136, kHead = 250, kFoot = 860, kUp = 64;
static constexpr float kWays = 960, kWaysHere = 606;  // below are the ways to other pages, there and here
static bool placed = false;  // whether a table read since the last page has rules
static float shrink = 1;     // of the pages with `small`: the least of the tables read since the last page
struct Row { std::vector<std::string> fields; float v[5]; };
static bool is_list(const Row& r) {
    const std::string& n = r.fields[5];
    bool area = n.find("scrl") != n.npos || n.find("scroll") != n.npos || n.find("clip") != n.npos || n.find("list_area") != n.npos;
    return area && r.v[3] > 300;
}
static bool is_ribbon(const Row& r) {
    const std::string& n = r.fields[5];
    return r.v[1] < kHead && (n.find("ubheader") != n.npos || n.find("ubHeader") != n.npos || n.find("sub_header") != n.npos);
}

// A page that is too tall. Its rows are placed so that they are where they belong once everything is smaller (wide_view).
static void shrink_to_fit(std::vector<Row>& rows) {
    float top = kTall, bottom = 0;
    for (const Row& r : rows)  // many tables have a sample of 80 x 80 at 1056 that is not to be seen
        if (r.v[2] > 1 && r.v[3] > 1 && r.v[3] < 900 && r.v[1] >= 90 && !is_ribbon(r) && !(r.v[1] == 1056 && r.v[2] == 80)) top = std::min(top, r.v[1]), bottom = std::max(bottom, r.v[1] + r.v[3]);
    float first = 150, last = bottom > kWays + 15 ? kHeight - 8 : kWaysHere;
    float k = std::min(1.0f, (last - first) / (bottom - top));
    if (bool own_ribbon = top < kHead - 30; own_ribbon || k < 0.67f) first = 66, k = std::min(1.0f, (last - first) / (bottom - top));  // beside the ribbon
    k = std::max(k, 0.6f);
    shrink = std::min(shrink, k);
    for (Row& r : rows) {
        float* v = r.v;
        if (is_ribbon(r)) { v[1] -= kUp; continue; }
        bool bar = v[0] <= 0 && v[0] > -10 && v[2] >= 630 && v[3] > 0 && v[3] <= 100 && !r.fields[6].empty();
        v[1] = kHeight / 2 + (first + (v[1] - top) * k - kHeight / 2) / k;
        if (bar) v[0] = kWidth / 2 * (1 - 1 / k), v[2] = kWidth / k;
        else v[0] += (kWidth - 640) / 2;
    }
}

static void put_in_middle(std::vector<Row>& rows, bool full) {
    // A window with a frame moves in one piece, also when it holds a list.
    bool above = open_scenes().size() > 1;  // opened on top of another page
    bool window = std::any_of(rows.begin(), rows.end(), [above](const Row& r) {
        const std::string& n = r.fields[5];
        return n.find("window_corner") != n.npos || n.starts_with("btn_close") || (above && n.find("window") != n.npos && r.v[3] > 400);
    });
    bool list = !window && std::any_of(rows.begin(), rows.end(), is_list);
    if (!list && above) window = true;
    float up = (kTall - kHeight) / 2, top = kTall, bottom = 0;
    for (const Row& r : rows)
        if (r.v[2] > 1 && r.v[3] > 1 && r.v[3] < 900 && (window || !(r.v[1] < kHead && r.v[3] < 120))) top = std::min(top, r.v[1]), bottom = std::max(bottom, r.v[1] + r.v[3]);
    if (window && bottom - top > kHeight - 16) {
        up = (top + bottom - kHeight) / 2;  // it gets smaller later (find_view)
    } else {
        if (bottom - up > kHeight - 8) up = bottom - kHeight + 8;
        if (top - up < 8 && top < bottom) up = top - 8;
        if (!window) up = std::min(up, std::max(top - 150, bottom - kHeight + 8));  // below the ribbon, if there is room
    }
    float down = bottom > kWays + 15 ? kTall - kHeight : kWays - kWaysHere;
    float foot = kFoot;
    for (const Row& r : rows)
        if (list && is_list(r)) foot = std::min(foot, r.v[1] + r.v[3] - 70);
    for (Row& r : rows) {
        float *v = r.v, y = v[1];
        bool whole = v[0] <= 0 && v[0] > -10 && v[2] >= 630;
        if (!window && is_ribbon(r)) {
            v[1] = y - kUp;  // the ribbon with Back is at the left of every page
            continue;
        }
        if (list && is_list(r)) {
            float end = std::max(y + v[3] - down, y - kUp + 60);
            v[1] = y < kHead + 200 ? y - kUp : y - down / 2;
            v[3] = std::max(60.0f, end - v[1]);
        } else if (!window && y < kHead && (list || y < 200)) v[1] = y - kUp;
        else if (list && y >= foot) v[1] = y - down;
        else v[1] = y - (list ? kUp : up);
        if (whole && !window && ((v[3] > 0 && v[3] <= 100 && !r.fields[6].empty()) || (full && is_list(r)))) v[0] = 0, v[2] = kWidth;  // a bar, a line, a list
        else if (!full) v[0] += (kWidth - 640) / 2;
        else if (v[0] > 600 && v[2] < 20) v[0] += kWidth - 640;  // the bar of a list
        else if (y < kHead && v[0] > 200) v[0] += kWidth - 640;
        else if (y >= kFoot) v[0] += v[0] > 320 ? kWidth - 640 : (kWidth - 640) / 2;
    }
}

// The table `name` as it is in a wide picture.
static std::string widen(std::string name, const std::string& text) {
    if (name.starts_with("layout/")) name.erase(0, 7);
    if (name.ends_with(".csv")) name.resize(name.size() - 4);
    if (name.ends_with("_640x1136")) name.replace(name.size() - 9, 9, "@");
    std::vector<const Rule*> rules;
    bool full = false, small = false;
    for (auto& t : tables)
        if (like_one(t.name, name))
            for (auto& r : t.rules) {
                if (r.name == "full") full = true;
                else if (r.name == "small") small = true;
                else if (r.name == "upright") return text;
                else rules.push_back(&r);
            }
    if (log_level <= 2) logf("layout %s: %zu rules", name.c_str(), rules.size());
    bool own = !rules.empty() || small, column = full || (!own && name.ends_with("@"));
    placed |= own && name.find('/') != name.npos && !name.starts_with("header/") && !name.starts_with("footer/");
    if (!own && !column) return text;
    std::vector<Row> rows;
    std::string rest;
    for (std::string line : lines_of(text)) {
        if (line.ends_with('\r')) line.pop_back();
        Row r;
        for (size_t at = 0; at <= line.size();) {
            size_t end = std::min(line.find(',', at), line.size());
            r.fields.push_back(line.substr(at, end - at));
            at = end + 1;
        }
        if (r.fields.size() < 6) { rest += line + "\n"; continue; }
        if (r.fields.size() < 7) r.fields.push_back("");
        for (size_t k = 0; k < 5; k++) r.v[k] = (float)atof(r.fields[k].c_str());
        rows.push_back(std::move(r));
    }
    if (small) shrink_to_fit(rows);
    else if (column) put_in_middle(rows, full);
    std::string out;
    for (Row& row : rows) {
        float* v = row.v;
        for (const Rule* r : rules) {
            if (!like(r->name.c_str(), row.fields[5].c_str()) || (r->side == '>' && v[1] < r->y) || (r->side == '<' && v[1] >= r->y)) continue;
            if (r->away) v[1] = -3000;
            for (int k = 0; k < 5; k++) {
                auto [kind, number] = r->changes[k];
                if (kind == '=') v[k] = number;
                if (kind == '+') v[k] += number;
                if (kind == 'x') v[k] *= number;
            }
        }
        for (size_t k = 0; k < row.fields.size(); k++) {
            char b[32];
            snprintf(b, sizeof b, "%g", k < 5 ? v[k] : 0);
            out += (k ? "," : "") + (k < 5 ? std::string(b) : row.fields[k]);
        }
        out += "\n";
    }
    if (log_level <= 2) logf("%s", out.c_str());
    return out + rest;
}

static u64 split_csv;  // CommonUtils::getCsvList(unsigned char*, unsigned long)
static void split_layout(Cpu& c) {
    // CriFileLoader::loadCsvList, which reads the layouts, has the name of the file in x21 at this call.
    if (c.r[30] != game.base + 0x1ef282c) { guest_call(split_csv, c.r[0], c.r[1]); return; }
    std::string text = widen(string_at((void*)c.r[21]), std::string((char*)c.r[0], c.r[1]));
    guest_call(split_csv, text.data(), text.size());
}

// ---- more things on a page

struct GuestString {  // for one call
    alignas(8) u8 room[24];
    explicit GuestString(std::string_view s) { set_string(room, s); }
    ~GuestString() { if (room[0] & 1) mi_free(*(void**)(room + 16)); }
};

static constexpr int kLayers = 186;
static u64 game_layer() {  // GameLayer::shared
    static const u64 shared = game_symbol("_ZN9GameLayer6sharedEv");
    return guest_call(shared);
}
static u64* all_layers() { return *(u64**)(*(u64*)(*(u64*)(game_layer() + 0x28) + 0x30) + 0x10); }
static u64 layer_of(int layer) { return layer >= 0 && layer < kLayers ? all_layers()[layer] : 0; }
static u64 texture_of(std::string name) {
    if (size_t colon = name.find(':'); colon != name.npos) {  // the archive that it is in
        guest_call(game_symbol("_ZN8CriUtils12groupBindCpkEPKcb"), name.substr(0, colon).c_str(), 0);
        name.erase(0, colon + 1);
    }
    GuestString s(name);
    if (name.starts_with("wide/")) return guest_call(game_symbol("_ZN7cocos2d12TextureCache8addImageERKNSt6__ndk112basic_stringIcNS1_11char_traitsIcEENS1_9allocatorIcEEEE"),
                                                     guest_call(game_symbol("_ZN7cocos2d12TextureCache11getInstanceEv")), s.room);
    return guest_call(game.base + 0x1f39248, guest_call(game.base + 0x1f38ef8), s.room);  // the files of the game
}
static u64 top_left() { return game_symbol("_ZN7cocos2d4Vec215ANCHOR_TOP_LEFTE"); }

static void resize(u64 sprite, float width, float height) { guest_call(((u64*)*(u64*)sprite)[0x6d8 / 8], sprite, width, height); }
static void paint(u64 sprite, u32 colour, int strong) {
    static u64 tint = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node8setColorERKNS_7Color3BE");
    static u64 opacity = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node10setOpacityEh");
    u8 rgb[] = {(u8)(colour >> 16), (u8)(colour >> 8), (u8)colour};
    call_slot(sprite, tint, rgb);
    call_slot(sprite, opacity, strong);
    guest_call(game_symbol("_ZN10GameSprite17setDefaultOpacityEi"), sprite, strong);  // so far it goes when a page comes in
}

static u64 add_picture(const std::string& name, int layer, int order, const float* at, const float* part) {
    u64 texture = texture_of(name);
    if (!texture) { logf("no picture %s", name.c_str()); return 0; }
    float all[4];
    if (!part || !part[2]) {
        Size s = *(Size*)(texture + 0x3c);
        all[0] = all[1] = 0, all[2] = s.width, all[3] = s.height;
        part = all;
    }
    u64 sprite = guest_call(game_symbol("_ZN11LayoutUtils23createGameSpriteByImageEPN7cocos2d9Texture2DERKNS0_4RectEiffiRKNS0_4Vec2E"), texture, part, layer, order, top_left(), at[0], at[1]);
    if (sprite) resize(sprite, at[2], at[3]);
    return sprite;
}

static std::vector<u64> add_extra(const Extra& e, int layer) {
    std::vector<u64> r;
    if (e.kind == "picture") r.push_back(add_picture(e.name, layer, e.order, e.at, e.part));
    else if (e.kind == "fill") r.push_back(add_picture("wide/white.png", layer, e.order, e.at, nullptr));
    else if (e.kind == "fade") {
        r.push_back(add_picture("wide/fade.png", layer, e.order, e.at, nullptr));  // grows to below
        if (r[0] && e.above > e.below) guest_call(game_symbol("_ZN7cocos2d6Sprite11setFlippedYEb"), r[0], 1);
        if (int least = std::min(e.above, e.below)) {
            r.push_back(add_picture("wide/white.png", layer, e.order, e.at, nullptr));
            if (r[1]) paint(r[1], e.colour, least);
        }
        if (r[0]) paint(r[0], e.colour, std::abs(e.above - e.below));
        return r;
    } else {
        GuestString name(e.name);
        if (e.kind == "piece") r.push_back(guest_call(game_symbol("_ZN11LayoutUtils33createGameSpriteBySpriteFrameNameERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEiffffi"),
                                                      name.room, layer, e.order, e.at[0], e.at[1], e.at[2], e.at[3]));
        else r.push_back(guest_call(game_symbol("_ZN11LayoutUtils39createGameScale9SpriteBySpriteFrameNameERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKN7cocos2d4RectEiffffiRKNS9_4Vec2E"),
                                    name.room, e.part, layer, e.order, top_left(), e.at[0], e.at[1], e.at[2], e.at[3]));
        return r;
    }
    if (r[0]) paint(r[0], e.colour, e.above);
    return r;
}

// A new thing of the game can get the address of one that is gone. So those that we made or moved have this in the place for data of
// the user of cocos2d (the game leaves it empty for all that we touch).
static constexpr u64 kOurs = 0x57494445;
static u64& note_of(u64 node) { return *(u64*)(node + 0x1c8); }
static bool is_ours(u64 node) { return note_of(node) >> 32 == kOurs; }
static void make_ours(u64 node) {
    static u32 number;
    if (!note_of(node)) note_of(node) = kOurs << 32 | ++number;  // another one with this address has another number
}

static std::pair<u64*, u64*> children_of(u64 node) { return {*(u64**)(node + 0x178), *(u64**)(node + 0x180)}; }

static Point& position_of(u64 node) { return *(Point*)(node + 0x50); }
static float scale_of(u64 node) { return *(float*)(node + 0x44); }
static void place(u64 node, float x, float y) {
    static u64 slot = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node11setPositionERKNS_4Vec2E");
    Point p{x, y};
    if (position_of(node).x != x || position_of(node).y != y) call_slot(node, slot, &p);
}
static void show(u64 node, bool on) {
    static u64 slot = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node10setVisibleEb");
    if ((*(u8*)(node + 0x1f9) == 1) != on) call_slot(node, slot, on ? 1 : 0);
}
static void fade(u64 node, int opacity) {
    static u64 slot = slot_of("_ZTVN7cocos2d4NodeE", "_ZN7cocos2d4Node10setOpacityEh");
    if (*(u8*)(node + 0x218) != opacity) call_slot(node, slot, opacity);
}

static bool is_leaving(u64 scene) { return *(u64*)(scene + 0x3a8) || *(u8*)(scene + 0x37a); }  // everything fades, and the game waits until it has

struct Made { u64 node, note; int most; };  // most: how strong it may be
struct Added {
    u64 scene = 0;
    int layer = 0;
    std::vector<Made> nodes;
    std::vector<Made> there() const {  // those that are still in the layer
        auto [from, to] = children_of(layer_of(layer));
        std::vector<Made> r;
        for (const Made& m : nodes)
            if (std::find(from, to, m.node) != to && note_of(m.node) == m.note) r.push_back(m);
        return r;
    }
    bool keep() const {  // false when something is gone
        std::vector<Made> all = there();
        for (auto [node, note, most] : all) {
            if (*(u8*)(node + 0x218) > most) fade(node, most);  // the fades of the game go further
            show(node, true);
        }
        return !all.empty() && all.size() == nodes.size();
    }
};
static std::unordered_map<const void*, Added> added;  // by what they are for: an Extra, or a picture of a map

// While a page fades in, the game has a list of the things that shall not get their full strength, by address, and it never takes one off.
// Whatever gets the address of one that is gone would then never be done, and the page would answer nothing. So ours stay out of it.
static u64 list_faint;  // GameLayer::setTransParentNodeList(layer)
static void list_faint_things(u64 layers, i32 number) {
    std::vector<Made> ours;
    for (auto& [what, a] : added)
        if (a.layer == number)
            for (Made m : a.there()) m.most = *(u8*)(m.node + 0x218), ours.push_back(m), fade(m.node, 255);
    guest_call(list_faint, layers, number);
    for (Made m : ours) fade(m.node, m.most);
}
static void add_own(Added& a, u64 node) {
    if (!node) return;
    u64 list = *(u64*)(*(u64*)(game_layer() + 0x30) + 0x30);
    for (int i = 0; i < *(i32*)list; i++) {  // what had this address before
        u64 entry = (*(u64**)(list + 16))[i];
        if (*(u64*)(entry + 0x28) == node) *(u64*)(entry + 0x28) = 0;
    }
    make_ours(node);
    a.nodes.push_back({node, note_of(node), *(u8*)(node + 0x218)});
}

// The next page may wait until the layers that it needs are empty.
static void remove_added(const std::vector<u64>& scenes) {
    std::erase_if(added, [&](auto& a) {
        if (std::find(scenes.begin(), scenes.end(), a.second.scene) != scenes.end()) return false;
        for (const Made& m : a.second.there()) guest_call(game_symbol("_ZN7cocos2d4Node16removeFromParentEv"), m.node);
        return true;
    });
}

// The game empties a layer when it has another use for it. So the things are made again whenever they are not there.
template <class At> static void add_extras(u64 scene, const Page& page, At at) {
    bool leaving = is_leaving(scene);
    if (page.alone)
        for (auto& [what, a] : added)
            if (a.scene != scene)
                for (const Made& m : a.there()) show(m.node, false);
    for (const Extra& e : page.extras) {
        int number = at(e.layer);
        u64 layer = layer_of(number);
        if (!layer) continue;
        if (auto a = added.find(&e); a != added.end()) {
            if (a->second.keep()) continue;
            added.erase(a);
        }
        auto [from, to] = children_of(layer);
        if (leaving || (e.together && from == to)) continue;
        Added& a = added[&e] = {scene, number, {}};
        for (u64 node : add_extra(e, number)) add_own(a, node);
    }
}

// The file of a sprite's picture.
static std::string picture_of(u64 sprite) {
    u64 texture = *(u64*)(sprite + 0x368);
    u64 cache = *(u64*)(director() + 0x118);
    for (u64 n = *(u64*)(cache + 0x158); n; n = *(u64*)n)
        if (*(u64*)(n + 0x28) == texture) return string_at((void*)(n + 0x10));
    return "";
}

// ---- windows and pages that are too tall
//
// Their layers are smaller, and elsewhere, while the scene is drawn. In between everything is as the game knows it, and touches are brought
// there. A page has its size from its table (`small`). For a window on top of a page we look at what it shows: a part of the windows
// is placed by tables that count from the corner of an upright screen, or by the code. Not so when its tables have rules.

struct View {
    float k = 1;
    Point by{};  // to the right and down
    bool plain() const { return k == 1 && by.x == 0 && by.y == 0; }
    Point there(Point p) const { return {kWidth / 2 + (p.x - kWidth / 2) * k + by.x, kHeight / 2 + (p.y - kHeight / 2) * k + by.y}; }
    Point back(Point p) const { return {kWidth / 2 + (p.x - kWidth / 2 - by.x) / k, kHeight / 2 + (p.y - kHeight / 2 - by.y) / k}; }
};
static std::unordered_map<std::string, View> views;  // by the class of the page
static View view;                                    // of the page that is open
static std::vector<int> page_layers;                 // those that belong to it

struct Kept { u64 node; Point at; float across, up; };
static std::vector<Kept> before_view;
static std::vector<std::pair<float*, std::array<float, 4>>> clips_before_view;

static void change(u64 node, Point to, float k) {
    before_view.push_back({node, position_of(node), scale_of(node), *(float*)(node + 0x48)});
    place(node, to.x, to.y);
    scale(node, before_view.back().across * k, before_view.back().up * k);
}

static Point middle_of(u64 node, Point p) {  // counted from above
    Point anchor = *(Point*)(node + 0x78);
    Size s = size_of(node);
    return {p.x + (0.5f - anchor.x) * s.width * scale_of(node), kHeight - p.y - (0.5f - anchor.y) * s.height * *(float*)(node + 0x48)};
}

// MapDrawManager moves the terrain, scenery and actors together. Keep the dialogue
// and screen effects at native size. Very small maps get equal margins instead of a deep crop.
static View story_map;
static View story_framing() {
    u64 manager = game.base + 0x3a6ebf0;  // MapManager::shared
    if (!*(u64*)(manager + 0x2578)) return {};  // MapDrawManager::isStartEvent
    // Some maps are padded with transparent map_obj_basic tiles. Measure
    // the painted floor, which can change partway through the same event.
    u64 floor = layer_of(2);
    float left = kWidth, right = 0;
    int painted = 0;
    for (auto [batch, end] = children_of(floor); batch < end; batch++) {
        auto [tile, last] = children_of(*batch);
        if (tile == last || class_name(*tile) != "GameSprite" || !picture_of(*tile).starts_with("mapchip_")) continue;
        for (; tile < last; tile++) {
            float x = middle_of(*tile, position_of(*tile)).x + position_of(floor).x;
            float half = size_of(*tile).width / 2;
            left = std::min(left, x - half);
            right = std::max(right, x + half);
            ++painted;
        }
    }
    float width = right - left;
    // Ignore sparse decoration and maps that already cover the viewport.
    if (width <= 0 || width >= kWidth || painted * 58 < 12 * width) return {};
    float k = width >= 20 * 58 ? kWidth / width : 1;
    return {k, {(kWidth - left - right) * k / 2, 0}};
}

static View card_view;
// Current Parameters begins at y=300. Fit the 489-point field above it, anchored at the top.
static constexpr float kBuffScale = 300.0f / 489;
static constexpr View kBuffField{kBuffScale, {0, (kBuffScale - 1) * kHeight / 2}};
static int buff_base;
static constexpr auto kAbilityWindow = "UnitEnhanceAblityClassUpScene";
static int covered_ability;
static bool choosing_target, mission_leader, summon_detail;
static void change_layer(u64 layer, View v) {
    Point p = position_of(layer);
    change(layer, {p.x * v.k + v.by.x, p.y * v.k - v.by.y}, v.k);  // it gets smaller around its middle
    auto* clip = (float*)(layer + 0x4a4);
    if (clip[2] >= kWidth && clip[3] >= kHeight) return;
    clips_before_view.push_back({clip, {clip[0], clip[1], clip[2], clip[3]}});
    Point corner = v.there({clip[0], kHeight - clip[1]});
    clip[0] = corner.x, clip[1] = kHeight - corner.y, clip[2] *= v.k, clip[3] *= v.k;
}

void wide_view(bool on) {
    static std::vector<u64> hidden_auras;
    if (!on) {
        for (u64 aura : hidden_auras) show(aura, true);
        hidden_auras.clear();
        for (; !before_view.empty(); before_view.pop_back()) {
            Kept& k = before_view.back();
            place(k.node, k.at.x, k.at.y);
            scale(k.node, k.across, k.up);
        }
        for (; !clips_before_view.empty(); clips_before_view.pop_back()) memcpy(clips_before_view.back().first, clips_before_view.back().second.data(), 16);
        return;
    }
    if (!before_view.empty()) return;
    if (buff_base) {
        u64 field = layer_of(buff_base + 1);
        // Bishamon draws at absolute battle coordinates even under a scaled parent.
        // Omit those particles during inspection, keeping each unit's status icons.
        static const u64 particles = game_symbol("_ZTV12BishamonData") + 16;
        for (auto [c, end] = children_of(field); c < end; c++) {
            if (*(u64*)*c != particles || !*(u8*)(*c + 0x1f9)) continue;
            hidden_auras.push_back(*c);
            show(*c, false);
        }
        change_layer(field, kBuffField);
        change_layer(layer_of(buff_base + 2), kBuffField);  // selected unit marker
    }
    if (!story_map.plain()) {
        for (int number : {2, 3, 5, 7, 9, 11, 12, 14, 15, 17, 18, 20, 21})
            change_layer(layer_of(number), story_map);
    }
    if (summon_detail) {
        // Step-Up art is centred at (640, 330) between the title ribbon and the cost button.
        for (auto [c, end] = children_of(layer_of(3)); c < end; c++) {
            float height = size_of(*c).height * *(float*)(*c + 0x48);
            if (height <= 240 || class_name(*c) != "GameSprite") continue;
            Point p = position_of(*c), centre = middle_of(*c, p);
            if (std::abs(centre.x - 640) > 1 || std::abs(centre.y - 330) > 1) continue;
            float k = 240 / height;
            change(*c, {centre.x + (p.x - centre.x) * k, kHeight - centre.y + (p.y - kHeight + centre.y) * k}, k);
        }
    }
    if (mission_leader) change_layer(layer_of(5), {1, {0, -45}});
    if (choosing_target) {
        // Only Back belongs to both the command list and target selection.
        for (auto [c, end] = children_of(layer_of(30)); c < end; c++) {
            float x = middle_of(*c, position_of(*c)).x;
            if (x < 486 || x > 664) change(*c, {-2000, 0}, 1);
        }
    }
    if (!card_view.plain()) {
        change_layer(layer_of(4), card_view);
        change_layer(layer_of(12), card_view);  // the music title scrolls on its own layer
    }
    // The materials and skill dialogs can cover the ability tree. Keep its
    // own scale and position underneath them while the top dialog takes input.
    if (covered_ability) {
        auto i = views.find(kAbilityWindow);
        if (i != views.end())
            for (int offset = 3; offset <= 6; offset++) change_layer(layer_of(covered_ability + offset), i->second);
    }
    if (view.plain()) return;
    for (int number : page_layers) {
        u64 layer = layer_of(number);
        if (!layer) continue;
        for (auto [from, to] = children_of(layer); from < to; from++) {  // what darkens the whole screen still does
            Size s = size_of(*from);
            if (s.width * scale_of(*from) <= kWidth - 10 || s.height * *(float*)(*from + 0x48) <= kHeight - 10) continue;
            Point p = position_of(*from), q = view.back({p.x, kHeight - p.y});
            change(*from, {q.x, kHeight - q.y}, 1 / view.k);
        }
        change_layer(layer, view);
    }
}

struct Box {  // counted from above
    float left = 1e6f, top = 1e6f, right = -1e6f, bottom = -1e6f;
    bool empty() const { return right <= left || bottom <= top; }
    void add(const Box& b) { left = std::min(left, b.left), top = std::min(top, b.top), right = std::max(right, b.right), bottom = std::max(bottom, b.bottom); }
    bool operator==(const Box&) const = default;
};

// What a node and those in it show, without what lies over the whole screen and what waits far outside.
static void add_shown(u64 node, Point corner, Point k, const Box& clip, Box& all) {
    if (*(u8*)(node + 0x1f9) != 1 || *(u8*)(node + 0x218) < 8) return;
    Point p = position_of(node), anchor = *(Point*)(node + 0x78);
    Size s = size_of(node);
    Point own = {k.x * scale_of(node), k.y * *(float*)(node + 0x48)};
    corner = {corner.x + p.x * k.x - anchor.x * s.width * own.x, corner.y + p.y * k.y - anchor.y * s.height * own.y};
    float width = std::abs(s.width * own.x), height = std::abs(s.height * own.y);
    std::string kind = class_name(node);
    bool picture = kind == "StringLabel" || (kind.find("Sprite") != kind.npos && kind.find("Batch") == kind.npos && kind.find("Button") == kind.npos);
    if (picture && width > 2 && height > 2 && width < 1000) {
        Box b = {std::max(corner.x, clip.left), std::max(kHeight - corner.y - height, clip.top), std::min(corner.x + width, clip.right), std::min(kHeight - corner.y, clip.bottom)};
        if (!b.empty() && b.right > 0 && b.left < kWidth && b.bottom > -400 && b.top < kHeight + 400) all.add(b);
    }
    for (auto [from, to] = children_of(node); from < to; from++) add_shown(*from, corner, own, clip, all);
}

static View view_for(const Box& b) {
    View v;
    if (b.empty()) return v;
    if (b.left > -20 && b.right < 660 && b.right - b.left > 400) v.by.x = (kWidth - b.left - b.right) / 2;  // made for an upright screen
    if (b.top >= -6 && b.bottom <= kHeight + 6) return v;
    v.k = std::min(1.0f, (kHeight - 16) / (b.bottom - b.top));
    float top = v.there({0, b.top}).y, bottom = v.there({0, b.bottom}).y;
    v.by.y = std::max(8 - top, 0.0f) + std::min(kHeight - 8 - bottom, 0.0f);
    v.by.x *= v.k;
    return v;
}

// Which layers belong to the page: those where the page below it had nothing, or next to nothing.
static void find_view(const std::string& name, const std::vector<u64>& scenes) {
    static std::unordered_map<u64, std::array<int, kLayers>> used;  // how many things a page has in each layer
    static std::string last;
    static Box seen, settled;
    static int still;  // for how many frames
    if (scenes.empty()) return;
    bool above = scenes.size() > 1;
    static std::unordered_map<std::string, bool> ruled;  // pages that are where their tables say; these are read only once
    if (!above && shrink < 1) views[name] = {shrink, {}};
    // These windows keep their upright geometry even when they load a ruled subtable.
    if (above && placed && name != "VisionCardDetailScene" && name != kAbilityWindow && name != "UnitClassUpConversionConfirmResultScene") ruled[name] = true;
    shrink = 1, placed = false;
    if (!above) used.clear();
    std::array<int, kLayers> now{}, below{};
    if (above) below = used[scenes[scenes.size() - 2]];
    page_layers.clear();
    u64* layers = all_layers();
    for (int layer = 2; layer < kLayers - 1; layer++) {
        auto [from, to] = children_of(layers[layer]);
        now[(size_t)layer] = (int)(to - from);
        static constexpr int kFrame[] = {100, 101, 103, 104, 106};  // lines, ribbon, shade, bars
        if (from != to && to - from > below[(size_t)layer] * 2 && std::find(std::begin(kFrame), std::end(kFrame), layer) == std::end(kFrame)) page_layers.push_back(layer);
    }
    used[scenes.back()] = now;
    // The windows that sort and filter share tables with rules, which only the first of them reads. The others are in their
    // place, too: their choices outside of the screen must not shrink them.
    auto sorts = [&] {
        auto names = class_names(scenes.back());
        return std::find(names.begin(), names.end(), "SortFilterSettingScene") != names.end();
    };
    if (above && !ruled.count(name) && !name.starts_with("Battle") && !sorts()) {
        Box box;
        for (int number : page_layers) {
            u64 layer = layers[number];
            auto* c = (const float*)(layer + 0x4a4);
            Box clip = {c[0], kHeight - c[1] - c[3], c[0] + c[2], kHeight - c[1]};
            if (c[2] >= kWidth && c[3] >= kHeight) clip = {-1e5f, -1e5f, 1e5f, 1e5f};
            Point at = position_of(layer);
            for (auto [from, to] = children_of(layer); from < to; from++) add_shown(*from, at, {1, 1}, clip, box);
        }
        if (last != name) settled = {}, seen = {};
        still = box == seen ? still + 1 : 0, seen = box;
        if (still == 3) settled.add(box), views[name] = view_for(settled);  // it has come in
        else if (!views.count(name) && !box.empty()) views[name] = view_for(box);
    }
    last = name;
    auto i = views.find(name);
    view = i == views.end() ? View{} : i->second;
}

// ---- Home
//
// The offline project turns the seven places to go to around in a band; only three can be seen at a time. Here they stand beside each
// other, below the party. Which is which tells the name of its picture.

static constexpr const char* kPlaces[] = {"craft", "espers", "arena", "world", "vortex", "expedition", "equipment"};
static constexpr int kVisionCard = std::size(kPlaces), kCardMusic = kVisionCard + 1, kFirstUnitTag = 23;
static constexpr int kPlaceTags[] = {0, 0, 1, 0, 13, 0, 6, 14, 15};  // for HomeScene::touchEnded
static constexpr float kFirst = 112, kStep = 176, kFloor = 607;

static struct {
    u64 scene = 0;
    bool row = false;
    u64 shown[7] = {};
    struct Moved { Point from, to; float from_scale, to_scale; };  // what the game wanted, and what became of it
    std::unordered_map<u64, Moved> moved;
    u64 pressed = 0;  // the button that the next question about a touch is for
} home;

static float place_size(int i) { return i == 3 ? 0.8f : 0.672f; }

static void find_places(u64 layer) {
    for (u64& n : home.shown) n = 0;
    auto [from, to] = children_of(layer);
    for (u64* c = from; c < to; c++) {
        if (class_name(*c) != "N7cocos2d4NodeE") continue;
        auto [a, b] = children_of(*c);
        for (; a < b; a++) {
            if (class_name(*a) != "N7cocos2d6SpriteE") continue;
            std::string name = picture_of(*a);
            size_t at = name.find("/sd/home/");
            if (at == name.npos) continue;
            for (int i = 0; i < 7; i++)
                if (name.find(kPlaces[i], at) != name.npos) home.shown[i] = *c, make_ours(*c);
            break;
        }
    }
    home.row = std::all_of(std::begin(home.shown), std::end(home.shown), [](u64 n) { return n != 0; });
    if (static bool said; !home.row && !said) said = true, logf("Home has not all of the seven places");
}

// Puts a node somewhere else in each frame, though the game may move it only now and then.
static void move_from(u64 node, Point to, float scale_to) {
    if (!is_ours(node)) home.moved.erase(node), make_ours(node);
    auto& m = home.moved[node];
    Point now = position_of(node);
    if (now.x != m.to.x || now.y != m.to.y || scale_of(node) != m.to_scale) m.from = now, m.from_scale = scale_of(node);
    m.to = to, m.to_scale = scale_to;
    place(node, to.x, to.y);
    if (scale_of(node) != scale_to) scale(node, scale_to, scale_to);
}

// The courtyard of December is shown whole. The offline project puts lights on it.
static void show_whole_scene() {
    auto [from, to] = children_of(layer_of(2));
    for (u64* c = from; c < to; c++) {
        if (class_name(*c) != "GameSprite") continue;
        Size all = *(Size*)(*(u64*)(*c + 0x368) + 0x3c), now = size_of(*c);
        if (now.width == all.width || all.width <= kWidth || !picture_of(*c).ends_with("/christmas.png")) continue;
        float rect[] = {0, 0, all.width, all.height}, k = std::max(kWidth / all.width, kHeight / all.height);
        guest_call(game_symbol("_ZN7cocos2d6Sprite14setTextureRectERKNS_4RectE"), *c, rect);
        auto [a, b] = children_of(*c);
        for (; a < b; a++) place(*a, position_of(*a).x + (all.width - now.width) / 2, position_of(*a).y);
        scale(*c, k, k);
        Point anchor = *(Point*)(*c + 0x78);
        place(*c, kWidth / 2 + (anchor.x - 0.5f) * all.width * k, kHeight + (anchor.y - 1) * all.height * k);
    }
}

// How often Equipment Enhancement can be done today stands on the plate below its picture (piece 14 in layouts.txt).
static void put_count_on_plate() {
    auto middle = [](u64 node) { return middle_of(node, position_of(node)); };
    auto [from, to] = children_of(layer_of(14));
    u64* plate = std::find_if(from, to, [](u64 n) { return class_name(n) == "GameSprite"; });
    if (plate == to) return;
    for (u64* c = from; c < to; c++) {
        if (class_name(*c) != "N7cocos2d15SpriteBatchNodeE") continue;
        auto [first, last] = children_of(*c);
        if (first == last || std::abs(middle(*first).y) > 1000) continue;  // a hidden count is far away
        Point a = middle(*first), b = middle(last[-1]), at = middle(*plate);
        place(*c, at.x - (a.x + b.x) / 2, a.y - at.y);
    }
}

static void arrange_home(u64 scene) {
    u64 layer = layer_of(13);
    if (home.scene != scene) home = {}, home.scene = scene;
    show_whole_scene();
    auto [from, to] = children_of(layer);
    if (from == to) return;
    bool here = home.shown[0] && std::all_of(std::begin(home.shown), std::end(home.shown), [&](u64 n) { return std::find(from, to, n) != to && is_ours(n); });
    if (!here) home = {}, home.scene = scene, find_places(layer);
    if (!home.row) return;
    put_count_on_plate();
    // A displayed card and its music control fit between the shortcuts and the row.
    // Keep the empty diamond at its original size.
    card_view = {};
    for (auto [c, end] = children_of(layer_of(4)); c < end; c++) {
        if (*(int*)(*c + 0x1a0) != kPlaceTags[kVisionCard]) continue;
        if (size_of(*c).height > 200) card_view = {0.6f, {-180, -34}};
        break;
    }
    bool leaving = is_leaving(scene);
    for (int i = 0; i < 7; i++) {
        float k = place_size(i);
        move_from(home.shown[i], {kFirst + kStep * (float)i - 172 * k, kHeight - kFloor}, k);
        show(home.shown[i], true);
        if (!leaving) fade(home.shown[i], 255);
    }
    auto arena = home.moved[home.shown[2]];
    for (u64* c = from; c < to; c++) {
        std::string kind = class_name(*c);
        if (kind == "N7cocos2d6SpriteE" || kind == "TouchObject" || kind == "SpriteButton") show(*c, false);  // the band and its old controls
        if (kind != "GameSprite") continue;
        Size s = size_of(*c);
        if (s.width > 300 && s.height > 200) { show(*c, false); continue; }  // the old pictures behind the new ones
        // The energy of the arena: a plate and ten lights, placed on its picture.
        auto old = home.moved.find(*c);
        Point now = position_of(*c);
        bool fresh = old == home.moved.end() || !is_ours(*c) || now.x != old->second.to.x || now.y != old->second.to.y;
        Point p = fresh ? now : old->second.from;
        float k = arena.from_scale ? arena.to_scale / arena.from_scale : 1, size = fresh ? scale_of(*c) : old->second.from_scale;
        move_from(*c, {arena.to.x + (p.x - arena.from.x) * k, arena.to.y + (p.y - arena.from.y) * k}, size * k);
        if (!leaving) fade(*c, 255);
    }
}

static void open_place(int i) {
    u64 scene = home.scene;
    if (!(guest_call(game_symbol("_ZN9GameScene13isTouchEnableEv"), scene) & 1)) return;
    if (i == 5) {
        u64 next = guest_call(game_symbol("_Znwm"), 0x600), ask = guest_call(game_symbol("_Znwm"), 0x30);
        guest_call(game_symbol("_ZN18sgExpdConnectSceneC1Ev"), next);
        guest_call(game_symbol("_ZN22sgExpdQuestInfoRequestC1Ev"), ask);
        guest_call(game_symbol("_ZN18sgExpdConnectScene8setParamEP11RequestDatai"), next, ask, 920000);
        guest_call(game_symbol("_ZN9GameScene15changeStepSceneEPS_b"), scene, next, 0);
    } else if (i < 2) guest_call(game_symbol("_ZN9GameScene22changeSceneWithSceneIDEi"), scene, i ? 1100 : 1000);
    else {
        static u64 buttons[std::size(kPlaceTags)];  // it asks what the finger is on for its tag
        if (!buttons[i]) {
            buttons[i] = guest_call(game_symbol("_ZN7cocos2d4Node6createEv"));
            guest_call(game_symbol("_ZN7cocos2d3Ref6retainEv"), buttons[i]);
            *(i32*)(buttons[i] + 0x1a0) = kPlaceTags[i];
        }
        home.pressed = buttons[i];
        alignas(16) static u8 finger[0x80], event[0x80];  // cocos2d::Touch, far away from everything else
        *(Point*)(finger + 0x34) = {-500, -500};
        *(u64*)(scene + 0x5d8) = home.pressed;
        guest_call(game.base + 0x1e502e0, scene, finger, event);  // HomeScene::touchEnded of the last official version
        home.pressed = 0;
    }
}

static u64 is_touched;  // BaseScene::isTouchObject(node, layer, touch)
static u32 is_touched_or_pressed(u64 scene, u64 node, i32 layer, u64 touch) {
    if (home.pressed && node == home.pressed) return 1;
    if (home.row && scene == home.scene && (layer == 13 || layer == 4)) return 0;
    return (u32)guest_call(is_touched, scene, node, layer, touch) & 1;
}

// The bars and the ribbon of a page keep their size (find_view).
static bool is_on_frame(float x, float y) {
    auto shown = [](int number) {
        u64 layer = layer_of(number);
        auto [from, to] = children_of(layer);
        Point p = position_of(layer);
        return from != to && p.x == 0 && p.y == 0;
    };
    return open_scenes().size() == 1 && ((y < 64 && shown(104)) || (y > 620 && shown(106)) || (x < 424 && y < 150 && shown(101)));
}

// The original carousel still tests its old rectangles above the row. Resolve the actual
// targets there first, from the same nodes that HomeScene::setUnitDot and the card placed.
static int home_target(float x, float y) {
    for (int layer : {3, 4}) {
        u64 parent = layer_of(layer);
        if (!parent || !*(u8*)(parent + 0x1f9)) continue;
        Point tap = layer == 4 ? card_view.back({x, y}) : Point{x, y};
        for (auto [c, end] = children_of(parent); c < end; c++) {
            if (!*(u8*)(*c + 0x1f9)) continue;
            int tag = *(int*)(*c + 0x1a0);
            int target = tag;
            if (layer == 4) {
                if (tag == kPlaceTags[kVisionCard]) target = kVisionCard;
                else if (tag == kPlaceTags[kCardMusic]) target = kCardMusic;
                else continue;
            } else if (tag < kFirstUnitTag || tag >= kFirstUnitTag + 5) continue;
            Point centre = middle_of(*c, position_of(*c));
            Size size = size_of(*c);
            if (std::abs(tap.x - centre.x) <= size.width * scale_of(*c) / 2 && std::abs(tap.y - centre.y) <= size.height * *(float*)(*c + 0x48) / 2)
                return target;
        }
    }
    int i = (int)std::floor((x - kFirst) / kStep + 0.5f);
    if (i < 0 || i > 6 || y < kFloor - 280 * place_size(i) + 12) return -1;
    return i;
}

static void tap_home_unit(int tag) {
    if (!(guest_call(game_symbol("_ZN9GameScene13isTouchEnableEv"), home.scene) & 1)) return;
    // HomeScene::touchEnded alternates the idle and victory animations for tags 23..27.
    u64 unit = ((u64*)(home.scene + 0x5e8))[tag - kFirstUnitTag];
    if (!unit) return;
    int active = (int)guest_call(game_symbol("_ZN9EdgeAnime14getActiveCgsIDEv"), unit);
    guest_call(game_symbol("_ZN9EdgeAnime12setActiveCgsEii"), unit, active == 1 ? 11 : 1, 0);
}

// A tap on one of the places. The game does not hear of it: the band would turn.
bool wide_touch(const char* method, float& x, float& y, const std::string& scene) {
    static View at;  // for the whole way of a finger, else it would jump where it comes to a bar
    if (!strcmp(method, "nativeTouchesBegin")) at = is_on_frame(x, y) ? View{} : view;
    Point p = at.back({x, y});
    x = p.x, y = p.y;
    static int down = -1;
    static float from_x, from_y;
    if (!strcmp(method, "nativeTouchesBegin")) {
        down = -1;
        if (scene != "HomeScene" || !home.row || y > kFloor + 4) return false;
        down = home_target(x, y);
        if (down < 0) return false;
        from_x = x, from_y = y;
        return true;
    }
    if (down < 0) return false;
    if (!strcmp(method, "nativeTouchesEnd")) {
        if (scene == "HomeScene" && home.row && std::hypot(x - from_x, y - from_y) < 24) {
            if (down >= kFirstUnitTag) tap_home_unit(down);
            else open_place(down);
        }
        down = -1;
    }
    return true;
}

// ---- lists in columns
//
// To the game such a list stays upright, with the clip area as high as all columns below each other (see the tables): so it makes and
// hides the right rows and knows how far it can scroll. Its rows are put beside each other here, and move only a part of the way.

struct InColumn {
    Point from, to, own;  // own: how far the place that a button keeps for itself was moved
    bool above = false;   // it is above the first row, like a field to search
};
static std::unordered_map<u64, InColumn> in_columns;
static constexpr int kColumns = 2;
struct Listed {
    float head;  // what is above the first row, like a field to search, moves all of the way
    float shown(float scrolled) const { return scrolled < head ? scrolled : head + (scrolled - head) / kColumns; }
    float scrolled(float shown) const { return shown < head ? shown : head + (shown - head) * kColumns; }
    float end = 0, original_end = 0;  // some pages set theirs again in each frame
};
static std::unordered_map<u64, Listed> lists;  // the layers of the page with such a list
static InColumn* moved_before(u64 node) {  // null when the game has placed it since
    auto i = in_columns.find(node);
    Point p = position_of(node);
    return i != in_columns.end() && is_ours(node) && p.x == i->second.to.x && p.y == i->second.to.y ? &i->second : nullptr;
}

static bool holds_others(u64 node) {
    // A scrolling row can pass through the origin. Keep its touch object as a row anchor.
    Point p = position_of(node);
    if (p.x || p.y) return false;
    if (!size_of(node).height) return true;  // a batch may still be waiting for its first sprite
    auto [from, to] = children_of(node);
    return from != to;
}

// Sorting reuses the same nodes. A new upright position can equal the previous
// wide one, so undo the column offsets before the game lays out units or items again.
static void restore_list_rows(u64 layer) {
    auto [from, to] = children_of(layer);
    for (; from < to; from++) {
        u64 node = *from;
        if (holds_others(node)) { restore_list_rows(node); continue; }
        auto* m = moved_before(node);
        if (!m) continue;
        // The game does not place anew what is above the rows. It stays in the middle, and only the scrolling is undone:
        // when the new list is empty, nothing here moves it again.
        float x = m->above ? m->to.x - m->from.x : 0, own_x = m->above ? m->own.x : 0;
        if (m->own.x || m->own.y) {
            auto& at = *(Point*)(node + 0x2f8);
            at.x -= m->own.x - own_x, at.y += m->own.y;
        }
        place(node, m->from.x + x, m->from.y);
        if (m->above) m->to = position_of(node), m->own = {own_x, 0};
        else in_columns.erase(node);
    }
}

static u64 draw_unit_list;
static u64 redraw_units(u64 list, u64 units, int number, int sort, u32 refresh) {
    if (u64 layer = layer_of(number)) restore_list_rows(layer);
    return guest_call(draw_unit_list, list, units, number, sort, refresh);
}

static u64 draw_item_list;
static u64 redraw_items(u64 list, int number, int bar, u32 first, u32 second) {
    if (u64 layer = layer_of(number)) restore_list_rows(layer);
    return guest_call(draw_item_list, list, number, bar, first, second);
}

// UnitListScene culls by the original five-unit rows. At either edge a visible
// row can have its other half one row outside that range. Keep both halves
// loaded without changing the rendered clip, touch area or scroll limits.
static u64 set_visible_units;
static void show_unit_pairs(u64 scene) {
    u64 area = *(u64*)(scene + 0x6e8);
    if (!area) {
        guest_call(set_visible_units, scene);
        return;
    }
    float row = *(float*)(scene + 0x6a4);
    float& y = *(float*)(area + 0x28);
    float& height = *(float*)(area + 0x30);
    float top = y, size = height;
    y -= row;
    height += 2 * row;
    guest_call(set_visible_units, scene);
    y = top;
    height = size;
}

static void move_things(const Move& m, u64 node) {
    auto [from, to] = children_of(node);
    for (; from < to; from++) {
        if (holds_others(*from)) { move_things(m, *from); continue; }
        Point p = position_of(*from);
        if (moved_before(*from)) continue;
        Point c = middle_of(*from, p);
        if (c.x < m.x || c.y < m.y || c.x > m.x + m.width || c.y > m.y + m.height) continue;
        place(*from, p.x + m.right, p.y - m.down);
        in_columns[*from] = {p, position_of(*from), {}};
        make_ours(*from);
    }
}

// The game can substitute the 304-point ticket art for a 204-point lapis
// button, or the smaller Free art for the ticket button. Match the actual art.
static void summon_price(int number, bool confirm, bool paid_page) {
    u64 layer = layer_of(number);
    auto [from, to] = children_of(layer);
    for (; from < to; from++) {
        u64 node = *from;
        Size s = size_of(node);
        if (s.width != (paid_page ? 304 : 204) || s.height != (paid_page ? 136 : 96) || class_name(node) != "GameSprite") continue;
        Point centre = middle_of(node, position_of(node));
        if (paid_page) {
            // Move price and icon to the ticket's cost line. The confirmation
            // normally draws the number above the button, beside the balance.
            if (confirm) {
                move_things({number, centre.x - 34, centre.y - 92, 80, 8, 0, 111}, layer);
                move_things({number, centre.x + 16, centre.y + 18, 6, 8, -51, 0}, layer);
            } else {
                move_things({number, centre.x - 88, centre.y - 7, 8, 8, 51, 26}, layer);
                move_things({number, centre.x - 72, centre.y - 7, 68, 8, 33, 26}, layer);
            }
        } else if (centre.x >= 588 && centre.x <= 591 && picture_of(node).find("gacha_btns_gold_free_") != std::string::npos) {
            // Free is already printed on the art. Remove the leftover ticket count.
            if (confirm) move_things({number, 637, 335, 6, 10, 0, -3000}, layer);
            else move_things({number, 638, 411, 28, 12, 0, -3000}, layer);
            move_things({number, 586, centre.y - 4, 8, 8, 640 - centre.x, 0}, layer);
        }
    }
}

// Keep the shop's page indicators inside the 640-point strip, with two rows for long catalogues.
static void fit_shop_pages() {
    for (auto [c, end] = children_of(layer_of(5)); c < end; c++) {
        auto [first, last] = children_of(*c);
        if (first == last || last - first < 18 || class_name(*c) != "N7cocos2d4NodeE") continue;
        if (size_of(*first).width != 24 || size_of(*first).height != 24) continue;
        int count = (int)(last - first), rows = count > 36 ? 2 : 1, columns = (count + rows - 1) / rows;
        float step = std::min(36.0f / (float)rows, 608.0f / (float)columns);
        float k = step / (rows == 1 ? 36 : 30);
        if (scale_of(*first) == k) continue;
        for (int i = 0; i < count; ++i) {
            float x = 640 + ((float)(i % columns) - (float)(columns - 1) * 0.5f) * step;
            float y = 311 + ((float)(i / columns) - (float)(rows - 1) * 0.5f) * 14;
            scale(first[i], k, k);
            place(first[i], x, kHeight - y);
        }
    }
}

static void fit_things(const Fit& f, u64 node) {
    auto [from, to] = children_of(node);
    for (; from < to; from++) {
        float width = size_of(*from).width * scale_of(*from);
        if (width > f.wider && width <= f.most) {
            // Battle command pictures shrink around their centre. Their hit boxes use the left edge.
            if (f.width < width && class_name(*from) == "TouchObject") {
                Point p = position_of(*from);
                place(*from, p.x + (width - f.width) / 2, p.y);
            }
            scale(*from, scale_of(*from) * f.width / width, *(float*)(*from + 0x48));
        }
        fit_things(f, *from);
    }
}

// Where the rows begin, as the game placed them.
static void find_rows(const Columns& c, u64 node, std::vector<float>& begins) {
    auto [from, to] = children_of(node);
    for (; from < to; from++) {
        if (holds_others(*from)) { find_rows(c, *from, begins); continue; }
        float height = size_of(*from).height * *(float*)(*from + 0x48);
        // Summon art varies in height. Each full-width touch box starts one entry.
        if (c.banners) {
            if (size_of(*from).width != c.width) continue;
        } else if (height < c.row * 0.6f || (height > c.row * 1.05f && !c.framed)) continue;
        std::string kind = class_name(*from);
        if (c.anchor_height && height != c.anchor_height) continue;
        if (c.framed) {
            if (size_of(*from).width < 600) continue;  // the frame of a row, which has no touch box
        } else if (c.uneven || c.anchor_height) {
            if (kind != "TouchObject") continue;
        } else if (kind == "TouchObject" || kind.find("Button") != kind.npos) continue;
        InColumn* m = moved_before(*from);
        begins.push_back(middle_of(*from, m ? m->from : position_of(*from)).y - height / 2 + c.top);
    }
}

struct Rows {
    float top, row;
    int last = 0;
    bool found = false;
    float entry_bottom = 0;
    std::vector<float> begins, lines;  // of uneven rows: where each begins, and where the lines of the columns do
    int row_at(float y) const {
        if (begins.empty()) return (int)std::floor((y - top) / row);
        return (int)(std::upper_bound(begins.begin(), begins.end(), y) - begins.begin()) - 1;
    }
    float line(int i) const { return begins.empty() ? top + (float)i * row : lines[(size_t)i]; }
    float begin(int i) const { return begins.empty() ? top + (float)i * row : begins[(size_t)i]; }
};

static Rows rows_of(const Columns& c, u64 layer) {
    Rows r{0, c.row};
    std::vector<float> all;
    find_rows(c, layer, all);
    if (all.empty()) return r;
    r.found = true;
    std::sort(all.begin(), all.end());
    r.top = all[0];
    if (!c.uneven) return r;
    for (float y : all)
        if (r.begins.empty() || y > r.begins.back() + (c.banners ? 0 : c.row / 2)) r.begins.push_back(y);
    float y = r.top;
    for (size_t i = 0; i <= r.begins.size(); i += kColumns) {
        r.lines.push_back(y);
        float tallest = 0;
        for (size_t k = i; k < i + kColumns && k < r.begins.size(); k++) tallest = std::max(tallest, k + 1 < r.begins.size() ? r.begins[k + 1] - r.begins[k] : c.row);
        y += tallest;
    }
    if (r.lines.back() != y) r.lines.push_back(y);
    return r;
}

static void put_into_column(const Columns& c, Rows& rows, u64 node, float shift) {
    if (holds_others(node)) {
        auto [from, to] = children_of(node);
        for (; from < to; from++) put_into_column(c, rows, *from, shift);
        return;
    }
    InColumn* m = moved_before(node);
    if (!m) {  // the game has just placed it
        m = &in_columns[node];
        Point p = position_of(node);
        // SupportSelectScene sets only Y on its final buttons every frame. Keep the original
        // X and the button's horizontal offset or they move another column each time.
        if (is_ours(node) && p.x == m->to.x && p.y != m->to.y) {
            m->from.y = p.y;
            m->own.y = 0;
        } else {
            *m = {p, {}, {}};
            make_ours(node);
        }
    }
    int row = rows.row_at(middle_of(node, m->from).y);
    Point by{0, -shift};
    m->above = row < 0;
    if (row >= 0) {
        rows.last = std::max(rows.last, row + 1);
        by.x = (float)(row % kColumns) * c.width;
        by.y += rows.begin(row) - rows.line(row / kColumns);
    } else if (c.width >= 624) by.x = c.width / 2;  // what is above the rows, like a field to search, in the middle: only if they fill the screen
    auto kind = class_name(node);
    if (row >= 0 && ((c.banners && kind == "TouchObject") || (c.framed && size_of(node).width >= 600)))
        rows.entry_bottom = std::max(rows.entry_bottom, rows.line(row / kColumns) - c.top + size_of(node).height);
    if (kind.ends_with("SpriteButton")) {
        auto& at = *(Point*)(node + 0x2f8);
        at.x += by.x - m->own.x, at.y -= by.y - m->own.y;
        m->own = by;
    }
    place(node, m->from.x + by.x, m->from.y + by.y);
    m->to = position_of(node);  // some keep whole points only
}

static void arrange_columns(const Columns& c) {
    u64 layer = layer_of(c.layer);
    auto [from, to] = children_of(layer);
    if (from == to) return;
    static std::unordered_map<u64, float> heights;  // what we made of the clip areas
    auto* clip = (float*)(layer + 0x4a4);
    // Empty unit tabs reset the clip but retain the previous tab's touch
    // objects. Do not treat their empty-state message as another unit.
    if (c.anchor_height == 168 && c.row == 180 && !clip[1] && clip[3] == kHeight) {
        move_things({c.layer, 638, 604, 4, 4, 0, -196}, layer);
        return;
    }
    if (clip[3] != heights[layer] && (clip[1] || clip[3] != kHeight)) {  // not when it is the whole screen
        float height = clip[3] / kColumns;
        clip[1] += clip[3] - height;
        heights[layer] = clip[3] = height;
    }
    Rows rows = rows_of(c, layer);
    if (!rows.found) return;
    Listed& list = lists[layer] = {std::max(0.0f, rows.top - (kHeight - clip[1] - clip[3]))};
    float scrolled = *(float*)(layer + 0x330);
    for (; from < to; from++) put_into_column(c, rows, *from, std::ceil(scrolled - list.shown(scrolled)));
    // A last line that is not full needs more than its part of the way.
    static std::unordered_map<u64, std::pair<float, float>> ends;  // how far the game would scroll, and how far it does now
    float& end = *(float*)(layer + 0x350);
    auto& known = ends[layer];
    if (end != known.second) known.first = end;
    float below = rows.line((rows.last + kColumns - 1) / kColumns) + 28 - (kHeight - clip[1]);
    // Each pair uses the taller entry. The accumulated difference can exceed a full row.
    if (c.banners || c.framed) known.second = std::max(0.0f, list.scrolled(rows.entry_bottom + 28 - (kHeight - clip[1])));
    else known.second = std::clamp(list.scrolled(below), known.first, known.first + c.row * kColumns);
    list.original_end = known.first;
    list.end = known.second;
    if (end == known.second) return;
    end = known.second;
    if (u64 bar = *(u64*)(layer + 0x3d0)) guest_call(game_symbol("_ZN9ScrollBar11setMaxValueEf"), bar, end);
}

static void shorten(const Shorten& s, u64 layer) {
    static std::unordered_map<u64, float> ends;
    float &end = *(float*)(layer + 0x350), &known = ends[layer];
    if (end == known) return;
    end = known = std::max(*(float*)(layer + 0x348), end - s.by);
}

// The companion page refreshes the scrollbar before it draws. Use the adjusted end there
// too, or its native clamp cuts off the unpaired final row before arrange_columns runs.
static u64 update_bar;
static void update_column_bar(u64 scene, int number, float end, u32 vertical, u32 reverse) {
    if (vertical && !reverse) {
        auto i = lists.find(layer_of(number));
        if (i != lists.end() && end == i->second.original_end) end = i->second.end;
    }
    guest_call(update_bar, scene, number, end, vertical, reverse);
}

static u64 scroll_layer;  // ScrlLayer::scrlLayer: a finger or its swing moves the list by so much
static void scroll_columns(u64 layer, Point* by) {
    Point way = *by;
    float scrolled = *(float*)(layer + 0x330);
    if (auto i = lists.find(layer); i != lists.end()) {
        way.y = scrolled - i->second.scrolled(i->second.shown(scrolled) - by->y);
        *(float*)(layer + 0x350) = i->second.end;
    }
    float more = way.y - by->y;
    guest_call(scroll_layer, layer, &way);
    ((Point*)(layer + 0x3c4))->y -= more;  // where it believes the finger is
}

// Both the tag and node forms of BaseScene::isTouchObject finish here. Rows behind a
// footer and panels that slide out of their column must stop receiving taps there.
static std::vector<u64> cut_layers;
static u64 touch_object;
static u32 touch_in_view(u64 node, float x, float y, float dx, float dy, float ex, float ey) {
    // BattleBuffListScene::onTap tests the original battle's ally and enemy targets.
    if (buff_base && node) {
        int tag = *(int*)(node + 0x1a0);
        if (tag >= 600 && tag < 700) {
            Point tap = kBuffField.back({x, y});
            x = tap.x;
            y = tap.y;
        }
    }
    if (node && (!lists.empty() || !cut_layers.empty() || choosing_target)) {
        u64 parent = *(u64*)(node + 0x190);
        if (choosing_target && parent == layer_of(30) && x < 970) return 0;
        if (lists.contains(parent) || std::find(cut_layers.begin(), cut_layers.end(), parent) != cut_layers.end()) {
            const float* clip = (float*)(parent + 0x4a4);
            if (x < clip[0] || x >= clip[0] + clip[2] || y < kHeight - clip[1] - clip[3] || y >= kHeight - clip[1]) return 0;
        }
    }
    return (u32)guest_call(touch_object, node, x, y, dx, dy, ex, ey) & 1;
}

// ---- battles

// BattleUnit::playBattleEffect gives whole-field groups the field rectangle. Other groups
// use a party or a single fighter. The same particle file can serve both kinds of group.
static u64 battle_effect, particle_scale;
static thread_local bool whole_field;
static void play_battle_effect(Cpu& c) {
    bool previous = whole_field;
    whole_field = ((const Picture*)c.r[2])->width == kWidth;
    guest_run(c, battle_effect);
    whole_field = previous;
}

// Bishamon draws independently of the cocos layer transform. Apply the wide aspect once
// when GameUtils::playEffectBishamon sets the authored scale. The narrower frames cover
// about 600 points, with up to eight points of random displacement on either side.
static void scale_particle(u64 node, float size) {
    if (whole_field) {
        constexpr float span = 600 - 2 * 8;
        scale(node, size * kWidth / span, size * kHeight / span);
    } else guest_call(particle_scale, node, size);
}

// Only the two menu drag handlers use the bottom of the field as the top of the list.
// Other callers need the full field for monster and effect placement.
static u64 field_rect;
static void menu_field(Cpu& c) {
    u64 caller = c.r[30] - game.base;
    float* rect = (float*)c.r[8];
    guest_run(c, field_rect);
    if (caller == 0x20130a0 || caller == 0x202a208) rect[1] = rect[3] = 0;
}

// Painted scenes have an animation on them that was made for the 960 points of the original, or only for the 640 of an upright screen (some
// parts are a little wider); all are in the middle now. Most paint the scene once more, in slabs of that size with things that move in
// between. Those would end where our wings begin. So everything up to the last slab is hidden: the picture below it shows the same.
// What comes after it is in front of the scene, like light, fog and snow. It stays, as wide as the screen when it reached over all of the
// original; a small part that ends at one of its sides would be cut there, and goes. So do black bars over the margins of the original.
static bool is_animation(u64 node) {
    static const u64 table = game_symbol("_ZTVN2ss6PlayerE") + 16;
    return *(u64*)node == table;
}
static bool is_part(u64 node) {
    static const u64 table = game_symbol("_ZTVN2ss12CustomSpriteE") + 16;
    return *(u64*)node == table;
}

struct Part { u64 node; float left, right, height, across; bool light, lying; };  // across: how much larger than its picture
static void parts_of(u64 player, float middle, float k, std::vector<Part>& parts) {  // in the order in which they are drawn
    for (auto [part, end] = children_of(player); part < end; part++) {
        u64 node = *part;
        Point at = position_of(node);
        if (is_animation(node)) {
            parts_of(node, middle + at.x * k, k * scale_of(node), parts);
            continue;
        }
        if (!is_part(node)) continue;
        float turn = -*(float*)(node + 0x2c) * 3.14159265f / 180;
        Point across = {std::cos(turn) * scale_of(node), std::sin(turn) * scale_of(node)}, up = {-std::sin(turn) * *(float*)(node + 0x48), std::cos(turn) * *(float*)(node + 0x48)};
        if (u64 holder = *(u64*)(node + 0x5f8)) {  // the part that this one hangs on, and where that is, as a matrix
            auto* m = (const float*)(holder + 0x548);
            auto turned = [&](Point p) { return Point{m[0] * p.x + m[4] * p.y, m[1] * p.x + m[5] * p.y}; };
            at = turned(at), at.x += m[12];
            across = turned(across), up = turned(up);
        }
        Size s = size_of(node);
        Point anchor = *(Point*)(node + 0x78);
        float x = middle + at.x * k, a = s.width * across.x * k, b = s.height * up.x * k;  // the two sides, and how far each goes to the right
        x -= anchor.x * a + anchor.y * b;
        parts.push_back({node, x + std::min(a, 0.0f) + std::min(b, 0.0f), x + std::max(a, 0.0f) + std::max(b, 0.0f), std::abs(s.width * across.y * k) + std::abs(s.height * up.y * k),
                         std::hypot(across.x, across.y) * std::abs(k), *(u32*)(node + 0x360) == 1, std::abs(b) > std::abs(a)});  // GL_ONE: is added
        parts_of(node, middle + at.x * k, across.x * k, parts);
    }
}

static void widen_animation(u64 player) {
    static std::unordered_map<u64, std::pair<u64, size_t>> slabs;  // the mark of an animation, and how many parts of it are hidden: never less again
    std::vector<Part> parts;
    parts_of(player, kWidth / 2, scale_of(player), parts);
    make_ours(player);
    auto& [note, hidden] = slabs[player];
    if (note != note_of(player)) note = note_of(player), hidden = 0;
    for (size_t i = 0; i < parts.size(); i++) {
        auto& [node, left, right, height, across, light, lying] = parts[i];
        float width = right - left;
        auto ends_at = [&](float edge) { return std::abs(left - edge) < 8 || std::abs(right - (kWidth - edge)) < 8; };
        bool centred = std::abs(left + right - kWidth) < 24 && width > 600 && width < kWidth - 10;
        bool painted = across < 2.1f || *(u8*)(node + 0x218) > 100;  // and no mist, which is a small picture made large
        if (!light && painted && (centred || (width > 300 && height > 200 && (ends_at(160) || ends_at(294) || ends_at(320))))) hidden = std::max(hidden, i + 1);
    }
    for (size_t i = 0; i < parts.size(); i++) {
        auto& [node, left, right, height, across, light, lying] = parts[i];
        float width = right - left;
        if (width <= 0) continue;
        bool bar = height > 500 && !light && (right < 330 || left > kWidth - 330) && right > 150 && left < kWidth - 150;  // over a margin of the original
        if (i < hidden || bar) show(node, false);
        else if (left < 340 && right > kWidth - 340 && (left > 0 || right < kWidth)) {
            float wider = (kWidth + 120) / width;
            scale(node, scale_of(node) * (lying ? 1 : wider), *(float*)(node + 0x48) * (lying ? wider : 1));
        }
        else if (width < 480 && (std::abs(left - 160) < 4 || std::abs(right - (kWidth - 160)) < 4)) show(node, false);
    }
}

static bool show_scene;  // one of wide_show_scene is there
static void hide_wide_parts(u64 node, float wider, bool inside) {
    for (auto [from, to] = children_of(node); from < to; from++) {
        bool part = is_part(*from);
        if (inside && part && size_of(*from).width * scale_of(*from) >= wider) show(*from, false);
        else if (part || is_animation(*from)) hide_wide_parts(*from, wider, true);
    }
}

static void widen_scene_animations() {
    for (int number : {1, 2, 3, 4, 5, 29, 30, 31, 32}) {
        u64 layer = layer_of(number);
        if (!layer) continue;
        for (auto [from, to] = children_of(layer); from < to; from++)
            if (position_of(*from).x == kWidth / 2 && is_animation(*from)) widen_animation(*from);
    }
}

// A flash is a few points of one colour drawn as large as the old screen. It may cover all of this one.
static void widen_flashes(u64 node, float k, int depth) {
    for (auto [from, to] = children_of(node); from < to; from++) {
        if (*(u8*)(*from + 0x1f9) != 1) continue;
        float across = std::abs(scale_of(*from)) * k, up = std::abs(*(float*)(*from + 0x48)) * k;
        Size s = size_of(*from);
        if (across > 8 && up > 6 && s.width * across > 600 && s.width * across < 2 * kWidth && s.height * up > 380)
            scale(*from, scale_of(*from) * 2 * kWidth / (s.width * across), *(float*)(*from + 0x48));
        if (depth < 6) widen_flashes(*from, std::max(across, up), depth + 1);
    }
}

static void move_layer(u64 layer, Point to) {
    auto& moved = *(Point*)(layer + 0x3ec);  // is a part of the position; a new page may begin with 0, 0 again
    Point p = position_of(layer);
    if (moved.x == to.x && moved.y == to.y && (p.x || p.y || (!to.x && !to.y))) return;
    if (p.x || p.y) p.x -= moved.x, p.y -= moved.y;
    moved = to;
    guest_call(game_symbol("_ZN9ScrlLayer16setLayerPositionEN7cocos2d4Vec2E"), layer, &p);
}

// Some maps are only as wide as an upright page, or a little more. They lie in the middle, and go on as in a mirror, darker, at both sides.
static void centre_narrow_map(u64 scene, int number) {
    u64 layer = layer_of(number);
    auto [from, to] = children_of(layer);
    std::vector<u64> tiles;
    for (; from < to; from++) {
        if (class_name(*from) != "GameSprite" || size_of(*from).width < 600) continue;
        if (auto a = added.find((const void*)*from); a != added.end() && is_ours(*from)) { a->second.keep(); continue; }
        if (is_ours(*from) || size_of(*from).width >= kWidth) continue;
        std::string file = picture_of(*from);
        if (file.ends_with(".jpg") && !file.starts_with("wide/") && !event_map(file.substr(file.rfind('/') + 1))) tiles.push_back(*from);
    }
    if (std::any_of(tiles.begin(), tiles.end(), [&](u64 tile) { return position_of(tile).x != position_of(tiles[0]).x; })) return;  // beside each other
    for (u64 tile : tiles) {
        make_ours(tile);
        Added& a = added[(const void*)tile] = {scene, number, {}};
        Size s = size_of(tile);
        move_layer(layer, {(kWidth - s.width) / 2, 0});
        for (float side : {-s.width, s.width}) {
            float part[] = {0, 0, s.width, s.height};
            u64 copy = guest_call(game_symbol("_ZN11LayoutUtils23createGameSpriteByImageEPN7cocos2d9Texture2DERKNS0_4RectEiffiRKNS0_4Vec2E"),
                                  *(u64*)(tile + 0x368), part, number, 1, tile + 0x78, 0.0f, 0.0f);
            const float at[] = {0, 0, s.height, (kWidth - s.width) / 2};
            u64 dark = add_picture("wide/fade.png", number, 1, at, nullptr);  // lying on its side
            if (!copy || !dark) continue;
            guest_call(game_symbol("_ZN7cocos2d6Sprite11setFlippedXEb"), copy, 1);
            place(copy, position_of(tile).x + side, position_of(tile).y);
            paint(dark, 0x00040C, 215);
            rotate(dark, side < 0 ? 90.0f : -90.0f);
            place(dark, position_of(tile).x + (side < 0 ? 0 : s.width), position_of(tile).y - (side < 0 ? 0 : s.height));
            add_own(a, copy), add_own(a, dark);
        }
    }
}

// ---- the maps of Dark Visions and World of Visions
//
// Their places go up an upright map in a zigzag. Here they go from the left to the right, in the same order, and nothing scrolls. The tables
// of the game keep them: a place that we changed has the original beside it, because the game may read its tables again.

static constexpr float kBoxesEnd = 606;
static Point place_of(const EventMap& map, int i, int n) {  // what stands there ends about 75 lower, and has its name below it
    if (int all = (int)map.places.size(); all >= n) return map.places[(size_t)(n == 1 ? all - 1 : (i * (all - 1) * 2 + n - 2) / ((n - 1) * 2))];  // with fewer some are left out, never the last
    if (!map.boxes.empty() && n < 4) {  // two beside the box, the last one behind it
        if (i < 2 && n > 1) return {i ? 1080.0f : 200.0f, 470};
        return {kWidth / 2, kBoxesEnd - map.boxes[0].height - 126};
    }
    if (n < 4) return {kWidth / 2 + ((float)i - (float)(n - 1) / 2) * (n == 2 ? 520 : 380), 430};
    return {165 + 950 * (float)i / (float)(n - 1), (n - 1 - i) % 2 ? 480.0f : 300.0f};
}

static void show_painting(const EventMap& map) {  // over the upright one, below everything else on the map
    static constexpr int kLayer = 1, kOrder = 1;
    const float all[] = {0, 0, kWidth, kHeight};
    add_picture("wide/map_" + map.painting + ".webp", kLayer, kOrder, all, nullptr);
    float step = kWidth / (float)map.boxes.size();
    for (size_t i = 0; i < map.boxes.size(); i++) {
        const Picture& box = map.boxes[i];
        const float at[] = {step * ((float)i + 0.5f) - box.width / 2, kBoxesEnd - box.height, box.width, box.height};
        add_picture(map.name, kLayer, kOrder, at, &box.x);
    }
}

static std::vector<u64> objects_of(u64 array) {  // cocos2d::__Array
    if (!array) return {};
    u64 list = *(u64*)(array + 0x30);
    u64* first = *(u64**)(list + 16);
    return {first, first + *(i64*)list};
}

// Parade uses the same PartyUnitUI scale as the five-unit page. Use each
// actual stand and frame after creation, before scrolling or dragging starts.
static u64 add_parade_party;
static u64 make_parade_party(u64 party, int layer, float x, float y) {
    u64 result = guest_call(add_parade_party, party, layer, x, y);
    auto espers = objects_of(*(u64*)(party + 0x328));
    if (espers.empty()) return result;
    auto units = objects_of(*(u64*)(party + 0x338));
    static const u64 stand_of = game_symbol("_ZNK6UnitUI14getStandSpriteEv");
    static const u64 frame_of = game_symbol("_ZNK18ParadePartyBeastUI14getFrameSpriteEv");
    static const u64 update = game_symbol("_ZN18ParadePartyBeastUI12updateLayoutEiffi");
    for (size_t i = 0; i < std::min(units.size(), espers.size()); ++i) {
        u64 stand = guest_call(stand_of, units[i]), frame = guest_call(frame_of, espers[i]);
        if (!stand || !frame) continue;
        Point at = position_of(frame);
        float shift = middle_of(stand, position_of(stand)).x - middle_of(frame, at).x;
        guest_call(update, espers[i], layer, at.x + shift, kHeight - at.y, 0);
    }
    return result;
}

static bool scroll_nowhere;  // the map that is made now has the size of the screen
static u64 set_scroll_width, set_scroll_height;  // of ScrlLayer: (from, to)
static void scroll_width_set(u64 layer, float from, float to) { guest_call(set_scroll_width, layer, scroll_nowhere ? 0 : from, scroll_nowhere ? 0 : to); }
static void scroll_height_set(u64 layer, float from, float to) { guest_call(set_scroll_height, layer, scroll_nowhere ? 0 : from, scroll_nowhere ? 0 : to); }

// Made for the places on the upright map: things that move over it, and points of ways.
static u64 make_map_animation, make_map_way;  // ParadeUtil::createAnime(name, x, y, layer, order), AreaMapManager::setRoute(layer, order, way, world, land)
static u64 map_animation_made(u64 name, i32 x, i32 y, i32 layer, i32 order) { return scroll_nowhere ? 0 : guest_call(make_map_animation, name, x, y, layer, order); }
static u64 map_way_made(u64 maps, i32 layer, i32 order, i32 way, i32 world, i32 land) { return scroll_nowhere ? 0 : guest_call(make_map_way, maps, layer, order, way, world, land); }

static u64 make_area_map;  // AreaMapManager::setLayoutAreaMap(scene)
static void make_wide_area_map(u64 maps, u64 scene) {
    static const u64 list = guest_call(game_symbol("_ZN11AreaMstList6sharedEv")), dungeons = guest_call(game_symbol("_ZN14DungeonMstList6sharedEv"));
    i32 id = *(i32*)(maps + 0x9c);
    u64 area = guest_call(game_symbol("_ZN11AreaMstList17getObjectByAreaIdEi"), list, id);
    const EventMap* map = area ? event_map(string_at((void*)guest_call(game_symbol("_ZN7AreaMst6getImgEb"), area, 0))) : nullptr;
    if (map) {
        static std::unordered_map<i32, std::pair<Point, Point>> changed;  // by the number of the dungeon: what it was, and what it is now
        std::vector<std::pair<Point*, Point*>> places;
        for (u64 dungeon : objects_of(guest_call(game_symbol("_ZN14DungeonMstList24getDungeonListWithAreaIdEi"), dungeons, id))) {
            auto& at = *(Point*)(dungeon + 0x38);
            auto& [was, is] = changed[*(i32*)(dungeon + 0x24)];
            if (at.x != is.x || at.y != is.y) was = is = at;
            if (was.x != 150 || was.y != 720) places.push_back({&at, &is});  // there is the one that holds the story; it is not on the map
        }
        for (size_t i = 0; i < places.size(); i++) *places[i].first = *places[i].second = place_of(*map, (int)i, (int)places.size());
    }
    scroll_nowhere = map;
    guest_call(make_area_map, maps, scene);
    scroll_nowhere = false;
    if (map) show_painting(*map);
}

// A monster has its middle at its place, and its name below that by half of its width. The upright maps leave each as much room as it needs.
// Here all names are equally far below their places, and the monsters stand on them.
static constexpr float kBelow = 109;
static bool painted_quests;  // the map of quests has a painting
static bool on_name;         // a monster of it is made now
static float lower;          // by how much the last monster was moved
static u64 size_asked;       // EdgeAnime::getSize(), which gives its result at x8
static void monster_size(Cpu& c) {
    u64 from = c.r[30] - game.base;
    if (painted_quests && (from == 0x23af5b8 || from == 0x23af5c8)) *(Size*)c.r[8] = {2 * kBelow, 2 * kBelow};  // for the name: ParadeDungeonMapManager::drawMission
    else guest_call(size_asked, c.r[0]);
}

static u64 make_monster;  // ParadeUtil::createMonsterIcon(quest, layer, order, tag, x, y, where)
static u64 make_monster_on_name(u64 quest, i32 number, i32 order, i32 tag, i32 x, i32 y, u64 where) {
    u64 monster = guest_call(make_monster, quest, number, order, tag, x, y, where);
    if (!on_name || !monster) return monster;
    Size size;
    cpu().r[8] = (u64)&size;
    guest_call(size_asked, monster);
    lower = kBelow - size.width / 2;
    ((Point*)(monster + 0x2f8))->y += lower;
    auto [from, to] = children_of(layer_of(number));
    if (from != to) place(to[-1], position_of(to[-1]).x, position_of(to[-1]).y - lower);  // where it can be touched
    return monster;
}

static u64 make_quest_monster;  // ParadeDungeonMapManager::setMonsterIcon(quest, layer, tag, x, y): also what moves around it
static u64 make_wide_quest_monster(u64 maps, u64 quest, i32 number, i32 tag, i32 x, i32 y) {
    on_name = painted_quests, lower = 0;
    size_t before = objects_of(*(u64*)(maps + 0xd8)).size();
    u64 monster = guest_call(make_quest_monster, maps, quest, number, tag, x, y);
    std::vector<u64> around = objects_of(*(u64*)(maps + 0xd8));
    for (size_t i = before; i < around.size(); i++) place(around[i], position_of(around[i]).x, position_of(around[i]).y - lower);
    on_name = false;
    return monster;
}

static std::vector<std::string> split(const std::string& text, char at) {
    std::vector<std::string> r(1);
    for (char c : text)
        if (c == at) r.emplace_back();
        else r.back() += c;
    return r;
}

// A quest has a text for this: what stands there, its place, where the way to it begins and ends, and an effect.
static u64 make_quest_map;  // ParadeDungeonMapManager::setLayoutAreaMap(scene)
static void make_wide_quest_map(u64 maps, u64 scene) {
    static const u64 dungeons = guest_call(game_symbol("_ZN14DungeonMstList6sharedEv")), list = guest_call(game_symbol("_ZN14MissionMstList6sharedEv"));
    i32 id = *(i32*)(maps + 0x80);
    u64 dungeon = guest_call(game_symbol("_ZN20SeekableMstCacheListIi10DungeonMstE12objectForKeyERKi"), dungeons, &id);
    const EventMap* map = dungeon ? event_map(string_at((void*)(dungeon + 0xa8))) : nullptr;
    if (map) {
        static std::unordered_map<i32, std::pair<std::string, std::string>> changed;
        std::vector<u64> quests = objects_of(guest_call(game_symbol("_ZN14MissionMstList27getMissionListWithDungeonIdEi"), list, id));
        for (size_t i = 0; i < quests.size(); i++) {
            auto* text = (String*)(quests[i] + 0x100);
            auto& [was, is] = changed[*(i32*)(quests[i] + 0x24)];
            if (text->view() != is) was = text->view();
            std::vector<std::string> parts = split(was, ',');
            if (parts.size() < 4) continue;
            auto at = [&](size_t k) { Point p = place_of(*map, (int)k, (int)quests.size()); return std::to_string((int)p.x) + ":" + std::to_string((int)p.y - 29); };  // the names hang lower here
            bool way = parts[2] != parts[3] && i > 0;
            parts[1] = at(i), parts[2] = at(way ? i - 1 : i), parts[3] = at(i);
            is.clear();
            for (const std::string& part : parts) is += (is.empty() ? "" : ",") + part;
            text->replace(is);
        }
    }
    scroll_nowhere = painted_quests = map;
    guest_call(make_quest_map, maps, scene);
    scroll_nowhere = false;
    if (map) show_painting(*map);
}

// The own result in Clash of Wills counts as long only with the challenges below it. On an upright page the rest fits.
static u64 set_ranking_length;  // TfaRankingScene::setLayoutClip(where it ends, whether it is the own result)
static void ranking_length_set(u64 scene, i32 end, bool own) { guest_call(set_ranking_length, scene, own ? std::max(end, 900) : end, own); }

// Monsters that stand at the front of an upright field have their feet under the gauge here. They come nearer to the others, in the same order.
static u64 set_y, set_default_y;  // BattleUnit::setY(y), setDefaultY(y)
static void default_y_set(u64 unit, float y) {
    static constexpr float kFront = 290;
    if (cpu().r[30] - game.base == 0x1ae2ac4 && y > kFront) {  // MonsterParty::entryMonster
        y = kFront + (y - kFront) * 0.4f;
        guest_call(set_y, unit, y);
    }
    guest_call(set_default_y, unit, y);
}

static void arrange_layers(u64 scene, const std::string& name) {
    int base = *(i32*)(scene + 0x46c);
    static std::string last;
    static std::vector<const Page*> found;
    static u32 rules;
    if (name != last || rules != rules_read) {
        if (log_level <= 2) logf("page %s, layers from %d", name.c_str(), base);
        found.clear();
        for (const Page& page : pages)
            if (page.name == "*") found.push_back(&page);
        size_t for_all = found.size();
        for (const std::string& one : class_names(scene)) {  // many pages are variants of one, with its tables
            if (found.size() > for_all) break;
            for (const Page& page : pages)
                if (page.name != "*" && like_one(page.name, one)) found.push_back(&page);
        }
        last = name, rules = rules_read;
    }
    for (const Page* one : found) {
        const Page& page = *one;
        auto at = [&](int layer) { return page.base < 0 || (layer >= 100 && layer <= 107) ? layer : layer + base - page.base; };  // those are of the frame of all pages
        add_extras(scene, page, at);
        for (auto c : page.columns) {
            c.layer = at(c.layer);
            c.banners = name == "GachaTopScene", c.framed = name == "sgEmblemEventScene";
            arrange_columns(c);
        }
        for (auto& c : page.cuts)
            if (u64 layer = layer_of(at(c.layer))) {
                auto* clip = (float*)(layer + 0x4a4);
                if (c.left >= 0) clip[0] = c.left;
                clip[2] = c.width;
                cut_layers.push_back(layer);
            }
        for (auto& f : page.fits)
            if (u64 layer = layer_of(at(f.layer))) fit_things(f, layer);
        for (auto& h : page.hides)
            if (u64 layer = layer_of(at(h.layer))) hide_wide_parts(layer, h.wider, false);
        for (auto& r : page.shortens)
            if (u64 layer = layer_of(at(r.layer))) shorten(r, layer);
        for (auto& m : page.moves)
            if (u64 layer = layer_of(at(m.layer))) move_things(m, layer);
        for (auto& rule : page.layers)
            if (u64 layer = layer_of(at(rule.layer))) move_layer(layer, {rule.x, -rule.y});
    }
}

// The offline client adds a requirement after the effect description without giving it
// any space. Use the free end of that effect's heading, before the next ability starts.
static void card_requirements(u64 layer) {
    std::vector<Point> headings;
    for (auto [c, end] = children_of(layer); c < end; c++) {
        u64 label = *c;
        if (class_name(label) == "StringLabelList") {
            auto [first, last] = children_of(label);
            if (first == last) continue;
            label = *first;
        }
        if (is_ours(*c) || class_name(label) != "StringLabel") continue;
        auto text = ((String*)(label + 0x328))->view();
        Point p = position_of(label), centre = middle_of(label, p);
        if (text.starts_with("Effect ")) {
            headings.push_back({centre.x + size_of(label).width / 2, centre.y});
        } else if (text.starts_with("Requirement:")) {
            Point heading{};
            for (Point h : headings)
                if (h.y < centre.y && h.y > heading.y) heading = h;
            float room = 520 - heading.x;
            if (!heading.y || room < 150) continue;
            float k = std::min(1.0f, room / size_of(label).width);
            scale(label, k, k);
            Point now = middle_of(label, p);
            Point list = position_of(*c);
            place(*c, list.x + 536 - k * size_of(label).width / 2 - now.x, list.y + now.y - heading.y);
            make_ours(*c);
        } else if (text == "Unit Requirement") {
            place(label, p.x, p.y + 13);
            make_ours(label);
        }
    }
}

static u64 draw_scene;  // Scene::render: after the page has moved everything for this frame
static void draw_wide_scene(u64 scene, u64 renderer, u64 matrices, u64 projection, u32 count) {
    std::string name = class_name(scene);
    // A page that others only lie on keeps its things where they are. The name counts, too: the next page may get the address of the one before.
    static std::vector<std::pair<u64, std::string>> open;
    static bool equipment_window, recipe_window;
    std::vector<u64> scenes = open_scenes();
    decltype(open) now;
    for (u64 s : scenes) now.emplace_back(s, class_name(s));
    if (now != open) {
        if (now.empty() || open.empty() || now[0] != open[0]) in_columns.clear();
        std::vector<u64> stay;
        for (auto& o : open)
            if (std::find(now.begin(), now.end(), o) != now.end()) stay.push_back(o.first);
        if (home.scene && std::find(stay.begin(), stay.end(), home.scene) == stay.end()) home = {}, card_view = {};
        remove_added(stay);
        open = now;
        summon_detail = !open.empty() && open.front().second == "GachaDetailScene";
        covered_ability = 0;
        for (auto& [window, type] : open)
            if (type == kAbilityWindow && window != scene) covered_ability = *(i32*)(window + 0x46c);
        // The equipment confirmations reach behind the status bar, even under a second prompt.
        recipe_window = std::any_of(open.begin(), open.end(), [](auto& entry) {
            return entry.second == "CraftRecipeConfirmScene" || entry.second == "StoreRecipeDetailScene";
        });
        equipment_window = std::any_of(open.begin(), open.end(), [](auto& entry) {
            const auto& page = entry.second;
            return page.starts_with("EquipGrow") && page.ends_with("ConfirmScene");
        });
    }
    buff_base = name == "BattleBuffListScene" ? *(i32*)(scene + 0x46c) : 0;
    story_map = !open.empty() && open.front().second == "MapScene" ? story_framing() : View{};
    // The scrolling leader text shares a table with the taller six-unit Parade formation.
    // Move it with its clip only on the ordinary five-unit page, including under dialogs.
    mission_leader = !open.empty() && open.front().second == "ReadyForMissionScene" && *(float*)(layer_of(5) + 0x4b0) == 20;
    bool target = name.starts_with("Battle") && name.ends_with("TargetSelectScene");
    if (target || choosing_target) {
        move_layer(layer_of(29), target ? Point{946, 140} : Point{});
        move_layer(layer_of(30), target ? Point{472, 10} : Point{});
        choosing_target = target;
    }
    lists.clear();
    cut_layers.clear();
    arrange_layers(scene, name);
    // The ribbon of a page leaves to the left, by its own 424 points. What stands beside it at the right here leaves with it.
    u64 ribbon = layer_of(101);
    *(float*)(ribbon + 0x4ac) = position_of(ribbon).x < -400 ? 1 : kWidth;
    if (name == "HomeScene") arrange_home(scene);
    if (name == "NVShopItemListScene_sg") fit_shop_pages();
    if (name == "AreaScene" || name == "ParadeAreaScene") centre_narrow_map(scene, 1);
    if (name == "WorldScene") centre_narrow_map(scene, 2);
    // also below a window that is open over it
    bool battle = std::any_of(open.begin(), open.end(), [](auto& o) { return o.second.ends_with("BattleScene") && o.second != "ParadeResultBattleScene"; });
    if (battle || name.starts_with("sgExpd") || name.starts_with("Clsm") || name == "GachaPayDetailScene" || show_scene) widen_scene_animations();
    if (battle) {
        for (int layer = 2; layer < 14; layer++)
            if (u64 l = layer_of(layer)) widen_flashes(l, 1, 0);
    }
    if (name == "GachaPayDetailScene") summon_price(22, false, true);
    if (name == "GachaDetailScene") summon_price(4, false, false);
    if (std::any_of(open.begin(), open.end(), [](auto& o) { return o.second == "GachaPayDetailScene"; })) {
        // The two-line ticket balance ends at y=90. Keep the note below it, including during preview movies.
        auto [from, to] = children_of(layer_of(106));
        for (; from < to; from++)
            if (size_of(*from).width > 400 && class_name(*from) == "StringLabelList")
                place(*from, (kWidth - size_of(*from).width) / 2, 477);
    }
    if (name == "GachaConfirmScene" && open.size() >= 2) {
        auto& parent = open[open.size() - 2].second;
        if (parent == "GachaPayDetailScene" || parent == "GachaDetailScene")
            summon_price(*(i32*)(scene + 0x46c) + 3, true, parent == "GachaPayDetailScene");
    }
    if (name == "UnitGetScene") {
        // The name starts at the left of the original phone page, above a centred quote.
        auto [from, to] = children_of(layer_of(*(i32*)(scene + 0x46c) + 7));
        for (; from < to; from++) {
            if (class_name(*from) != "StringLabelList") continue;
            for (auto [label, end] = children_of(*from); label < end; label++) {
                Point p = position_of(*label);
                Point centre = middle_of(*label, p);
                if (centre.y < -40) place(*label, p.x + 640 - centre.x, p.y);
            }
        }
    }
    if (name == "VisionCardDetailScene") card_requirements(layer_of(113));
    find_view(name, scenes);
    // The owner list opens inside the same frame as the ability.
    if (name == "LimitOwnerDetailScene" && open.size() >= 2 && open[open.size() - 2].second == "SkillDetailScene")
        page_layers.insert(page_layers.end(), {133, 134, 135});
    u64 header = equipment_window || recipe_window ? layer_of(104) : 0;
    bool hide_ribbon = (recipe_window || name == "MissionResultDamageLogScene") && *(u8*)(ribbon + 0x1f9) == 1;
    if (hide_ribbon) show(ribbon, false);
    bool restore = header && *(u8*)(header + 0x1f9) == 1;
    if (restore) show(header, false);
    wide_view(true);
    guest_call(draw_scene, scene, renderer, matrices, projection, count);
    wide_view(false);
    if (restore) show(header, true);
    if (hide_ribbon) show(ribbon, true);
}

void wide_show_scene(int id) {
    static constexpr int kLayer = 29;
    for (int number = kLayer; number < kLayer + 4; number++) {
        auto [from, to] = children_of(layer_of(number));
        for (u64 node : std::vector<u64>(from, to)) guest_call(game_symbol("_ZN7cocos2d4Node16removeFromParentEv"), node);
    }
    guest_call(game_symbol("_ZN8CriUtils12groupBindCpkEPKcb"), "battlebg", 0);
    show_scene = true;
    guest_call(game_symbol("_ZN12BattleBgUtil11setBattleBgEiiffi"), id, kLayer, 0, 0.0f, -291.0f);
}

void reload_wide_layouts() {
    remove_added({});
    views.clear();
    load_tables();
    if (u64 kept = *(u64*)(game.base + 0x3a4d5b0)) guest_call(game_symbol("_ZN7cocos2d12__Dictionary16removeAllObjectsEv"), kept);
}

// CommonUtils::getScreenWidth. Some things stay as wide as an upright page, because they belong to one half of it or to a window: a row of
// tabs (TabObjList), what a skill does (SkillDetailScene::setLayoutSkillExplain), a vision card (VisionCardDetailScene::setLayoutWindow, setLayoutVisionCard).
static void width_asked(Cpu& c) {
    static constexpr u64 kUpright[] = {0x1f35b00, 0x2531b80, 0x26f6a80, 0x26f704c};  // where they ask
    c.r[0] = std::find(std::begin(kUpright), std::end(kUpright), c.r[30] - game.base) != std::end(kUpright) ? 640 : (u64)kWidth;
}

// CommonUtils::isTouchGameCanvas takes the height for the width. What was made to fit (wide_view) reaches past the screen of the game.
static u32 is_on_screen(const Point* p) { return !view.plain() || (p->x >= 0 && p->y >= 0 && p->x <= kWidth && p->y <= kHeight); }

// ScrlLayer::getClipRect, asked where a touch counts. A layer that shows the whole screen then has more than that, too.
static const float* clip_asked(u64 layer) {
    static const float kEverywhere[] = {-10000, -10000, 20000, 20000};
    auto* clip = (const float*)(layer + 0x4a4);
    return !view.plain() && clip[2] >= kWidth && clip[3] >= kHeight ? kEverywhere : clip;
}

// ReinforcementObj draws a companion on a 148 x 168 stand. The original fixed scale lets
// large sprites cover the next card or the stats. Leave the bottom strip for stars and the name.
static u64 make_portrait;
static void companion_portrait(Cpu& c) {
    u64 stand = c.r[0], caller = c.r[30] - game.base;
    u64 sprite = guest_call(make_portrait, stand, c.r[1], c.r[2], c.r[3], c.r[4], c.r[5]);
    if (caller == 0x2271c18 && sprite && stand) {  // ReinforcementObj::setLayout
        Size size = size_of(sprite);
        float k = std::min({scale_of(sprite), 122 / size.width, 116 / size.height});
        scale(sprite, k, k);
        Point at = position_of(sprite), centre = middle_of(sprite, at), target = middle_of(stand, position_of(stand));
        place(sprite, at.x + target.x - centre.x, at.y + centre.y - target.y + 13);
    }
    c.r[0] = sprite;
}

// The added part looks for touches on Adventurer Crests where it put things: Claim All, and the titles of cards, which lead to their
// missions, in one column. So before a touch it gets the places where they are now, and which part of the list is to be seen. What it
// builds anew has its own places again.
static u64 crests_touched;  // sgEmblemEventScene::touchEnded(touch, event)
static u64* crests;         // points to what the added part knows about the page
static void find_crests() {
    auto* code = (const u32*)crests_touched;
    // adrp x22; ldr x8, [x22, ..]; and where it takes the titles: ldp x9, x8, [x19, 0xb8]
    if ((code[3] & 0x9f00001f) != 0x90000016 || (code[15] & 0xffc003ff) != 0xf94002c8 || code[0x127] != 0xa94ba269) return logf("the added part has another touch of Adventurer Crests");
    crests = (u64*)(page_at(code + 3) + (code[15] >> 10 & 0xfff) * 8);
}
static u32 touch_crests(u64 scene, u64 touch, u64 event) {
    u64 page = crests ? *crests : 0, cards = layer_of(8);
    if (page && *(u64*)page == scene) {
        auto &list = *(Picture*)(page + 0x70), &claim_all = *(Picture*)(page + 0x80);
        list.height = kHeight - ((float*)(cards + 0x4a4))[1] - list.y;
        static float moved;
        if (claim_all.x != moved) moved = claim_all.x += ((Point*)(layer_of(7) + 0x3ec))->x;  // as move_layer did
        auto [titles, last] = *(std::pair<Picture*, Picture*>*)(page + 0xb8);
        for (auto [c, end] = children_of(cards); c < end; c++) {
            u32 card = *(u32*)(*c + 0x1a0) - 77400;  // by its tag
            auto [frame, others] = children_of(*c);
            if (card < last - titles && frame < others) titles[card].x = position_of(*frame).x, titles[card].y = kHeight - position_of(*frame).y;
        }
    }
    return (u32)guest_call(crests_touched, scene, touch, event);
}

void init_layouts() {
    make_portrait = game_symbol("_ZN9GameUtils11setThumUnitEP10GameSpriteiiRKNSt6__ndk112basic_stringIcNS2_11char_traitsIcEENS2_9allocatorIcEEEESA_SA_");
    redirect(make_portrait, bind_raw("setThumUnit", companion_portrait, Runs::outside));
    if (!wide_screen) return;
    load_tables();
    choose_resolution = game.base + 0x1ad68b0;
    redirect(game_symbol("_ZN11AppDelegate14initResolutionEv"), bind("initResolution", wide_resolution, Runs::outside));
    redirect(game_symbol("_ZN11CommonUtils14getScreenWidthEv"), bind_raw("getScreenWidth", width_asked));
    redirect(game_symbol("_ZN11CommonUtils17isTouchGameCanvasERKN7cocos2d4Vec2E"), bind("isTouchGameCanvas", is_on_screen));
    redirect(game_symbol("_ZNK9ScrlLayer11getClipRectEv"), bind("getClipRect", clip_asked));
    redirect(game_symbol("_ZN9GameScene12setBaseLayerEi"), bind("setBaseLayer", lay_ground, Runs::outside));
    measure_for<0>("_ZN15sgHomeIconUtils11createIconsEiiP9HomeScene", kPicture, kPicture);
    measure_for<1>("_ZN9HomeScene9setLayoutEv", kNothing, kPhone);
    measure_for<2>("_ZN9HomeScene11updateEventEv", kNothing, kPhone);
    measure_for<3>("_ZN9GateScene13setListLayoutEbiN7cocos2d4Vec2E", kPhone, kPhone);
    measure_for<4>("_ZN16GateDungeonScene13setListLayoutEv", kPhone, kPhone);
    measure_for<5>("_ZN13GachaTopScene13setListLayoutEv", kPhone, kPhone);
    replace_moved("place_menu", place_menu, 0x4273ea0, 0xa90b4ff4d10303ff, 0x320, 0x7e5acc295e856b26);
    replace_moved("place_battle_buttons", place_battle_buttons, 0x4272aac, 0xa9064ff4d101c3ff, 0x174, 0xa12f9ae104a84774);
    replace_moved("place_refresh_button", place_refresh_button, 0x42741d8, 0xf90023f3d10143ff, 0x94, 0x4b07455279c520a9);
    crests_touched = game_symbol("_ZN18sgEmblemEventScene10touchEndedEPN7cocos2d5TouchEPNS0_5EventE");
    find_crests();
    redirect(crests_touched, bind("sgEmblemEventScene::touchEnded", touch_crests, Runs::outside));
    make_sprite = game_symbol("_ZN11LayoutUtils33createGameSpriteBySpriteFrameNameERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEiffi");
    redirect(make_sprite, bind("createGameSpriteBySpriteFrameName", make_wider_sprite, Runs::outside));
    battle_effect = game_symbol("_ZN9GameUtils27playBattleEffectWithGroupIDEiiN7cocos2d4RectEiibP15AnimeMoveParamsb");
    redirect(battle_effect, bind_raw("playBattleEffectWithGroupID", play_battle_effect, Runs::outside));
    particle_scale = game_symbol("_ZN12BishamonData8setScaleEf");
    redirect(particle_scale, bind("scaleParticle", scale_particle, Runs::outside));
    field_rect = game_symbol("_ZN13BattleManager12getFieldRectEv");
    redirect(field_rect, bind_raw("getFieldRect", menu_field, Runs::outside));
    touch_object = game_symbol("_ZN11CommonUtils13isTouchObjectEPN7cocos2d4NodeEffffff");
    redirect(touch_object, bind("isTouchObjectInView", touch_in_view, Runs::outside));
    is_touched = game_symbol("_ZN9BaseScene13isTouchObjectEPN7cocos2d4NodeEiPNS0_5TouchE");
    redirect(is_touched, bind("isTouchObject", is_touched_or_pressed, Runs::outside));
    draw_scene = game_symbol("_ZN7cocos2d5Scene6renderEPNS_8RendererEPKNS_4Mat4ES5_j");
    redirect(draw_scene, bind("Scene::render", draw_wide_scene, Runs::outside));
    draw_unit_list = game_symbol("_ZN14UnitListCommon12drawUnitListEP12GenericArrayIP12UserUnitInfoEiib");
    redirect(draw_unit_list, bind("drawUnitList", redraw_units, Runs::outside));
    draw_item_list = game_symbol("_ZN14ItemListCommon12drawItemListEiibb");
    redirect(draw_item_list, bind("drawItemList", redraw_items, Runs::outside));
    set_visible_units = game_symbol("_ZN13UnitListScene25setVisibleClipInnerObjectEv");
    redirect(set_visible_units, bind("setVisibleClipInnerObject", show_unit_pairs, Runs::outside));
    update_bar = game_symbol("_ZN9GameScene15updateScrollBarEifbb");
    redirect(update_bar, bind("updateScrollBar", update_column_bar, Runs::outside));
    scroll_layer = game_symbol("_ZN9ScrlLayer9scrlLayerEN7cocos2d4Vec2E");
    redirect(scroll_layer, bind("scrlLayer", scroll_columns, Runs::outside));
    set_ranking_length = game_symbol("_ZN15TfaRankingScene13setLayoutClipEib");
    redirect(set_ranking_length, bind("setLayoutClip", ranking_length_set, Runs::outside));
    set_scroll_width = game_symbol("_ZN9ScrlLayer14setScrollWidthEff");
    redirect(set_scroll_width, bind("setScrollWidth", scroll_width_set, Runs::outside));
    set_scroll_height = game_symbol("_ZN9ScrlLayer15setScrollHeightEff");
    redirect(set_scroll_height, bind("setScrollHeight", scroll_height_set, Runs::outside));
    make_stars = game_symbol("_ZN6UnitUI17setThumUnitRarityEiiRKN7cocos2d4RectEiii");
    redirect(make_stars, bind("setThumUnitRarity", make_stars_above_level, Runs::outside));
    make_ex_stars = game_symbol("_ZN6UnitUI13setThumNvExLvEP12UnitInfoBaseiiRKN7cocos2d4RectEiif");
    redirect(make_ex_stars, bind("setThumNvExLv", make_ex_stars_above_level, Runs::outside));
    make_map_animation = game_symbol("_ZN10ParadeUtil11createAnimeENSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEEiiii");
    redirect(make_map_animation, bind("createAnime", map_animation_made, Runs::outside));
    make_map_way = game_symbol("_ZN14AreaMapManager8setRouteEiiiii");
    redirect(make_map_way, bind("setRoute", map_way_made, Runs::outside));
    make_area_map = game_symbol("_ZN14AreaMapManager16setLayoutAreaMapEP9GameScene");
    redirect(make_area_map, bind("setLayoutAreaMap", make_wide_area_map, Runs::outside));
    size_asked = game_symbol("_ZN9EdgeAnime7getSizeEv");
    redirect(size_asked, bind_raw("getSize", monster_size, Runs::outside));
    make_monster = game_symbol("_ZN10ParadeUtil17createMonsterIconEP10MissionMstiiiiiRNS_8POS_DATAE");
    redirect(make_monster, bind("createMonsterIcon", make_monster_on_name, Runs::outside));
    make_quest_monster = game_symbol("_ZN23ParadeDungeonMapManager14setMonsterIconEP10MissionMstiiii");
    redirect(make_quest_monster, bind("setMonsterIcon", make_wide_quest_monster, Runs::outside));
    make_quest_map = game_symbol("_ZN23ParadeDungeonMapManager16setLayoutAreaMapEP9GameScene");
    redirect(make_quest_map, bind("setLayoutAreaMap of quests", make_wide_quest_map, Runs::outside));
    list_faint = game_symbol("_ZN9GameLayer22setTransParentNodeListEi");
    redirect(list_faint, bind("setTransParentNodeList", list_faint_things, Runs::outside));
    make_frame = game_symbol("_ZN16GameScale9Sprite25createWithSpriteFrameNameERKNSt6__ndk112basic_stringIcNS0_11char_traitsIcEENS0_9allocatorIcEEEERKN7cocos2d4RectE");
    redirect(make_frame, bind("createWithSpriteFrameName", make_wider_frame, Runs::outside));
    // The tables of battles place monsters for the upright field, which is as wide as half of this one and higher.
    patch(0x1ae2a70, 0x2a0003f3, 0x1101b813);  // MonsterParty::entryMonster: 110 to the right
    patch(0x1ae2a84, 0x2a0003f4, 0x51019014);  // 100 up
    set_y = game_symbol("_ZN10BattleUnit4setYEf"), set_default_y = game_symbol("_ZN10BattleUnit11setDefaultYEf");
    redirect(set_default_y, bind("setDefaultY", default_y_set, Runs::outside));
    // The fighters stand higher than on an upright field. The scene goes up as far, so that they stand on its ground (MissionBattleManager::setBackGround).
    patch(0x1af87e8, 0x51054018, 0x51072c18);  // 459 above the canvas instead of 336
    // Five party slots, each with space for an esper and the full level including +10.
    patch(0x26d0a8c, 0x52a85f48, 0x52a86d88);  // UnitPartyScrlObj::addObject: 236
    patch(0x1feec70, 0xbd423002, 0x1e2e1002);  // PartyUnitUI::setLayout: leave room for the level cap bonus at 1.0
    add_parade_party = game_symbol("_ZN22ParadeUnitPartyScrlObj9addObjectEiff");
    redirect(add_parade_party, bind("ParadeUnitPartyScrlObj::addObject", make_parade_party, Runs::outside));
    patch(0x23e2a28, 0x72a85a88, 0x72a86908);  // and one of six in Dark Visions, 106.25: 200.5 (ParadeUnitPartyScrlObj::addObject)
    patch(0x23d29ec, 0x72a85a9a, 0x72a8691a);  // the lines to their espers (ParadePartyCommonScene::setLayoutUnitBg)
    // The same in Clash of Wills, from 100 to 200, and pictures of 1.317 instead of 0.85.
    patch(0x24aade4, 0x52a85908, 0x52a86908);  // TfaUnitPartyScrlObj::addObject
    patch(0x24aae10, 0x72a7eb28, 0x72a7f508);
    patch(0x2497ff8, 0x52a8591a, 0x52a8691a);  // TfaReadyForMissionScene::setLayoutUnitBg
    patch(0x2492c2c, 0x52a8591a, 0x52a8691a);  // TfaReadyForMissionScene::updateBeastLines
    patch(0x2497240, 0x72a78469, 0x72a77ea9);  // the boss below: 0.0075 instead of 0.01 (TfaReadyForMissionScene::setLayoutBossAnimation)
    // The boss in the lower part of the page of Dark Visions has three quarters of its size: its scale is 3/100 instead of 1/100 of a number, in quarters.
    patch(0x23c489c, 0x72aa3d6a, 0x72a7ae2a);  // ParadeReadyForMissionScene::drawBossAnimation
    patch(0x23c48ac, 0x9365fd08, 0x9363fd08);
    patch(0x23c48b8, 0x1e220100, 0x1e02f900);
    // The menu of a unit without Brave Shift moves up what is below that. Here that is beside it, and stays.
    for (u64 at : {0x23dcbd8, 0x23dfbfc, 0x26ab6ac, 0x26ac640}) patch(at, 0x52b85b88, 0x52a00008);  // ParadeUnitMenuScene and UnitMenuScene: -110 in setLayout, setLayoutLeaderSkill
    // UnitDetailScene::setLayoutCharaResist adds the panel origin to the icons but only its Y to the
    // scrolling strip. Include the panel X in the clip and keep that same X for the swipe area.
    patch(0x25e2018, 0x4ea01c09, 0x1e292809);  // fadd s9, s0, s9 (local X + panel X)
    patch(0x25e2060, 0x4ea01c09, 0xd503201f);  // keep s9 across setClip instead of replacing it with local X
    patch(0x1a4ae94, 0x52800205, 0x52800265);  // the text on a medium button: 19 points instead of 16
    read_image = game_symbol("_ZN7cocos2d5Image17initWithImageDataEPKhlRKNSt6__ndk112basic_stringIcNS3_11char_traitsIcEENS3_9allocatorIcEEEE");
    redirect(read_image, bind_raw("initWithImageData", read_wide_image, Runs::outside));
    split_csv = game_symbol("_ZN11CommonUtils10getCsvListEPhm");
    redirect(split_csv, bind_raw("getCsvList", split_layout, Runs::outside));
}
