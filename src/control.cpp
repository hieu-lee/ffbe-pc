#include "control.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <deque>
#include <unordered_map>

#include "app.h"
#include "audio.h"
#include "faster.h"
#include "gl.h"
#include "guest.h"
#include "host.h"
#include "jni.h"
#include "profile.h"
#include "saves.h"
#include "tables.h"
#include "web.h"
#include "wide.h"

// ---- the scene graph. The offsets come from the getters of this libgame.so; ffbe-cli found them.

using Matrix = std::array<float, 16>;
static constexpr Matrix kIdentity = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};

template <class T> static T at(u64 a) { T x; memcpy(&x, (void*)a, sizeof x); return x; }
static u64 pointer(u64 a) { return at<u64>(a); }

static std::string std_string(u64 a) {
    u8 first = at<u8>(a);
    return first & 1 ? std::string((char*)pointer(a + 16), pointer(a + 8)) : std::string((char*)a + 1, first >> 1);
}

struct Class { std::string name; bool label; };
static const Class& class_of(u64 object) {
    static std::unordered_map<u64, Class> known;
    u64 table = pointer(object);
    auto [i, fresh] = known.try_emplace(table);
    if (!fresh) return i->second;
    u64 type = pointer(table - 8);
    const char* name = (char*)pointer(type + 8);
    while (*name >= '0' && *name <= '9') name++;
    i->second.name = name;
    for (int depth = 0; depth < 12; depth++) {
        if (!strcmp((char*)pointer(type + 8), "N7cocos2d5LabelE")) i->second.label = true;
        const char* kind = (char*)pointer(pointer(pointer(type) - 8) + 8);
        if (!strstr(kind, "__si_class")) break;
        type = pointer(type + 16);
    }
    return i->second;
}

static Matrix multiply(const Matrix& a, const Matrix& b) {
    Matrix r{};
    for (int c = 0; c < 4; c++)
        for (int k = 0; k < 4; k++)
            for (int i = 0; i < 4; i++) r[c * 4 + k] += a[i * 4 + k] * b[c * 4 + i];
    return r;
}

struct Rect { float x0, y0, x1, y1; };
static Rect overlap(const Rect& a, const Rect& b) { return {std::max(a.x0, b.x0), std::max(a.y0, b.y0), std::min(a.x1, b.x1), std::min(a.y1, b.y1)}; }
static bool empty(const Rect& r) { return r.x1 <= r.x0 || r.y1 <= r.y0; }

struct Item { char kind; Rect at; std::string text; };  // t text, b button, x button that is off, i picture

static u64 director() { return pointer(game.base + 0x3efd320); }
static u64 running_scene() { u64 d = director(); return d ? pointer(d + 0x160) : 0; }

struct Reader {
    Matrix camera = kIdentity;
    Rect viewport{};
    std::vector<Item> items;
    std::unordered_map<u64, std::string> textures;
    bool pictures;

    Rect place(const Matrix& m, float w, float h) const {
        Matrix t = multiply(camera, m);
        auto point = [&](float x, float y) {
            float k = t[3] * x + t[7] * y + t[15], nx = (t[0] * x + t[4] * y + t[12]) / k, ny = (t[1] * x + t[5] * y + t[13]) / k;
            return std::pair(viewport.x0 + (nx + 1) / 2 * viewport.x1, (float)screen_height - (viewport.y0 + (ny + 1) / 2 * viewport.y1));
        };
        auto [ax, ay] = point(0, 0);
        auto [bx, by] = point(w, h);
        return {std::min(ax, bx), std::min(ay, by), std::max(ax, bx), std::max(ay, by)};
    }

    static Matrix world(u64 node) {
        std::vector<u64> chain;
        for (; node && chain.size() < 64; node = pointer(node + 0x190)) chain.push_back(node);
        Matrix m = kIdentity;
        for (size_t i = chain.size(); i--;) m = multiply(m, at<Matrix>(chain[i] + 0xcc));
        return m;
    }

