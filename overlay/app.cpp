// Ties everything together: the engine that records, the menu, the things shown over the game,
// hotkeys, the notification area and whatever Windows has to tell.
#include "app.h"
#include "desktop.h"
#include "games.h"
#include "panel.h"
#include "shell.h"
#include "snip.h"
#include <ole2.h>
#include <shellapi.h>
#include <windowsx.h>

namespace {

constexpr UINT kTrayMessage = WM_APP + 1, kEngineMessage = WM_APP + 2, kLibraryMessage = WM_APP + 3, kFactsMessage = WM_APP + 4, kClipMessage = WM_APP + 5, kPackedMessage = WM_APP + 6, kKeysMessage = WM_APP + 7, kNvidiaMessage = WM_APP + 8;
constexpr UINT_PTR kTick = 1, kLeave = 2, kFront = 3, kSave = 4, kHud = 5, kClips = 6, kUnseen = 7, kShotDone = 8, kCount = 9, kRest = 10, kReturn = 11;
enum Command { kPanelCommand = 1, kRecordCommand, kSaveCommand, kShotCommand, kStatsCommand, kReplayCommand, kMicCommand, kSnipCommand, kFolderCommand, kLogCommand, kQuitCommand };

// What takes a moment to find out, collected on another thread.
struct Facts {
    std::vector<SoundDevice> microphones;
    bool codecs[3] = {true, true, true};
};

// A piece on its way to the clipboard.
struct Packed {
    int number = 0;
    Picture picture;
    Bytes png;
};

struct WindowsKeys final : KeySystem {
    bool take(HWND window, int id, const Hotkey& key) override { return RegisterHotKey(window, id, key.modifiers | MOD_NOREPEAT, key.key); }
    void drop(HWND window, int id) override { UnregisterHotKey(window, id); }
    bool rest(bool on) override { return restHotkeys(on); }
    bool released() override {
        for (int key = VK_BACK; key < 255; key++) if (GetAsyncKeyState(key) < 0) return false;  // before them are the buttons of the mouse
        return true;
    }
    bool leave(wchar_t letter, bool on, bool* changed) override { return leaveToOthers(letter, on, changed); }
    bool restart(const std::function<void()>& between) override { return restartExplorer(between); }
};

// The pointer for drawing: as large as the line, in its colour, with a thin rim that can be seen on everything.
HCURSOR cursorOf(const Snip::Nib& nib) {
    const int size = nib.size + 5 | 1;
    const double middle = size / 2.0, radius = nib.size / 2.0;
    BITMAPINFO format{{sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB}};
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(nullptr, &format, DIB_RGB_COLORS, &bits, nullptr, 0), mask = CreateBitmap(size, size, 1, 1, std::vector<uint8_t>(size_t(size + 15) / 16 * 2 * size).data());
    if (!color || !mask) return nullptr;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            const double from = std::hypot(x + 0.5 - middle, y + 0.5 - middle);
            const double in = std::clamp(radius - from + 0.5, 0.0, 1.0), dark = std::clamp(radius + 1 - from + 0.5, 0.0, 1.0) - in, light = std::clamp(radius + 2 - from + 0.5, 0.0, 1.0) - in - dark;
            const double solid = in * nib.color.a + dark + light * 0.7;
            auto part = [&](float c, int shift) { return uint32_t(std::lround(solid > 0 ? (c * in * nib.color.a + light * 0.7) / solid * 255 : 0)) << shift; };
            ((uint32_t*)bits)[y * size + x] = uint32_t(std::lround(solid * 255)) << 24 | part(nib.color.r, 16) | part(nib.color.g, 8) | part(nib.color.b, 0);
        }
    ICONINFO made{FALSE, DWORD(size / 2), DWORD(size / 2), mask, color};
    HCURSOR cursor = CreateIconIndirect(&made);
    DeleteObject(color);
    DeleteObject(mask);
    return cursor;
}

