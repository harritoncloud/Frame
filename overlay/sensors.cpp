#include "sensors.h"
#include <evntcons.h>
#include <pdh.h>
#include <pdhmsg.h>

namespace {

constexpr GUID kDxgi = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
constexpr GUID kD3D9 = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
constexpr GUID kKernel = {0x802EC45A, 0x1E99, 0x4B83, {0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D}};
enum : USHORT { kPresent9 = 1, kPresentStart = 42, kPresentPlanes = 55, kPresentInfo = 184 };  // what the events are called by their number
constexpr wchar_t kSessionName[] = L"Frame Overlay Frames";
constexpr Ticks kMemory = 60 * kSecond;  // the lows describe the last minute

// How long it takes until a frame is known, by origin: kernel, NVIDIA's service, runtime.
// At first a guess, then what has been seen. Whatever takes longer than the last number was a pause of the game.
struct Lateness { Ticks guess, least, most; };
constexpr Lateness kLate[] = {{130 * kMs, 60 * kMs, 600 * kMs}, {2250 * kMs, 800 * kMs, 3500 * kMs}, {130 * kMs, 60 * kMs, 600 * kMs}};
constexpr Ticks kMargin = 160 * kMs;     // until the next picture of the statistics is on the screen

struct Trace {
    EVENT_TRACE_PROPERTIES head{};
    wchar_t name[64]{};
    Trace() {
        head.Wnode.BufferSize = sizeof(Trace);
        head.Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        head.Wnode.ClientContext = 1;  // stamps from the performance counter, the clock of the whole program
        head.LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        head.BufferSize = 32;
        head.MinimumBuffers = 8;
        head.MaximumBuffers = 64;
        head.FlushTimer = 1;
        head.LoggerNameOffset = offsetof(Trace, name);
    }
};

// The NVIDIA library that comes with the driver.
struct Card {
    struct Utilization { unsigned gpu, memory; };
    struct Memory { unsigned long long total, free, used; };
    struct Fan { unsigned version, index, speed; };
    HMODULE module = nullptr;
    void* device = nullptr;
    int (*utilization)(void*, Utilization*) = nullptr;
    int (*temperature)(void*, int, unsigned*) = nullptr;
    int (*clock)(void*, int, unsigned*) = nullptr;
    int (*power)(void*, unsigned*) = nullptr;
    int (*memory)(void*, Memory*) = nullptr;
    int (*fan)(void*, Fan*) = nullptr;  // drivers of 2025 and later
    Card() {
        module = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) return;
        auto init = (int (*)())GetProcAddress(module, "nvmlInit_v2");
        auto byIndex = (int (*)(unsigned, void**))GetProcAddress(module, "nvmlDeviceGetHandleByIndex_v2");
        utilization = (decltype(utilization))GetProcAddress(module, "nvmlDeviceGetUtilizationRates");
        temperature = (decltype(temperature))GetProcAddress(module, "nvmlDeviceGetTemperature");
        clock = (decltype(clock))GetProcAddress(module, "nvmlDeviceGetClockInfo");
        power = (decltype(power))GetProcAddress(module, "nvmlDeviceGetPowerUsage");
        memory = (decltype(memory))GetProcAddress(module, "nvmlDeviceGetMemoryInfo");
        fan = (decltype(fan))GetProcAddress(module, "nvmlDeviceGetFanSpeedRPM");
        if (!init || !byIndex || init() || byIndex(0, &device)) device = nullptr;
    }
    ~Card() {
        if (!module) return;
        if (auto end = (int (*)())GetProcAddress(module, "nvmlShutdown")) end();
        FreeLibrary(module);
    }
    // The fan changes slowly, and to ask for it takes longer than for everything else together.
    void read(Readings& r, bool all) const {
        r.card = device != nullptr;
        if (!device) return;
        Utilization u{};
        Memory m{};
        unsigned value = 0;
        if (utilization && !utilization(device, &u)) r.gpuLoad = u.gpu;
        if (temperature && !temperature(device, 0, &value)) r.gpuTemperature = value;
        if (clock && !clock(device, 0, &value)) r.gpuClock = value;
        if (power && !power(device, &value)) r.gpuPower = value / 1000.0;
        if (memory && !memory(device, &m)) r.vram = m.used / 1073741824.0;
        Fan f{sizeof(Fan) | 1u << 24, 0, 0};
        if (all && (r.fan = fan && !fan(device, &f))) r.gpuFan = f.speed;
    }
};