    void walk(u64 node, const Matrix& parent, Rect clip, int depth) {
        if (depth > 48 || at<u8>(node + 0x1f9) != 1 || at<u8>(node + 0x218) < 8) return;
        const Class& c = class_of(node);
        Matrix m = multiply(parent, at<Matrix>(node + 0xcc));
        Rect r = place(m, at<float>(node + 0x80), at<float>(node + 0x84));
        if (c.name == "ScrlLayer") {
            auto k = at<std::array<float, 4>>(node + 0x4a4);
            if (k[2] > 1 && k[3] > 1) {
                Matrix t = kIdentity;
                t[12] = k[0], t[13] = k[1];
                clip = overlap(clip, place(t, k[2], k[3]));
            }
        }
        Rect seen = overlap(r, clip);
        if (!empty(seen)) {
            if (c.name == "SpriteButton") {
                u64 base = pointer(node + 0x360);
                if (base) seen = overlap(place(world(base), at<float>(base + 0x80), at<float>(base + 0x84)), clip);
                items.push_back({at<u8>(node + 0x310) ? 'b' : 'x', seen, ""});
            } else if (c.name == "TouchObject") {
                items.push_back({'b', seen, ""});
            } else if (c.label) {
                std::string t = std_string(node + 0x328);
                std::replace(t.begin(), t.end(), '\n', ' ');
                if (!t.empty()) items.push_back({'t', seen, t});
            } else if (pictures && c.name.find("Sprite") != std::string::npos && c.name.find("Batch") == std::string::npos) {
                auto i = textures.find(pointer(node + 0x368));
                auto k = at<std::array<float, 4>>(node + 0x408);
                char b[64];
                snprintf(b, sizeof b, "@%g,%g,%g,%g", k[0], k[1], k[2], k[3]);
                items.push_back({'i', seen, (i == textures.end() ? "?" : i->second) + b});
            }
        }
        u64 child = pointer(node + 0x178), end = pointer(node + 0x180);
        for (; child < end; child += 8) walk(pointer(child), m, clip, depth + 1);
    }

    // Everything that is there, one line each, below what holds it. A layer of the game has its number.
    void tree(u64 node, const Matrix& parent, int depth, std::string& out) {
        if (depth > 48 || at<u8>(node + 0x1f9) != 1) return;
        const Class& c = class_of(node);
        Matrix m = multiply(parent, at<Matrix>(node + 0xcc));
        Rect r = place(m, at<float>(node + 0x80), at<float>(node + 0x84));
        char b[160];
        snprintf(b, sizeof b, "%*s%s %.0f,%.0f %.0fx%.0f @%llx", depth, "", c.name.c_str(), r.x0, r.y0, r.x1 - r.x0, r.y1 - r.y0, (unsigned long long)node);
        std::string line = b;
        if (c.name == "ScrlLayer") {
            auto k = at<std::array<float, 4>>(node + 0x4a4);
            u64 all = pointer(pointer(guest_call(game_symbol("_ZN9GameLayer6sharedEv")) + 0x28) + 0x30);
            for (int i = 0; i < at<i32>(all); i++)
                if (pointer(pointer(all + 16) + (u64)i * 8) == node) line += " layer " + std::to_string(i);
            snprintf(b, sizeof b, " clip %g,%g %gx%g", k[0], k[1], k[2], k[3]);
            line += b;
            if (pointer(node + 0x178) == pointer(node + 0x180)) return;
        }
        if (c.name == "EdgeAnime") line += " cgs " + std::to_string((int)guest_call(game_symbol("_ZN9EdgeAnime14getActiveCgsIDEv"), node));
        if (int tag = at<i32>(node + 0x1a0); tag != -1) line += " tag " + std::to_string(tag);
        if (at<u8>(node + 0x218) < 255) line += " alpha " + std::to_string(at<u8>(node + 0x218));
        if (c.label) line += " \"" + std_string(node + 0x328) + "\"";
        else if (c.name.find("Sprite") != std::string::npos && c.name.find("Batch") == std::string::npos && c.name.find("Button") == std::string::npos) {
            auto i = textures.find(pointer(node + 0x368));
            auto k = at<std::array<float, 4>>(node + 0x408);
            snprintf(b, sizeof b, "@%g,%g,%g,%g", k[0], k[1], k[2], k[3]);
            if (i != textures.end()) line += " " + i->second + b;
        }
        out += line + "\n";
        u64 child = pointer(node + 0x178), end = pointer(node + 0x180);
        for (; child < end; child += 8) tree(pointer(child), m, depth + 1, out);
    }

