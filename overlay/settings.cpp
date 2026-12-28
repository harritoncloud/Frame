#include "settings.h"
#include <shlobj.h>
#include <variant>

namespace {

using Value = std::variant<bool*, int*, std::wstring*>;
struct Field { const char* name; Value value; int low = INT_MIN, high = INT_MAX; };

std::vector<Field> fields(Settings& s) {
    std::vector<Field> list = {
        {"fps", &s.fps, 0, 480}, {"height", &s.height, 0, 4320}, {"codec", &s.codec, 0, 2},
        {"megabits", &s.megabits, 0, 400}, {"rateMode", &s.rateMode, 0, 2}, {"sharpColors", &s.sharpColors}, {"pointer", &s.pointer}, {"monitor", &s.monitor, 0, 16},
        {"replay", &s.replay}, {"replaySeconds", &s.replaySeconds, 15, 1200},
        {"systemSound", &s.systemSound}, {"systemVolume", &s.systemVolume, 0, 200}, {"microphone", &s.microphone}, {"microphoneId", &s.microphoneId},
        {"microphoneVolume", &s.microphoneVolume, 0, 400}, {"microphoneMono", &s.microphoneMono}, {"separateTracks", &s.separateTracks},
        {"folder", &s.folder}, {"shotFormat", &s.shotFormat, 0, 1}, {"clipVolume", &s.clipVolume, 0, 100}, {"clipMuted", &s.clipMuted},
        {"snipMode", &s.snipMode, 0, 2}, {"snipEdit", &s.snipEdit}, {"penColor", &s.penColor, 0, 0xFFFFFF}, {"penWidth", &s.penWidth, 1, 40}, {"markerColor", &s.markerColor, 0, 0xFFFFFF}, {"markerWidth", &s.markerWidth, 8, 80},
        {"indicator", &s.indicator}, {"indicatorCorner", &s.indicatorCorner, 0, 3},
        {"messages", &s.messages}, {"messageCorner", &s.messageCorner, 0, 3}, {"messageSeconds", &s.messageSeconds, 1, 15},
        {"messageRecording", &s.messageRecording}, {"messageReplay", &s.messageReplay}, {"messageShot", &s.messageShot}, {"messageMicrophone", &s.messageMicrophone},
        {"messagesCaptured", &s.messagesCaptured},
        {"color", &s.color, 0, 0xFFFFFF},
        {"panelScale", &s.panelScale, 60, 160}, {"menuWidth", &s.panelWidth, 0, 10000}, {"menuHeight", &s.panelHeight, 0, 10000}, {"menuX", &s.panelX, -20000, 20000}, {"menuY", &s.panelY, -10000, 10000},
        {"menuPage", &s.panelPage, 0, 4}, {"menuTab", &s.panelTab, 0, 3}, {"menuCard", &s.panelCard, 0, 2}, {"panelDim", &s.panelDim, 0, 90}, {"panelCaptured", &s.panelCaptured},
        {"stats", &s.stats}, {"statsLayout", &s.statsLayout, 0, 3}, {"statsPerLine", &s.statsPerLine, 0, 6}, {"statsFramesFirst", &s.statsFramesFirst},
        {"statsLeft", &s.statsX, 0, 10000}, {"statsTop", &s.statsY, 0, 10000}, {"statsScale", &s.statsScale, 60, 200},
        {"statsBack", &s.statsBack, 0, 100}, {"statsGlass", &s.statsGlass, 0, 100}, {"statsName", &s.statsName}, {"statsTime", &s.statsTime}, {"statsCaptured", &s.statsCaptured},
        {"graph", &s.graph}, {"graphStyle", &s.graphStyle, 0, 2}, {"graphSize", &s.graphSize, 50, 300}, {"graphSpan", &s.graphSpan, 2, 20}, {"graphFirst", &s.graphFirst},
        {"frames", &s.frames}, {"lows", &s.lows}, {"lows01", &s.lows01}, {"frameTime", &s.frameTime},
        {"card", &s.card}, {"gpu", &s.gpu}, {"gpuTemperature", &s.gpuTemperature}, {"gpuClock", &s.gpuClock}, {"gpuPower", &s.gpuPower}, {"gpuVoltage", &s.gpuVoltage}, {"gpuFan", &s.gpuFan}, {"vram", &s.vram},
        {"processor", &s.processor}, {"cpu", &s.cpu}, {"cpuTemperature", &s.cpuTemperature}, {"cpuClock", &s.cpuClock}, {"cpuPower", &s.cpuPower}, {"ram", &s.ram},
        {"autostart", &s.autostart}, {"explorerKeys", &s.explorerKeys},
    };
    static const char* keys[kHotkeys][2] = {{"panelMods", "panelKey"}, {"recordMods", "recordKey"}, {"saveMods", "saveKey"}, {"shotMods", "shotKey"},
                                            {"statsMods", "statsKey"}, {"replayMods", "replayKey"}, {"micMods", "micKey"}, {"snipMods", "snipKey"}};
    for (int i = 0; i < kHotkeys; i++) {
        list.push_back({keys[i][0], &s.hotkeys[i].modifiers, 0, 15});
        list.push_back({keys[i][1], &s.hotkeys[i].key, 0, 254});
    }
    return list;
}

std::wstring settingsPath() { return dataFolder() + L"\\settings.ini"; }

}  // namespace

