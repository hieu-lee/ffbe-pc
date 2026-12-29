// Window, start of the game and frame loop.
#include <windows.h>
#include <mmsystem.h>
#include <SDL.h>
#include <SDL_system.h>
#include <SDL_syswm.h>
#include <dwmapi.h>
#include <mimalloc.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <mutex>
#include <set>

#include "app.h"
#include "audio.h"
#include "control.h"
#include "faster.h"
#include "gl.h"
#include "gl_queue.h"
#include "guest.h"
#include "host.h"
#include "jni.h"
#include "libc.h"
#include "packs.h"
#include "phone.h"
#include "prefs.h"
#include "profile.h"
#include "saves.h"
#include "selftest.h"
#include "settings.h"
#include "translations.h"
#include "update.h"
#include "web.h"
#include "wide.h"

int screen_width = 720, screen_height = 1280;
bool headless = false;

static SDL_Window* window;
static std::atomic<bool> quitting;
static double frame_interval = 1.0 / 60;

static std::mutex work_lock;
static std::vector<std::function<void()>> work;

void post_to_game(std::function<void()> f) {
    std::lock_guard l(work_lock);
    work.push_back(std::move(f));
}
static void run_posted() {
    std::vector<std::function<void()>> now;
    {
        std::lock_guard l(work_lock);
        now.swap(work);
    }
    for (auto& f : now) f();
}

void set_frame_interval(double s) {
    if (s != frame_interval) logf("frame interval %.4f s", s);
    frame_interval = s;
}
void set_text_entry(bool on) { on ? SDL_StartTextInput() : SDL_StopTextInput(); }
void request_quit() { quitting = true; }
void quit_with_error() { quit_process(1); }
void show_message(const std::string& title, const std::string& text) {
    logf("message: %s: %s", title.c_str(), text.c_str());
    if (!headless) SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_INFORMATION, title.c_str(), text.c_str(), window);
}
void set_clipboard(const std::string& s) { SDL_SetClipboardText(s.c_str()); }

static void note_window();
static constexpr double kNever = -1000;
static struct { bool wanted, on, maximised; std::wstring screen; double asked = kNever, seen = kNever; SDL_Rect place; } phone;  // see phone_frame

void quit_process(int code) {
    logf("exit %d", code);
    if (window && !headless) note_window(), save_settings();
    take_all_fingers(false);
    if (window) {  // Windows keeps it until the memory is given back, which takes seconds; see lock_data_folder
        SDL_HideWindow(window);
        SDL_SetWindowTitle(window, "");
    }
    Preferences::flush_all();
    audio_finish_record();
    save_translations();
    gl_finish();  // nobody stops in the middle of the driver
    ExitProcess((UINT)code);
}

static void wait_for_process(DWORD id) {
    HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, id);
    if (!p) return;
    WaitForSingleObject(p, 20000);
    CloseHandle(p);
}

bool wide_next;
void restart_program(const std::wstring& more) {
    if (window && !headless) note_window(), save_settings();  // the new program reads them at once
    std::wstring line = GetCommandLineW();
    line = line.substr(0, line.find(L" --after ")) + L" --after " + std::to_wstring(GetCurrentProcessId()) + more + (wide_next ? L" --wide" : L" --upright");
    if (phone.wanted && line.find(L" --phone") == line.npos) line += L" --phone " + phone.screen;
    STARTUPINFOW start{};
    start.cb = sizeof start;
    PROCESS_INFORMATION p;
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &start, &p)) die("The game cannot start again. Please start it by hand.");
    logf("restart");
    request_quit();
}

void put_on_phone(struct HWND__* dialog) {
    if (!phone.wanted) return;
    SDL_Rect to = place_of_screen(phone.screen);
    RECT r;
    GetWindowRect(dialog, &r);
    SetWindowPos(dialog, nullptr, to.x + (to.w - r.right + r.left) / 2, to.y + (to.h - r.bottom + r.top) / 2, 0, 0, SWP_NOSIZE | SWP_NOZORDER);
}

struct HWND__* main_window() {
    SDL_SysWMinfo info;
    SDL_VERSION(&info.version);
    return SDL_GetWindowWMInfo(window, &info) ? info.info.win.window : nullptr;
}