    explicit Reader(bool with_pictures) : pictures(with_pictures) {
        u64 scene = running_scene();
        if (!scene) return;
        u64 view = pointer(director() + 0x110);
        viewport = at<Rect>(view + 0x34);
        for (u64 c = pointer(scene + 0x178); c < pointer(scene + 0x180); c += 8)
            if (class_of(pointer(c)).name.find("Camera") != std::string::npos) {
                camera = multiply(at<Matrix>(pointer(c) + 0x300), at<Matrix>(pointer(c) + 0x340));
                break;
            }
        if (pictures)
            for (u64 n = pointer(pointer(director() + 0x118) + 0x158); n; n = pointer(n)) textures[pointer(n + 0x28)] = std_string(n + 0x10);
        if (wide_screen) wide_view(true);
        walk(scene, kIdentity, {0, 0, (float)screen_width, (float)screen_height}, 0);
        if (wide_screen) wide_view(false);
    }
};

static std::string scene_name() {
    u64 s = running_scene();
    return s ? class_of(s).name : "";
}

// A battle remains on the director's stack while its menus and target pickers cover it.
static bool battle_open() {
    u64 d = director();
    if (!d) return false;
    for (u64 p = pointer(d + 0x178), end = pointer(d + 0x180); p < end; p += sizeof(u64))
        if (u64 scene = pointer(p); scene && class_of(scene).name.ends_with("BattleScene")) return true;
    return false;
}

static std::string describe_items(const std::vector<Item>& items) {
    std::string r = "scene " + scene_name() + "\n";
    for (auto& i : items) {
        char b[64];
        snprintf(b, sizeof b, "%c %4.0f %4.0f %4.0f %4.0f ", i.kind, i.at.x0, i.at.y0, i.at.x1, i.at.y1);
        r += b + i.text + "\n";
    }
    return r;
}

std::string screen_text() { return describe_items(Reader(false).items); }

// ---- commands

// The dialogs of the save menu delete the labels of the menu below them, and the game would use
// those again the next time (it crashes there on a phone too). So a used menu gets a new title screen,
// and taps wait until that has built its menu.
static bool title_ready, title_was_ready;
void title_is_ready() { title_ready = title_was_ready = true; }
bool title_seen() { return title_was_ready; }
void renew_title() {
    if (scene_name() != "TitleScene") return;
    title_ready = false;
    guest_call(game_symbol("_ZN9GameScene22changeSceneWithSceneIDEib"), running_scene(), 4, 0);
}

static void move_touch(float x, float y) {
    LocalFrame frame;
    call_native("org/cocos2dx/lib/Cocos2dxRenderer", "nativeTouchesMove", new_array<int>("[I", {0}), new_array<float>("[F", {x}), new_array<float>("[F", {y}));
}

// A page of the game hears of a finger that moves only when it was more than 11 points away from its start before that
// move. A quick swipe can come as a single move, most of all through a network. The page would then see a finger go down
// and up, and press a button. So the finger first stops just past that distance.
void send_touch(const char* method, float x, float y) {
    static constexpr float kFar = 14;
    static float from_x, from_y;
    static bool far_away;
    if (!title_ready && scene_name() == "TitleScene") return;
    if (wide_screen && wide_touch(method, x, y, scene_name())) return;
    if (!strcmp(method, "nativeTouchesMove")) {
        float way = std::hypot(x - from_x, y - from_y);
        if (way > kFar && !far_away) move_touch(from_x + (x - from_x) * kFar / way, from_y + (y - from_y) * kFar / way);
        far_away = way >= kFar;
        return move_touch(x, y);
    }
    from_x = x, from_y = y, far_away = false;
    call_native("org/cocos2dx/lib/Cocos2dxRenderer", method, 0, x, y, 0.0f);  // the last one is a delay in seconds
}

