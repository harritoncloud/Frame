#pragma once
#include "common.h"
#include <condition_variable>
#include <map>

struct ScreenMode {
    int width = 0, height = 0, hertz = 0;
    bool operator==(const ScreenMode&) const = default;
};

// What the menu sets in NVIDIA's driver. A fresh one holds what NVIDIA delivers.
struct NvidiaColors {
    int brightness = 100, contrast = 100;  // 80 to 120, which NVIDIA's own panel calls 0 to 100 %
    int gamma = 100;                       // in hundredths, 30 to 280
    int vibrance = 50, hue = 0;            // percent and degrees
    bool operator==(const NvidiaColors&) const = default;
};

// For all games. Other programs can choose more than the menu has names for.
struct NvidiaGames {
    int latency = 0;                       // low latency: off, on, ultra. -1: something else
    int limit = 0, quietLimit = 0;         // FPS, and those of a game that is not in front. 0: no limit
    int sync = 0;                          // V-Sync: as the game wants, off, on, adaptive, fast. -1: something else
    bool triple = false;                   // triple buffering
    int power = 5, threads = 0, textures = 0;  // the driver's own numbers
    int anisotropy = 0;                    // 0: as the game wants
    bool fxaa = false;
    int cache = 0x4000;                    // for shaders, in MB. -1: no limit
    bool operator==(const NvidiaGames&) const = default;
};

struct NvidiaSettings {
    ScreenMode mode;
    int scaling = 0;                       // of a lower resolution: in its proportions, to the full screen, none, by whole pixels. -1: something else
    int scaler = 0;                        // the monitor, the card
    int gsync = 1;                         // off, for games in full screen, for those in windows, too
    NvidiaColors colors;
    NvidiaGames games;
    bool operator==(const NvidiaSettings&) const = default;
};

struct NvidiaState {
    bool there = false;                    // NVIDIA's driver is installed
    bool known = false;                    // and has answered
    bool busy = false;                     // the screen is changing right now
    int trial = 0;                         // seconds until a new resolution goes again. 0: there is nothing to decide
    std::shared_ptr<const std::vector<ScreenMode>> modes = std::make_shared<std::vector<ScreenMode>>();  // of the screen, the largest and fastest first
    bool canScale = false, canSync = false, canColor = false, canVibrance = false;  // what can be set for this screen
    NvidiaSettings now;
};

// The settings for games as the driver keeps them: numbers by numbers. Those that the menu has no name for are left out.
using NvidiaNumbers = std::map<uint32_t, uint32_t>;
NvidiaNumbers numbersOf(const NvidiaGames& games);
NvidiaGames gamesOf(const NvidiaNumbers& numbers);  // what is missing is as NVIDIA delivers it

// What the program asks of NVIDIA's driver. This one is not installed, for checks.
struct NvidiaDriver {
    virtual ~NvidiaDriver() = default;
    virtual bool there() { return false; }
    // The screen goes by the name that Windows has for it, such as \\.\DISPLAY1.
    virtual NvidiaState read(const std::wstring& screen) { return {}; }
    // Writes what differs. False if something was refused. Windows forgets a new resolution at its next start unless it is kept.
    virtual bool write(const std::wstring& screen, const NvidiaSettings& from, const NvidiaSettings& to) { return true; }
    virtual bool keep() { return true; }
    virtual void rest() {}                 // nobody will ask for a while, so nothing has to stay in memory
    static NvidiaDriver& real();
    static inline bool rehearsal = false;  // for checks: the real one goes every way but the last step
};

// Talks to the driver on a thread of its own, because some of it takes seconds. The menu sees at once what it has asked for.
class Nvidia {
public:
    Nvidia(NvidiaDriver& driver, std::function<void()> news);  // `news` is called from the other thread
    ~Nvidia();                             // a resolution that nobody has confirmed goes again
    Nvidia(const Nvidia&) = delete;
    void look(const std::wstring& screen);  // from now on the menu shows this one. Asks for everything anew
    void rest();                           // the menu shows something else
    void set(const NvidiaSettings& wanted);
    void decide(bool keep);                // about the new resolution
    NvidiaState state();
    bool changing();                       // the screen changes because the menu wants it to, or has done so a moment ago
    bool refused();                        // the driver has not taken something. Told only once
    static inline Ticks patience = 15 * kSecond;  // so long a new resolution waits for an answer

private:
    using Guard = std::unique_lock<std::mutex>;
    void run();
    void read(Guard& guard);
    void write(Guard& guard);
    void answer(Guard& guard);
    void tell(Guard& guard);

    NvidiaDriver& driver_;
    std::function<void()> news_;
    std::mutex lock_;
    std::condition_variable wake_;
    std::wstring screen_;
    NvidiaState state_{.there = true};     // what the menu sees
    NvidiaSettings known_;                 // what the driver has
    bool watched_ = false;                 // the menu shows it
    bool look_ = false, set_ = false, rest_ = false, stop_ = false;  // what the thread shall do next
    Ticks lookAt_ = 0;                     // when it looks again by itself, 0: not at all
    ScreenMode before_;                    // the resolution to go back to
    std::wstring tried_;                   // on this screen
    Ticks until_ = 0;                      // at this moment, 0: there is nothing on trial
    int answer_ = 0;                       // of the user: 1 it stays, -1 it goes
    Ticks calmAt_ = 0;                     // when Windows has told everybody of the latest change
    bool refused_ = false;
    std::thread thread_;
};
