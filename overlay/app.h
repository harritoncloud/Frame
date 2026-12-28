#pragma once
#include "common.h"

constexpr wchar_t kAppClass[] = L"Frame.Overlay";

// Registered window messages other instances of the program send to the running one.
constexpr wchar_t kOpenRequest[] = L"Frame.Overlay.Open", kQuitRequest[] = L"Frame.Overlay.Quit", kGrantedRequest[] = L"Frame.Overlay.Granted";

struct Picture;
struct Hotkey;
struct NvidiaDriver;

// What the program asks of Windows for its hotkeys. This one agrees to everything and does nothing, for checks.
struct KeySystem {
    virtual ~KeySystem() = default;
    virtual bool take(HWND window, int id, const Hotkey& key) { return true; }  // unless somebody else holds it
    virtual void drop(HWND window, int id) {}
    virtual bool rest(bool on) { return true; }      // see restHotkeys
    virtual bool released() { return true; }         // no key is down
    virtual bool leave(wchar_t letter, bool on, bool* changed) { return true; }  // see leaveToOthers
    virtual bool restart(const std::function<void()>& between) { return true; }  // see restartExplorer
};

struct AppOptions {
    bool background = false;   // no menu at the start
    bool statistics = false;   // the menu opens where frame counting was allowed
    bool quiet = false;        // for checks: shows no window, takes no hotkeys, leaves the tray, the clipboard and the autostart alone
    std::function<void(const Picture&, const Bytes& png)> clipboard;  // gets what would have gone there
    KeySystem* keys = nullptr;                                        // another one than that of Windows
    NvidiaDriver* nvidia = nullptr;                                   // another one than the real one
};

// The program in the notification area. Returns when the user has closed it.
int runApp(HINSTANCE instance, const AppOptions& options);