struct Processor {
    struct Moment { uint64_t idle, total; Ticks at; };
    std::deque<Moment> moments;
    PDH_HQUERY query = nullptr;
    PDH_HCOUNTER performance = nullptr;
    DWORD base = 0;
    bool open = false;
    Ticks clockAt = 0;
    ~Processor() { if (query) PdhCloseQuery(query); }
    // A load is the difference between two moments. They lie about a second apart, or as far as the figures do.
    void load(Readings& r, Ticks apart) {
        FILETIME i, k, u;
        if (!GetSystemTimes(&i, &k, &u)) return;
        auto value = [](FILETIME t) { return uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime; };
        const Moment m{value(i), value(k) + value(u), now()};  // kernel time contains the idle time
        while (moments.size() > 1 && moments[1].at <= m.at - apart) moments.pop_front();
        if (!moments.empty() && m.total > moments[0].total) r.cpuLoad = std::clamp(100.0 * (1 - double(m.idle - moments[0].idle) / double(m.total - moments[0].total)), 0.0, 100.0);
        if (!moments.empty() && moments[0].at < m.at - 3 * apart) moments.clear();  // the statistics were hidden meanwhile
        moments.push_back(m);
    }
    // Finding the counter takes a tenth of a second, so it happens after the first figures are on the screen.
    void prepare() {
        if (std::exchange(open, true)) return;
        DWORD size = sizeof base;
        RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz", RRF_RT_REG_DWORD, nullptr, &base, &size);
        if (PdhOpenQueryW(nullptr, 0, &query)) query = nullptr;
        if (query && PdhAddEnglishCounterW(query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &performance)) performance = nullptr;
        if (performance) PdhCollectQueryData(query);
        clockAt = now() + kSecond / 10;
    }
    void clock(Readings& r) {
        r.clock = !open || performance;
        if (!performance || now() < clockAt) return;
        clockAt = now() + kSecond / 4;
        PDH_FMT_COUNTERVALUE value;
        if (!PdhCollectQueryData(query) && !PdhGetFormattedCounterValue(performance, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &value) && value.CStatus <= PDH_CSTATUS_NEW_DATA) r.cpuClock = base * value.doubleValue / 100;
    }
};

// With a list of events only those ever reach this program.
ULONG enable(TRACEHANDLE session, const GUID& provider, ULONGLONG keywords, std::initializer_list<USHORT> events) {
    alignas(EVENT_FILTER_EVENT_ID) BYTE buffer[sizeof(EVENT_FILTER_EVENT_ID) + 8 * sizeof(USHORT)]{};
    auto wanted = (EVENT_FILTER_EVENT_ID*)buffer;
    wanted->FilterIn = TRUE;
    for (USHORT id : events) wanted->Events[wanted->Count++] = id;
    // Windows refuses the list unless the size is exactly that of its events.
    EVENT_FILTER_DESCRIPTOR filter{(ULONGLONG)buffer, ULONG(sizeof(EVENT_FILTER_EVENT_ID) + sizeof(USHORT) * (events.size() - ANYSIZE_ARRAY)), EVENT_FILTER_TYPE_EVENT_ID};
    ENABLE_TRACE_PARAMETERS parameters{ENABLE_TRACE_PARAMETERS_VERSION_2, EVENT_ENABLE_PROPERTY_IGNORE_KEYWORD_0};
    parameters.EnableFilterDesc = &filter;
    parameters.FilterDescCount = 1;
    return EnableTraceEx2(session, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, TRACE_LEVEL_INFORMATION, keywords, 0, 0, events.size() ? &parameters : nullptr);
}

}  // namespace

// ---------------------------------------------------------------- frames