// The program icon with a red dot in the corner.
HICON withDot(HICON icon) {
    ICONINFO info{};
    if (!GetIconInfo(icon, &info)) return CopyIcon(icon);
    BITMAP shape{};
    GetObjectW(info.hbmColor, sizeof shape, &shape);
    const int size = shape.bmWidth;
    BITMAPINFO format{{sizeof(BITMAPINFOHEADER), size, -size, 1, 32, BI_RGB}};
    std::vector<uint8_t> pixels(size_t(size) * size * 4);
    HDC screen = GetDC(nullptr);
    GetDIBits(screen, info.hbmColor, 0, size, pixels.data(), &format, DIB_RGB_COLORS);
    const double radius = size * 0.27, center = size - radius - 0.5;
    for (int y = 0; y < size; y++)
        for (int x = 0; x < size; x++) {
            double distance = std::hypot(x + 0.5 - center, y + 0.5 - center);
            uint8_t* p = &pixels[(size_t(y) * size + x) * 4];
            const uint8_t dot[4] = {48, 48, 240, 255};
            double ring = std::clamp(radius + size * 0.07 - distance + 0.5, 0.0, 1.0), cover = std::clamp(radius - distance + 0.5, 0.0, 1.0);
            p[3] = uint8_t(p[3] * (1 - ring));  // a gap between the picture and the dot
            for (int k = 0; k < 4; k++) p[k] = uint8_t(std::lround(p[k] * (1 - cover) + dot[k] * cover));
        }
    void* bits = nullptr;
    HBITMAP color = CreateDIBSection(screen, &format, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (bits) memcpy(bits, pixels.data(), pixels.size());
    ReleaseDC(nullptr, screen);
    ICONINFO made{TRUE, 0, 0, info.hbmMask, color};
    HICON result = CreateIconIndirect(&made);
    DeleteObject(color);
    DeleteObject(info.hbmColor);
    DeleteObject(info.hbmMask);
    return result;
}

class App final : public PanelHost, public SnipHost {
public:
    int run(HINSTANCE instance, const AppOptions& options);

private:
    static LRESULT CALLBACK entry(HWND window, UINT message, WPARAM w, LPARAM l);
    LRESULT handle(UINT message, WPARAM w, LPARAM l);
    void loop();
    void registerKeys();
    bool needs(wchar_t letter) const { return std::ranges::any_of(settings_.hotkeys, [&](const Hotkey& key) { return key.explorers() == letter; }); }
    void tellExplorer();
    void explorerCame(const Hotkey& key, bool restarted);
    void command(int id);
    void unseen(std::function<void()> action);
    void shoot();
    void onEvent(const EngineEvent& event);
    void say(const Message& message);
    void showTray(DWORD action);
    void showMenu(POINT at);
    void tick();
    void drawHud();
    void lookAtGame();
    void frontChanged();
    void lookAtFront();
    void lookAtMonitor();
    void collectFacts();
    bool prepareGraphics();
    HMONITOR monitor() const;

    // The scissors.
    void snip();
    void cut(Picture&& picture, HMONITOR monitor);
    std::optional<Picture> piece();
    void copy();
    void letGo();
    void countDown();
    bool cutting() const { return open_ && open_ == snip_.get(); }

    // The window that covers the monitor, for the menu or for the scissors.
    void openPanel(std::optional<Panel::Page> page = {}, HMONITOR where = nullptr);  // as it was closed, or at this page. On the monitor in use, or on this one
    void comeBack();
    bool prepareLayer(HMONITOR monitor);
    void present(Controls& what);
    void closePanel(bool backToGame);
    void hidePanel();
    void withoutPanel(std::function<void()> action);
    void fitPanel();
    void drawPanel();
    void pointPanel();
    HCURSOR pointer(const Controls& what);
    void applyChange();
    void save();
    void quit();
    bool panelMessage(UINT message, WPARAM w, LPARAM l, LRESULT& result);

    // What the menu and the scissors ask for.
    const Settings& settings() override { return settings_; }
    PanelData look() override;
    ID2D1Bitmap* preview(const ClipFile& file) override;
    void change(const Settings& settings) override;
    void record() override;
    void saveReplay() override { engine_->saveReplay(); }
    void taken() override { copy(); }
    void keep(bool ask) override;
    void again(int seconds) override;
    void play(const ClipFile& file, bool cut) override;
    void reveal(const ClipFile& file) override;
    void remove(const ClipFile& file) override { library_->remove(file.path); }
    void openFolder() override;
    void chooseFolder() override;
    void allowCounting() override;
    void listen(bool on) override;
    void grabKeys(bool on) override;
    void takeKeys(int key) override;
    void watchNvidia(bool on) override;
    void setNvidia(const NvidiaSettings& s) override { if (nvidia_) nvidia_->set(s); }
    void keepMode(bool keep) override { if (nvidia_) nvidia_->decide(keep); }
    void close() override { closePanel(true); }
    bool watch(const ClipFile& file, Ticks from, bool play) override;
    void leave() override { clip_->close(); }
    ID2D1Bitmap* picture() override;
    void run(bool on) override { clip_->play(on); }
    void seek(Ticks to, bool dragging) override { clip_->seek(to, dragging); }
    void voice(bool on) override { clip_->setVoice(on); }
    void loudness() { clip_->setVolume(settings_.clipMuted ? 0 : settings_.clipVolume / 100.f); }

    bool quiet_ = false;
    std::function<void(const Picture&, const Bytes&)> clipboard_;
    KeySystem* keys_ = nullptr;
    HWND window_ = nullptr;
    UINT taskbarCreated_ = 0, openRequest_ = 0, quitRequest_ = 0, grantedRequest_ = 0;
    HICON plain_ = nullptr, recordingIcon_ = nullptr;
    HWINEVENTHOOK hook_ = nullptr;
    std::wstring tip_;

    Settings settings_;
    EngineStatus status_;
    GameWatcher watcher_;
    Facts facts_;
    Hotkey held_[kHotkeys];                  // those that Windows has given to this program
    bool taken_[kHotkeys] = {}, counting_ = false;
    bool taking_ = false;                    // Explorer restarts right now
    std::thread restart_;
    int monitors_ = 1, screenWidth_ = 1920, screenHeight_ = 1080;
    double refresh_ = 60;
    uint64_t free_ = 0;
    Ticks freeAt_ = 0;

    std::unique_ptr<Sensors> sensors_;
    std::unique_ptr<Engine> engine_;         // tells the sensors about every picture on the monitor
    std::unique_ptr<Library> library_;
    std::unique_ptr<SoundSource> ear_;       // for the level of the microphone
    std::wstring earDevice_;
    float level_ = 0;

    std::unique_ptr<Graphics> graphics_;
    std::unique_ptr<Hud> hud_;
    std::unique_ptr<Layer> layer_;
    std::unique_ptr<Panel> panel_;
    std::unique_ptr<Snip> snip_;             // stays until its window has gone
    Controls* open_ = nullptr;               // which of the two is to be seen
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> bitmaps_;
    NvidiaDriver* driver_ = nullptr;
    bool hasNvidia_ = false, watching_ = false;  // the driver is there, its page is seen
    std::unique_ptr<Nvidia> nvidia_;         // from the first look at its page
    std::wstring screen_, back_;             // the monitor on which that is, and where the menu comes back when the screen has changed
    std::unique_ptr<ClipPlayer> clip_;       // from the first one that is looked at
    bool pictured_ = false;                  // its picture is somewhere in the menu
    std::function<void()> unseen_;           // waits for the screen without the message
    int count_ = 0;                          // seconds until the scissors come
    int copies_ = 0, copied_ = 0;            // pieces that were sent to the clipboard, and the newest one that has arrived
    bool kept_ = false;                      // the piece is saved
    bool dirty_ = false, permit_ = false, dialog_ = false, done_ = false;
    bool unsaved_ = false;                   // the settings file does not know the latest change yet
    bool drawing_ = false;                   // the menu is being drawn, and nothing else may draw or take the tools away
    std::optional<Settings> before_;         // as they were when the last change took effect
    HWND previous_ = nullptr;
    std::function<void()> next_;             // waits until the menu is gone
    float scale_ = 1;
    Ticks nextPicture_ = 0, graphicsAt_ = 0;
    Alarm alarm_;
    HCURSOR cursor_ = nullptr, nibCursor_ = nullptr;
    Snip::Nib nib_;
};

App* theApp = nullptr;

LRESULT CALLBACK App::entry(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto app = (App*)((CREATESTRUCTW*)l)->lpCreateParams;
        app->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)app);
    }
    auto app = (App*)GetWindowLongPtrW(window, GWLP_USERDATA);
    return app ? app->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

