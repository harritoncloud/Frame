// What NVIDIA's own control panel does, for a page of the menu: the screen, its colours, and the settings for all games.
// Three ways lead there: Windows for the resolution, nvapi64.dll for most of the rest, and nvcpl.dll for the colours.
#include "nvidia.h"
#include "desktop.h"
#include <chrono>
#include <optional>
#include <tuple>

namespace {

// ---------------------------------------------------------------- the resolution

ScreenMode modeOf(const DEVMODEW& m) { return {(int)m.dmPelsWidth, (int)m.dmPelsHeight, (int)m.dmDisplayFrequency}; }

ScreenMode modeNow(const std::wstring& screen) {
    DEVMODEW m{};
    m.dmSize = sizeof m;
    return EnumDisplaySettingsExW(screen.c_str(), ENUM_CURRENT_SETTINGS, &m, 0) ? modeOf(m) : ScreenMode{};
}

// What the monitor and the card can do together.
std::vector<ScreenMode> modesOf(const std::wstring& screen) {
    std::vector<ScreenMode> list{modeNow(screen)};
    DEVMODEW m{};
    m.dmSize = sizeof m;
    for (DWORD i = 0; EnumDisplaySettingsExW(screen.c_str(), i, &m, 0); i++)
        if (m.dmBitsPerPel == 32 && !(m.dmDisplayFlags & DM_INTERLACED)) list.push_back(modeOf(m));
    std::erase(list, ScreenMode{});
    std::ranges::sort(list, std::greater{}, [](const ScreenMode& a) { return std::tuple(a.width * a.height, a.width, a.hertz); });
    list.erase(std::ranges::unique(list).begin(), list.end());
    return list;
}

// Until Windows starts again.
bool setMode(const std::wstring& screen, const ScreenMode& mode) {
    DEVMODEW m{};
    m.dmSize = sizeof m;
    m.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL;
    m.dmPelsWidth = (DWORD)mode.width;
    m.dmPelsHeight = (DWORD)mode.height;
    m.dmDisplayFrequency = (DWORD)mode.hertz;
    m.dmBitsPerPel = 32;
    LONG code = ChangeDisplaySettingsExW(screen.c_str(), &m, nullptr, CDS_TEST, nullptr);
    if (code == DISP_CHANGE_SUCCESSFUL && !NvidiaDriver::rehearsal) code = ChangeDisplaySettingsExW(screen.c_str(), &m, nullptr, 0, nullptr);
    logLine("screen: %d x %d, %d Hz: %ld", mode.width, mode.height, mode.hertz, code);
    return code == DISP_CHANGE_SUCCESSFUL;
}

// Windows remembers how all the screens are now. Nothing changes on them.
bool keepScreens() {
    UINT32 paths = 0, modes = 0;
    LONG code = GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE, &paths, &modes);
    std::vector<DISPLAYCONFIG_PATH_INFO> path(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    if (!code) code = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_MODE_AWARE, &paths, path.data(), &modes, mode.data(), nullptr);
    if (!code) code = SetDisplayConfig(paths, path.data(), modes, mode.data(), SDC_USE_SUPPLIED_DISPLAY_CONFIG | SDC_VIRTUAL_MODE_AWARE | (NvidiaDriver::rehearsal ? SDC_VALIDATE : SDC_APPLY | SDC_SAVE_TO_DATABASE));
    logLine("screen: it stays: %ld", code);
    return !code;
}

// ---------------------------------------------------------------- nvapi64.dll

// Its calls go by numbers. NVIDIA documents most of them.
enum Call : uint32_t {
    kInitialize = 0x0150E828, kUnload = 0xD22BDD7E, kMessage = 0x6C2D048C, kDisplay = 0xAE457190, kDisplayHandle = 0x35C29134,
    kAbilities = 0x3B05C7E1, kGetScreens = 0x11ABCCF8, kSetScreens = 0x5D8CF8DE,
    kOpenSettings = 0x0694D52E, kCloseSettings = 0xDAD9CFF8, kLoadSettings = 0x375DBD6B, kSaveSettings = 0xFCBC7E14, kAllGames = 0x617BFF9F,
    kReadKnown = 0x73BF8338, kWriteKnown = 0x577DD202, kEraseKnown = 0xE4A26362,
    // The others are known from tools like NVIDIA Profile Inspector, which have used them for many years. The first three
    // take every setting there is, those above only the ones in NVIDIA's documents.
    kReadAny = 0xEA99498D, kWriteAny = 0x8A2CF5F5, kEraseAny = 0xD20D29DF,
    kGetVibrance = 0x0E45002D, kSetVibrance = 0x4A82C2B1, kGetHue = 0x95B64341, kSetHue = 0xF5A0F22C,
};
constexpr int kNoSuchCall = -3, kNotSet = -160;  // what the library answers then