DWORD FrameCounter::start() {
    if (session_) return 0;
    Trace trace;
    ULONG error = StartTraceW(&session_, kSessionName, &trace.head);
    if (error == ERROR_ALREADY_EXISTS) {
        // Left behind by a crash.
        Trace old;
        ControlTraceW(0, kSessionName, &old.head, EVENT_TRACE_CONTROL_STOP);
        trace = {};
        error = StartTraceW(&session_, kSessionName, &trace.head);
    }
    if (error) {
        session_ = 0;
        return error;
    }
    // Windows 10 files the kernel event under "Base", later versions under "Present".
    constexpr ULONGLONG kEvents = 0x2, kBase = 0x1, kPresent = 0x8000000;
    ULONG dxgi = enable(session_, kDxgi, kEvents, {kPresentStart, kPresentPlanes}), d3d9 = enable(session_, kD3D9, kEvents, {kPresent9}), kernel = enable(session_, kKernel, kBase | kPresent, {kPresentInfo});
    if (dxgi || d3d9 || kernel) logLine("frame events with a list: %lu %lu %lu", dxgi, d3d9, kernel);
    // Everything these two have to say is little more. The kernel would say far too much.
    if (dxgi) dxgi = enable(session_, kDxgi, kEvents, {});
    if (d3d9) d3d9 = enable(session_, kD3D9, kEvents, {});
    EVENT_TRACE_LOGFILEW log{};
    log.LoggerName = const_cast<LPWSTR>(kSessionName);
    log.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    log.EventRecordCallback = entry;
    log.Context = this;
    consumer_ = OpenTraceW(&log);
    logLine("counting frames: providers %lu %lu %lu", dxgi, d3d9, kernel);
    if (consumer_ == INVALID_PROCESSTRACE_HANDLE) {
        error = GetLastError();
        stop();
        return error ? error : ERROR_GEN_FAILURE;
    }
    thread_ = std::thread([this] {
        SetThreadDescription(GetCurrentThread(), L"Frame counter");
        ProcessTrace(&consumer_, 1, nullptr, nullptr);
    });
    return 0;
}

void FrameCounter::stop() {
    if (session_) {
        Trace trace;
        ControlTraceW(session_, nullptr, &trace.head, EVENT_TRACE_CONTROL_STOP);
    }
    if (consumer_ != INVALID_PROCESSTRACE_HANDLE) CloseTrace(consumer_);
    if (thread_.joinable()) thread_.join();
    session_ = 0;
    consumer_ = INVALID_PROCESSTRACE_HANDLE;
    std::lock_guard guard(lock_);
    chains_.clear();
}

void FrameCounter::follow(DWORD process, bool game) {
    std::lock_guard guard(lock_);
    if (process != process_ || game != game_) since_ = now();
    process_ = process;
    game_ = game;
}

void FrameCounter::ignore(const RECT& area) {
    std::lock_guard guard(lock_);
    ignored_ = area;
}

void FrameCounter::screen(const ScreenNews& news) {
    std::lock_guard guard(lock_);
    const Ticks t = now();
    if (t - screenSeen_ > kSecond) {
        screen_.clear();
        screenSince_ = t;
    }
    screenSeen_ = t;
    refresh_ = Ticks(kSecond / std::clamp(news.refresh, 20.0, 1000.0));
    if (!news.image || (!screen_.empty() && news.image <= screen_.back())) return;
    RECT rest;
    if (!SubtractRect(&rest, &news.changed, &ignored_)) return;
    screen_.push_back(news.image);
    while (screen_.front() < news.image - kMemory) screen_.pop_front();
}

void FrameCounter::flush() {
    if (!session_) return;
    Trace trace;
    ControlTraceW(session_, nullptr, &trace.head, EVENT_TRACE_CONTROL_FLUSH);
}

void WINAPI FrameCounter::entry(EVENT_RECORD* event) { ((FrameCounter*)event->UserContext)->take(*event); }

void FrameCounter::take(const EVENT_RECORD& e) {
    const DWORD process = e.EventHeader.ProcessId;
    const USHORT event = e.EventHeader.EventDescriptor.Id;
    const bool kernel = e.EventHeader.ProviderId == kKernel, old = e.EventHeader.ProviderId == kD3D9;
    if (kernel ? event != kPresentInfo : old ? event != kPresent9 : event != kPresentStart && event != kPresentPlanes) return;
    uint64_t id = 0;
    if (!kernel) {
        size_t pointer = e.EventHeader.Flags & EVENT_HEADER_FLAG_32_BIT_HEADER ? 4 : 8;
        if (e.UserDataLength < pointer + 4) return;
        memcpy(&id, e.UserData, pointer);
        uint32_t flags = 0;
        memcpy(&flags, (const uint8_t*)e.UserData + pointer, 4);
        if (!old && flags & 1) return;  // only asks whether the window can be seen
    }
    {
        std::lock_guard guard(lock_);
        events_[kernel ? 2 : old ? 1 : 0]++;
    }
    add(process, id, kernel ? Kernel : Runtime, fromQpc(e.EventHeader.TimeStamp.QuadPart));
}

