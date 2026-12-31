#include "settings.h"

#include <windows.h>
#include <commctrl.h>
#include <shlobj.h>

#include <json.hpp>
#include <atomic>
#include <thread>

#include "app.h"
#include "audio.h"
#include "guest.h"
#include "host.h"
#include "packs.h"
#include "update.h"

using nlohmann::json;

Settings settings;
static std::wstring settings_file() { return program_dir + L"\\settings.json"; }

static Settings::Window window_from(const json& j) { return {j.value("width", 0), j.value("height", 0), j.value("x", kNoPlace), j.value("y", kNoPlace)}; }

void load_settings() {
    std::string text;
    if (!read_file(settings_file(), text)) return;
    json j = json::parse(text, nullptr, false);
    if (!j.is_object()) return;
    try {
        settings.upright = window_from(j);
        settings.wide_one = window_from(j.value("wide_window", json::object()));
        settings.fullscreen = j.value("fullscreen", false);
        settings.wide = j.value("wide", false);
        settings.volume = std::clamp(j.value("volume", 100), 0, 100);
        settings.frame_limit = j.value("frame_limit", 60) == 30 ? 30 : 60;
        settings.run_minimised = j.value("run_minimised", false);
        settings.update = j.value("update", true);
        settings.data = wide(j.value("data", ""));
    } catch (json::exception&) { settings = {}; }
}

void save_settings() {
    const auto &a = settings.upright, &b = settings.wide_one;
    json j = {{"width", a.width}, {"height", a.height}, {"x", a.x}, {"y", a.y},
              {"wide_window", {{"width", b.width}, {"height", b.height}, {"x", b.x}, {"y", b.y}}},
              {"fullscreen", settings.fullscreen}, {"wide", settings.wide},
              {"volume", settings.volume}, {"frame_limit", settings.frame_limit}, {"run_minimised", settings.run_minimised}, {"update", settings.update},
              {"data", narrow(settings.data)}};
    write_file_atomic(settings_file(), j.dump(2) + "\n");
}

// ---- the settings window

enum { kFullscreen = 100, kWide, kVolume, kLimit, kMinimised, kUpdate, kFolder, kClose };
static const int kLimits[] = {30, 60};  // the game itself never asks for more than 60