// The window of another copy of this program. Its folder in the Explorer has the same title.
static HWND other_window() {
    wchar_t ours[MAX_PATH], theirs[MAX_PATH];
    GetModuleFileNameW(nullptr, ours, MAX_PATH);
    for (HWND w = nullptr; (w = FindWindowExW(nullptr, w, nullptr, L"Exvius"));) {
        DWORD id = 0, length = MAX_PATH;
        GetWindowThreadProcessId(w, &id);
        HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id);
        if (!p) continue;
        bool same = QueryFullProcessImageNameW(p, 0, theirs, &length) && !_wcsicmp(ours, theirs);
        CloseHandle(p);
        if (same) return w;
    }
    return nullptr;
}

// "ExviusPhone" is another start with --phone, with the number of the screen: \\.\DISPLAY2 is 2.
static const std::wstring kScreen = L"\\\\.\\DISPLAY";
static const UINT phone_message = RegisterWindowMessageW(L"ExviusPhone");

// Two games on one save would destroy it.
void lock_data_folder() {
    std::wstring name = L"Local\\exvius-";
    for (wchar_t c : plain_path(data_dir)) name += c == L'\\' || c == L':' ? L'_' : (wchar_t)towlower(c);
    static std::set<std::wstring> held;
    if (!held.insert(name).second) return;  // the player chose the same folder again
    HANDLE mutex = CreateMutexW(nullptr, TRUE, name.c_str());
    if (GetLastError() != ERROR_ALREADY_EXISTS) return;
    if (HWND other = other_window()) {
        if (phone.wanted) PostMessageW(other, phone_message, 0, wcstol(phone.screen.c_str() + kScreen.size(), nullptr, 10));
        SetForegroundWindow(other);
    }
    // Without a window of that name it is ending, see quit_process.
    else if (WaitForSingleObject(mutex, 20000) != WAIT_TIMEOUT) return;
    ExitProcess(0);
}

static Settings::Window& window_of(bool wide) { return wide ? settings.wide_one : settings.upright; }
static int monitor_of(const Settings::Window& w) {  // -1: none
    SDL_Rect r = {w.x, w.y, w.width, w.height};
    return w.x == kNoPlace ? -1 : SDL_GetRectDisplayIndex(&r);
}

// Remembers place and size of the window.
static void note_window() {
    if (headless || phone.on || settings.fullscreen || SDL_GetWindowFlags(window) & (SDL_WINDOW_MINIMIZED | SDL_WINDOW_MAXIMIZED)) return;
    Settings::Window& w = window_of(wide_screen);
    SDL_GetWindowSize(window, &w.width, &w.height);
    SDL_GetWindowPosition(window, &w.x, &w.y);
}

void switch_picture(bool wide) {
    settings.wide = wide_next = wide;
    if (!phone.on) SDL_RestoreWindow(window);  // a maximised window has no place of its own
    note_window();
    Settings::Window& next = window_of(wide);
    if (monitor_of(next) != monitor_of(window_of(wide_screen))) next = {};  // the picture stays where the player is, as large as fits there
    restart_program();
}

// A window without a frame. It is one line higher than the screen: a window of exactly its size would show
// the pictures past the desktop, and the driver of Intel then takes up to a second for each.
static void cover_screen(SDL_Rect r) {
    SDL_SetWindowBordered(window, SDL_FALSE);
    SDL_SetWindowPosition(window, r.x, r.y);  // first, because a screen of another scale changes the size
    SDL_SetWindowSize(window, r.w, r.h + 1);
    SDL_SetWindowPosition(window, r.x, r.y);
}

static void show_window() {
    const Settings::Window& w = window_of(wide_screen);
    if (settings.fullscreen) {
        SDL_Rect screen{};
        SDL_GetDisplayBounds(std::max(0, monitor_of(w)), &screen);
        return cover_screen(screen);
    }
    SDL_SetWindowBordered(window, SDL_TRUE);
    SDL_SetWindowPosition(window, w.x, w.y);
    SDL_SetWindowSize(window, w.width, w.height);
    SDL_SetWindowPosition(window, w.x, w.y);
}

void set_fullscreen(bool on) {
    if (phone.on) return;
    SDL_RestoreWindow(window);  // a maximised window has no place of its own to come back to
    note_window();
    settings.fullscreen = on;
    show_window();
}