void FrameCounter::add(DWORD process, uint64_t id, Origin origin, Ticks time, float ms) {
    std::lock_guard guard(lock_);
    if (origin == View) events_[3]++;
    auto chain = std::find_if(chains_.begin(), chains_.end(), [&](auto& c) { return c.id == id && c.process == process && c.origin == origin; });
    if (chain == chains_.end()) {
        std::erase_if(chains_, [&](auto& c) { return c.frames.back().time < time - kMemory; });
        chains_.push_back({process, id, origin});
        chain = chains_.end() - 1;
        chain->born = now();
    }
    auto& frames = chain->frames;
    const Lateness& usual = kLate[origin];
    const Ticks t = now(), gap = frames.empty() ? usual.guess : t - frames.back().time;
    // The longest wait counts and is forgotten slowly. What comes at the very beginning may have been collected for a while.
    chain->late = std::clamp(chain->late - (t - chain->told) / 25, usual.least, usual.most);
    chain->told = t;
    if (gap <= usual.most && (t - chain->born > 3 * kSecond / 2 || frames.empty())) chain->late = std::max(chain->late, gap);
    // Events of different processors may come slightly out of order.
    auto place = std::upper_bound(frames.begin(), frames.end(), time, [](Ticks t, auto& f) { return t < f.time; });
    if (place != frames.begin() && place[-1].time == time) return;
    frames.insert(place, {time, ms});
    while (frames.front().time < frames.back().time - kMemory) frames.pop_front();
}

// What the program in front reports about its own pictures, if that is enough to go by.
const FrameCounter::Chain* FrameCounter::program() const {
    const Chain* best = nullptr;
    int64_t most = 0;
    for (auto& c : chains_) {
        if (c.process != process_) continue;
        const Ticks from = now() - 2 * kSecond - (c.origin == View ? c.late : 0);
        int64_t n = c.frames.end() - std::ranges::lower_bound(c.frames, from, {}, &Frame::time);
        // Ordinary programs draw only when something changes. Then the whole desktop says more.
        if (n < (game_ ? 3 : 40)) continue;
        // What the runtime reports is exact. The kernel is only asked where there is nothing else, as with some Vulkan games.
        n += c.origin * 1'000'000;
        if (n > most) {
            most = n;
            best = &c;
        }
    }
    return best;
}

bool FrameCounter::heard(bool byWindows) const {
    return std::any_of(chains_.begin(), chains_.end(), [&](auto& c) { return c.process == process_ && c.frames.back().time > now() - kMemory && !(byWindows && c.origin == View); });
}

bool FrameCounter::deaf() {
    std::lock_guard guard(lock_);
    return game_ && now() - since_ > 3 * kSecond && !heard(true);
}

bool FrameCounter::needsScreen() {
    std::lock_guard guard(lock_);
    return !game_ || !heard();
}

// On the desktop Windows draws only what changes. While nothing moves the monitor shows the last picture
// again, and that is no slow frame. Only pictures that follow each other closely tell how smooth it is.
void FrameCounter::desktop(Ticks from, Ticks to, std::vector<Shot>& list) const {
    const Ticks close = std::max(24 * kMs, refresh_ * 5 / 2);
    auto rest = [&](Ticks begin, Ticks end) {
        const Ticks n = std::max<Ticks>(1, (end - begin + refresh_ / 2) / refresh_);
        for (Ticks i = 1; i <= n; i++) list.push_back({begin + (end - begin) * i / n, float(refresh_) / kMs});
    };
    const auto until = std::upper_bound(screen_.begin(), screen_.end(), to);
    Ticks last = std::max(from, screenSince_);
    for (auto at = std::lower_bound(screen_.begin(), until, from); at != until;) {
        auto end = at + 1;
        while (end != until && *end - end[-1] <= close) ++end;
        if (*at - last > refresh_ / 2) rest(last, *at);
        if (end - at >= 8) for (auto i = at + 1; i != end; ++i) list.push_back({*i, float(*i - i[-1]) / kMs});
        else if (end - at > 1) rest(*at, end[-1]);
        last = end[-1];
        at = end;
    }
    if (to - last > close) rest(last, to);
}