void Settings::load() {
    Handle file(CreateFileW(settingsPath().c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) return;
    std::string text(1 << 20, '\0');
    DWORD n = 0;
    if (!ReadFile(file.get(), text.data(), (DWORD)text.size(), &n, nullptr)) return;
    text.resize(n);
    auto list = fields(*this);
    bool level = false;  // up to version 1.6 the bit rate was one of three levels unless it was "custom"
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        std::string line = text.substr(at, end - at);
        at = end + 1;
        while (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string name = line.substr(0, eq), value = line.substr(eq + 1);
        if (name == "statsLine" && value == "1") statsLayout = Line;  // up to version 1.3
        if (name == "quality") level = value != "3";
        for (auto& f : list) {
            if (name != f.name) continue;
            if (auto b = std::get_if<bool*>(&f.value)) **b = value == "1";
            else if (auto i = std::get_if<int*>(&f.value)) **i = std::clamp(atoi(value.c_str()), f.low, f.high);
            else **std::get_if<std::wstring*>(&f.value) = wide(value);
        }
    }
    if (level) megabits = 0;
}

bool Settings::save() const {
    std::string text;
    for (auto& f : fields(const_cast<Settings&>(*this))) {
        text += f.name;
        text += '=';
        if (auto b = std::get_if<bool*>(&f.value)) text += **b ? "1" : "0";
        else if (auto i = std::get_if<int*>(&f.value)) text += std::to_string(**i);
        else text += utf8(**std::get_if<std::wstring*>(&f.value));
        text += "\r\n";
    }
    // Written aside first, so a crash cannot leave half a file.
    std::wstring path = settingsPath(), aside = path + L".new";
    {
        Handle file(CreateFileW(aside.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD n = 0;
        if (!file || !WriteFile(file.get(), text.data(), (DWORD)text.size(), &n, nullptr) || n != text.size()) return false;
    }
    // Somebody else, a virus scanner perhaps, may be looking at the old one right now.
    for (int i = 0; i < 15; i++, Sleep(10)) if (MoveFileExW(aside.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) return true;
    return false;
}

std::wstring Settings::clipFolder() const {
    if (!folder.empty()) return folder;
    PWSTR videos = nullptr;
    std::wstring path;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Videos, KF_FLAG_CREATE, nullptr, &videos))) path = std::wstring(videos) + L"\\Frame";
    else path = dataFolder() + L"\\Clips";
    CoTaskMemFree(videos);
    return path;
}

VideoConfig Settings::video() const { return {fps, height, (Codec)codec, megabits, pointer, (RateMode)rateMode}; }

SoundConfig Settings::sound() const {
    return {systemSound, microphone, microphoneId, separateTracks, systemVolume, microphoneVolume, microphoneMono};
}

// Names of our own: Windows would give those of the keyboard layout, in its language.
std::wstring keyName(const Hotkey& h) {
    if (!h.key) return L"None";
    std::wstring name;
    if (h.modifiers & MOD_WIN) name += L"Win+";
    if (h.modifiers & MOD_CONTROL) name += L"Ctrl+";
    if (h.modifiers & MOD_ALT) name += L"Alt+";
    if (h.modifiers & MOD_SHIFT) name += L"Shift+";
    if (h.key >= VK_F1 && h.key <= VK_F24) return name + textf(L"F%d", h.key - VK_F1 + 1);
    if ((h.key >= 'A' && h.key <= 'Z') || (h.key >= '0' && h.key <= '9')) return name + (wchar_t)h.key;
    if (h.key >= VK_NUMPAD0 && h.key <= VK_NUMPAD9) return name + textf(L"Num %d", h.key - VK_NUMPAD0);
    static const struct { int key; const wchar_t* name; } known[] = {
        {VK_INSERT, L"Insert"}, {VK_DELETE, L"Delete"}, {VK_HOME, L"Home"}, {VK_END, L"End"}, {VK_PRIOR, L"Page Up"}, {VK_NEXT, L"Page Down"}, {VK_LEFT, L"Left"}, {VK_RIGHT, L"Right"},
        {VK_UP, L"Up"}, {VK_DOWN, L"Down"}, {VK_SNAPSHOT, L"Print Screen"}, {VK_PAUSE, L"Pause"}, {VK_SCROLL, L"Scroll Lock"}, {VK_CAPITAL, L"Caps Lock"}, {VK_NUMLOCK, L"Num Lock"},
        {VK_SPACE, L"Space"}, {VK_TAB, L"Tab"}, {VK_RETURN, L"Enter"}, {VK_BACK, L"Backspace"}, {VK_APPS, L"Menu"}, {VK_ADD, L"Num +"}, {VK_SUBTRACT, L"Num -"}, {VK_MULTIPLY, L"Num *"},
        {VK_DIVIDE, L"Num /"}, {VK_DECIMAL, L"Num ."}, {VK_CLEAR, L"Num 5"}, {VK_OEM_1, L";"}, {VK_OEM_PLUS, L"="}, {VK_OEM_COMMA, L","}, {VK_OEM_MINUS, L"-"}, {VK_OEM_PERIOD, L"."}, {VK_OEM_2, L"/"},
        {VK_OEM_3, L"`"}, {VK_OEM_4, L"["}, {VK_OEM_5, L"\\"}, {VK_OEM_6, L"]"}, {VK_OEM_7, L"'"}, {VK_OEM_102, L"<"}, {VK_VOLUME_MUTE, L"Mute"}, {VK_VOLUME_DOWN, L"Volume Down"}, {VK_VOLUME_UP, L"Volume Up"},
        {VK_MEDIA_NEXT_TRACK, L"Next Track"}, {VK_MEDIA_PREV_TRACK, L"Previous Track"}, {VK_MEDIA_STOP, L"Stop"}, {VK_MEDIA_PLAY_PAUSE, L"Play"}};
    for (auto& k : known) if (k.key == h.key) return name + k.name;
    return name + textf(L"Key %02X", h.key);
}