int App::run(HINSTANCE instance, const AppOptions& options) {
    quiet_ = Layer::quiet = options.quiet;
    clipboard_ = options.clipboard;
    static KeySystem none;
    static WindowsKeys windows;
    keys_ = options.keys ? options.keys : quiet_ ? &none : &windows;
    static NvidiaDriver absent;
    driver_ = options.nvidia ? options.nvidia : quiet_ ? &absent : &NvidiaDriver::real();
    hasNvidia_ = driver_->there();
    theApp = this;
    const bool fresh = GetFileAttributesW((dataFolder() + L"\\settings.ini").c_str()) == INVALID_FILE_ATTRIBUTES;
    settings_.load();

    WNDCLASSEXW type{sizeof type};
    type.lpfnWndProc = entry;
    type.hInstance = instance;
    type.lpszClassName = kAppClass;
    RegisterClassExW(&type);
    taskbarCreated_ = RegisterWindowMessageW(L"TaskbarCreated");
    openRequest_ = RegisterWindowMessageW(kOpenRequest);
    quitRequest_ = RegisterWindowMessageW(kQuitRequest);
    grantedRequest_ = RegisterWindowMessageW(kGrantedRequest);
    // Never shown. It is an ordinary window and not a message-only one, because only those hear broadcasts.
    CreateWindowExW(WS_EX_TOOLWINDOW, kAppClass, L"Frame", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, instance, this);
    if (!window_) return 1;
    for (UINT message : {taskbarCreated_, openRequest_, quitRequest_, grantedRequest_}) ChangeWindowMessageFilterEx(window_, message, MSGFLT_ALLOW, nullptr);

    int size = GetSystemMetricsForDpi(SM_CXSMICON, GetDpiForSystem());
    plain_ = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, size, size, 0);
    recordingIcon_ = withDot(plain_);

    HWND window = window_;
    sensors_ = std::make_unique<Sensors>();
    engine_ = std::make_unique<Engine>([window](const EngineEvent& event) {
        auto copy = new EngineEvent(event);
        if (!PostMessageW(window, kEngineMessage, 0, (LPARAM)copy)) delete copy;
    }, [sensors = sensors_.get()](const ScreenNews& news) { sensors->screen(news); });
    library_ = std::make_unique<Library>([window] { PostMessageW(window, kLibraryMessage, 0, 0); });
    panel_ = std::make_unique<Panel>(*this);
    if (fresh) settings_.save();
    if (settings_.autostart && !quiet_) setAutostart(true);  // the program may have moved
    engine_->configure(settings_);
    lookAtMonitor();
    collectFacts();
    registerKeys();
    tellExplorer();  // it got the letters back if this program was removed in between
    if (std::erase_if(settings_.explorerKeys, [&](wchar_t letter) { return !needs(letter); })) settings_.save();
    showTray(NIM_ADD);
    // Told by Windows about every change of the window in front. Nothing is loaded into other programs.
    hook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, [](HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
        theApp->lookAtGame();
        theApp->frontChanged();
    }, 0, 0, WINEVENT_OUTOFCONTEXT);
    logLine("started: %s rights, frame counting %s, FrameView %s", elevated() ? "administrator" : "ordinary", Sensors::tryCounting() ? "not allowed" : "allowed", FrameView::installed() ? "is there" : "is missing");
    SetTimer(window_, kTick, 250, nullptr);
    SetTimer(window_, kClips, 15'000, nullptr);  // Explorer gets the previews that it is missing, once Windows has settled down
    tick();
    if (options.statistics) openPanel(Panel::Page::Interface);
    else if (!options.background) openPanel();
    std::wstring taken;
    for (int i = 0; i < kHotkeys; i++) if (taken_[i]) taken += (taken.empty() ? L"" : L", ") + keyName(settings_.hotkeys[i]);
    if (!taken.empty()) say({Message::Warning, L"Keys in use: " + taken, L"Another program holds them"});

    loop();

    if (hook_) UnhookWinEvent(hook_);
    if (restart_.joinable()) restart_.join();  // nobody is left without Explorer
    ear_.reset();
    clip_.reset();
    snip_.reset();
    layer_.reset();
    hud_.reset();
    bitmaps_.clear();
    if (nibCursor_) DestroyCursor(nibCursor_);
    library_.reset();
    engine_.reset();
    sensors_.reset();
    nvidia_.reset();
    logLine("ended");
    return 0;
}

// Draws the menu when it has something new and otherwise sleeps until a message comes.
void App::loop() {
    while (true) {
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_QUIT) return;
            TranslateMessage(&message);
            DispatchMessageW(&message);
        }
        DWORD wait = INFINITE;
        HANDLE pace = nullptr, due = nullptr;
        if (open_ && layer_) {
            Ticks t = now();
            if (dirty_ || t >= nextPicture_) {
                pace = layer_->pace();
                if (!pace || permit_) {
                    drawPanel();
                    continue;
                }
                wait = 100;
            } else if (due = alarm_.ring(nextPicture_); !due) wait = DWORD((nextPicture_ - t) / kMs) + 1;
        }
        HANDLE awaited = pace ? pace : due;
        DWORD result = MsgWaitForMultipleObjectsEx(awaited ? 1 : 0, &awaited, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        // One picture may be drawn whenever the screen has taken the previous one.
        if (pace && (result == WAIT_OBJECT_0 || result == WAIT_TIMEOUT)) permit_ = true;
    }
}

LRESULT App::handle(UINT message, WPARAM w, LPARAM l) {
    if (message == taskbarCreated_) {
        showTray(NIM_ADD);  // Explorer has restarted
        registerKeys();
        return 0;
    }
    if (message == openRequest_) {
        openPanel();
        return 0;
    }
    if (message == quitRequest_) {
        quit();
        return 0;
    }
    if (message == grantedRequest_) {
        if (w) say({Message::Done, L"FPS allowed", L"Works after the next sign-in"});
        else say({Message::Warning, L"FPS not allowed", L"Details are in the log"});
        return 0;
    }
    switch (message) {
        case WM_HOTKEY: {
            static const int commands[kHotkeys] = {kPanelCommand, kRecordCommand, kSaveCommand, kShotCommand, kStatsCommand, kReplayCommand, kMicCommand, kSnipCommand};
            if (w < kHotkeys) command(commands[w]);
            return 0;
        }
        case kEngineMessage: {
            std::unique_ptr<EngineEvent> event((EngineEvent*)l);
            onEvent(*event);
            return 0;
        }
        case kLibraryMessage: dirty_ = true; return 0;
        case kFactsMessage: {
            std::unique_ptr<Facts> facts((Facts*)l);
            facts_ = *facts;
            dirty_ = true;
            return 0;
        }
        case kClipMessage: dirty_ = true; return 0;
        case kNvidiaMessage:
            dirty_ = true;
            if (nvidia_ && nvidia_->refused()) say({Message::Warning, L"The NVIDIA driver refused", L"Details are in the log"});
            return 0;
        case kPackedMessage: {
            std::unique_ptr<Packed> packed((Packed*)l);
            if (packed->number < copied_) return 0;  // a newer one was faster
            copied_ = packed->number;
            if (clipboard_) clipboard_(packed->picture, packed->png);
            else if (!quiet_ && !copyPicture(window_, packed->picture, packed->png)) {
                logLine("the clipboard did not take the picture: %lu", GetLastError());
                say({Message::Warning, L"The clipboard is in use", L"The snip was not copied"});
            }
            return 0;
        }
        case kKeysMessage:
            registerKeys();
            dirty_ = true;
            if (w) explorerCame({LOWORD(l), HIWORD(l)}, w == 1);  // otherwise it is gone for a moment, and with it its claim to the keys
            return 0;
        case kTrayMessage:
            if (LOWORD(l) == NIN_SELECT || LOWORD(l) == NIN_KEYSELECT) openPanel();
            if (LOWORD(l) == WM_CONTEXTMENU) showMenu({GET_X_LPARAM(w), GET_Y_LPARAM(w)});
            return 0;
        case WM_COMMAND:
            if (LOWORD(w) == kSnipCommand) again(0);  // the menu in the notification area is still fading away
            else command(LOWORD(w));
            return 0;
        case WM_TIMER:
            if (w == kLeave) hidePanel();
            else if (w == kFront) lookAtFront();
            else if (w == kSave) save();
            else if (w == kHud) drawHud();
            else if (w == kUnseen) {
                KillTimer(window_, kUnseen);
                if (auto action = std::exchange(unseen_, nullptr)) action();
            } else if (w == kCount) countDown();
            else if (w == kReturn) comeBack();
            else if (w == kShotDone) {
                KillTimer(window_, kShotDone);
                if (hud_) hud_->hush(false);
            } else if (w == kRest) {
                if (keys_->released()) KillTimer(window_, kRest), keys_->rest(false);
            }
            else if (w == kClips) {
                KillTimer(window_, kClips);
                library_->open(settings_.clipFolder());
            } else tick();
            return 0;
        case WM_DISPLAYCHANGE:
            engine_->displayChanged();
            lookAtMonitor();
            if (open_ == panel_.get() && nvidia_ && nvidia_->changing()) back_ = screen_;
            if (open_) closePanel(false);
            if (!back_.empty()) SetTimer(window_, kReturn, 500, nullptr);  // more changes may follow
            return 0;
        case WM_POWERBROADCAST:
            if (w == PBT_APMSUSPEND) engine_->suspend(true);
            if (w == PBT_APMRESUMEAUTOMATIC) engine_->suspend(false);
            return TRUE;
        case WM_QUERYENDSESSION:
            if (status_.recording) ShutdownBlockReasonCreate(window_, L"Finishing the recording");
            return TRUE;
        case WM_ENDSESSION:
            if (w) {
                save();
                engine_->shutdown();
                logLine("ended together with Windows");
            }
            ShutdownBlockReasonDestroy(window_);
            return 0;
        case WM_CLOSE: quit(); return 0;
        case WM_DESTROY:
            showTray(NIM_DELETE);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window_, message, w, l);
}