// The pictures between two moments.
std::vector<Shot> FrameCounter::shots(Ticks from, Ticks to, Readings::Source& source) const {
    std::vector<Shot> list;
    source = Readings::Nothing;
    if (auto chain = program()) {
        source = Readings::Program;
        const auto& frames = chain->frames;
        for (auto i = std::ranges::lower_bound(frames, from, {}, &Frame::time); i != frames.end() && i->time <= to; ++i) {
            if (i->ms > 0) list.push_back({i->time, i->ms});
            else if (i != frames.begin()) list.push_back({i->time, float(i->time - i[-1].time) / kMs});
        }
    } else if (game_ && heard()) source = Readings::Program;  // it loads something or hangs
    else if (now() - screenSeen_ < kSecond) {
        source = Readings::Screen;
        if (!game_) desktop(from, to, list);
        else for (auto i = std::upper_bound(screen_.begin(), screen_.end(), from); i != screen_.end() && *i <= to; ++i) if (i != screen_.begin()) list.push_back({*i, float(*i - i[-1]) / kMs});
    }
    return list;
}

// Up to this moment there are no gaps any more.
Ticks FrameCounter::shown() const {
    auto chain = program();
    return now() - (chain ? chain->late : 0) - kMargin;
}

uint64_t FrameCounter::name(const Chain* chain, Readings::Source source) const {
    return (chain ? chain->id * 31 + chain->process * 7ull + chain->origin : 0) + source * 0x9E3779B97F4A7C15ull;
}

Timeline FrameCounter::timeline(Ticks span) {
    std::lock_guard guard(lock_);
    Timeline made;
    Readings::Source source;
    made.shown = shown();
    made.shots = shots(made.shown - span, now(), source);
    made.source = name(program(), source);
    return made;
}

void FrameCounter::measure(Readings& r, Ticks window, Ticks graph) {
    std::lock_guard guard(lock_);
    r.game = game_;
    const Chain* chain = program();
    Ticks to = shown();
    if (chain) to = std::min(to, chain->frames.back().time);
    r.fps = r.frameTime = 0;
    auto list = shots(to - window, to, r.source);
    if (list.empty()) list = shots(to - 2 * kSecond, to, r.source);  // slower than the window is long
    double sum = 0;
    for (auto& shot : list) sum += shot.ms;
    if (sum > 0) {
        r.frameTime = sum / list.size();
        r.fps = 1000 / r.frameTime;
    }
    // A whole minute has many pictures, and these figures do not change quickly.
    if (now() - lowsAt_ > kSecond * 2 / 5 || name(chain, r.source) != lowsOf_) {
        lowsAt_ = now();
        lowsOf_ = name(chain, r.source);
        lows_ = {};
        list = shots(to - kMemory, to, r.source);
        for (size_t i = list.size(); i-- && list[i].at > to - graph;) {
            lows_.longest = std::max<double>(lows_.longest, list[i].ms);
            lows_.shortest = lows_.shortest ? std::min<double>(lows_.shortest, list[i].ms) : list[i].ms;
        }
        auto low = [&](double share) {
            const size_t at = std::min(list.size() - 1, size_t(list.size() * share));
            std::nth_element(list.begin(), list.begin() + at, list.end(), [](auto& a, auto& b) { return a.ms > b.ms; });
            return 1000.0 / list[at].ms;
        };
        if (list.size() >= 100) lows_.low1 = low(0.01);
        if (list.size() >= 1000) lows_.low01 = low(0.001);
    }
    r.low1 = lows_.low1, r.low01 = lows_.low01, r.shortest = lows_.shortest, r.longest = lows_.longest;
}