static void window_size();
static void set_phone(bool on) {
    logf("phone %s", on ? "connected" : "gone");
    if (on) phone.maximised = false;
    for (int i = 0; i < 2; i++) {  // a minimised window can be a maximised one after the first time
        if (on && SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) phone.maximised = true;
        SDL_RestoreWindow(window);
    }
    note_window();
    phone.on = on;
    take_all_fingers(on);
    if (on) cover_screen(phone.place = use_phone_mode(phone.screen));
    else {
        use_own_mode(phone.screen);
        SDL_PumpEvents();  // SDL hears of the change
        show_window();
        if (phone.maximised) SDL_MaximizeWindow(window);
    }
    SDL_SetWindowAlwaysOnTop(window, on ? SDL_TRUE : SDL_FALSE);
    SDL_ShowCursor(on ? SDL_DISABLE : SDL_ENABLE);
    SDL_SetHint(SDL_HINT_MOUSE_FOCUS_CLICKTHROUGH, on ? "1" : "0");  // else the first tap would only make the window active
    window_size();
}

// Sunshine runs `Exvius.exe --phone` when a phone opens the game. After that the picture is turned whenever a phone
// is connected, and the window is as before when none is.
static void want_phone(const std::wstring& screen) { phone.wanted = true, phone.screen = screen, phone.asked = seconds(); }
static void phone_frame() {
    static double next;
    double now = seconds();
    if (!phone.wanted || now < next) return;
    next = now + 0.5;
    if (phone_connected()) phone.seen = now;
    bool on = now - phone.asked < 15 || now - phone.seen < 3;  // it takes a moment until the picture is sent
    if (on != phone.on) return set_phone(on);
    // Windows also moves and shrinks windows, some time after the mode of a screen has changed.
    int x, y, w, h;
    SDL_GetWindowPosition(window, &x, &y);
    SDL_GetWindowSize(window, &w, &h);
    if (on && (x != phone.place.x || y != phone.place.y || w != phone.place.w || h != phone.place.h + 1)) cover_screen(phone.place);
}

// ffbe-cli and a second start look for the window by its name. It has none while the program may start again.
static bool named;
static void name_window() {
    if (named || (update_open() && !title_seen())) return;
    SDL_SetWindowTitle(window, "Exvius");
    named = true;
}

static void open_window() {
    SDL_SetHint(SDL_HINT_WINDOWS_DPI_AWARENESS, "permonitorv2");
    SDL_SetHint(SDL_HINT_OPENGL_ES_DRIVER, "0");
    SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, "0");  // else the first finger would come as the mouse, too
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO | SDL_INIT_EVENTS)) die("SDL cannot start: %s", SDL_GetError());
    SDL_StopTextInput();  // SDL begins with it; here it is on only while the game has a text field open
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 2);
    SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0);
    SDL_GL_SetAttribute(SDL_GL_DEPTH_SIZE, 24);
    SDL_GL_SetAttribute(SDL_GL_STENCIL_SIZE, 8);
    SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1);
    auto [width, height, x, y] = window_of(wide_screen);
    SDL_Rect screen{};
    int monitor = std::max(0, x == kNoPlace ? monitor_of(window_of(!wide_screen)) : monitor_of(window_of(wide_screen)));
    SDL_GetDisplayUsableBounds(monitor, &screen);
    if (width < 200 || height < 200) {  // as large as the screen allows
        height = std::max(480, screen.h * 9 / 10);
        width = height * screen_width / screen_height;
        if (screen.w && width > screen.w * 9 / 10) width = screen.w * 9 / 10, height = width * screen_height / screen_width;
    }
    SDL_Point corner = {x + 40, y - 10};  // a part of the title bar
    bool visible = false;
    for (int i = 0; i < SDL_GetNumVideoDisplays(); i++) visible |= SDL_GetDisplayBounds(i, &screen) == 0 && x != kNoPlace && SDL_PointInRect(&corner, &screen);
    if (!visible) x = y = (int)SDL_WINDOWPOS_CENTERED_DISPLAY(monitor);
    u32 flags = SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE | SDL_WINDOW_ALLOW_HIGHDPI | (headless ? SDL_WINDOW_HIDDEN : 0);
    window = SDL_CreateWindow("", x, y, width, height, flags);
    if (!window) {
        logf("no OpenGL ES profile: %s", SDL_GetError());
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, 0);
        window = SDL_CreateWindow("", x, y, width, height, flags);
    }
    if (!window) die("Cannot open the window: %s", SDL_GetError());
    take_edges(main_window());
    if (!SDL_GL_CreateContext(window)) die("This PC has no OpenGL ES 2 driver: %s", SDL_GetError());
    // The driver has a thread of its own, and the game asks it something in every frame. It would first have to
    // show the last picture then, and wait for the screen. So it never waits; pace() does. Windows still shows
    // only whole pictures, because they go through the desktop.
    SDL_GL_SetSwapInterval(0);
    if (settings.fullscreen && !headless) settings.fullscreen = false, set_fullscreen(true);
    auto get = (const char*(WINAPI*)(unsigned))SDL_GL_GetProcAddress("glGetString");
    logf("OpenGL %s, %s", get(0x1f02), get(0x1f01));
}