// What this program holds already it does not let go of: somebody else might be waiting for it.
void App::registerKeys() {
    for (int i = 0; i < kHotkeys; i++) {
        taken_[i] = false;
        if (held_[i].key && !(held_[i] == settings_.hotkeys[i])) keys_->drop(window_, i), held_[i] = {};
    }
    for (int i = 0; i < kHotkeys; i++) {
        const Hotkey& key = settings_.hotkeys[i];
        if (!key.key || held_[i] == key) continue;
        if (keys_->take(window_, i, key)) held_[i] = key;
        else taken_[i] = true, logLine("hotkey %s is taken: %lu", utf8(keyName(key)).c_str(), GetLastError());
    }
}

// The letters that no key needs any more go back to Explorer, though it looks at that only when it starts again.
void App::tellExplorer() {
    for (wchar_t letter : settings_.explorerKeys) keys_->leave(letter, needs(letter), nullptr);
}

// It has restarted because of this key, or should have done so.
void App::explorerCame(const Hotkey& key, bool restarted) {
    taking_ = false;
    const auto i = std::ranges::find(settings_.hotkeys, key) - settings_.hotkeys;
    if (i == kHotkeys) return;  // there is another key by now
    const std::wstring name = keyName(key);
    logLine("%s: %s", utf8(name).c_str(), !taken_[i] ? "ours" : restarted ? "another program holds it" : "Explorer did not restart");
    if (!taken_[i]) return say({Message::Done, name + L" is yours"});
    if (!restarted) return say({Message::Warning, name + L" is still taken", L"Explorer did not restart. Sign out once"});
    say({Message::Warning, name + L" is still taken", L"Another program holds these keys"});
    // It was not Explorer, so that gets its letter back.
    if (std::ranges::any_of(held_, [&](const Hotkey& other) { return other.explorers() == key.explorers(); })) return;
    keys_->leave(key.explorers(), false, nullptr);
    Settings s = settings_;
    std::erase(s.explorerKeys, key.explorers());
    change(s);
}

void App::command(int id) {
    if (done_ || dialog_) return;
    switch (id) {
        case kPanelCommand:
            if (open_) closePanel(true);
            else openPanel();
            break;
        case kRecordCommand: engine_->toggleRecording(); break;
        case kSaveCommand: engine_->saveReplay(); break;
        case kShotCommand: shoot(); break;
        case kSnipCommand: snip(); break;
        case kStatsCommand: {
            Settings s = settings_;
            s.stats = !s.stats;
            change(s);
            break;
        }
        case kReplayCommand: {
            Settings s = settings_;
            s.replay = !s.replay;
            change(s);
            if (!s.replay) say({Message::Replay, L"Instant replay off", {}, {}, Message::OfReplay});  // that it is on is told once it really runs
            break;
        }
        case kMicCommand: {
            Settings s = settings_;
            s.microphone = !s.microphone;
            change(s);
            say({Message::Microphone, s.microphone ? L"Microphone on" : L"Microphone off", {}, {}, Message::OfMicrophone});
            break;
        }
        case kFolderCommand: openFolder(); break;
        case kLogCommand: openAsUser(dataFolder() + L"\\overlay.log"); break;
        case kQuitCommand: quit(); break;
    }
}

// Messages can be seen in recordings, but they shall not get into a screenshot. Windows takes them out of all
// pictures of the screen for a moment, the monitor itself goes on showing them.
void App::unseen(std::function<void()> action) {
    if (!hud_ || !hud_->hush(true)) return action();
    unseen_ = std::move(action);
    SetTimer(window_, kUnseen, 40, nullptr);
}

void App::shoot() {
    unseen([this] {
        engine_->screenshot();
        SetTimer(window_, kShotDone, 400, nullptr);
    });
}

void App::onEvent(const EngineEvent& event) {
    logLine("event %d: %s %s %lld ms, %llu bytes, %08lx", event.kind, event.reason.c_str(), utf8(event.path).c_str(), event.milliseconds, event.size, event.error);
    Message message = describe(event);
    say(message);
    if (!message.path.empty()) library_->open(settings_.clipFolder());  // makes its preview at once, for the menu and for Explorer
    tick();
}

// Warnings come through even when the user has switched messages off.
void App::say(const Message& message) {
    const Settings& s = settings_;
    const bool wanted[] = {true, s.messageRecording, s.messageReplay, s.messageShot, s.messageMicrophone};
    if ((message.kind != Message::Warning && !(s.messages && wanted[message.topic])) || !prepareGraphics()) return;
    hud_->say(message);
    tick();
}

// ---------------------------------------------------------------- notification area

void App::showTray(DWORD action) {
    if (quiet_) return;
    NOTIFYICONDATAW data{sizeof data};
    data.hWnd = window_;
    data.uID = 1;
    data.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP | NIF_SHOWTIP;
    data.uCallbackMessage = kTrayMessage;
    data.hIcon = status_.recording ? recordingIcon_ : plain_;
    wcsncpy_s(data.szTip, tip_.empty() ? L"Frame" : tip_.c_str(), _TRUNCATE);
    Shell_NotifyIconW(action, &data);
    if (action != NIM_ADD) return;
    data.uVersion = NOTIFYICON_VERSION_4;
    Shell_NotifyIconW(NIM_SETVERSION, &data);
}