class Nvapi {
public:
    Nvapi() : module_(LoadLibraryExW(L"nvapi64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (module_) query_ = (void* (*)(uint32_t))GetProcAddress(module_, "nvapi_QueryInterface");
        ready_ = query_ && good(call(kInitialize), "the driver");
    }
    ~Nvapi() {
        if (ready_) call(kUnload);
        if (module_) FreeLibrary(module_);
    }
    Nvapi(const Nvapi&) = delete;
    explicit operator bool() const { return ready_; }
    template <class... Args> int call(Call number, Args... args) const {
        const auto function = (int (*)(Args...))query_(number);
        return function ? function(args...) : kNoSuchCall;
    }
    // What does not work goes into the log.
    bool good(int code, const char* what, uint32_t number = 0) const {
        if (!code) return true;
        char words[64] = "";
        call(kMessage, code, &words[0]);
        logLine("NVIDIA: %s %08x: %s (%d)", what, number, words, code);
        return false;
    }
private:
    HMODULE module_ = nullptr;
    void* (*query_)(uint32_t) = nullptr;
    bool ready_ = false;
};

// How the card drives its monitors. All of it goes back to the driver when something is changed, so nothing may be missing here.
struct Timing {
    uint16_t width = 0, borderX = 0, frontX = 0, syncX = 0, totalX = 0;
    uint8_t polarityX = 0;
    uint16_t height = 0, borderY = 0, frontY = 0, syncY = 0, totalY = 0;
    uint8_t polarityY = 0;
    uint16_t interlaced = 0;
    uint32_t clock = 0, flag = 0;
    uint16_t rate = 0;
    uint32_t exactRate = 0, aspect = 0;
    uint16_t repeats = 0;
    uint32_t status = 0;
    char name[40]{};
};
struct Details {
    uint32_t version = sizeof(Details) | 1 << 16, rotation = 0, scaling = 0, rate = 0, bits = 0, connector = 0, television = 0, standard = 0;
    Timing timing;
};
struct Target {
    uint32_t display = 0;
    Details* details = nullptr;
    uint32_t id = 0;
};
struct Source {
    uint32_t width = 0, height = 0, depth = 0, format = 0;
    int x = 0, y = 0;
    uint32_t span = 0, bits = 0;
};
struct Path {
    uint32_t version = sizeof(Path) | 2 << 16, source = 0, count = 0;
    Target* targets = nullptr;
    Source* mode = nullptr;
    uint32_t bits = 0;
    void* system = nullptr;
};
static_assert(sizeof(Timing) == 96 && sizeof(Details) == 128 && sizeof(Target) == 24 && sizeof(Source) == 32 && sizeof(Path) == 48);

class Screens {
public:
    // The first call tells how many pictures the card sends, the second one to how many monitors each of them goes, the third one the rest.
    explicit Screens(const Nvapi& nv) {
        uint32_t count = 0;
        if (nv.call(kGetScreens, &count, (Path*)nullptr)) return;
        paths.resize(count);
        if (nv.call(kGetScreens, &count, paths.data())) return;
        modes_.resize(paths.size());
        targets_.resize(paths.size());
        details_.resize(paths.size());
        for (size_t i = 0; i < paths.size(); i++) {
            targets_[i].resize(paths[i].count);
            details_[i].resize(paths[i].count);
            for (size_t k = 0; k < targets_[i].size(); k++) targets_[i][k].details = &details_[i][k];
            paths[i].targets = targets_[i].data();
            paths[i].mode = &modes_[i];
        }
        known_ = !nv.call(kGetScreens, &count, paths.data());
    }
    Screens(const Screens&) = delete;
    // Null if the card does not drive this one.
    Details* of(uint32_t display) {
        if (known_) for (auto& targets : targets_) for (auto& target : targets) if (target.display == display) return target.details;
        return nullptr;
    }
    std::vector<Path> paths;
private:
    std::vector<Source> modes_;
    std::vector<std::vector<Target>> targets_;
    std::vector<std::vector<Details>> details_;
    bool known_ = false;
};
// In its proportions, to the full screen, none, by whole pixels. First by the monitor, then by the card.
constexpr uint32_t kScalings[][2] = {{6, 5}, {1, 2}, {7, 3}, {8, 8}};

// What the monitor tells of itself.
struct Abilities {
    uint32_t version = sizeof(Abilities) | 1 << 16;
    uint16_t size = sizeof(Abilities);
    uint32_t kind = 0x1002, connector = 0;
    uint8_t known = 0, bits[49]{};
};
static_assert(sizeof(Abilities) == 68);

// How strong the colours are. NVIDIA's panel calls the usual strength 50 %, whatever the numbers of the driver are.
struct Vibrance {
    uint32_t version = sizeof(Vibrance) | 1 << 16;
    int now = 0, low = 0, high = 0, usual = 0;
    int percent() const {
        const int range = now > usual ? high - usual : usual - low;
        return 50 + (range > 0 ? (int)std::lround(50.0 * (now - usual) / range) : 0);
    }
    void set(int wanted) { now = usual + (int)std::lround((wanted - 50) / 50.0 * (wanted > 50 ? high - usual : usual - low)); }
};
struct Hue {
    uint32_t version = sizeof(Hue) | 1 << 16;
    int now = 0, usual = 0;
};

// ---------------------------------------------------------------- the settings for games

// They go by numbers, too. NVIDIA documents all but the first two and the one for the limit in the background.
enum Setting : uint32_t {
    kLatency = 0x0005F543, kUltra = 0x10835000, kWaiting = 0x007BA09E,  // what NVIDIA's panel shows, and how many pictures may wait for the card
    kLimit = 0x10835002, kQuietLimit = 0x10835005,
    kSync = 0x00A879CF, kLate = 0x005A375C, kTriple = 0x20FDD1F9,       // whether a picture that is late still waits for the screen
    kPower = 0x1057EB71, kThreads = 0x20C1221E, kTextures = 0x00CE2691, kFilter = 0x10D2BB16, kFilterLevel = 0x101E61A9, kFxaa = 0x1074C972, kCache = 0x00AC8497,
    kGsync = 0x1194F158, kGsyncState = 0x10A879CF, kGsyncShown = 0x1094F157, kGsyncWanted = 0x1094F1F7,
};
constexpr uint32_t kSyncs[] = {0x60925292, 0x08416747, 0x47814940, 0x47814940, 0x18888888};  // as the game wants, off, on, adaptive, fast
constexpr uint32_t kWaits = 0x96861077, kAdaptive = 0x99941284;
constexpr uint32_t kFixedRate = 4;  // the state without G-SYNC

struct Value {
    uint32_t version = sizeof(Value) | 1 << 16;
    wchar_t name[2048]{};
    uint32_t id = 0, type = 0, origin = 0, delivered = 0, known = 0;
    uint32_t before[1025]{}, now[1025]{};  // of a number only the first one counts. Texts would take all of them.
};
static_assert(sizeof(Value) == 12320);

// The profile that holds for every game without one of its own. Read anew each time, because other programs change it, too.
class Profile {
public:
    explicit Profile(const Nvapi& nv) : nv_(nv) {
        open_ = nv.good(nv.call(kOpenSettings, &session_), "the settings") && nv.good(nv.call(kLoadSettings, session_), "reading the settings") &&
                nv.good(nv.call(kAllGames, session_, &profile_), "the settings for all games");
    }
    ~Profile() { if (session_) nv_.call(kCloseSettings, session_); }
    Profile(const Profile&) = delete;
    explicit operator bool() const { return open_; }
    // Nothing if nobody has chosen anything.
    std::optional<uint32_t> get(uint32_t id) const {
        Value v;
        uint32_t none = 0;
        int code = nv_.call(kReadAny, session_, profile_, id, &v, &none);
        if (code == kNoSuchCall) code = nv_.call(kReadKnown, session_, profile_, id, &v);
        return code ? std::nullopt : std::optional(v.now[0]);
    }
    bool set(uint32_t id, uint32_t number) {
        Value v;
        v.id = id;
        v.now[0] = number;
        int code = nv_.call(kWriteAny, session_, profile_, &v, 0u, 0u);
        if (code == kNoSuchCall) code = nv_.call(kWriteKnown, session_, profile_, &v);
        return nv_.good(code, "setting", id) && get(id) == number;
    }
    bool erase(uint32_t id) {
        int code = nv_.call(kEraseAny, session_, profile_, id);
        if (code == kNoSuchCall) code = nv_.call(kEraseKnown, session_, profile_, id);
        return code == kNotSet || nv_.good(code, "setting", id);
    }
    bool save() { return NvidiaDriver::rehearsal || nv_.good(nv_.call(kSaveSettings, session_), "saving the settings"); }
private:
    const Nvapi& nv_;
    void* session_ = nullptr;
    void* profile_ = nullptr;
    bool open_ = false;
};

// ---------------------------------------------------------------- nvcpl.dll

// NVIDIA's panel sets the colours with it. Nothing about it is documented. It takes 17 MB and four threads, so it only
// stays while somebody looks at them.
struct PanelAddress { int card = 0, display = 0, rest[30]{}; };  // of a monitor, counted in a way of its own
struct PanelColors { uint32_t first = 0, size = sizeof(PanelColors), brightness[3]{}, contrast[3]{}, gamma[3]{}, last = 0; };
static_assert(sizeof(PanelAddress) == 128 && sizeof(PanelColors) == 48);

class ControlPanel {
public:
    ControlPanel() : module_(LoadLibraryExW(L"nvcpl.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        if (!module_) return;
        const auto open = (int (*)(int, void*, HMODULE, int, void*))GetProcAddress(module_, "NvCplApiInit");
        get_ = (decltype(get_))GetProcAddress(module_, "NvCplApiGetSetting");
        set_ = (decltype(set_))GetProcAddress(module_, "NvCplApiSetSetting");
        name_ = (decltype(name_))GetProcAddress(module_, "NvCplApiGetFriendlyNameW");
        ready_ = open && get_ && set_ && name_ && !open(1, nullptr, module_, 1, state_);
        if (!ready_) logLine("NVIDIA: the colours cannot be set with this driver");
    }
    ~ControlPanel() {
        const auto close = module_ ? (int (*)(int))GetProcAddress(module_, "NvCplApiClose") : nullptr;
        if (ready_ && close) close(1);
        if (module_) FreeLibrary(module_);
    }
    ControlPanel(const ControlPanel&) = delete;
    // The only monitor that answers, or the only one with this name.
    std::optional<PanelAddress> find(const std::wstring& model) const {
        std::vector<PanelAddress> all, named;
        for (int card = 0; ready_ && card < 4; card++)
            for (int display = 0, silent = 0; display < 16 && silent < 4; display++) {
                const PanelAddress one{card, display};
                if (!read(one)) {
                    silent++;
                    continue;
                }
                all.push_back(one);
                wchar_t name[128] = L"";
                if (!name_(&one, 1, 128, name, 128) && !model.empty() && std::wstring(name).find(model) != std::wstring::npos) named.push_back(one);
            }
        if (all.size() == 1) return all[0];
        if (named.size() == 1) return named[0];
        return {};
    }
    std::optional<PanelColors> read(const PanelAddress& at) const {
        PanelColors c;
        if (get_(1, &at, kColors, &c, sizeof c) || c.size != sizeof c) return {};
        return c;
    }
    bool write(const PanelAddress& at, PanelColors c) const {
        const int code = NvidiaDriver::rehearsal ? 0 : set_(1, &at, kColors, &c, sizeof c);
        if (code) logLine("NVIDIA: the colours were not taken: %d", code);
        return !code;
    }
private:
    static constexpr uint32_t kColors = 0x106;
    HMODULE module_ = nullptr;
    int (*get_)(int, const PanelAddress*, uint32_t, void*, uint32_t) = nullptr;
    int (*set_)(int, const PanelAddress*, uint32_t, void*, uint32_t) = nullptr;
    int (*name_)(const PanelAddress*, int, int, wchar_t*, int) = nullptr;
    alignas(16) uint8_t state_[4096]{};  // the library writes into it
    bool ready_ = false;
};

// ---------------------------------------------------------------- all of it together

class Driver final : public NvidiaDriver {
public:
    bool there() override {
        wchar_t folder[MAX_PATH] = L"";
        GetSystemDirectoryW(folder, MAX_PATH);
        return GetFileAttributesW((std::wstring(folder) + L"\\nvapi64.dll").c_str()) != INVALID_FILE_ATTRIBUTES;
    }
    NvidiaState read(const std::wstring& screen) override;
    bool write(const std::wstring& screen, const NvidiaSettings& from, const NvidiaSettings& to) override;
    bool keep() override { return keepScreens(); }
    void rest() override {
        place_.reset();
        panel_.reset();
        nv_.reset();
    }

private:
    bool open() {
        if (!nv_) nv_.emplace();
        return (bool)*nv_;
    }
    // 0 if the monitor hangs on another card.
    uint32_t displayOf(const std::wstring& screen) const {
        uint32_t display = 0;
        return nv_->call(kDisplay, utf8(screen).c_str(), &display) ? 0 : display;
    }
    void* handleOf(const std::wstring& screen) const {
        void* handle = nullptr;
        return nv_->call(kDisplayHandle, utf8(screen).c_str(), &handle) ? nullptr : handle;
    }
    void readScreen(uint32_t display, NvidiaState& s) const;
    void readColors(const std::wstring& screen, NvidiaState& s);
    bool save(const NvidiaNumbers& numbers, const NvidiaNumbers& usual);
    bool writeGsync(const std::wstring& screen, int from, int to);
    void settle(const std::wstring& screen) const;
    bool writeScaling(const std::wstring& screen, int scaling, int scaler);
    bool writeColors(const std::wstring& screen, const NvidiaColors& from, const NvidiaColors& to);