// The game follows one finger only. So a key touches and lets go at once, and keys pressed together all count.
void press_unit(int unit) {
    if (!scene_name().ends_with("BattleScene")) return;
    float x = unit % 2 ? 180.0f : 540.0f, y = 815.0f + 130.0f * (float)((unit - 1) / 2);
    if (wide_screen) x = 170.0f + 320.0f * (float)((unit - 1) % 3), y = 565.0f + 86.0f * (float)((unit - 1) / 3);
    send_touch("nativeTouchesBegin", x, y);
    send_touch("nativeTouchesEnd", x, y);
}

void type_text(const std::string& text) {
    LocalFrame frame;
    call_native("org/cocos2dx/lib/Cocos2dxRenderer", "nativeInsertText", new_string(text));
}

static std::deque<std::string> waiting;
static std::wstring folder;
static bool scripted;
static std::string reply;
static double started;       // of the current command
static bool begun;
static struct { bool down = false; float x0, y0, x1, y1; double start, seconds; } finger;

static std::vector<std::string> words(const std::string& line) {
    std::vector<std::string> r;
    for (size_t i = 0; i < line.size();) {
        if (line[i] == ' ' || line[i] == '\r') { i++; continue; }
        size_t e = line[i] == '"' ? line.find('"', i + 1) : line.find_first_of(" \r", i);
        if (line[i] == '"') i++;
        e = std::min(e, line.size());
        r.push_back(line.substr(i, e - i));
        i = e + 1;
    }
    return r;
}

// The nth label with exactly this text, else the nth that contains it.
static const Item* find_text(const std::vector<Item>& items, const std::string& text, int nth) {
    for (bool exact : {true, false}) {
        int left = nth;
        for (auto& i : items)
            if (i.kind == 't' && (exact ? i.text == text : i.text.find(text) != std::string::npos) && left-- == 0) return &i;
    }
    return nullptr;
}

static void press(float x0, float y0, float x1, float y1, double seconds_down) {
    finger = {true, x0, y0, x1, y1, seconds(), seconds_down};
    send_touch("nativeTouchesBegin", x0, y0);
}