void App::showMenu(POINT at) {
    HMENU menu = CreatePopupMenu();
    auto add = [&](int id, const wchar_t* text, int key, bool checked = false) {
        std::wstring line = text;
        if (key >= 0 && settings_.hotkeys[key].key) line += L"\t" + keyName(settings_.hotkeys[key]);
        AppendMenuW(menu, MF_STRING | (checked ? MF_CHECKED : 0), id, line.c_str());
    };
    add(kPanelCommand, L"Open menu", kPanelKey);
    SetMenuDefaultItem(menu, kPanelCommand, FALSE);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(kRecordCommand, status_.recording ? L"Stop recording" : L"Record", kRecordKey);
    add(kSaveCommand, L"Save replay", kSaveKey);
    add(kShotCommand, L"Screenshot", kShotKey);
    add(kSnipCommand, L"Snip", kSnipKey);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(kReplayCommand, L"Instant replay", kReplayKey, settings_.replay);
    add(kMicCommand, L"Microphone", kMicKey, settings_.microphone);
    add(kStatsCommand, L"Statistics", kStatsKey, settings_.stats);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    add(kFolderCommand, L"Clips folder", -1);
    add(kLogCommand, L"Log", -1);
    add(kQuitCommand, L"Exit", -1);
    SetForegroundWindow(window_);  // otherwise the menu would not close on a click elsewhere
    TrackPopupMenuEx(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, at.x, at.y, window_, nullptr);
    DestroyMenu(menu);
}

// ---------------------------------------------------------------- several times a second

void App::lookAtGame() {
    if (done_) return;
    if (watcher_.look()) engine_->setGame(watcher_.game());
    const bool playing = watcher_.game().running && watcher_.game().inFront;
    sensors_->follow(playing ? watcher_.process() : watcher_.frontProcess(), playing);
}

// Windows may pass through others before it settles on somebody.
void App::frontChanged() {
    if (open_ && !dialog_ && !quiet_) SetTimer(window_, kFront, 100, nullptr);
}

// The menu closes when something else gets in front, but not for a tool that wants to take a picture of it.
void App::lookAtFront() {
    KillTimer(window_, kFront);
    if (!open_ || dialog_) return;
    HWND front = GetForegroundWindow();
    if (front != layer_->window() && (cutting() || !takesPictures(GameWatcher::processOf(front)))) closePanel(false);
}

