#include "web.h"

#include <windows.h>
#include <shellapi.h>
#include <wrl/client.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunknown-pragmas"
#include <WebView2.h>
#pragma GCC diagnostic pop

#include <atomic>
#include <functional>
#include <memory>
#include <json.hpp>

#include "app.h"
#include "gl.h"
#include "guest_string.h"
#include "host.h"
#include "jni.h"
#include "local.h"
#include "wide.h"

using Microsoft::WRL::ComPtr;

#define JNI "com/square_enix/android_googleplay/FFBEWW/LapisJNI"
#define BUG_REPORT "com/exvius/local/BugReportActivity"

// ---- COM helpers

// The object behind one callback of the browser.
template <class I, const IID* id, class M = decltype(&I::Invoke)> class Callback;
template <class I, const IID* id, class... A> class Callback<I, id, HRESULT (STDMETHODCALLTYPE I::*)(A...)> final : public I {
public:
    explicit Callback(std::function<void(A...)> f) : run_(std::move(f)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** out) override {
        bool known = IsEqualIID(i, IID_IUnknown) || IsEqualIID(i, *id);
        *out = known ? this : nullptr;
        if (known) AddRef();
        return known ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG left = --references_;
        if (!left) delete this;
        return left;
    }
    HRESULT STDMETHODCALLTYPE Invoke(A... a) override { run_(a...); return S_OK; }

private:
    std::atomic<ULONG> references_{0};
    std::function<void(A...)> run_;
};
#define HANDLER(name, ...) ComPtr<ICoreWebView2##name##Handler>(new Callback<ICoreWebView2##name##Handler, &IID_ICoreWebView2##name##Handler>(__VA_ARGS__)).Get()

template <class T> static ComPtr<T> as(IUnknown* from, REFIID id) {
    ComPtr<T> r;
    if (from) from->QueryInterface(id, (void**)r.GetAddressOf());
    return r;
}
#define AS(type, from) as<type>(from, IID_##type)

static std::string take(LPWSTR s) {
    std::string r = s ? narrow(s) : "";
    CoTaskMemFree(s);
    return r;
}
template <class T> static std::string text(T* from, HRESULT (STDMETHODCALLTYPE T::*get)(LPWSTR*)) {
    LPWSTR s = nullptr;
    (from->*get)(&s);
    return take(s);
}

static ComPtr<IStream> stream(const std::string& bytes) {
    ComPtr<IStream> s;
    CreateStreamOnHGlobal(nullptr, TRUE, &s);
    s->Write(bytes.data(), (ULONG)bytes.size(), nullptr);
    s->Seek({}, STREAM_SEEK_SET, nullptr);
    return s;
}
static std::string read(IStream* s) {
    std::string r;
    char part[16384];
    for (ULONG n; s && SUCCEEDED(s->Read(part, sizeof part, &n)) && n;) r.append(part, n);
    return r;
}

// Every request of a page is answered here. The switches keep the browser itself off the network too: what it still
// tries (connections in advance, for one) ends at a proxy that does not exist, before any name is looked up.
static const wchar_t kArguments[] =
    L"--proxy-server=127.0.0.1:9 --proxy-bypass-list=<-loopback> --host-resolver-rules=\"MAP * ~NOTFOUND, EXCLUDE 127.0.0.1\" --disable-quic --disable-background-networking --disable-component-update --disable-sync --disable-domain-reliability "
    L"--disable-client-side-phishing-detection --disable-default-apps --disable-breakpad --no-first-run --no-pings --metrics-recording-only "
    L"--disable-features=msSmartScreenProtection,OptimizationHints,MediaRouter,Translate,CalculateNativeWinOcclusion";