static Result run(const std::vector<std::string>& w) {
    double elapsed = seconds() - started;
    auto number = [&](size_t i, double otherwise) { return i < w.size() ? atof(w[i].c_str()) : otherwise; };
    const std::string& c = w[0];
    if (c == "tap" || c == "hold" || c == "drag") {
        if (finger.down) return kAgain;
        if (begun) return elapsed > 0.05 ? kDone : kAgain;
        double time = c == "hold" ? 1.2 : 0.08;
        if (c == "drag") press((float)number(1, 0), (float)number(2, 0), (float)number(3, 0), (float)number(4, 0), number(5, 0.4));
        else if (w.size() > 2 && isdigit((u8)w[1][0]) && isdigit((u8)w[2][0])) press((float)number(1, 0), (float)number(2, 0), (float)number(1, 0), (float)number(2, 0), time);
        else {
            Reader r(false);
            const Item* i = w.size() > 1 ? find_text(r.items, w[1], (int)number(2, 0)) : nullptr;
            if (!i) return elapsed < 5 ? kAgain : kFailed;
            float x = (i->at.x0 + i->at.x1) / 2, y = (i->at.y0 + i->at.y1) / 2;
            press(x, y, x, y, time);
        }
        begun = true;
        return kAgain;
    }
    if (c == "wait" && w.size() > 1 && w[1] == "title") return title_ready && scene_name() == "TitleScene" ? kDone : elapsed < number(2, 90) ? kAgain : kFailed;
    if (c == "wait" && w.size() > 1 && w[1] == "play") {  // a page where the player can do something, behind the title
        std::string scene = scene_name();
        bool there = !scene.empty() && !game_is_loading() && scene != "TitleScene" && scene != "BaseScene" && scene != "StepScene";
        return there ? kDone : elapsed < number(2, 90) ? kAgain : kFailed;
    }
    if (c == "wait" && w.size() > 2) {
        bool ok;
        if (w[1] == "scene") ok = scene_name() == w[2];
        else {
            bool there = find_text(Reader(false).items, w[2], 0);
            ok = w[1] == "gone" ? !there : there;
        }
        return ok ? kDone : elapsed < number(3, 30) ? kAgain : kFailed;
    }
    if (c == "expect" && w.size() > 1) return find_text(Reader(false).items, w[1], 0) ? kDone : kFailed;
    if (c == "sleep") return elapsed < number(1, 1) ? kAgain : kDone;
    if (c == "screen") { reply += screen_text(); return kDone; }
    if (c == "pictures") { reply += describe_items(Reader(true).items); return kDone; }
    if (c == "tree") { Reader(true).tree(running_scene(), kIdentity, 0, reply); return kDone; }
    if (c == "shot" && w.size() > 1 && !gl_has_picture()) return kAgain;
    if (c == "shot" && w.size() > 1) {
        bool whole = w[1].find(':') != w[1].npos || w[1].starts_with("\\\\");  // with a drive or a server
        return save_png(whole ? wide(w[1]) : program_dir + L"\\" + wide(w[1])) ? kDone : kFailed;
    }
    if (c == "type" && w.size() > 1) { type_text(w[1]); return kDone; }
    if (c == "battlefx" && w.size() == 2 && scene_name() == "WaveBattleScene") {
        // Replay a field effect behind the fighters through the same GameUtils::playBattleEffectWithGroupID
        // entry as BattleUnit. No skill, damage or gauge changes. See tests/wide-effects.py.
        u64 manager = pointer(running_scene() + 0x5f8);
        if (!manager) return kFailed;
        float field[] = {0, 0, at<float>(manager + 0x340), at<float>(manager + 0x344)};
        guest_call(game.base + 0x13472a0, 2, atoi(w[1].c_str()), field, 0, 50, 0, 0, 0);
        return kDone;
    }
    if (c == "units" && w.size() > 1) {  // the keys 1 to 6, pressed together
        for (char unit : w[1]) press_unit(unit - '0');
        return kDone;
    }
    if (c == "scene" && w.size() > 1 && wide_screen) { wide_show_scene((int)number(1, 0)); return kDone; }  // see tools/scenes.py
    if (c == "layouts") { reload_wide_layouts(); return kDone; }  // the next page takes the changed file
    if (c == "enter") { type_text("\n"); return kDone; }
    if (c == "pick" && w.size() > 1) { saves_pick(wide(w[1])); return kDone; }
    if (c == "back") { call_native("com/square_enix/android_googleplay/FFBEWW/LapisJNI", "backButtonCallback"); return kDone; }
    if (c == "page") {
        Result r = page_command(w, begun, reply);
        begun = true;
        return r;
    }
    if (c == "sound") { reply += "loudest sample " + std::to_string(audio_level()) + "\n"; return kDone; }
    if (c == "peek" && w.size() > 1) {  // a word of the library's data, address in hexadecimal
        char b[48];
        snprintf(b, sizeof b, "%s %016llx\n", w[1].c_str(), (unsigned long long)at<u64>(game.base + strtoull(w[1].c_str(), nullptr, 16)));
        reply += b;
        return kDone;
    }
    if (c == "frames") { reply += frame_report() + import_time_report(); return kDone; }
    if (c == "profile" && w.size() > 1) { w[1] == "start" ? profile_start() : profile_stop(data_dir + L"\\profile.txt", w.size() > 2 ? w[2] : ""); return kDone; }
    if (c == "memory") { reply += memory_report(w.size() > 1); return kDone; }  // `memory all` for the pieces and classes
    if (c == "leaks" && trace_memory) {  // `leaks mark` before and after some rounds of the same, some more rounds, then `leaks`; or `leaks all`
        if (w.size() > 1 && w[1] == "mark") mark_leaks();
        else reply += leak_report(w.size() > 1);
        return kDone;
    }
    if (c == "threads") { log_all_guest_threads(); return kDone; }
    if (c == "log") { logf("control: %s", w.size() > 1 ? w[1].c_str() : ""); return kDone; }
    if (c == "quit") { request_quit(); return kDone; }
    logf("control: unknown command %s", c.c_str());
    return kFailed;
}