    std::optional<Nvapi> nv_;
    std::optional<ControlPanel> panel_;
    std::optional<PanelAddress> place_;  // of the screen that was read last
    std::wstring placed_;
};

NvidiaState Driver::read(const std::wstring& screen) {
    NvidiaState s;
    s.known = true;
    s.now.mode = modeNow(screen);
    s.modes = std::make_shared<std::vector<ScreenMode>>(modesOf(screen));
    s.there = open();
    if (!s.there) return s;
    const uint32_t display = displayOf(screen);
    if (const Profile all(*nv_); all) {
        NvidiaNumbers numbers;
        for (auto& one : numbersOf({})) if (auto number = all.get(one.first)) numbers[one.first] = *number;
        s.now.games = gamesOf(numbers);
        s.now.gsync = all.get(kGsyncState) == kFixedRate ? 0 : std::min((int)all.get(kGsync).value_or(1), 2);
    }
    if (!display) return s;
    readScreen(display, s);
    readColors(screen, s);
    return s;
}

void Driver::readScreen(uint32_t display, NvidiaState& s) const {
    Abilities able;
    s.canSync = !nv_->call(kAbilities, display, &able) && (able.known & 1) && (able.bits[0] & 1);
    Screens screens(*nv_);
    const Details* details = screens.of(display);
    if (!details) return;
    s.canScale = true;
    s.now.scaling = -1;
    for (int way = 0; way < (int)std::size(kScalings); way++) for (int by : {0, 1}) if (details->scaling == kScalings[way][by]) s.now.scaling = way, s.now.scaler = by;
}

void Driver::readColors(const std::wstring& screen, NvidiaState& s) {
    NvidiaColors& c = s.now.colors;
    if (void* handle = handleOf(screen)) {
        Vibrance vibrance;
        Hue hue;
        s.canVibrance = !nv_->call(kGetVibrance, handle, 0u, &vibrance) && !nv_->call(kGetHue, handle, 0u, &hue);
        if (s.canVibrance) c.vibrance = vibrance.percent(), c.hue = hue.now;
    }
    if (!panel_) panel_.emplace();
    place_ = panel_->find(modelOf(screen));
    placed_ = screen;
    const auto colors = place_ ? panel_->read(*place_) : std::nullopt;
    if (!colors) return;
    s.canColor = true;
    // Red, green and blue can be set apart, though nobody does that.
    auto middle = [](const uint32_t (&three)[3]) { return int((three[0] + three[1] + three[2] + 1) / 3); };
    c.brightness = middle(colors->brightness);
    c.contrast = middle(colors->contrast);
    c.gamma = middle(colors->gamma);
}

bool Driver::write(const std::wstring& screen, const NvidiaSettings& from, const NvidiaSettings& to) {
    bool good = from.mode == to.mode || setMode(screen, to.mode);
    if (from.gsync != to.gsync) good &= open() && writeGsync(screen, from.gsync, to.gsync);
    if (from.scaling != to.scaling || from.scaler != to.scaler) good &= open() && writeScaling(screen, to.scaling, to.scaler);
    if (!(from.colors == to.colors)) good &= open() && writeColors(screen, from.colors, to.colors);
    if (!(from.games == to.games)) {
        NvidiaNumbers numbers = numbersOf(to.games);
        const NvidiaNumbers old = numbersOf(from.games);
        std::erase_if(numbers, [&](auto& one) { auto was = old.find(one.first); return was != old.end() && was->second == one.second; });
        good &= open() && save(numbers, numbersOf({}));
    }
    return good;
}

// What is as NVIDIA delivers it needs no entry in the profile.
bool Driver::save(const NvidiaNumbers& numbers, const NvidiaNumbers& usual) {
    Profile all(*nv_);
    if (!all) return false;
    bool good = true;
    for (auto& [id, number] : numbers) {
        const auto same = usual.find(id);
        good &= same != usual.end() && same->second == number ? all.erase(id) : all.set(id, number);
        logLine("NVIDIA: setting %08x is to be %08x", id, number);
    }
    return all.save() && good;
}

// NVIDIA's own panel does it in these two steps. After the first one the driver takes the monitor away and brings it back
// as if it had just been plugged in, sometimes with a lower rate.
bool Driver::writeGsync(const std::wstring& screen, int from, int to) {
    const ScreenMode mode = modeNow(screen);
    if (!save({{kGsync, (uint32_t)to}, {kGsyncState, to ? 0 : kFixedRate}}, {})) return false;
    if (!from != !to && !rehearsal) settle(screen);
    const bool good = save({{kGsyncShown, to ? 1u : 0u}, {kGsyncWanted, (uint32_t)to}}, {});
    return (modeNow(screen) == mode || (setMode(screen, mode) && keepScreens())) && good;
}

// Waits until the monitor is back and has come to rest.
void Driver::settle(const std::wstring& screen) const {
    const Ticks begin = now();
    Ticks since = begin;
    ScreenMode last;
    while (now() - begin < 10 * kSecond) {
        Sleep(100);
        const ScreenMode mode = displayOf(screen) ? modeNow(screen) : ScreenMode{};
        if (!(mode == last)) last = mode, since = now();
        if (mode.width && now() - since > kSecond && now() - begin > 3 * kSecond) return;
    }
    logLine("NVIDIA: the monitor does not come back");
}

bool Driver::writeScaling(const std::wstring& screen, int scaling, int scaler) {
    Screens screens(*nv_);
    Details* details = screens.of(displayOf(screen));
    if (!details || scaling < 0) return false;
    // 2 remembers it. 1 only asks whether it would work, but even then the driver takes over who does the scaling.
    // So a rehearsal asks with what there is.
    if (!rehearsal) details->scaling = kScalings[scaling][scaler];
    return nv_->good(nv_->call(kSetScreens, (uint32_t)screens.paths.size(), screens.paths.data(), rehearsal ? 1u : 2u), "the scaling");
}

bool Driver::writeColors(const std::wstring& screen, const NvidiaColors& from, const NvidiaColors& to) {
    bool good = true;
    if (from.brightness != to.brightness || from.contrast != to.contrast || from.gamma != to.gamma) {
        auto colors = panel_ && place_ && placed_ == screen ? panel_->read(*place_) : std::nullopt;
        if (colors) {
            if (from.brightness != to.brightness) std::ranges::fill(colors->brightness, (uint32_t)to.brightness);
            if (from.contrast != to.contrast) std::ranges::fill(colors->contrast, (uint32_t)to.contrast);
            if (from.gamma != to.gamma) std::ranges::fill(colors->gamma, (uint32_t)to.gamma);
        }
        good = colors && panel_->write(*place_, *colors);
    }
    if (from.vibrance == to.vibrance && from.hue == to.hue) return good;
    void* handle = handleOf(screen);
    if (!handle) return false;
    if (from.vibrance != to.vibrance) {
        Vibrance vibrance;
        if (!nv_->good(nv_->call(kGetVibrance, handle, 0u, &vibrance), "the vibrance")) return false;
        vibrance.set(to.vibrance);
        good &= rehearsal || nv_->good(nv_->call(kSetVibrance, handle, 0u, &vibrance), "the vibrance");
    }
    if (from.hue != to.hue) good &= rehearsal || nv_->good(nv_->call(kSetHue, handle, 0u, to.hue), "the hue");
    return good;
}

// So long after a change of the screen Windows may still tell everybody about it.
constexpr Ticks kEcho = 2 * kSecond;

// Whether the screen goes dark on the way from one to the other.
bool blinks(const NvidiaSettings& a, const NvidiaSettings& b) { return !(a.mode == b.mode) || a.scaling != b.scaling || a.scaler != b.scaler || a.gsync != b.gsync; }

}  // namespace

NvidiaNumbers numbersOf(const NvidiaGames& g) {
    NvidiaNumbers n;
    auto set = [&](Setting id, int number) { n[id] = (uint32_t)number; };
    if (g.latency >= 0) {
        set(kLatency, g.latency);
        set(kUltra, g.latency == 2);
        set(kWaiting, g.latency > 0);
    }
    if (g.sync >= 0) {
        n[kSync] = kSyncs[g.sync];
        n[kLate] = g.sync == 3 ? kAdaptive : kWaits;
    }
    set(kLimit, g.limit);
    set(kQuietLimit, g.quietLimit);
    set(kTriple, g.triple);
    set(kPower, g.power);
    set(kThreads, g.threads);
    set(kTextures, g.textures);
    set(kFilter, g.anisotropy > 0);
    set(kFilterLevel, std::max(1, g.anisotropy));
    set(kFxaa, g.fxaa);
    set(kCache, g.cache);
    return n;
}

NvidiaGames gamesOf(const NvidiaNumbers& numbers) {
    NvidiaNumbers n = numbersOf({});
    for (auto& [id, number] : numbers) n[id] = number;
    NvidiaGames g;
    g.latency = n[kUltra] == 1 ? 2 : n[kWaiting] < 2 ? (int)n[kWaiting] : -1;
    const int sync = int(std::ranges::find(kSyncs, n[kSync]) - std::begin(kSyncs));
    g.sync = sync == 2 && n[kLate] == kAdaptive ? 3 : sync < (int)std::size(kSyncs) ? sync : -1;
    g.limit = (int)n[kLimit];
    g.quietLimit = (int)n[kQuietLimit];
    g.triple = n[kTriple] == 1;
    g.power = (int)n[kPower];
    g.threads = (int)n[kThreads];
    g.textures = (int)n[kTextures];
    g.anisotropy = n[kFilter] ? (int)n[kFilterLevel] : 0;
    g.fxaa = n[kFxaa] == 1;
    g.cache = (int)n[kCache];
    return g;
}

NvidiaDriver& NvidiaDriver::real() {
    static Driver driver;
    return driver;
}

// ---------------------------------------------------------------- the thread

Nvidia::Nvidia(NvidiaDriver& driver, std::function<void()> news) : driver_(driver), news_(std::move(news)), thread_([this] { run(); }) {}

Nvidia::~Nvidia() {
    {
        std::lock_guard guard(lock_);
        stop_ = true;
    }
    wake_.notify_all();
    thread_.join();
}

void Nvidia::look(const std::wstring& screen) {
    std::lock_guard guard(lock_);
    if (screen != screen_) state_.known = set_ = false;  // another monitor has settings of its own
    screen_ = screen;
    watched_ = look_ = true;
    rest_ = false;
    wake_.notify_all();
}

void Nvidia::rest() {
    std::lock_guard guard(lock_);
    watched_ = look_ = false;
    lookAt_ = 0;
    rest_ = true;
    wake_.notify_all();
}

void Nvidia::set(const NvidiaSettings& wanted) {
    std::lock_guard guard(lock_);
    if (!state_.known || state_.now == wanted) return;
    state_.now = wanted;
    state_.busy = blinks(known_, wanted);
    set_ = true;
    wake_.notify_all();
}

void Nvidia::decide(bool keep) {
    std::lock_guard guard(lock_);
    if (!until_) return;
    answer_ = keep ? 1 : -1;
    if (!keep) state_.busy = true;
    wake_.notify_all();
}

NvidiaState Nvidia::state() {
    std::lock_guard guard(lock_);
    NvidiaState s = state_;
    if (until_ && !answer_ && tried_ == screen_) s.trial = std::max(1, int((until_ - now() + kSecond - 1) / kSecond));
    return s;
}

bool Nvidia::changing() {
    std::lock_guard guard(lock_);
    return state_.busy || now() < calmAt_;
}

bool Nvidia::refused() {
    std::lock_guard guard(lock_);
    return std::exchange(refused_, false);
}

void Nvidia::run() {
    SetThreadDescription(GetCurrentThread(), L"Frame NVIDIA");
    ComThread com;
    Guard guard(lock_);
    while (true) {
        const Ticks t = now();
        if (until_ && (answer_ || stop_ || t >= until_ || (set_ && tried_ != screen_))) answer(guard);
        else if (set_) write(guard);
        else if (stop_) break;
        else if (look_ || (lookAt_ && t >= lookAt_)) read(guard);
        else if (rest_) {
            rest_ = false;
            guard.unlock();
            driver_.rest();
            guard.lock();
        } else if (const Ticks next = until_ && lookAt_ ? std::min(until_, lookAt_) : until_ + lookAt_) wake_.wait_for(guard, std::chrono::milliseconds((next - t) / kMs + 1));
        else wake_.wait(guard);
    }
    driver_.rest();
}

void Nvidia::read(Guard& guard) {
    look_ = false;
    lookAt_ = 0;
    const std::wstring screen = screen_;
    guard.unlock();
    NvidiaState fresh = driver_.read(screen);
    guard.lock();
    if (set_ || screen != screen_) return;  // the menu wants something else by now. Afterwards there is another look
    if (until_ && tried_ == screen && fresh.now.mode == before_) until_ = answer_ = 0;  // the monitor has not taken the new resolution
    known_ = fresh.now;
    state_ = std::move(fresh);
    tell(guard);
}

// Only the latest wish counts. While something is being dragged, others have come and gone.
void Nvidia::write(Guard& guard) {
    set_ = false;
    const std::wstring screen = screen_;
    const NvidiaSettings from = known_, to = state_.now;
    const bool blink = blinks(from, to);
    guard.unlock();
    const bool good = driver_.write(screen, from, to);
    guard.lock();
    if (!good) refused_ = true;
    if (screen == screen_) known_ = to;  // if something was refused, the next look tells
    if (!(from.mode == to.mode)) {
        if (!until_) before_ = from.mode, tried_ = screen;
        until_ = to.mode == before_ ? 0 : now() + patience;
        answer_ = 0;  // one from before was about another resolution
    }
    if (blink) calmAt_ = now() + kEcho;
    state_.busy = set_ && blinks(known_, state_.now);
    if (watched_ && (blink || !good)) look_ = true;
    lookAt_ = watched_ ? now() + kSecond / 2 : 0;  // when nothing is being dragged any more
    tell(guard);
}

// The user has decided about the new resolution, or has not been able to.
void Nvidia::answer(Guard& guard) {
    const bool keep = std::exchange(answer_, 0) > 0;
    const std::wstring screen = tried_;
    const ScreenMode mode = before_;
    until_ = 0;
    calmAt_ = now() + kEcho;
    if (!keep) state_.busy = true;
    guard.unlock();
    NvidiaSettings from, to;
    to.mode = mode;  // nothing else differs
    const bool good = keep ? driver_.keep() : driver_.write(screen, from, to);
    guard.lock();
    if (!good) refused_ = true;
    if (!keep && screen == screen_) known_.mode = state_.now.mode = mode;
    calmAt_ = now() + kEcho;
    state_.busy = set_ && blinks(known_, state_.now);
    if (watched_) look_ = true;
    tell(guard);
}

void Nvidia::tell(Guard& guard) {
    guard.unlock();
    news_();
    guard.lock();
}