// Waits until the next frame is due. Windows collects the frames when the screen begins with a new picture, and takes
// only those that the graphics chip has finished. When the game is as fast as the screen or a whole part of that, its
// frames shall be finished 4.5 ms before: later, two frames would often come for one picture and none for the next;
// earlier, a tap would take longer to be seen. When the graphics chip needs too long for that, a frame comes just
// before one picture begins and is shown with the next.
static void pace() {
    static double due = seconds();
    double interval = std::max(frame_interval, 1.0 / settings.frame_limit), now = seconds();
    due = std::max(due + interval, now - interval);  // never catch up more than one frame
    DWM_TIMING_INFO t{};
    t.cbSize = sizeof t;
    LARGE_INTEGER count, second;
    if (DwmGetCompositionTimingInfo(nullptr, &t) == S_OK && t.qpcRefreshPeriod) {
        QueryPerformanceFrequency(&second);
        QueryPerformanceCounter(&count);
        double period = (double)t.qpcRefreshPeriod / (double)second.QuadPart, rounds = interval / period;
        double shown = now - (double)(i64)(count.QuadPart - t.qpcVBlank) / (double)second.QuadPart;
        double wanted = std::max(period - gl_drawing() - 0.0045, -0.001);  // when to give a frame to Windows, after a picture began
        if (std::abs(rounds - std::round(rounds)) < 0.02 && rounds > 0.9) due -= std::remainder(gl_shown() - shown - wanted, period) * 0.05;
    }
    if (due - now > 0.0002) sleep_ns((i64)((due - now) * 1e9));
}

static void window_size() {
    int w, h;
    SDL_GL_GetDrawableSize(window, &w, &h);
    if (headless) w = screen_width, h = screen_height;
    if (w && h) gl_set_window(w, h, phone.on && w > h && !wide_screen);
}

static void start_game() {
    const char* helper = "org/cocos2dx/lib/Cocos2dxHelper";
    u64 on_load = game_symbol("JNI_OnLoad");
    logf("JNI_OnLoad gives %llx", (unsigned long long)guest_call(on_load, java_vm, 0));
    call_native(helper, "nativeSetAudioDeviceInfo", 0, 44100, 192);
    LocalFrame frame;
    call_native(helper, "nativeSetApkPath", new_string(kGuestFiles + "/exvius/data/static/client/game-assets.apk"));
    call_native(helper, "nativeSetContext", new_object("android/app/Activity"), new_object("android/content/res/AssetManager"));
    call_native("org/cocos2dx/lib/Cocos2dxActivity", "getGLContextAttrs");
    const char* renderer = "org/cocos2dx/lib/Cocos2dxRenderer";
    call_native(renderer, "nativeInit", screen_width, screen_height);
    call_native(renderer, "nativeOnSurfaceChanged", screen_width, screen_height);
    call_native(renderer, "nativeOnResume");  // the first one only counts; without it the game stays asleep after the next pause
}

static void touch(const char* method, int x, int y) {
    SDL_FPoint p = gl_place(x, y);
    send_touch(method, p.x, p.y);
}

// A minimised window is what the background is on the phone: no frames, no sound.
static bool asleep;
static void sleep_game(bool sleep) {
    if (sleep == asleep || (sleep && settings.run_minimised)) return;
    asleep = sleep;
    call_native("org/cocos2dx/lib/Cocos2dxRenderer", sleep ? "nativeOnPause" : "nativeOnResume");
    audio_pause(sleep);
}