void control_script(const std::wstring& path) {
    std::string text;
    if (!read_file(path, text)) die("Cannot read the script");
    scripted = true;
    for (const std::string& line : lines_of(text)) waiting.push_back(line);
}

void control_folder(const std::wstring& path) {
    folder = path;
    make_parents(folder + L"\\");
}

static void answer() {
    write_file(folder + L"\\reply.tmp", reply + "end\n");
    MoveFileExW((folder + L"\\reply.tmp").c_str(), (folder + L"\\reply.txt").c_str(), MOVEFILE_REPLACE_EXISTING);
    reply.clear();
}

static std::string last_scene;
bool game_is_loading() {
    for (const char* s : {"StartupScene", "PostStartupScene", "InitializeScene", "DownloadSequencePopup", "ConnectScene", "LoginScene"})
        if (last_scene == s) return true;
    return false;
}

void control_frame() {
    if (!battle_open()) give_back_lost_objects(running_scene());  // its menus count as pages, and it may still know a unit that left
    if (std::string scene = scene_name(); scene != last_scene) {
        if (scene == "TitleScene" && last_scene == "ConfirmScene") renew_title();
        if (scene != "TitleScene") title_ready = false;
        // The start needs much that is hardly ever read again. Windows may now compress what is not used soon; what is
        // needed comes back at once.
        if (scene == "HomeScene" && last_scene == "LoginScene") pack_tables(), SetProcessWorkingSetSize(GetCurrentProcess(), (SIZE_T)-1, (SIZE_T)-1);
        last_scene = scene;
    }
    if (finger.down) {
        double part = (seconds() - finger.start) / finger.seconds;
        float p = (float)std::min(part, 1.0), x = finger.x0 + (finger.x1 - finger.x0) * p, y = finger.y0 + (finger.y1 - finger.y0) * p;
        if (finger.x0 != finger.x1 || finger.y0 != finger.y1) send_touch("nativeTouchesMove", x, y);
        if (part >= 1) {
            send_touch("nativeTouchesEnd", x, y);
            finger.down = false;
            started = seconds();
        }
    }
    if (waiting.empty() && !folder.empty()) {
        std::string text;
        std::wstring file = folder + L"\\cmd.txt";
        if (!read_file(file, text)) return;
        DeleteFileW(file.c_str());
        for (const std::string& line : lines_of(text)) waiting.push_back(line);
        if (waiting.empty()) waiting.push_back("#");
    }
    static bool broken;  // a script failed; its last command is the picture of that
    while (!waiting.empty()) {
        std::vector<std::string> w = words(waiting.front());
        if (!w.empty() && w[0][0] != '#') {
            if (!started) started = seconds();
            Result r = run(w);
            if (r == kAgain) return;
            if (r == kFailed) {
                std::string line = waiting.front();
                logf("control: FAILED %s\n%s", line.c_str(), screen_text().c_str());
                reply += "FAILED " + line + "\n";
                waiting.clear();
                begun = false;
                started = 0;
                if (!scripted || broken) break;
                broken = true;
                waiting.push_back("shot \"" + narrow(data_dir) + "\\failed.png\"");
                continue;
            }
        }
        waiting.pop_front();
        begun = false;
        started = 0;
    }
    if (broken) quit_with_error();
    if (scripted) request_quit();
    else if (!folder.empty()) answer();
}
