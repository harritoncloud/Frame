#pragma once
#include "common.h"
#include <evntrace.h>
#include <condition_variable>
#include <deque>

struct Readings {
    bool known = false;                     // these are figures and not only noughts
    bool card = false, fan = false, clock = false;              // whether there is somebody who tells
    double gpuLoad = 0, gpuTemperature = 0, gpuClock = 0, gpuPower = 0, gpuFan = 0, vram = 0;  // %, °C, MHz, W, turns a minute, GiB
    double cpuLoad = 0, cpuClock = 0, ram = 0;
    bool view = false;                      // these three come from NVIDIA's service, 0 until it has told them
    double cpuTemperature = 0, cpuPower = 0, gpuVoltage = 0;    // °C, W, mV
    enum Source { Nothing, Program, Screen } source = Nothing;  // whose frames these are
    bool game = false;                      // a game is in front
    double fps = 0, low1 = 0, low01 = 0, frameTime = 0;         // 0: not known
    double shortest = 0, longest = 0;       // ms, of the frames in the graph
    int time = -1;                          // seconds since midnight, -1: not asked for
    bool operator==(const Readings&) const = default;
};

// A picture of a program: when it came and how long it took.
struct Shot { Ticks at = 0; float ms = 0; };

// The pictures of the last seconds. The service of NVIDIA tells of them only once a second. Whoever shows
// everything a little later has no gaps, and it can move evenly.
struct Timeline {
    std::vector<Shot> shots;                // oldest first
    Ticks shown = 0;                        // the moment that may be shown now
    uint64_t source = 0;                    // another number: another program, or it is counted in another way
};

// Counts frames in three ways and touches no other program for any of them.
// Windows reports whenever a program shows a picture. That is exact, but needs a permission.
// NVIDIA's service has that permission and tells everybody. And while something captures the
// monitor it is known when the screen shows a new picture.
class FrameCounter {
public:
    enum Origin { Kernel, View, Runtime };  // the graphics kernel, NVIDIA's service, the library the game draws with
    ~FrameCounter() { stop(); }
    DWORD start();                          // ERROR_ACCESS_DENIED without the permission
    void stop();
    bool running() const { return session_ != 0; }
    void follow(DWORD process, bool game);  // the program in front
    void screen(const ScreenNews& news);    // while somebody looks at the monitor
    void ignore(const RECT& area);          // the statistics change the screen, too, and that does not count
    bool needsScreen();                     // the program in front may not tell enough
    bool deaf();                            // Windows does not say a word about the game in front
    void add(DWORD process, uint64_t chain, Origin origin, Ticks time, float ms = 0);  // a picture and, if known, how long it took
    void flush();                           // makes Windows hand over what it has collected
    void measure(Readings& readings, Ticks window, Ticks graph = 5 * kSecond);
    Timeline timeline(Ticks span);          // from so long before the moment that may be shown until now
    void take(const EVENT_RECORD& event);
    std::string summary();                  // for the log: what has been heard since the last time
private:
    struct Frame {
        Ticks time = 0;
        float ms = 0;                       // 0: as long as the one before lies back
    };
    struct Chain {
        DWORD process = 0;
        uint64_t id = 0;
        Origin origin = Runtime;
        std::deque<Frame> frames;
        Ticks born = 0;
        Ticks late = 0, told = 0;           // how long nothing new was known before a frame came, and when that was seen
    };
    static void WINAPI entry(EVENT_RECORD* event);
    const Chain* program() const;
    bool heard(bool byWindows = false) const;
    std::vector<Shot> shots(Ticks from, Ticks to, Readings::Source& source) const;
    void desktop(Ticks from, Ticks to, std::vector<Shot>& list) const;
    Ticks shown() const;
    uint64_t name(const Chain* chain, Readings::Source source) const;
    TRACEHANDLE session_ = 0, consumer_ = INVALID_PROCESSTRACE_HANDLE;
    std::thread thread_;
    std::mutex lock_;
    DWORD process_ = 0;
    bool game_ = false;
    std::vector<Chain> chains_;
    std::deque<Ticks> screen_;
    RECT ignored_{};
    Ticks refresh_ = kSecond / 60, screenSeen_ = 0, screenSince_ = 0;
    Ticks since_ = 0;                       // when the program in front came there
    Ticks lowsAt_ = 0;                      // when the whole last minute was looked at, and at whose pictures
    uint64_t lowsOf_ = 0;
    Readings lows_;
    uint32_t events_[4] = {};               // DXGI, Direct3D 9, kernel, NVIDIA's service
};

// NVIDIA's FrameView service, a part of the NVIDIA App. It knows the temperature and the power of the
// processor and the voltage of the card, and it counts the frames of games. Any program may ask it.
// It loads a driver of NVIDIA for that, so it runs only while somebody looks at the statistics.
class FrameView {
public:
    explicit FrameView(FrameCounter& frames);
    ~FrameView();
    static bool installed();
    void run(bool figures, bool frames);    // starting takes the service a second or two
    void read(Readings& readings);
private:
    struct Shared;
    static void loop(std::shared_ptr<Shared> shared);
    std::shared_ptr<Shared> shared_;        // outlives this object if the service does not answer
};

class Sensors {
public:
    struct Wish {
        bool on = false;
        bool frames = true;
        bool view = true;                   // the figures of NVIDIA's service
        int span = 5;                       // seconds in the graph
        bool operator==(const Wish&) const = default;
    };
    Sensors();
    ~Sensors();
    void run(const Wish& wish);             // measuring costs a little, so only while it is looked at
    void follow(DWORD process, bool game);
    void screen(const ScreenNews& news) { frames_.screen(news); }
    void ignore(const RECT& area) { frames_.ignore(area); }
    bool needsScreen() { return frames_.needsScreen(); }
    Readings read();
    Timeline timeline(Ticks span) { return frames_.timeline(span); }
    static DWORD tryCounting();             // 0 if this user may count frames
private:
    void loop();
    std::mutex lock_;
    std::condition_variable news_;
    Wish wish_;
    bool stop_ = false;
    DWORD game_ = 0;
    Ticks tellAt_ = 0;                      // when the log gets a few words about the frames
    Readings readings_;
    FrameCounter frames_;
    FrameView view_{frames_};
    std::thread thread_;
};