HMONITOR App::monitor() const {
    if (watcher_.game().running && watcher_.game().inFront && watcher_.game().monitor) return watcher_.game().monitor;
    HWND front = GetForegroundWindow();
    return front ? MonitorFromWindow(front, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void App::lookAtMonitor() {
    auto list = listMonitors();
    monitors_ = std::max(1, (int)list.size());
    HMONITOR wanted = settings_.monitor > 0 && settings_.monitor <= (int)list.size() ? list[settings_.monitor - 1].handle : monitor();
    for (auto& m : list) {
        if (m.handle != wanted) continue;
        screenWidth_ = m.area.right - m.area.left;
        screenHeight_ = m.area.bottom - m.area.top;
        refresh_ = m.refresh;
    }
}

void App::collectFacts() {
    std::thread([window = window_] {
        ComThread com;
        auto facts = std::make_unique<Facts>();
        facts->microphones = microphones();
        static std::mutex lock;
        static bool known = false, codecs[3];
        {
            std::lock_guard guard(lock);
            if (!known) {
                for (int i = 0; i < 3; i++) known |= codecs[i] = codecSupported((Codec)i);  // if there is none, the driver may still come
            }
            std::copy(codecs, codecs + 3, facts->codecs);
        }
        if (PostMessageW(window, kFactsMessage, 0, (LPARAM)facts.get())) facts.release();
    }).detach();
}

void App::tick() {
    if (done_ || drawing_) return;
    lookAtGame();
    const EngineStatus status = engine_->status();
    std::wstring tip = L"Frame";
    int64_t seconds = status.recording && status.recordingSince ? (now() - status.recordingSince) / kSecond : 0;
    if (status.recording) tip += L"\nRecording " + lengthText(seconds * 1000);
    if (status.replay == EngineStatus::Running) tip += L"\nInstant replay is on";
    bool changed = tip != tip_ || status.recording != status_.recording;
    status_ = status;
    tip_ = tip;
    if (changed) showTray(NIM_MODIFY);

    if (now() > freeAt_) {
        freeAt_ = now() + 5 * kSecond;
        std::wstring folder = settings_.clipFolder();
        ULARGE_INTEGER left{};
        // The folder may not exist yet, its drive does.
        while (!GetDiskFreeSpaceExW((folder + L"\\").c_str(), &left, nullptr, nullptr) && folder.find_last_of(L'\\') != std::wstring::npos) folder.resize(folder.find_last_of(L'\\'));
        free_ = left.QuadPart;
    }

    const Settings& s = settings_;
    sensors_->run({s.stats, s.frames, (s.card && s.gpuVoltage) || (s.processor && (s.cpuTemperature || s.cpuPower)), s.graphSpan});
    engine_->watchScreen(s.stats && s.frames && sensors_->needsScreen() ? monitor() : nullptr);
    if (s.stats || status.recording) prepareGraphics();
    drawHud();
}

// What lies over the game. It says itself when it wants to be looked after again.
void App::drawHud() {
    if (done_ || drawing_ || !hud_) return;
    if (!graphics_->lost) {
        Hud::State state;
        state.monitor = monitor();
        state.recording = status_.recording;
        state.seconds = status_.recording && status_.recordingSince ? (now() - status_.recordingSince) / kSecond : 0;
        state.statistics = settings_.stats;
        state.menu = open_ ? layer_->window() : nullptr;
        if (settings_.stats) {
            state.readings = sensors_->read();
            if (settings_.frames && settings_.graph) state.frames = sensors_->timeline((settings_.graphSpan + 2) * kSecond);
        }
        try {
            hud_->update(state);
            sensors_->ignore(hud_->statisticsArea());
        } catch (const Failure& f) {
            logLine("on the screen: %s %08lx", f.what.c_str(), f.code);
            graphics_->lost = true;
        }
    }
    if (graphics_->lost) prepareGraphics();
    if (const int wait = hud_ ? hud_->wait() : 0) SetTimer(window_, kHud, wait, nullptr);
    else KillTimer(window_, kHud);
}

// ---------------------------------------------------------------- the window of the menu

bool App::prepareGraphics() {
    if (drawing_) return true;
    if (graphics_ && graphics_->lost) {
        // The driver has restarted: everything on the card is gone.
        logLine("drawing starts over");
        hidePanel();
        layer_.reset();
        hud_.reset();
        bitmaps_.clear();
        graphics_.reset();
    }
    if (graphics_) return true;
    if (now() < graphicsAt_) return false;
    graphicsAt_ = now() + 2 * kSecond;  // if it does not work, trying all the time would not help
    try {
        graphics_ = std::make_unique<Graphics>();
        hud_ = std::make_unique<Hud>(*graphics_);
        hud_->configure(settings_);
        return true;
    } catch (const Failure& f) {
        logLine("no drawing: %s %08lx", f.what.c_str(), f.code);
        hud_.reset();
        graphics_.reset();
        return false;
    }
}

bool App::prepareLayer(HMONITOR monitor) {
    KillTimer(window_, kLeave);
    if (!open_) {
        HWND front = GetForegroundWindow();
        DWORD process = 0;
        wchar_t type[64] = L"";
        if (front) {
            GetWindowThreadProcessId(front, &process);
            GetClassNameW(front, type, 64);
        }
        // Whoever is in front gets the keyboard back later, but not the taskbar.
        previous_ = process == GetCurrentProcessId() || !wcscmp(type, L"Shell_TrayWnd") || !wcscmp(type, L"NotifyIconOverflowWindow") ? nullptr : front;
    }
    MONITORINFO info{sizeof info};
    GetMonitorInfoW(monitor, &info);
    try {
        if (!layer_) {
            layer_ = std::make_unique<Layer>(*graphics_, true);
            layer_->message = [this](UINT m, WPARAM w, LPARAM l, LRESULT& result) { return panelMessage(m, w, l, result); };
        }
    } catch (const Failure& f) {
        logLine("no menu: %s %08lx", f.what.c_str(), f.code);
        return false;
    }
    layer_->place(info.rcMonitor);
    layer_->setCaptured(settings_.panelCaptured);
    fitPanel();
    return true;
}

// Draws the first picture and shows it, and gets the mouse and the keyboard.
void App::present(Controls& what) {
    const bool there = open_ != nullptr;  // the window goes from the menu to the scissors
    open_ = &what;
    permit_ = false;
    tick();
    pointPanel();
    drawPanel();
    if (!open_ || there) return;
    layer_->fade(0, 1, 0.14f);
    layer_->show();
    if (quiet_) return;
    SetForegroundWindow(layer_->window());
    SetFocus(layer_->window());
    ClipCursor(nullptr);  // games lock the pointer into their window
}

void App::openPanel(std::optional<Panel::Page> page, HMONITOR where) {
    KillTimer(window_, kReturn);
    back_.clear();
    if (open_ || done_ || !prepareGraphics() || !prepareLayer(where ? where : monitor())) return;
    lookAtMonitor();
    counting_ = !Sensors::tryCounting() || mayCountFrames();
    library_->open(settings_.clipFolder());
    collectFacts();
    freeAt_ = 0;
    if (page) panel_->opened(*page);
    else panel_->opened();
    present(*panel_);
}

// The menu has closed because it has changed the screen itself. The user is not done with it: a new resolution waits for an answer.
void App::comeBack() {
    if (!back_.empty() && !nvidia_->state().busy) openPanel({}, monitorOf(back_));
}

void App::fitPanel() {
    const RECT& r = layer_->area();
    scale_ = Panel::scale(float(r.right - r.left), float(r.bottom - r.top), settings_.panelScale);
}

// Tells the menu where the pointer is without waiting for it to move.
void App::pointPanel() {
    const RECT& r = layer_->area();
    POINT at;
    if (!quiet_ && open_ && GetCursorPos(&at)) open_->move((at.x - r.left) / scale_, (at.y - r.top) / scale_);
}

void App::closePanel(bool backToGame) {
    if (!open_) return;
    if (cutting()) letGo();
    else {
        panel_->closed();
        if (clip_) clip_->close();
    }
    open_ = nullptr;
    save();
    ReleaseCapture();
    if (layer_) layer_->fade(1, 0, 0.11f);
    if (backToGame && previous_ && IsWindow(previous_) && GetForegroundWindow() == layer_->window()) SetForegroundWindow(previous_);
    SetTimer(window_, kLeave, 140, nullptr);
    tick();
}

// What is started in the menu shall not show the menu.
void App::withoutPanel(std::function<void()> action) {
    if (!settings_.panelCaptured) return action();
    closePanel(true);
    next_ = std::move(action);
}

void App::hidePanel() {
    KillTimer(window_, kLeave);
    if (open_ == panel_.get() && open_) panel_->closed();
    open_ = nullptr;
    snip_.reset();
    if (clip_) clip_->close(), clip_->forget();
    if (!layer_) return;
    layer_->hide();
    layer_->release();
    permit_ = false;
    bitmaps_.clear();
    library_->release();
    if (auto action = std::exchange(next_, nullptr); action && !done_) action();
}

void App::drawPanel() {
    const RECT& r = layer_->area();
    const float width = (r.right - r.left) / scale_, height = (r.bottom - r.top) / scale_;
    Controls& what = *open_;
    drawing_ = true;
    pictured_ = false;
    layer_->draw(scale_, [&](Canvas& c) {
        for (int pass = 0; pass < 5; pass++) {
            if (pass) graphics_->context()->Clear(D2D1::ColorF(0, 0));
            what.frame(c, width, height, now());
            if (!what.again()) break;
        }
    });
    drawing_ = false;
    if (clip_) {
        clip_->drawn();
        if (!pictured_ && clip_->status().state == ClipPlayer::Status::Closed) clip_->forget();
    }
    dirty_ = permit_ = false;
    nextPicture_ = now() + Ticks(what.wait() * kSecond);
    if (clip_ && pictured_) nextPicture_ = std::min(nextPicture_, clip_->next());
    // Windows asks for the pointer only when the mouse moves, but what is under it may change by itself.
    HCURSOR cursor = pointer(what);
    POINT at;
    if (cursor != cursor_ && !quiet_ && GetCursorPos(&at) && WindowFromPoint(at) == layer_->window()) SetCursor(cursor);
    cursor_ = cursor;
    applyChange();
    if (what.settle()) dirty_ = true;
    if (graphics_ && graphics_->lost) prepareGraphics();
}

HCURSOR App::pointer(const Controls& what) {
    static const LPCWSTR names[] = {IDC_ARROW, IDC_HAND, IDC_SIZEALL, IDC_SIZENWSE, IDC_SIZENESW, IDC_SIZEWE, IDC_SIZENS, IDC_CROSS};
    if (what.pointer() == Controls::Pointer::None) return nullptr;
    if (what.pointer() != Controls::Pointer::Own || !snip_) return LoadCursorW(nullptr, names[std::min((int)what.pointer(), 7)]);
    if (const Snip::Nib nib = snip_->nib(); !nibCursor_ || !(nib == nib_)) {
        HCURSOR old = std::exchange(nibCursor_, cursorOf(nib_ = nib));
        if (old == cursor_) SetCursor(cursor_ = nibCursor_);
        if (old) DestroyCursor(old);
    }
    return nibCursor_;
}

bool App::panelMessage(UINT message, WPARAM w, LPARAM l, LRESULT& result) {
    result = 0;
    auto modifiers = [] {
        auto down = [](int key) { return GetKeyState(key) < 0; };
        return (down(VK_MENU) ? MOD_ALT : 0) | (down(VK_CONTROL) ? MOD_CONTROL : 0) | (down(VK_SHIFT) ? MOD_SHIFT : 0) | (down(VK_LWIN) || down(VK_RWIN) ? MOD_WIN : 0);
    };
    switch (message) {
        case WM_MOUSEMOVE: {
            if (!open_) return true;
            if (cutting()) snip_->straight(w & MK_SHIFT);
            open_->move(GET_X_LPARAM(l) / scale_, GET_Y_LPARAM(l) / scale_);
            TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, layer_->window(), 0};
            TrackMouseEvent(&track);
            dirty_ = true;
            return true;
        }
        case WM_MOUSELEAVE:
            if (open_) open_->move(-1, -1);
            dirty_ = true;
            return true;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (!open_) return true;
            SetCapture(layer_->window());
            open_->move(GET_X_LPARAM(l) / scale_, GET_Y_LPARAM(l) / scale_);
            open_->button(true);
            dirty_ = true;
            return true;
        case WM_LBUTTONUP:
            ReleaseCapture();
            if (!open_) return true;
            open_->move(GET_X_LPARAM(l) / scale_, GET_Y_LPARAM(l) / scale_);
            open_->button(false);
            dirty_ = true;
            return true;
        case WM_RBUTTONUP:
            if (cutting()) snip_->back();
            dirty_ = true;
            return true;
        case WM_MOUSEWHEEL:
            if (open_) open_->wheel(GET_WHEEL_DELTA_WPARAM(w) / 120.f);
            dirty_ = true;
            return true;
        case WM_XBUTTONUP:  // the button on the side of the mouse that means "back"
            if (open_ && GET_XBUTTON_WPARAM(w) == XBUTTON1) open_->key(VK_BROWSER_BACK, 0);
            dirty_ = true;
            return true;
        case WM_SETCURSOR:
            SetCursor(cursor_);
            result = TRUE;
            return true;
        case WM_SYSKEYDOWN:
        case WM_KEYDOWN:
            if (l & 1 << 30 && (w < VK_LEFT || w > VK_DOWN)) return true;  // only the arrows go on while they are held down
            if (open_ && !open_->key((int)w, modifiers()) && w == VK_F4 && message == WM_SYSKEYDOWN) closePanel(true);
            dirty_ = true;
            return true;
        case WM_KEYUP:
        case WM_SYSKEYUP:
            // The only key that is reported just once, when it is let go.
            if (open_ && w == VK_SNAPSHOT) open_->key((int)w, modifiers());
            dirty_ = true;
            return true;  // Alt alone must not open a window menu
        case WM_SYSCHAR: return true;
        case WM_ACTIVATE:
            if (LOWORD(w) == WA_INACTIVE) frontChanged();
            return true;
    }
    return false;
}

// ---------------------------------------------------------------- the scissors

// The screen stands still, and the user cuts a piece out of it. The menu may be in the picture.
void App::snip() {
    KillTimer(window_, kCount);
    count_ = 0;
    if (cutting()) return closePanel(true);
    if (!prepareGraphics()) return;
    unseen([this] {
        POINT at{};
        GetCursorPos(&at);
        const HMONITOR monitor = MonitorFromPoint(at, MONITOR_DEFAULTTONEAREST);
        const Ticks begin = now();
        auto picture = engine_->still(monitor);
        if (hud_) hud_->hush(false);
        logLine("scissors: a picture of the screen after %.0f ms", double(now() - begin) / kMs);
        if (picture) return cut(std::move(*picture), monitor);
        say({Message::Warning, L"The screen gave no picture"});
    });
}

void App::cut(Picture&& picture, HMONITOR monitor) {
    if (done_ || !prepareGraphics() || !prepareLayer(monitor)) return;
    kept_ = false;
    try {
        snip_ = std::make_unique<Snip>(*this, *graphics_, std::move(picture), windowsOn(layer_->area()), scale_);
    } catch (const Failure& f) {
        logLine("no scissors: %s %08lx", f.what.c_str(), f.code);
        return say({Message::Warning, L"The scissors do not open", L"Details are in the log"});
    }
    if (open_ == panel_.get() && open_) {
        panel_->closed();
        if (clip_) clip_->close(), clip_->forget();
        bitmaps_.clear();
        library_->release();
    }
    present(*snip_);
}

// The piece as it looks now. None if the graphics driver has just restarted: everything starts over then.
std::optional<Picture> App::piece() {
    try {
        return snip_->piece();
    } catch (const Failure& f) {
        logLine("no piece: %s %08lx", f.what.c_str(), f.code);
        graphics_->lost = true;
        return {};
    }
}

// Packing takes a moment, so another thread does it.
void App::copy() {
    auto cut = piece();
    if (!cut) return;
    auto packed = std::make_unique<Packed>();
    packed->number = ++copies_;
    packed->picture = std::move(*cut);
    snip_->copied();
    std::thread([window = window_, packed = std::move(packed)]() mutable {
        ComThread com;
        try {
            packed->png = packPicture(packed->picture, false);
        } catch (const Failure& f) { logLine("the piece was not packed: %s %08lx", f.what.c_str(), f.code); }
        packed->picture = onWhite(std::move(packed->picture));
        if (PostMessageW(window, kPackedMessage, 0, (LPARAM)packed.get())) packed.release();
    }).detach();
}

// The scissors close. Whatever has been drawn since the piece was copied goes to the clipboard, too.
void App::letGo() {
    if (!snip_->chosen()) return;
    if (snip_->changed()) copy();
    if (!kept_) say({Message::Picture, L"Snip copied", textf(L"%d × %d", snip_->width(), snip_->height()), {}, Message::OfShots});
}

void App::keep(bool ask) {
    std::wstring path;
    if (ask) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        path = settings_.clipFolder();
        makeFolder(path);
        path += textf(L"\\Snip %04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        dialog_ = true;
        const bool chosen = choosePicture(layer_->window(), path);
        dialog_ = false;
        dirty_ = true;
        if (!chosen || !cutting()) return;
    }
    if (auto cut = piece()) {
        engine_->keep(std::move(*cut), path);
        kept_ = true;
    }
    closePanel(true);
}

// The scissors come back with a new picture. Until then the user can get ready what shall be seen on it.
void App::again(int seconds) {
    closePanel(true);
    count_ = seconds;
    if (seconds) countDown();
    else SetTimer(window_, kCount, 250, nullptr);
}

void App::countDown() {
    KillTimer(window_, kCount);
    if (done_ || dialog_) return;
    if (!count_) return snip();
    say({Message::Picture, L"Snip in " + spanText(count_), {}, {}, Message::Always, false, count_ > 1 ? 2 : 0.7, true});
    count_--;
    SetTimer(window_, kCount, 1000, nullptr);
}

// ---------------------------------------------------------------- what the menu asks for

PanelData App::look() {
    PanelData d;
    d.engine = engine_->status();
    d.clips = library_->files();
    d.microphones = facts_.microphones;
    std::copy(facts_.codecs, facts_.codecs + 3, d.codecs);
    std::copy(taken_, taken_ + kHotkeys, d.taken);
    for (int i = 0; i < kHotkeys; i++) d.explorers[i] = taken_[i] && !taking_ && settings_.hotkeys[i].explorers();
    d.monitors = monitors_;
    d.screenWidth = screenWidth_;
    d.screenHeight = screenHeight_;
    d.refresh = refresh_;
    d.freeBytes = free_;
    d.counting = counting_;
    d.view = FrameView::installed();
    if (ear_) level_ = std::max(ear_->peak(), level_ * 0.86f);
    d.microphoneLevel = level_;
    if (clip_) d.clip = clip_->status();
    if (nvidia_) d.nvidia = nvidia_->state();
    else d.nvidia.there = hasNvidia_;
    // Where the statistics are, in the units of the menu, whose window covers the whole monitor.
    const RECT s = hud_->statisticsHeld(), &r = layer_->area();
    if (s.right > s.left) {
        const float width = float(r.right - r.left), height = float(r.bottom - r.top), w = float(s.right - s.left), h = float(s.bottom - s.top), margin = settings_.statsLayout == Settings::Bar ? 0 : std::round(height / 90);
        d.statistics = {(s.left - r.left) / scale_, (s.top - r.top) / scale_, w / scale_, h / scale_};
        d.room = {margin / scale_, margin / scale_, std::max(0.f, width - 2 * margin - w) / scale_, std::max(0.f, height - 2 * margin - h) / scale_};
    }
    return d;
}

ID2D1Bitmap* App::preview(const ClipFile& file) {
    auto found = bitmaps_.find(file.path);
    if (found != bitmaps_.end()) return found->second.Get();
    auto picture = library_->preview(file);
    if (!picture) return nullptr;
    return (bitmaps_[file.path] = graphics_->bitmap(picture->width, picture->height, picture->pixels.data())).Get();
}

// The menu changes settings while it is being drawn. It sees the new ones at once, everything else follows afterwards.
void App::change(const Settings& s) {
    if (!before_) before_ = settings_;
    settings_ = s;
    if (!drawing_) applyChange();
}

void App::applyChange() {
    if (!before_) return;
    const Settings old = std::move(*before_), &s = settings_;
    before_.reset();
    if (!std::equal(s.hotkeys, s.hotkeys + kHotkeys, old.hotkeys)) registerKeys(), tellExplorer();
    if (s.autostart != old.autostart && !quiet_) setAutostart(s.autostart);
    if (s.monitor != old.monitor) lookAtMonitor();
    if (s.clipFolder() != old.clipFolder()) {
        library_->open(s.clipFolder());
        freeAt_ = 0;
    }
    if (s.panelScale != old.panelScale && layer_) {
        fitPanel();
        pointPanel();
    }
    if (s.panelCaptured != old.panelCaptured && layer_) layer_->setCaptured(s.panelCaptured);
    if (clip_) loudness();
    if (hud_) hud_->configure(s);
    engine_->configure(s);
    // Something that is being dragged changes with every picture, the file can wait for the end of it.
    unsaved_ = true;
    SetTimer(window_, kSave, 300, nullptr);
    tick();
}

void App::save() {
    KillTimer(window_, kSave);
    if (!std::exchange(unsaved_, false)) return;
    if (!settings_.save()) logLine("settings were not saved: %lu", GetLastError());
}

void App::record() {
    if (status_.recording) engine_->toggleRecording();
    else withoutPanel([this] { engine_->toggleRecording(); });
}

void App::play(const ClipFile& file, bool cut) {
    const std::wstring player = appFolder() + L"\\Frame.exe", what = L"\"" + file.path + L"\"" + (cut ? L" --cut" : L"");
    if (GetFileAttributesW(player.c_str()) != INVALID_FILE_ATTRIBUTES ? openAsUser(player, what) : openAsUser(file.path)) closePanel(false);
}

bool App::watch(const ClipFile& file, Ticks from, bool play) {
    if (GetFileAttributesW(file.path.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    if (!clip_) clip_ = std::make_unique<ClipPlayer>([window = window_] { PostMessageW(window, kClipMessage, 0, 0); });
    loudness();
    clip_->setVoice(true);
    clip_->open(file.path, file.picture, *graphics_, from, play);
    return true;
}

ID2D1Bitmap* App::picture() {
    pictured_ = true;
    return clip_ ? clip_->picture(*graphics_) : nullptr;
}

void App::reveal(const ClipFile& file) {
    showInFolder(file.path);
    closePanel(false);
}

void App::openFolder() {
    std::wstring folder = settings_.clipFolder();
    makeFolder(folder);
    openAsUser(folder);
    closePanel(false);
}

void App::chooseFolder() {
    std::wstring folder = settings_.clipFolder();
    makeFolder(folder);
    dialog_ = true;
    bool chosen = ::chooseFolder(layer_->window(), folder);
    dialog_ = false;
    dirty_ = true;
    if (!chosen) return;
    Settings s = settings_;
    s.folder = folder;
    change(s);
}

void App::allowCounting() {
    dialog_ = true;
    startElevated(layer_->window(), L"--allow-frames " + currentUser());  // takes over or tells how it went
    dialog_ = false;
    dirty_ = true;
}

void App::listen(bool on) {
    if (on == !!ear_ && (!on || earDevice_ == settings_.microphoneId)) return;
    ear_.reset();
    level_ = 0;
    earDevice_ = settings_.microphoneId;
    if (on) ear_ = std::make_unique<SoundSource>(true, earDevice_, now());
}

// The hotkeys come back when everything has been let go. Otherwise a key that is held for long would start at once what it was chosen for.
void App::grabKeys(bool on) {
    KillTimer(window_, kRest);
    if (!on) SetTimer(window_, kRest, 50, nullptr);
    else if (!keys_->rest(true)) logLine("the hotkeys do not rest: %lu", GetLastError());
}

// Explorer is told to leave the letter alone and starts again. While it is gone the keys are free for sure.
void App::takeKeys(int i) {
    const Hotkey key = settings_.hotkeys[i];
    const wchar_t letter = key.explorers();
    if (taking_ || !letter) return;
    bool changed = false;
    if (!keys_->leave(letter, true, &changed)) return say({Message::Warning, L"Windows does not allow this", L"The registry cannot be written"});
    if (changed && settings_.explorerKeys.find(letter) == std::wstring::npos) {
        Settings s = settings_;
        s.explorerKeys += letter;
        change(s);
        save();
    }
    logLine("Explorer restarts and leaves Win+%c to others", (char)letter);
    taking_ = dirty_ = true;
    if (restart_.joinable()) restart_.join();  // has ended long ago
    restart_ = std::thread([window = window_, keys = keys_, key] {
        const bool good = keys->restart([&] { SendMessageTimeoutW(window, kKeysMessage, 0, 0, SMTO_NORMAL, 3000, nullptr); });
        PostMessageW(window, kKeysMessage, good ? 1 : 2, MAKELPARAM(key.modifiers, key.key));
    });
}

// The driver is asked anew whenever its page comes into sight, because NVIDIA's own panel may have been used in between.
void App::watchNvidia(bool on) {
    if (on == watching_) return;
    watching_ = on;
    if (!on) return nvidia_->rest();
    if (!nvidia_) nvidia_ = std::make_unique<Nvidia>(*driver_, [window = window_] { PostMessageW(window, kNvidiaMessage, 0, 0); });
    screen_ = deviceOf(MonitorFromRect(&layer_->area(), MONITOR_DEFAULTTONEAREST));
    nvidia_->look(screen_);
}

void App::quit() {
    if (done_) return;
    hidePanel();
    save();
    done_ = true;
    KillTimer(window_, kTick);
    KillTimer(window_, kHud);
    engine_->shutdown();
    DestroyWindow(window_);
}

}  // namespace

int runApp(HINSTANCE instance, const AppOptions& options) { return App().run(instance, options); }
