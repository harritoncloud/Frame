#pragma once
#include "session.h"

struct Hotkey {
    int modifiers = 0, key = 0;  // MOD_* and a virtual key code, key 0 means none
    bool operator==(const Hotkey&) const = default;
    // Explorer may hold it. If so, it can be made to leave the letter to others.
    wchar_t explorers() const { return modifiers & MOD_WIN && ((key >= 'A' && key <= 'Z') || (key >= '0' && key <= '9')) ? (wchar_t)key : 0; }
};
enum HotkeyId { kPanelKey, kRecordKey, kSaveKey, kShotKey, kStatsKey, kReplayKey, kMicKey, kSnipKey, kHotkeys };

struct Settings {
    // Recording
    int fps = 120;               // 0: as the monitor
    int height = 0;              // 0: as the monitor
    int codec = 0;               // H.264, HEVC, AV1
    int megabits = 0;            // 0: what goes with the size, the rate and the codec
    int rateMode = 0;            // see RateMode
    bool sharpColors = true;     // thin coloured lines stay crisp
    bool pointer = true;
    int monitor = 0;             // 0: the one in use, then by number

    // Instant replay
    bool replay = false;
    int replaySeconds = 180;

    // Sound
    bool systemSound = true;
    int systemVolume = 100;
    bool microphone = true;
    std::wstring microphoneId;   // empty: the Windows default
    int microphoneVolume = 100;
    bool microphoneMono = true;
    bool separateTracks = true;

    // Files
    std::wstring folder;         // empty: Videos\Frame. Each game has one of its own in it
    int shotFormat = 0;          // PNG, JPEG
    int clipVolume = 100;        // of a clip that is played in the menu
    bool clipMuted = false;

    // The scissors
    int snipMode = 0;            // rectangle, free form, window
    bool snipEdit = true;        // the piece can be drawn on before it is let go
    int penColor = 0xE53935, penWidth = 4;        // pixels
    int markerColor = 0xFFEB3B, markerWidth = 24;

    // On screen
    bool indicator = true;
    int indicatorCorner = 1;     // top left, top right, bottom left, bottom right
    bool messages = true;
    int messageCorner = 1;
    int messageSeconds = 4;
    bool messageRecording = true, messageReplay = true, messageShot = true, messageMicrophone = true;
    bool messagesCaptured = true;
    int color = 0x9FCA2B;        // of everything that is lit, RGB

    // The menu
    int panelScale = 100;
    int panelWidth = 720, panelHeight = 430;  // before scaling
    int panelX = 0, panelY = 0;  // how far its middle is from that of the screen, in ten thousandths of the height
    int panelPage = 0, panelTab = 0, panelCard = 0;  // where it was closed
    int panelDim = 30;           // how dark the screen behind it gets, in percent
    bool panelCaptured = true;   // screenshots and recordings show it

    // Statistics
    enum Layout { Vertical, Horizontal, Line, Bar };  // one below the other, side by side, one line, one line along the whole edge of the screen
    enum Style { Curve, Area, Bars };
    bool stats = false;
    int statsLayout = Vertical;
    int statsPerLine = 2;        // values in a line of the first two layouts, 0: all of a kind
    bool statsFramesFirst = false;  // FPS before the hardware
    int statsX = 0, statsY = 0;  // 0 left and top, 10000 right and bottom
    int statsScale = 100;
    int statsBack = 85;          // how solid the background is, in percent
    int statsGlass = 50;         // the same for the layouts of one line
    bool statsName = true, statsTime = true;  // in one line: the name in front, the time at the end
    bool statsCaptured = true;
    bool graph = true;           // of the frame times
    int graphStyle = Curve;
    int graphSize = 100;
    int graphSpan = 5;           // seconds
    bool graphFirst = false;     // before the figures
    // The first of each line switches the whole line.
    bool frames = true, lows = true, lows01 = true, frameTime = true;
    bool card = true, gpu = true, gpuTemperature = true, gpuClock = true, gpuPower = true, gpuVoltage = true, gpuFan = true, vram = true;
    bool processor = true, cpu = true, cpuTemperature = true, cpuClock = true, cpuPower = true;
    bool ram = true;

    // Program
    bool autostart = true;
    std::wstring explorerKeys;   // letters that this program has taken from Explorer
    Hotkey hotkeys[kHotkeys] = {{MOD_ALT, 'Z'}, {MOD_ALT, VK_F9}, {MOD_ALT, VK_F10}, {MOD_ALT, VK_F1}, {MOD_ALT, 'R'}, {MOD_ALT | MOD_SHIFT, VK_F10}, {}, {MOD_ALT, VK_F2}};

    bool operator==(const Settings&) const = default;
    void load();
    bool save() const;
    std::wstring clipFolder() const;
    VideoConfig video() const;
    SoundConfig sound() const;
};

std::wstring keyName(const Hotkey& hotkey);  // Alt+F10