static LRESULT CALLBACK settings_window(HWND w, UINT message, WPARAM a, LPARAM b) {
    switch (message) {
    case WM_HSCROLL:
        settings.volume = (int)SendDlgItemMessageW(w, kVolume, TBM_GETPOS, 0, 0);
        audio_set_volume((float)settings.volume / 100);
        return 0;
    case WM_COMMAND:
        switch (LOWORD(a)) {
        case kFullscreen: { bool on = IsDlgButtonChecked(w, kFullscreen); post_to_game([on] { set_fullscreen(on); }); break; }
        case kWide: post_to_game([on = IsDlgButtonChecked(w, kWide) != 0] { switch_picture(on); }); break;
        case kMinimised: settings.run_minimised = IsDlgButtonChecked(w, kMinimised); break;
        case kUpdate: settings.update = IsDlgButtonChecked(w, kUpdate); break;
        case kLimit: settings.frame_limit = kLimits[std::max<LRESULT>(0, SendDlgItemMessageW(w, kLimit, CB_GETCURSEL, 0, 0))]; break;
        case kFolder: ShellExecuteW(w, L"open", plain_path(data_dir).c_str(), nullptr, nullptr, SW_SHOWNORMAL); break;
        case kClose: case IDCANCEL: DestroyWindow(w); break;
        }
        return 0;
    case WM_CLOSE: DestroyWindow(w); return 0;
    case WM_DESTROY: save_settings(); PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(w, message, a, b);
}

static std::atomic<HWND> open_settings;

static void run_settings(HWND parent) {
    static bool registered = [] {
        INITCOMMONCONTROLSEX c{sizeof c, ICC_BAR_CLASSES | ICC_STANDARD_CLASSES};
        InitCommonControlsEx(&c);
        WNDCLASSW k{};
        k.lpfnWndProc = settings_window;
        k.hInstance = GetModuleHandleW(nullptr);
        k.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        k.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
        k.lpszClassName = L"ExviusSettings";
        return RegisterClassW(&k) != 0;
    }();
    if (!registered) return;
    int dpi = (int)GetDpiForWindow(parent);
    auto s = [&](int v) { return MulDiv(v, dpi, 96); };
    RECT at, size = {0, 0, s(320), s(268)};
    GetWindowRect(parent, &at);
    DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU | WS_VISIBLE;
    AdjustWindowRectExForDpi(&size, style, FALSE, 0, (UINT)dpi);
    int width = size.right - size.left, height = size.bottom - size.top;
    HWND open = open_settings = CreateWindowExW(WS_EX_CONTROLPARENT, L"ExviusSettings", (L"Settings (version " + wide(program_version) + L")").c_str(), style, (at.left + at.right - width) / 2, (at.top + at.bottom - height) / 2, width, height, parent, nullptr, nullptr, nullptr);
    NONCLIENTMETRICSW m{};
    m.cbSize = sizeof m;
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof m, &m, 0, (UINT)dpi);
    HFONT font = CreateFontIndirectW(&m.lfMessageFont);
    auto add = [&](const wchar_t* cls, const wchar_t* text, DWORD flags, int id, int x, int y, int cx, int cy) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | flags, s(x), s(y), s(cx), s(cy), open, (HMENU)(INT_PTR)id, nullptr, nullptr);
        SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
        return c;
    };
    add(L"BUTTON", L"Full screen (F11)", BS_AUTOCHECKBOX | WS_TABSTOP, kFullscreen, 16, 14, 280, 22);
    CheckDlgButton(open, kFullscreen, settings.fullscreen);
    add(L"BUTTON", L"Wide picture (starts the game again)", BS_AUTOCHECKBOX | WS_TABSTOP, kWide, 16, 42, 280, 22);
    CheckDlgButton(open, kWide, wide_next);
    add(L"BUTTON", L"Keep playing while minimised", BS_AUTOCHECKBOX | WS_TABSTOP, kMinimised, 16, 70, 280, 22);
    CheckDlgButton(open, kMinimised, settings.run_minimised);
    add(L"BUTTON", L"Update game and program at the start", BS_AUTOCHECKBOX | WS_TABSTOP, kUpdate, 16, 98, 280, 22);
    CheckDlgButton(open, kUpdate, settings.update);
    add(L"STATIC", L"Volume", 0, 0, 16, 134, 90, 22);
    HWND volume = add(TRACKBAR_CLASSW, L"", TBS_HORZ | TBS_NOTICKS | WS_TABSTOP, kVolume, 104, 130, 200, 28);
    SendMessageW(volume, TBM_SETRANGE, TRUE, MAKELPARAM(0, 100));
    SendMessageW(volume, TBM_SETPOS, TRUE, settings.volume);
    add(L"STATIC", L"Frame limit", 0, 0, 16, 170, 90, 22);
    HWND limit = add(L"COMBOBOX", L"", CBS_DROPDOWNLIST | WS_TABSTOP, kLimit, 110, 166, 100, 200);
    for (int i = 0; i < 2; i++) {
        SendMessageW(limit, CB_ADDSTRING, 0, (LPARAM)std::to_wstring(kLimits[i]).c_str());
        if (kLimits[i] == settings.frame_limit || !i) SendMessageW(limit, CB_SETCURSEL, (WPARAM)i, 0);
    }
    add(L"BUTTON", L"Open data folder", WS_TABSTOP, kFolder, 16, 220, 140, 30);
    add(L"BUTTON", L"Close", BS_DEFPUSHBUTTON | WS_TABSTOP, kClose, 204, 220, 100, 30);
    for (MSG m; GetMessageW(&m, nullptr, 0, 0) > 0;) {
        if (IsDialogMessageW(open, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    DeleteObject(font);
    open_settings = nullptr;
}

// On its own thread, so that the game goes on.
void show_settings() {
    static std::atomic<bool> running;
    if (HWND w = open_settings) { SetForegroundWindow(w); return; }
    if (running.exchange(true)) return;
    std::thread([parent = main_window()] { run_settings(parent); running = false; }).detach();
}

// ---- a line of text for the game

struct Question { std::wstring title, text; int longest; };
static std::atomic<HWND> open_question;

static INT_PTR CALLBACK question_window(HWND w, UINT message, WPARAM a, LPARAM b) {
    enum { kTitle = 100, kText };
    if (message == WM_INITDIALOG) {
        auto& q = *(Question*)b;
        SetWindowLongPtrW(w, DWLP_USER, b);
        SetDlgItemTextW(w, kTitle, q.title.c_str());
        SetDlgItemTextW(w, kText, q.text.c_str());
        if (q.longest > 0) SendDlgItemMessageW(w, kText, EM_LIMITTEXT, (WPARAM)q.longest, 0);
        open_question = w;
        return TRUE;  // the text field gets the keyboard
    }
    if (message != WM_COMMAND || (LOWORD(a) != IDOK && LOWORD(a) != IDCANCEL)) return FALSE;
    open_question = nullptr;
    if (LOWORD(a) == IDOK) {
        auto& q = *(Question*)GetWindowLongPtrW(w, DWLP_USER);
        q.text.resize((size_t)GetWindowTextLengthW(GetDlgItem(w, kText)) + 1);
        q.text.resize(GetDlgItemTextW(w, kText, q.text.data(), (int)q.text.size()));
    }
    EndDialog(w, 0);
    return TRUE;
}

// On its own thread, so that the game goes on drawing.
void ask_text(const std::string& title, const std::string& text, int longest, std::function<void(std::string)> done) {
    if (headless) return done(text);
    std::thread([=, parent = main_window()] {
        Question q{wide(title), wide(text), longest};
        DialogBoxParamW(GetModuleHandleW(nullptr), L"TEXT", parent, question_window, (LPARAM)&q);
        done(narrow(q.text));
    }).detach();
}

bool cancel_question() {
    HWND w = open_question;
    return w && PostMessageW(w, WM_COMMAND, IDCANCEL, 0);
}

// ---- first start

static bool choose_folder(std::wstring& folder) {
    IFileDialog* d = nullptr;
    if (CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&d))) return false;
    DWORD options;
    d->GetOptions(&options);
    d->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    d->SetTitle(L"Folder for the game data");
    IShellItem* item = nullptr;
    PWSTR path = nullptr;
    bool ok = d->Show(nullptr) == S_OK && d->GetResult(&item) == S_OK && item->GetDisplayName(SIGDN_FILESYSPATH, &path) == S_OK;
    if (ok) folder = path;
    CoTaskMemFree(path);
    if (item) item->Release();
    d->Release();
    return ok;
}