class Options final : public ICoreWebView2EnvironmentOptions, public ICoreWebView2EnvironmentOptions3, public ICoreWebView2EnvironmentOptions8 {
    static HRESULT copy(const wchar_t* s, LPWSTR* out) {
        size_t n = (wcslen(s) + 1) * sizeof *s;
        *out = (LPWSTR)CoTaskMemAlloc(n);
        if (*out) memcpy(*out, s, n);
        return *out ? S_OK : E_OUTOFMEMORY;
    }

public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID i, void** out) override {
        *out = nullptr;
        if (IsEqualIID(i, IID_IUnknown) || IsEqualIID(i, IID_ICoreWebView2EnvironmentOptions)) *out = (ICoreWebView2EnvironmentOptions*)this;
        if (IsEqualIID(i, IID_ICoreWebView2EnvironmentOptions3)) *out = (ICoreWebView2EnvironmentOptions3*)this;
        if (IsEqualIID(i, IID_ICoreWebView2EnvironmentOptions8)) *out = (ICoreWebView2EnvironmentOptions8*)this;
        return *out ? S_OK : E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; }  // there is one, and it stays
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE get_AdditionalBrowserArguments(LPWSTR* v) override { return copy(kArguments, v); }
    HRESULT STDMETHODCALLTYPE get_Language(LPWSTR* v) override { return copy(L"en-US", v); }
    HRESULT STDMETHODCALLTYPE get_TargetCompatibleBrowserVersion(LPWSTR* v) override { return copy(L"100.0.1185.36", v); }
    HRESULT STDMETHODCALLTYPE get_AllowSingleSignOnUsingOSPrimaryAccount(BOOL* v) override { *v = FALSE; return S_OK; }
    HRESULT STDMETHODCALLTYPE get_IsCustomCrashReportingEnabled(BOOL* v) override { *v = TRUE; return S_OK; }  // else crashes go to Microsoft
    // Over the page as on the phone: a normal one would make the page narrower.
    HRESULT STDMETHODCALLTYPE get_ScrollBarStyle(COREWEBVIEW2_SCROLLBAR_STYLE* v) override { *v = COREWEBVIEW2_SCROLLBAR_STYLE_FLUENT_OVERLAY; return S_OK; }
    HRESULT STDMETHODCALLTYPE put_AdditionalBrowserArguments(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_Language(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_TargetCompatibleBrowserVersion(LPCWSTR) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_AllowSingleSignOnUsingOSPrimaryAccount(BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_IsCustomCrashReportingEnabled(BOOL) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE put_ScrollBarStyle(COREWEBVIEW2_SCROLLBAR_STYLE) override { return E_NOTIMPL; }
};

// ---- the browser. It lives on the main thread, which is also the one of the game: its callbacks come
// from the message loop in events(), and what they have for the game waits for post_to_game.

static struct {
    ComPtr<ICoreWebView2Environment> environment;
    ComPtr<ICoreWebView2Controller> controller;
    ComPtr<ICoreWebView2> view;
} browser;
static bool starting;
static double hidden_since;
static const double kKeepFor = 30;  // seconds that a hidden browser stays, for the next page

static struct {
    int instance = 0;  // of the game's LayerWebView
    std::string url, params, challenge;
    float x = 0, y = 0, width = 0, height = 0;  // in pixels of the game's screen
    bool shown = false;
    bool visible = false, finished = false;  // isVisible and webViewState of LapisWebView
} page;

static void stop_browser() {
    if (browser.controller) browser.controller->Close();
    browser = {};
}

static void page_failed(const std::string& why) {
    logf("page: %s", why.c_str());
    post_to_game([why, id = page.instance] {
        LocalFrame frame;
        call_native(JNI, "onLayerWebViewLoadError", id, new_string(why));
    });
}

// Hidden windows draw no page, so tests get a window outside of the screen.
static HWND parent_window() {
    if (!headless) return main_window();
    static HWND w = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN, -20000, -20000, screen_width, screen_height,
                                    nullptr, nullptr, nullptr, nullptr);
    return w;
}

// For a phone the page stands where it does in the turned picture, but its text is not turned.
static RECT page_rectangle() {
    auto place = [](float x, float y) { return gl_window_place(std::clamp(x, 0.0f, (float)screen_width), std::clamp(y, 0.0f, (float)screen_height)); };
    SDL_FPoint a = place(page.x, page.y), b = place(page.x + page.width, page.y + page.height);
    return {(LONG)std::min(a.x, b.x), (LONG)std::min(a.y, b.y), (LONG)std::max(a.x, b.x), (LONG)std::max(a.y, b.y)};
}

static void place_page() {
    // Pages may be transparent. With this style, which SDL sets, the picture of the game would stand still behind them.
    LONG_PTR style = GetWindowLongPtrW(main_window(), GWL_STYLE);
    if (style & WS_CLIPCHILDREN) SetWindowLongPtrW(main_window(), GWL_STYLE, style & ~(LONG_PTR)WS_CLIPCHILDREN);
    browser.controller->put_Bounds(page_rectangle());
    // The phone has 320 dpi: two pixels of its screen for one of the page.
    SDL_FPoint left = gl_window_place(0, 0), right = gl_window_place((float)screen_width, 0);
    double width = std::abs(right.x - left.x) + std::abs(right.y - left.y);  // when it is turned, this goes up
    if (auto c = AS(ICoreWebView2Controller3, browser.controller.Get())) c->put_RasterizationScale((wide_screen ? 16.0 / 9 : 2.0) * width / screen_width);  // a wide screen shows less of each
    browser.controller->put_IsVisible(page.shown && !IsIconic(main_window()));
}

static void load_page() {
    page.finished = false;
    if (page.url.ends_with(".jpg") || page.url.ends_with(".png")) {
        browser.view->NavigateToString(wide("<!DOCTYPE html><html><body style=\"text-align:center\"><img src=\"" + page.url + "\" alt=\"pageNo\" width=\"100%\"></body></html>").c_str());
        return;
    }
    if (page.params.empty()) { browser.view->Navigate(wide(page.url).c_str()); return; }
    ComPtr<ICoreWebView2WebResourceRequest> request;
    auto environment = AS(ICoreWebView2Environment2, browser.environment.Get());
    auto view2 = AS(ICoreWebView2_2, browser.view.Get());
    if (!environment || !view2) { page_failed("WebView2 is too old"); return; }
    environment->CreateWebResourceRequest(wide(page.url).c_str(), L"POST", stream(page.params).Get(), L"Content-Type: application/x-www-form-urlencoded", &request);
    view2->NavigateWithWebResourceRequest(request.Get());
}

static bool is_web(const std::string& url) { return url.starts_with("http://") || url.starts_with("https://"); }

// Links of the form ffbecall://... are messages to the game. True when the browser may go to the address itself.
static bool follow(const std::string& url) {
    static const std::string call = "ffbecall://";
    if (url.starts_with(call)) {
        logf("page calls the game: %s", url.c_str());
        post_to_game([param = url.substr(call.size())] {
            LocalFrame frame;
            call_native(JNI, "webViewOnReceivedParam", new_string(param));
        });
        return false;
    }
    if (is_web(url) || url.starts_with("about:") || url.starts_with("data:")) return true;
    logf("page: link %s is not followed", url.c_str());
    return false;
}

static constexpr std::string_view kEquipment = "/exvius/equipment-enhancement/";

// The first visit can still point at Steel Castle even when another edition is selected.
static std::string equipment_page(const std::string& url) {
    if (!is_web(url)) return url;
    std::string path = url_path(url);
    if (!path.starts_with(kEquipment) || (!path.ends_with("/top.html") && !path.ends_with("/rewards.html"))) return url;
    u64 user = guest_call(game_symbol("_ZN9UserState6sharedEv"));
    int area = (int)guest_call(game_symbol("_ZNK9UserState13getLastAreaIdEv"), user);
    std::string wanted = std::string(kEquipment) + std::to_string(area) + path.substr(path.rfind('/'));
    if (wanted == path || !file_exists(host_path(kGuestFiles + wanted))) return url;
    return std::string(url).replace(url.find(path), path.size(), wanted);
}

static std::string table_text(const std::string& table, const std::string& key) {
    size_t at = table.find("\"" + key + "\"");
    if (at == table.npos) return {};
    size_t from = table.rfind('\n', at) + 1;
    auto row = nlohmann::json::parse(table.substr(from, table.find('\n', at) - from), nullptr, false);
    if (!row.contains("v") || !row["v"].is_array() || row["v"].empty() || !row["v"][0].is_string()) return {};
    return row["v"][0].get<std::string>();
}

// The offline app opens spChallenge.php without the POST data. Capture the cid
// that SpChallengeWebViewScene::setParameter uses while the scene is current.
static std::string challenge_id() {
    u64 director = *(u64*)(game.base + 0x3efd320);
    u64 scene = director ? *(u64*)(director + 0x160) : 0;
    if (!scene || *(u64*)scene != game_symbol("_ZTV23SpChallengeWebViewScene") + 16) return {};
    return std::string(((const String*)(scene + 0x690))->view());
}

static std::string quest_text(std::string_view s) {
    std::string out;
    // Only keep the formatting used by the quest table. The page controls type size.
    while (!s.empty()) {
        if (s.front() == '<') {
            size_t end = s.find('>');
            if (end != s.npos) {
                auto tag = s.substr(0, end + 1);
                if (tag == "<br>" || tag == "<b>" || tag == "</b>" || tag == "<span>" || tag == "</span>") out += tag;
                s.remove_prefix(tag.size());
                continue;
            }
            out += "&lt;";
        } else if (s.front() == '&' && !s.starts_with("&gt;")) out += "&amp;";
        else out += s.front();
        s.remove_prefix(1);
    }
    return out;
}

static std::string challenge_page(const std::string& id) {
    std::string table, css;
    if (!read_file(host_path(kGuestFiles + "/exvius/data/static/text_decoded/F_TEXT_SPCHALLENGE.ndjson"), table)) return {};
    auto field = [&](const char* kind) { return table_text(table, std::string("MST_SPCHALLENGE_") + kind + "_" + id); };
    auto title = field("NAME"), goal = field("DES"), guide = field("SYS_DES");
    if (title.empty() && goal.empty() && guide.empty()) return {};
    // The online page offered a Challenge shortcut. Keep the alternate route.
    for (std::string_view prefix : {"Select Challenge above or ", "Select Challenge above, or ", "Choose Challenge here or ", "Choose Challenge, "}) {
        if (!guide.starts_with(prefix)) continue;
        guide.erase(0, prefix.size());
        if (!guide.empty()) guide.front() = (char)toupper((unsigned char)guide.front());
    }
    constexpr std::string_view route = "from Challenge or the Vortex";
    if (size_t at = guide.find(route); at != guide.npos) guide.replace(at, route.size(), "from the Vortex");
    wide_file("quests.css", css);
    std::string html = "<!doctype html><meta charset=utf-8><style>" + css + "</style><main>";
    if (!title.empty()) html += "<h1>" + quest_text(title) + "</h1>";
    if (!goal.empty() && goal != title) html += "<section>" + quest_text(goal) + "</section>";
    if (!guide.empty()) html += "<aside>" + quest_text(guide) + "</aside>";
    return html + "</main>";
}

// The offline guide lists weapons by number. Read just the names it uses.
static void weapon_names(std::string& html) {
    constexpr std::string_view prefix = "<li>Equipment ";
    size_t at = html.find(prefix);
    std::string names;
    if (at == html.npos || !read_file(host_path(kGuestFiles + "/exvius/data/static/text_decoded/F_TEXT_ITEM_EQUIP_NAME.ndjson"), names)) return;
    for (; at != html.npos; at = html.find(prefix, at)) {
        size_t start = at + std::string_view("<li>").size();
        at += prefix.size();
        size_t end = html.find_first_not_of("0123456789", at);
        if (end == at || end == html.npos || html[end] != ':') continue;
        std::string name;
        for (char c : table_text(names, "MST_EQUIP_ITEM_NAME_" + html.substr(at, end - at))) {
            if (c == '&') name += "&amp;";
            else if (c == '<') name += "&lt;";
            else name += c;
        }
        if (!name.empty()) html.replace(start, end - start, "<strong>" + name + "</strong>");
    }
}

static void format_equipment_page(const std::string& path, std::string& html) {
    if (!path.starts_with(kEquipment)) return;
    size_t title = html.find("</h1>"), end = html.find("</main>");
    std::string css;
    if (title == html.npos || end == html.npos || end < title || !wide_file("equipment.css", css)) return;
    if (path.ends_with("/top.html")) {
        if (wide_screen) {
            html.insert(end, "</div></details>");
            html.insert(title + 5, "<details><summary><span>Event Guide</span><b>Close Guide</b></summary><div>");
        }
        weapon_names(html);
    }
    if (size_t head = html.find("</head>"); head != html.npos) html.insert(head, "<style>" + css + "</style>");
}

// A request of a page on its way to the local server and back. Used and deleted on the main thread only.
struct Request {
    ComPtr<ICoreWebView2WebResourceRequestedEventArgs> args;
    ComPtr<ICoreWebView2Deferral> deferral;
    ComPtr<ICoreWebView2Environment> environment;
    bool document;

    void answer(const LocalReply& r) {
        std::string type = "application/octet-stream";
        for (auto& [k, v] : r.headers)
            if (k == "Content-Type") type = v;
        if (document && type == "application/octet-stream") type = "text/html";
        if (type.starts_with("text/") && type.find("charset") == type.npos) type += "; charset=utf-8";
        std::string body = r.body;
        if (document && body.empty()) body = "<body style=\"color:#fff\">Unable to load local game data.</body>";  // else Edge shows a page of its own
        ComPtr<ICoreWebView2WebResourceResponse> response;
        bool ok = r.status >= 100;
        environment->CreateWebResourceResponse(stream(body).Get(), ok ? r.status : 500, ok && r.status < 400 ? L"OK" : L"Local data unavailable",
                                               wide("Content-Type: " + type + "\r\nCache-Control: no-store").c_str(), &response);
        args->put_Response(response.Get());
        deferral->Complete();
    }
};

static void on_request(ICoreWebView2WebResourceRequestedEventArgs* args) {
    ComPtr<ICoreWebView2WebResourceRequest> request;
    ComPtr<IStream> content;
    COREWEBVIEW2_WEB_RESOURCE_CONTEXT context;
    args->get_Request(&request);
    args->get_ResourceContext(&context);
    std::string url = text(request.Get(), &ICoreWebView2WebResourceRequest::get_Uri), method = text(request.Get(), &ICoreWebView2WebResourceRequest::get_Method);
    request->get_Content(&content);
    auto r = new Request{args, nullptr, browser.environment, context == COREWEBVIEW2_WEB_RESOURCE_CONTEXT_DOCUMENT};
    args->GetDeferral(&r->deferral);
    if (!is_web(url)) {
        r->answer({404, {}, ""});
        delete r;
        return;
    }
    std::string challenge = r->document && url_path(url).ends_with("/statics/spChallenge.php") ? page.challenge : "";
    run_in_background(Queue::resources, [r, url, method, challenge, body = read(content.Get())] {
        LocalReply reply;
        if (!challenge.empty()) reply = {200, {{"Content-Type", "text/html"}}, challenge_page(challenge)};
        if (reply.body.empty()) reply = local_request(method, url, body, method == "POST" ? "application/x-www-form-urlencoded" : "");
        if (r->document && reply.status == 200) format_equipment_page(url_path(url), reply.body);
        if (reply.status != 200) logf("page: %s gives %d", url.c_str(), reply.status);
        post_to_game([r, reply = std::move(reply)] {
            r->answer(reply);
            delete r;
        });
    });
}

static void set_up() {
    auto* v = browser.view.Get();
    EventRegistrationToken t;
    ComPtr<ICoreWebView2Settings> s;
    v->get_Settings(&s);
    s->put_AreDefaultContextMenusEnabled(FALSE);
    s->put_AreDefaultScriptDialogsEnabled(FALSE);
    s->put_AreDevToolsEnabled(FALSE);
    s->put_IsBuiltInErrorPageEnabled(FALSE);
    s->put_IsStatusBarEnabled(FALSE);
    s->put_IsZoomControlEnabled(FALSE);
    if (auto s3 = AS(ICoreWebView2Settings3, s.Get())) s3->put_AreBrowserAcceleratorKeysEnabled(FALSE);
    if (auto s5 = AS(ICoreWebView2Settings5, s.Get())) s5->put_IsPinchZoomEnabled(FALSE);
    if (auto s6 = AS(ICoreWebView2Settings6, s.Get())) s6->put_IsSwipeNavigationEnabled(FALSE);
    if (auto s8 = AS(ICoreWebView2Settings8, s.Get())) s8->put_IsReputationCheckingRequired(FALSE);
    if (auto c2 = AS(ICoreWebView2Controller2, browser.controller.Get())) c2->put_DefaultBackgroundColor({0, 0, 0, 0});
    if (auto c3 = AS(ICoreWebView2Controller3, browser.controller.Get())) c3->put_ShouldDetectMonitorScaleChanges(FALSE);

    v->AddWebResourceRequestedFilter(L"*", COREWEBVIEW2_WEB_RESOURCE_CONTEXT_ALL);
    v->add_WebResourceRequested(HANDLER(WebResourceRequestedEvent, [](auto*, auto* args) { on_request(args); }), &t);
    auto starts = [](auto*, ICoreWebView2NavigationStartingEventArgs* args) {
        if (!follow(text(args, &ICoreWebView2NavigationStartingEventArgs::get_Uri))) args->put_Cancel(TRUE);
    };
    v->add_NavigationStarting(HANDLER(NavigationStartingEvent, starts), &t);
    v->add_FrameNavigationStarting(HANDLER(NavigationStartingEvent, starts), &t);
    v->add_NavigationCompleted(HANDLER(NavigationCompletedEvent, [](auto*, auto* args) {
        BOOL ok = FALSE;
        COREWEBVIEW2_WEB_ERROR_STATUS status;
        args->get_IsSuccess(&ok);
        args->get_WebErrorStatus(&status);
        if (!ok && (status == COREWEBVIEW2_WEB_ERROR_STATUS_OPERATION_CANCELED || status == COREWEBVIEW2_WEB_ERROR_STATUS_CONNECTION_ABORTED)) return;  // a link to the game, or the next page
        if (!ok) logf("page: loading failed (%d)", status);
        page.finished = page.visible;
    }), &t);
    v->add_NewWindowRequested(HANDLER(NewWindowRequestedEvent, [](ICoreWebView2* view, auto* args) {
        args->put_Handled(TRUE);
        std::string url = text(args, &ICoreWebView2NewWindowRequestedEventArgs::get_Uri);
        if (follow(url)) view->Navigate(wide(url).c_str());
    }), &t);
    v->add_ProcessFailed(HANDLER(ProcessFailedEvent, [](auto*, auto* args) {
        COREWEBVIEW2_PROCESS_FAILED_KIND kind;
        args->get_ProcessFailedKind(&kind);
        logf("page: a process of the browser failed (%d)", kind);
        if (kind != COREWEBVIEW2_PROCESS_FAILED_KIND_BROWSER_PROCESS_EXITED && kind != COREWEBVIEW2_PROCESS_FAILED_KIND_RENDER_PROCESS_EXITED) return;
        post_to_game([] {
            stop_browser();
            if (page.shown) page_failed("the browser has stopped");
        });
    }), &t);
    if (auto v4 = AS(ICoreWebView2_4, v)) v4->add_DownloadStarting(HANDLER(DownloadStartingEvent, [](auto*, auto* args) { args->put_Cancel(TRUE); }), &t);
    browser.controller->add_AcceleratorKeyPressed(HANDLER(AcceleratorKeyPressedEvent, [](auto*, auto* args) {
        COREWEBVIEW2_KEY_EVENT_KIND kind;
        UINT key;
        args->get_KeyEventKind(&kind);
        args->get_VirtualKey(&key);
        if (kind != COREWEBVIEW2_KEY_EVENT_KIND_KEY_DOWN || key != VK_ESCAPE) return;
        args->put_Handled(TRUE);
        post_to_game([] { call_native(JNI, "backButtonCallback"); });
    }), &t);
}

static void start_browser() {
    if (starting) return;
    if (browser.view) { place_page(); load_page(); return; }
    static Options options;
    static HMODULE loader = LoadLibraryW((program_dir + L"\\WebView2Loader.dll").c_str());
    auto create = loader ? (decltype(&CreateCoreWebView2EnvironmentWithOptions))(void*)GetProcAddress(loader, "CreateCoreWebView2EnvironmentWithOptions") : nullptr;
    if (!create) { page_failed("WebView2Loader.dll is missing"); return; }
    starting = true;
    auto failed = [](const char* what, HRESULT e) {
        char b[96];
        snprintf(b, sizeof b, "%s (%lx)", what, (unsigned long)e);
        starting = false;
        stop_browser();
        page_failed(b);
    };
    double start = seconds();
    HRESULT e = create(nullptr, plain_path(data_dir + L"\\webview").c_str(), &options, HANDLER(CreateCoreWebView2EnvironmentCompleted, [=](HRESULT e, ICoreWebView2Environment* environment) {
        if (FAILED(e)) { failed("Microsoft Edge WebView2 does not start", e); return; }
        browser.environment = environment;
        e = environment->CreateCoreWebView2Controller(parent_window(), HANDLER(CreateCoreWebView2ControllerCompleted, [=](HRESULT e, ICoreWebView2Controller* controller) {
            if (FAILED(e)) { failed("the page view cannot be made", e); return; }
            starting = false;
            browser.controller = controller;
            controller->get_CoreWebView2(&browser.view);
            logf("page: WebView2 %s ready after %.2f s", text(environment, &ICoreWebView2Environment::get_BrowserVersionString).c_str(), seconds() - start);
            set_up();
            place_page();
            if (page.shown) load_page();
        }));
        if (FAILED(e)) failed("the page view cannot be made", e);
    }));
    if (FAILED(e)) failed("Microsoft Edge WebView2 is not installed", e);
}

void web_frame() {
    if (!browser.controller) return;
    // Everything that moves the page: the window, the picture in it (it follows a frame later), and whether it is minimised.
    static RECT last, last_page;
    static bool minimised;
    RECT now, now_page = page_rectangle();
    GetWindowRect(main_window(), &now);
    if (!EqualRect(&now, &last) || !EqualRect(&now_page, &last_page) || minimised != (bool)IsIconic(main_window())) {
        last = now;
        last_page = now_page;
        minimised = IsIconic(main_window());
        place_page();
        browser.controller->NotifyParentWindowPositionChanged();
    }
    if (page.shown || seconds() - hidden_since < kKeepFor) return;
    logf("page: the browser is closed");
    stop_browser();
}

// ---- LapisWebView

static void show_page(const std::string& url, const std::string& params, float x, float y, float width, float height) {
    page.url = equipment_page(url);
    page.challenge = url_path(url).ends_with("/statics/spChallenge.php") ? challenge_id() : "";
    logf("page: %s at %g,%g size %g,%g%s%s", page.url.c_str(), x, y, width, height, params.empty() ? "" : " POST ", params.c_str());
    page.params = params.substr(params.find('?') + 1);
    size_t query = url.find('?');
    if (query != url.npos && query + 1 < url.size() && !page.params.empty()) page.params.insert(0, "&");
    page.x = x, page.y = y;
    page.width = width > 0 ? width : 1000;
    page.height = height > 0 ? height : 1000;
    page.shown = page.visible = true;
    page.finished = false;
    start_browser();
}

static void set_page_visible(bool on) {
    page.shown = on;
    if (!on) {
        page.visible = page.finished = false;
        hidden_since = seconds();
    }
    if (!browser.view) return;
    if (!on) {
        browser.view->Navigate(L"about:blank");
        if (GetForegroundWindow() == main_window()) SetFocus(main_window());
    }
    place_page();
}

// ---- links and the bug report

// The few addresses outside of the game that it may open, or nothing.
static std::string outside_link(const std::string& url) {
    std::string s = url.substr(0, url.find_first_of("?#"));
    size_t path = s.find('/', std::min(s.size(), s.find("://") + 3));
    if (path == s.npos) return {};
    for (size_t i = 0; i < path; i++) s[i] = (char)tolower((unsigned char)s[i]);
    if (s.ends_with("/")) s.pop_back();
    if (s == "https://youtube.com/@elvlin9821") s.insert(8, "www.");
    for (const char* known : {"https://www.youtube.com/@elvlin9821", "https://discord.gg/Wnqh9q5WMY", "https://github.com/Elvlin/exvius-offline"})
        if (s == known) return s;
    return {};
}

static u64 open_url(Call& c) {
    std::string link = outside_link(c.s(0));
    logf("openURL %s%s", c.s(0).c_str(), link.empty() ? ": refused" : headless ? ": not opened in a test" : "");
    if (!link.empty() && !headless) ShellExecuteW(main_window(), L"open", wide(link).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
    return !link.empty();
}

// The original sends the log and the save by mail. Here the player gets the log and decides.
static u64 bug_report(Call& c) {
    std::wstring log = plain_path(data_dir + L"\\log.txt");
    std::string text = "This program sends nothing over the network. The log of this session is the file\n\n" + narrow(log) +
                       "\n\nAttach it when you report a problem yourself. The next start of the game overwrites it.\n\nOK shows the file in its folder.";
    logf("bug report: %s", c.args.empty() ? "opened" : c.s(0).c_str());
    post_to_game([=] {
        if (headless) { logf("message: %s", text.c_str()); return; }
        if (MessageBoxW(main_window(), wide(text).c_str(), L"Bug Report", MB_OKCANCEL | MB_ICONINFORMATION) == IDOK)
            ShellExecuteW(main_window(), L"open", L"explorer.exe", (L"/select,\"" + log + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
    });
    return 1;
}

void init_web() {
    java(JNI, "showWebView", [](Call& c) -> u64 {
        page.instance = c.i(0);
        show_page(c.s(1), c.s(2), c.f(3), c.f(4), c.f(5), c.f(6));
        return 0;
    }, "(ILjava/lang/String;Ljava/lang/String;FFFF)V");
    java(JNI, "showWebView", [](Call& c) -> u64 { show_page(c.s(0), c.s(1), c.f(2), c.f(3), c.f(4), c.f(5)); return 0; }, "(Ljava/lang/String;Ljava/lang/String;FFFF)V");
    java(JNI, "setWebViewVisible", [](Call& c) -> u64 { set_page_visible(c.args[0] & 1); return 0; });
    java(JNI, "isWebViewVisible", [](Call&) -> u64 { return page.visible; });
    java(JNI, "isWebViewInvisible", [](Call&) -> u64 { return !page.visible && !page.finished; });
    // Empty in the app too, or without a meaning here: double taps, and a zoom that the game never sets.
    for (const char* n : {"launchNewBrowser", "launchNewApplication", "setViewGestureState", "setViewScaleTransform"}) java(JNI, n, [](Call&) -> u64 { return 0; });
    java("org/cocos2dx/lib/Cocos2dxHelper", "openURL", open_url);
    java(BUG_REPORT, "openBugReport", bug_report);
    java(BUG_REPORT, "openBugReportForError", bug_report);
}

// ---- for tests

Result page_command(const std::vector<std::string>& w, bool begun, std::string& reply) {
    struct Answer { bool done = false; HRESULT error = S_OK; std::string value; };
    static std::shared_ptr<Answer> answer;  // of the browser
    static double start;
    std::string what = w.size() > 1 ? w[1] : "";
    if (!begun) {
        answer = nullptr;
        start = seconds();
        if (what == "open" && w.size() > 2) show_page(w[2], w.size() > 3 ? w[3] : "", 0, 0, (float)screen_width, (float)screen_height);
        if (what == "close") { set_page_visible(false); return kDone; }
    }
    if (what.empty() && !page.shown) { reply += "no page\n"; return kDone; }
    if (!page.shown || seconds() - start > 20) return kFailed;
    if (!browser.view || !page.finished) return !browser.view && !starting ? kFailed : kAgain;
    if (what == "open") return kDone;
    if (!answer) {
        answer = std::make_shared<Answer>();
        auto finish = [a = answer](HRESULT e, const std::string& value) { *a = {true, e, value}; };
        if (what == "shot" && w.size() > 2) {
            ComPtr<IStream> s = stream("");
            browser.view->CapturePreview(COREWEBVIEW2_CAPTURE_PREVIEW_IMAGE_FORMAT_PNG, s.Get(), HANDLER(CapturePreviewCompleted, [=](HRESULT e) {
                s->Seek({}, STREAM_SEEK_SET, nullptr);
                finish(e, read(s.Get()));
            }));
        } else {
            std::string script = what == "run" && w.size() > 2 ? w[2] : "document.body.innerText";
            browser.view->ExecuteScript(wide(script).c_str(), HANDLER(ExecuteScriptCompleted, [=](HRESULT e, LPCWSTR json) { finish(e, json ? narrow(json) : ""); }));
        }
    }
    if (!answer->done) return kAgain;
    if (FAILED(answer->error)) return kFailed;
    if (what == "shot") return write_file(w[2].find(':') == w[2].npos ? program_dir + L"\\" + wide(w[2]) : wide(w[2]), answer->value) ? kDone : kFailed;
    if (what.empty()) {
        RECT r = page_rectangle();
        char b[128];
        snprintf(b, sizeof b, " at %g,%g size %g,%g in the window %ld,%ld to %ld,%ld\n", page.x, page.y, page.width, page.height, r.left, r.top, r.right, r.bottom);
        reply += "page " + text(browser.view.Get(), &ICoreWebView2::get_Source) + b;
    }
    auto value = nlohmann::json::parse(answer->value, nullptr, false);
    reply += (value.is_string() ? value.get<std::string>() : answer->value) + "\n";
    return kDone;
}
