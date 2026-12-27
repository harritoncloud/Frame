#pragma once
#include "engine.h"

// Finds the running game by looking at windows, so that clips and screenshots get into a folder with
// its name and frames are counted for the right program. Nothing else depends on it. Processes are only
// asked for the path of their program, which every task manager does. Used by the window thread.
class GameWatcher {
public:
    // Apps from the Microsoft Store live in a window of Windows itself. This finds the one they really belong to.
    static DWORD processOf(HWND window);
    bool look();                                          // true if something has changed
    const GameInfo& game() const { return game_; }
    HWND window() const { return window_; }
    DWORD process() const { return process_; }            // of the game, 0 without one
    DWORD frontProcess() const { return front_; }

    // Decides from facts alone, so that checks can go through many cases.
    struct Facts {
        std::wstring path, title;
        bool covers = false;    // fills its monitor and has no frame
        int width = 0, height = 0;
    };
    static bool isGame(const Facts& facts);
    static std::wstring gameName(const std::wstring& path, const std::wstring& title);

private:
    GameInfo game_;
    HWND window_ = nullptr, candidate_ = nullptr;
    DWORD process_ = 0, front_ = 0;
    Ticks candidateSince_ = 0;
};