struct Progress { Installation state; std::atomic<bool> finished{false}; bool ok = false; double start = 0; };

static HRESULT CALLBACK progress_step(HWND w, UINT message, WPARAM, LPARAM, LONG_PTR data) {
    auto& p = *(Progress*)data;
    if (message == TDN_BUTTON_CLICKED) {
        p.state.cancel = true;
        return p.finished ? S_OK : S_FALSE;  // closes when the threads have ended
    }
    if (message != TDN_TIMER) return S_OK;
    uint64_t done = p.state.done, total = std::max<uint64_t>(1, p.state.total);
    uint64_t loaded = p.state.loaded;
    if (!loaded) p.start = seconds();
    SendMessageW(w, TDM_SET_PROGRESS_BAR_POS, (WPARAM)(done * 1000 / total), 0);
    double speed = (double)loaded / std::max(1.0, seconds() - p.start);
    wchar_t text[512];
    std::wstring saying = p.state.cancel ? L"Stopping" : wide(p.state.saying());
    bool big = total > 1000000000;
    if (p.state.total) swprintf(text, 512, L"%.*f of %.*f %ls   %.1f MB/s\n%.80ls", big, (double)done / (big ? 1e9 : 1e6), big, (double)total / (big ? 1e9 : 1e6), big ? L"GB" : L"MB", speed / 1e6, saying.c_str());
    else swprintf(text, 512, L"%.80ls\n ", saying.c_str());
    SendMessageW(w, TDM_SET_ELEMENT_TEXT, TDE_CONTENT, (LPARAM)text);
    if (p.finished) SendMessageW(w, TDM_CLICK_BUTTON, IDCANCEL, 0);
    return S_OK;
}

static void dress(HWND w) {  // a dialog without a parent has the icon of no program
    put_on_phone(w);
    for (int kind : {ICON_SMALL, ICON_BIG}) SendMessageW(w, WM_SETICON, kind, (LPARAM)LoadIconW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(1)));
}