// Touches of another program (ffbe-cli): the message "ExviusTouch" with 0 down, 1 move or 2 up and the place, x in the
// low and y in the high word, in pixels of the game's screen. The mouse and the focus stay with the player. A
// window that takes them has a property of that name.
static const wchar_t kTouch[] = L"ExviusTouch";
static const UINT touch_message = RegisterWindowMessageW(kTouch);
static void SDLCALL take_touch(void*, void*, unsigned message, Uint64 what, Sint64 place) {
    static const char* const methods[] = {"nativeTouchesBegin", "nativeTouchesMove", "nativeTouchesEnd"};
    if (message == phone_message) want_phone(kScreen + std::to_wstring(place));
    if (message != touch_message || what > 2 || (asleep && !what)) return;  // but a finger that is down can always go up
    post_to_game([=] { send_touch(methods[what], (float)LOWORD(place), (float)HIWORD(place)); });
}

static void paste_text() {
    char* s = SDL_GetClipboardText();
    std::string line = s ? s : "";
    SDL_free(s);
    type_text(line.substr(0, line.find_first_of("\r\n")));
}

// The mouse or a finger on the screen. The game follows only one, so it is the one that came last: with two thumbs a unit
// attacks when its finger goes up or when the next one comes down.
static constexpr SDL_FingerID kMouse = -1;
static struct { bool down; SDL_FingerID id; int x, y; } finger;
static void end_touch() {
    finger.down = false;
    touch("nativeTouchesEnd", finger.x, finger.y);
}
static void press_finger(SDL_FingerID id, int x, int y) {
    if (finger.down) end_touch();
    finger = {true, id, x, y};
    touch("nativeTouchesBegin", x, y);
}
static void move_finger(SDL_FingerID id, int x, int y) {
    if (!finger.down || finger.id != id || (finger.x == x && finger.y == y)) return;
    finger.x = x, finger.y = y;
    touch("nativeTouchesMove", x, y);
}
static void lift_finger(SDL_FingerID id) {
    if (finger.down && finger.id == id) end_touch();
}

static void events() {
    SDL_Event e;
    bool refresh = false;
    int scale_w, draw_w, h;
    SDL_GetWindowSize(window, &scale_w, &h);
    SDL_GL_GetDrawableSize(window, &draw_w, &h);
    auto pixel = [&](int v) { return scale_w ? v * draw_w / scale_w : v; };
    while (SDL_PollEvent(&e)) {
        switch (e.type) {
        case SDL_QUIT: quitting = true; break;
        case SDL_WINDOWEVENT:
            if (e.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) window_size();
            if (e.window.event == SDL_WINDOWEVENT_MINIMIZED) sleep_game(true);
            if (e.window.event == SDL_WINDOWEVENT_RESTORED || e.window.event == SDL_WINDOWEVENT_MAXIMIZED) {
                sleep_game(false);
                refresh = true;
            }
            if (e.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) refresh = true;
            break;
        case SDL_MOUSEBUTTONDOWN:
            if (e.button.button == SDL_BUTTON_LEFT) press_finger(kMouse, pixel(e.button.x), pixel(e.button.y));
            break;
        case SDL_MOUSEBUTTONUP:
            if (e.button.button == SDL_BUTTON_LEFT) lift_finger(kMouse);
            break;
        case SDL_MOUSEMOTION: move_finger(kMouse, pixel(e.motion.x), pixel(e.motion.y)); break;
        case SDL_FINGERDOWN: press_finger(e.tfinger.fingerId, (int)(e.tfinger.x * (float)draw_w), (int)(e.tfinger.y * (float)h)); break;
        case SDL_FINGERMOTION: move_finger(e.tfinger.fingerId, (int)(e.tfinger.x * (float)draw_w), (int)(e.tfinger.y * (float)h)); break;
        case SDL_FINGERUP: lift_finger(e.tfinger.fingerId); break;
        case SDL_TEXTINPUT: type_text(e.text.text); break;
        case SDL_KEYDOWN:
            if (SDL_IsTextInputActive()) {
                if (e.key.keysym.sym == SDLK_BACKSPACE) call_native("org/cocos2dx/lib/Cocos2dxRenderer", "nativeDeleteBackward");
                if (e.key.keysym.sym == SDLK_RETURN || e.key.keysym.sym == SDLK_KP_ENTER) type_text("\n");
                if (e.key.keysym.sym == SDLK_v && e.key.keysym.mod & KMOD_CTRL) paste_text();
            }
            if (e.key.keysym.sym == SDLK_F11 || (e.key.keysym.sym == SDLK_RETURN && e.key.keysym.mod & KMOD_ALT)) { set_fullscreen(!settings.fullscreen); break; }
            if (e.key.keysym.sym == SDLK_F1) { show_settings(); break; }
            if (!e.key.repeat && !finger.down && !SDL_IsTextInputActive()) {  // the mouse is the same finger
                int unit = e.key.keysym.scancode - SDL_SCANCODE_1 + 1, pad = e.key.keysym.scancode - SDL_SCANCODE_KP_1 + 1;
                if (unit >= 1 && unit <= 6) press_unit(unit);
                if (pad >= 1 && pad <= 6) press_unit(pad);
            }
            if (e.key.keysym.sym == SDLK_ESCAPE && !e.key.repeat && !cancel_question()) call_native("com/square_enix/android_googleplay/FFBEWW/LapisJNI", "backButtonCallback");
            break;
        }
    }
    if (refresh && !headless && !(SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED)) {
        gl_restore_window();
        window_size();
    }
}