std::string FrameCounter::summary() {
    std::lock_guard guard(lock_);
    size_t count[3] = {};
    double told = 0, passed = 0;  // what NVIDIA's service says about a game: the length of its frames together, and the time they span
    for (auto& c : chains_) {
        if (c.process != process_) continue;
        count[c.origin] += c.frames.size();
        if (c.origin != View) continue;
        for (size_t i = 1; i < c.frames.size(); i++) told += c.frames[i].ms;
        passed += double(c.frames.back().time - c.frames.front().time) / kMs;
    }
    char text[300];
    snprintf(text, sizeof text, "events %u %u %u %u, %s %lu: %zu pictures, kernel %zu, FrameView %zu, %.0f of %.0f ms; screen: %zu%s", events_[0], events_[1], events_[2], events_[3], game_ ? "game" : "program",
             process_, count[Runtime], count[Kernel], count[View], told, passed, screen_.size(), now() - screenSeen_ < kSecond ? "" : ", not watched");
    std::fill(events_, events_ + 4, 0);
    return text;
}

// ---------------------------------------------------------------- everything together

Sensors::Sensors() : thread_([this] { loop(); }) {}

Sensors::~Sensors() {
    {
        std::lock_guard guard(lock_);
        stop_ = true;
        news_.notify_one();
    }
    thread_.join();
}

void Sensors::run(const Wish& wish) {
    std::lock_guard guard(lock_);
    if (wish_ == wish) return;
    if (wish.on && !wish_.on) tellAt_ = now() + 5 * kSecond;
    wish_ = wish;
    news_.notify_one();
}

void Sensors::follow(DWORD process, bool game) {
    frames_.follow(process, game);
    std::lock_guard guard(lock_);
    if (!game || process == game_) return;
    game_ = process;
    tellAt_ = now() + 5 * kSecond;
}

Readings Sensors::read() {
    std::lock_guard guard(lock_);
    return readings_;
}

DWORD Sensors::tryCounting() {
    Trace trace;
    TRACEHANDLE session = 0;
    wchar_t name[] = L"Frame Overlay Permission";
    ULONG error = StartTraceW(&session, name, &trace.head);
    if (!error || error == ERROR_ALREADY_EXISTS) {
        Trace old;
        ControlTraceW(0, name, &old.head, EVENT_TRACE_CONTROL_STOP);
        return 0;
    }
    return error;
}

void Sensors::loop() {
    SetThreadDescription(GetCurrentThread(), L"Frame sensors");
    std::unique_ptr<Card> card;
    std::unique_ptr<Processor> processor;
    Readings r;
    Ticks countAgain = 0, allAt = 0;
    while (true) {
        Wish wish;
        {
            std::unique_lock guard(lock_);
            if (!wish_.on) {
                readings_ = {};
                guard.unlock();
                view_.run(false, false);
                frames_.stop();
                guard.lock();
                // Whoever hides the statistics may want them back soon.
                auto wanted = [&] { return wish_.on || stop_; };
                if (!news_.wait_for(guard, std::chrono::seconds(20), wanted)) {
                    guard.unlock();
                    card.reset();
                    processor.reset();
                    guard.lock();
                    news_.wait(guard, wanted);
                }
                allAt = 0;
                r = {};
            }
            if (stop_) break;
            wish = wish_;
        }
        if (!card) card = std::make_unique<Card>();
        if (!processor) processor = std::make_unique<Processor>();
        if (!wish.frames) frames_.stop();
        else if (!frames_.running() && now() >= countAgain && frames_.start()) countAgain = now() + 15 * kSecond;
        view_.run(wish.view, wish.frames && (!frames_.running() || frames_.deaf()));
        frames_.flush();
        const Ticks t = now();
        const bool all = t >= allAt;
        if (all) allAt = t + kSecond;
        card->read(r, all);
        processor->load(r, kSecond);
        processor->clock(r);
        view_.read(r);
        MEMORYSTATUSEX memory{sizeof memory};
        if (GlobalMemoryStatusEx(&memory)) r.ram = (memory.ullTotalPhys - memory.ullAvailPhys) / 1073741824.0;
        frames_.measure(r, kSecond / 2, wish.span * kSecond);
        r.known = true;
        bool tell;
        {
            std::lock_guard guard(lock_);
            readings_ = r;
            tell = tellAt_ && t > tellAt_;
            if (tell) tellAt_ = 0;
        }
        // Whether counting works shows only on the computer of whoever plays there.
        if (tell) logLine("frames: %s; %.1f fps", frames_.summary().c_str(), r.fps);
        processor->prepare();
        std::unique_lock guard(lock_);
        news_.wait_for(guard, std::chrono::milliseconds(100), [&] { return stop_ || !(wish_ == wish); });
    }
    frames_.stop();
}