bool show_progress(const std::string& title, const std::string& button, const std::function<bool(Installation&)>& work, std::string& error) {
    Progress p;
    if (headless) {
        p.ok = work(p.state);
        error = p.state.error;
        return p.ok;
    }
    std::thread worker([&] { p.ok = work(p.state); p.finished = true; });
    std::wstring heading = wide(title), label = wide(button);
    const TASKDIALOG_BUTTON stop = {IDCANCEL, label.c_str()};
    TASKDIALOGCONFIG g{};
    g.cbSize = sizeof g;
    g.pszWindowTitle = L"Exvius";
    g.pszMainInstruction = heading.c_str();
    g.pszContent = L"\n\n";
    g.cButtons = 1;
    g.pButtons = &stop;
    g.dwFlags = TDF_SHOW_PROGRESS_BAR | TDF_CALLBACK_TIMER | TDF_CAN_BE_MINIMIZED | TDF_ALLOW_DIALOG_CANCELLATION;
    g.cxWidth = 260;
    g.pfCallback = [](HWND w, UINT m, WPARAM a, LPARAM b, LONG_PTR d) -> HRESULT {
        if (m == TDN_CREATED) dress(w), SendMessageW(w, TDM_SET_PROGRESS_BAR_RANGE, 0, MAKELPARAM(0, 1000));
        return progress_step(w, m, a, b, d);
    };
    g.lpCallbackData = (LONG_PTR)&p;
    TaskDialogIndirect(&g, nullptr, nullptr, nullptr);
    p.state.cancel = p.state.cancel || !p.finished;
    worker.join();
    error = p.state.error;
    return p.ok;
}

void show_notice(const std::string& text) {
    logf("notice: %s", text.c_str());
    if (headless) return;
    std::wstring content = wide(text);
    TASKDIALOGCONFIG c{};
    c.cbSize = sizeof c;
    c.pszWindowTitle = L"Exvius";
    c.pszContent = content.c_str();
    c.dwCommonButtons = TDCBF_OK_BUTTON;
    c.dwFlags = TDF_CALLBACK_TIMER | TDF_ALLOW_DIALOG_CANCELLATION;
    c.pfCallback = [](HWND w, UINT m, WPARAM passed, LPARAM, LONG_PTR) -> HRESULT {
        if (m == TDN_CREATED) dress(w);
        if (m == TDN_TIMER && passed > 20000) SendMessageW(w, TDM_CLICK_BUTTON, IDOK, 0);
        return S_OK;
    };
    TaskDialogIndirect(&c, nullptr, nullptr, nullptr);
}

bool prepare_data() {
    if (packs_installed()) return true;
    if (headless) {  // tests: no questions
        std::string error;
        bool ok = show_progress("", "", packs_install, error);
        if (!ok) logf("installation failed: %s", error.c_str());
        return ok;
    }
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    std::string error;
    for (;;) {
        std::wstring text = (error.empty() ? L"" : wide(error) + L"\n\n") +
            L"The game data (17.7 GB) are downloaded once from the pages of the Exvius Offline project. You can stop at any time and go on later.\n\nFolder: " + plain_path(data_dir);
        const TASKDIALOG_BUTTON buttons[] = {{1, L"Download"}, {2, L"Other folder..."}};
        TASKDIALOGCONFIG c{};
        c.cbSize = sizeof c;
        c.pszWindowTitle = L"Exvius";
        c.pszMainInstruction = L"The game needs its data";
        c.pszContent = text.c_str();
        c.cButtons = 2;
        c.pButtons = buttons;
        c.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        c.nDefaultButton = 1;
        c.dwFlags = TDF_SIZE_TO_CONTENT;
        c.pfCallback = [](HWND w, UINT m, WPARAM, LPARAM, LONG_PTR) -> HRESULT {
            if (m == TDN_CREATED) dress(w);
            return S_OK;
        };
        int pressed = 0;
        if (TaskDialogIndirect(&c, &pressed, nullptr, nullptr) || pressed == IDCANCEL) return false;
        if (pressed == 2) {
            std::wstring folder;
            if (choose_folder(folder)) {
                settings.data = folder + (folder.ends_with(L"\\") ? L"Exvius" : L"\\Exvius");
                data_dir = long_path(settings.data);
                save_settings();
                make_parents(data_dir + L"\\");
                lock_data_folder();
                open_log(data_dir + L"\\log.txt");
            }
            continue;
        }
        if (show_progress("Downloading the game data", "Cancel", packs_install, error)) return true;
    }
}