int main() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    program_dir = exe;
    program_dir.resize(program_dir.rfind(L'\\'));
    load_settings();
    wide_screen = settings.wide;
    data_dir = settings.data.empty() ? program_dir + L"\\data" : settings.data;
    std::wstring shot, script, selftest, index;
    double run_for = 0, profile_from = -1, profile_to = -1;
    bool restarted = false, trial = false, updating = false, look = true;
    int width = 0, height = 0;
    int count;
    wchar_t** words = CommandLineToArgvW(GetCommandLineW(), &count);  // those of main cannot have every letter
    std::vector<std::string> args;
    for (int i = 1; i < count; i++) args.push_back(narrow(words[i]));
    if (!args.empty() && args[0].starts_with("@")) {  // one argument for each line of a file
        std::string text;
        read_file(wide(args[0].substr(1)), text);
        args.erase(args.begin());
        std::vector<std::string> more = lines_of(text);
        args.insert(args.begin(), more.begin(), more.end());
    }
    for (size_t i = 0; i < args.size(); i++) {
        std::string a = args[i];
        auto next = [&] { return i + 1 < args.size() ? args[++i] : std::string(); };
        if (a == "--data") data_dir = wide(next());
        else if (a == "--hidden") headless = true;
        else if (a == "--index") index = wide(next());
        else if (a == "--shot") shot = wide(next());
        else if (a == "--seconds") run_for = atof(next().c_str());
        else if (a == "--proxy") {
            if (!packs_set_proxy(next())) die("--proxy needs the address of an HTTP proxy, for example http://user:password@host:8080");
        }
        else if (a == "--no-update") look = false;
        else if (a == "--update") updating = true;
        else if (a == "--trial") trial = true;
        else if (a == "--latest") packs_latest = next();
        else if (a == "--latest-program") program_latest = next();
        else if (a == "--no-picture") gl_no_picture = true;
        else if (a == "--phone") want_phone(find_phone_screen(i + 1 < args.size() && args[i + 1][0] != '-' ? wide(next()) : L""));
        else if (a == "--wide") wide_screen = true;
        else if (a == "--upright") wide_screen = false;
        else if (a == "--wide-files") wide_folder = wide(next());
        else if (a == "--window") sscanf(next().c_str(), "%dx%d", &width, &height);
        else if (a == "--after") wait_for_process((DWORD)atoi(next().c_str())), restarted = true;
        else if (a == "--verbose") log_level = 2;
        else if (a == "--selftest") selftest = wide(next());
        else if (a == "--volume") settings.volume = atoi(next().c_str());
        else if (a == "--record") audio_record(wide(next()).c_str());
        else if (a == "--script") script = wide(next());
        else if (a == "--control") control_folder(wide(next()));
        else if (a == "--profile") profile_from = atof(next().c_str()), profile_to = atof(next().c_str());
        else if (a == "--trace") trace_after = next();
        else if (a == "--check") check_shortcuts = true;
        else if (a == "--leaks") trace_memory = true;
        else if (a == "--time") timed_imports = next();
    }
    if (trial) wide_screen = false;  // its script taps on the upright title
    wide_next = wide_screen;
    if (wide_screen) std::swap(screen_width, screen_height);
    if (restarted) phone.asked = kNever;  // by the player, who may be at the PC again
    data_dir = long_path(data_dir);
    make_parents(data_dir + L"\\");
    lock_data_folder();
    open_log(data_dir + L"\\log.txt");
    logf("version %s of this program", program_version.c_str());
    if (trial) {  // of a new version by update.cpp: this folder is data\update\trial or data\update-program\trial, with a copy of the saves
        // An older version of this program may have started this one, so the places and the arguments of a trial must stay.
        std::wstring update = data_dir.substr(0, data_dir.rfind(L'\\')), game = update.substr(0, update.rfind(L'\\'));
        packs_use_folders(update + L"\\packs.json", {update + L"\\files\\", game + L"\\files\\"});
    } else if (!index.empty()) {  // development: missing files are loaded while playing
        if (std::string error = packs_use_index(index); !error.empty()) die("%s", error.c_str());
    } else {
        if (!prepare_data()) return 1;
        updating ? update_game() : look_for_update(look);
    }
    make_parents(data_dir + L"\\files\\");
    make_parents(data_dir + L"\\shared_prefs\\");
    make_parents(data_dir + L"\\proc\\self\\");
    write_file(data_dir + L"\\proc\\self\\cmdline", std::string("com.exvius.offline.test") + '\0');
    install_crash_handler();
    timeBeginPeriod(1);
    mi_option_set(mi_option_purge_delay, 1000);  // a page needs the memory of the one before again
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);  // before what other programs do in the background

    open_saves();
    if (width) window_of(wide_screen) = {width, height};
    open_window();
    if (!trial) name_window();
    SDL_SetWindowsMessageHook(take_touch, nullptr);
    SetPropW(main_window(), kTouch, (HANDLE)1);
    init_libc();
    if (trace_memory) trace_memory_calls();
    init_stdio();
    init_threads();
    init_android();
    init_gl();
    init_audio();
    audio_set_volume((float)settings.volume / 100);
    init_jni();
    window_size();
    if (profile_from == 0) profile_start();  // from the start of the library
    double t = seconds();
    load_game(narrow(data_dir) + "\\libgame.so");
    logf("library loaded in %.2f s", seconds() - t);
    t = seconds();
    check_game();
    if (selftest.empty()) use_faster_functions();  // the test compares them with the originals
    if (selftest.empty()) init_layouts();
    load_translations();
    run_constructors(game);
    logf("constructors in %.2f s", seconds() - t);
    if (!selftest.empty()) quit_process(run_selftest(selftest) ? 0 : 1);
    t = seconds();
    start_game();
    logf("game started in %.2f s", seconds() - t);

    gl_start_frames(window);
    if (!script.empty()) control_script(script);
    double last = seconds(), shown = 0, previous = last, work = 0;
    int frames = 0;
    while (!quitting) {
        if (profile_from > 0 && seconds() > profile_from) profile_from = 0, profile_start();
        if (profile_from == 0 && profile_to > 0 && seconds() > profile_to) profile_to = 0, profile_stop(data_dir + L"\\profile.txt");
        if (!trial) name_window();
        if (update_found() && !named) {
            restart_program(L" --update");
            break;
        }
        bool loading = game_is_loading();  // then no frame waits, and not all are shown
        if (!loading && !asleep) pace();
        events();  // after the wait, so that a frame shows what the player did just before it
        web_frame();
        phone_frame();
        if (asleep) {
            SDL_WaitEventTimeout(nullptr, 100);
            continue;
        }
        double begin = seconds();
        note_frame(work, begin - previous);
        previous = begin;
        run_posted();
        gl_begin_frame();
        call_native("org/cocos2dx/lib/Cocos2dxRenderer", "nativeRender");
        frames++;
        control_frame();
        if (!shot.empty() && seconds() > run_for && gl_has_picture()) {
            save_png(shot);
            if (log_level < 3) log_all_guest_threads();
            break;
        }
        double now = seconds();
        work = now - begin;
        if (work > 0.1) logf("a frame took %d ms%s", (int)(work * 1000), loading ? " while loading" : "");
        bool show = !loading || now - shown > 1.0 / settings.frame_limit;
        if (SDL_GetWindowFlags(window) & SDL_WINDOW_MINIMIZED) show = false;
        if (show) gl_turn();
        gl_end_frame(show);
        now = seconds();
        if (show) shown = now;
        if (now - last > 10) {
            logf("%.1f frames per second", frames / (now - last));
            frames = 0;
            last = now;
        }
        if (run_for && shot.empty() && now > run_for) break;
    }
    quit_process(0);
}
