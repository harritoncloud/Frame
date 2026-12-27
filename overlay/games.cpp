#include "games.h"
#include <cwctype>
#include <map>
#include <set>

namespace {

std::wstring lower(std::wstring text) {
    for (auto& c : text) c = towlower(c);
    return text;
}

std::wstring fileOf(const std::wstring& path) { return lower(path.substr(path.find_last_of(L'\\') + 1)); }

// Programs that fill the screen or live among games without being one.
const std::set<std::wstring>& ordinary() {
    static const std::set<std::wstring> list = {
        L"explorer", L"applicationframehost", L"shellexperiencehost", L"startmenuexperiencehost", L"searchapp", L"searchui", L"searchhost", L"lockapp",
        L"textinputhost", L"systemsettings", L"taskmgr", L"mmc", L"cmd", L"powershell", L"pwsh", L"windowsterminal", L"conhost", L"notepad", L"notepad++",
        L"code", L"cursor", L"claude", L"devenv", L"idea64", L"pycharm64", L"webstorm64", L"clion64", L"rider64", L"sublime_text",
        L"chrome", L"msedge", L"firefox", L"opera", L"brave", L"browser", L"vivaldi", L"iexplore", L"chromium", L"arc", L"thorium", L"librewolf", L"zen", L"tor",
        L"vlc", L"mpv", L"mpvnet", L"mpc-hc", L"mpc-hc64", L"mpc-be", L"mpc-be64", L"potplayermini", L"potplayermini64", L"potplayer", L"potplayer64", L"kmplayer", L"kmplayer64",
        L"wmplayer", L"video.ui", L"microsoft.photos", L"microsoft.media.player", L"photosapp", L"frame", L"frameoverlay", L"spotify", L"aimp", L"foobar2000", L"plex", L"kodi", L"stremio",
        L"obs64", L"obs32", L"streamlabs obs", L"streamlabs desktop", L"nvidia app", L"nvidia overlay", L"nvidia share", L"medal", L"medalencoder", L"overwolf", L"outplayed", L"action",
        L"telegram", L"ayugram", L"64gram", L"discord", L"discordptb", L"discordcanary", L"skype", L"zoom", L"teams", L"ms-teams", L"slack", L"whatsapp", L"viber",
        L"winword", L"excel", L"powerpnt", L"onenote", L"outlook", L"acrobat", L"acrord32", L"foxitpdfreader", L"sumatrapdf", L"obsidian", L"notion",
        L"photoshop", L"illustrator", L"afterfx", L"adobe premiere pro", L"resolve", L"blender", L"figma", L"3dsmax", L"maya", L"acad", L"unity", L"unity hub", L"unrealeditor", L"ue4editor", L"godot", L"robloxstudiobeta", L"hammer",
        L"mstsc", L"anydesk", L"teamviewer", L"rustdesk", L"parsecd", L"moonlight", L"vmware", L"vmplayer", L"virtualbox", L"virtualboxvm",
        L"steam", L"steamwebhelper", L"epicgameslauncher", L"epicwebhelper", L"riotclientservices", L"riotclientux", L"riotclientuxrender", L"riot client", L"battle.net", L"galaxyclient",
        L"upc", L"ubisoftconnect", L"eadesktop", L"ealauncher", L"origin", L"xboxpcapp", L"xboxapp", L"gamebar", L"faceit", L"faceitclient", L"launcher", L"rockstarservice", L"socialclubhelper",
        L"wallpaper32", L"wallpaper64", L"wallpaperservice32", L"ui32", L"rainmeter", L"lively", L"livelywpf", L"vrserver", L"vrmonitor", L"vrdashboard", L"crashhandler", L"crashreportclient",
        L"unitycrashhandler64", L"unitycrashhandler32", L"easyanticheat", L"easyanticheat_eos", L"beservice", L"vc_redist.x64", L"dxsetup",
    };
    return list;
}

// Folders where stores and launchers keep games.
bool inLibrary(const std::wstring& path) {
    static const wchar_t* places[] = {L"\\steamapps\\common\\", L"\\epic games\\", L"\\riot games\\", L"\\gog games\\", L"\\gog galaxy\\games\\", L"\\ubisoft game launcher\\games\\",
                                      L"\\ea games\\", L"\\origin games\\", L"\\xboxgames\\", L"\\roblox\\versions\\", L"\\rockstar games\\", L"\\battlestate games\\", L"\\wargaming.net\\games\\", L"\\osu!\\"};
    for (auto place : places) if (path.find(place) != std::wstring::npos) return true;
    return false;
}

std::string readSmall(const std::wstring& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    std::string text(64 << 10, '\0');
    DWORD n = 0;
    if (!file || !ReadFile(file.get(), text.data(), (DWORD)text.size(), &n, nullptr)) return {};
    text.resize(n);
    return text;
}

// The value after "key" in Steam's own text format.
std::string quoted(const std::string& text, const char* key) {
    size_t at = text.find("\"" + std::string(key) + "\"");
    if (at == std::string::npos) return {};
    at = text.find('"', at + strlen(key) + 2);
    if (at == std::string::npos) return {};
    size_t end = at + 1;
    while (end < text.size() && text[end] != '"') end += text[end] == '\\' ? 2 : 1;
    return text.substr(at + 1, std::min(end, text.size()) - at - 1);
}

std::wstring steamName(const std::wstring& path) {
    constexpr wchar_t kPlace[] = L"\\steamapps\\common\\";
    size_t at = lower(path).find(kPlace);
    if (at == std::wstring::npos) return {};
    std::wstring apps = path.substr(0, at + 11);
    size_t from = at + wcslen(kPlace), to = path.find(L'\\', from);
    if (to == std::wstring::npos) return {};
    std::wstring folder = lower(path.substr(from, to - from));
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileExW((apps + L"appmanifest_*.acf").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, 0);
    if (search == INVALID_HANDLE_VALUE) return {};
    std::wstring name;
    do {
        std::string text = readSmall(apps + data.cFileName);
        if (lower(wide(quoted(text, "installdir"))) == folder) name = wide(quoted(text, "name"));
    } while (name.empty() && FindNextFileW(search, &data));
    FindClose(search);
    return name;
}

std::wstring versionName(const std::wstring& path) {
    DWORD unused = 0, size = GetFileVersionInfoSizeW(path.c_str(), &unused);
    if (!size) return {};
    std::vector<uint8_t> data(size);
    if (!GetFileVersionInfoW(path.c_str(), 0, size, data.data())) return {};
    struct Language { WORD language, page; }* languages = nullptr;
    UINT n = 0;
    if (!VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", (void**)&languages, &n) || n < sizeof(Language)) return {};
    for (const wchar_t* key : {L"ProductName", L"FileDescription"}) {
        wchar_t* value = nullptr;
        UINT length = 0;
        if (!VerQueryValueW(data.data(), textf(L"\\StringFileInfo\\%04x%04x\\%s", languages[0].language, languages[0].page, key).c_str(), (void**)&value, &length) || length < 2) continue;
        std::wstring name(value, wcsnlen(value, length)), plain = lower(name);
        static const wchar_t* useless[] = {L"unreal", L"unity", L"bootstrap", L"java", L"openjdk", L"launcher", L"microsoft", L"game", L"application", L"electron", L"nw.js", L"godot", L"mono", L"project"};
        bool good = name.size() > 2;
        for (auto word : useless) good = good && plain.compare(0, wcslen(word), word);
        if (good) return name;
    }
    return {};
}

std::wstring tidy(std::wstring name) {
    std::erase_if(name, [](wchar_t c) { return c < 32 || c == 0x2122 || c == 0xAE || c == 0xA9; });
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    while (!name.empty() && iswspace(name.front())) name.erase(0, 1);
    if (name.size() > 60) name.resize(60);
    return name;
}

std::wstring programPath(DWORD process) {
    Handle p(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, process));
    wchar_t path[1024];
    DWORD size = 1024;
    return p && QueryFullProcessImageNameW(p.get(), 0, path, &size) ? std::wstring(path, size) : std::wstring();
}

std::wstring titleOf(HWND window) {
    wchar_t text[256] = L"";
    // Asks Windows and not the program, so a program that hangs cannot hold this one up.
    return std::wstring(text, InternalGetWindowText(window, text, 256));
}

}  // namespace

DWORD GameWatcher::processOf(HWND window) {
    DWORD process = 0;
    wchar_t type[32] = L"";
    GetWindowThreadProcessId(window, &process);
    if (!GetClassNameW(window, type, 32) || wcscmp(type, L"ApplicationFrameWindow")) return process;
    DWORD inner = 0;
    if (HWND core = FindWindowExW(window, nullptr, L"Windows.UI.Core.CoreWindow", nullptr)) GetWindowThreadProcessId(core, &inner);
    return inner ? inner : process;
}

std::wstring GameWatcher::gameName(const std::wstring& path, const std::wstring& title) {
    static const std::map<std::wstring, const wchar_t*> known = {
        {L"cs2.exe", L"Counter-Strike 2"}, {L"robloxplayerbeta.exe", L"Roblox"}, {L"valorant-win64-shipping.exe", L"VALORANT"}, {L"league of legends.exe", L"League of Legends"},
        {L"fortniteclient-win64-shipping.exe", L"Fortnite"}, {L"minecraft.windows.exe", L"Minecraft"}, {L"gta5.exe", L"Grand Theft Auto V"}, {L"gta5_enhanced.exe", L"Grand Theft Auto V"},
        {L"r5apex.exe", L"Apex Legends"}, {L"r5apex_dx12.exe", L"Apex Legends"}, {L"escapefromtarkov.exe", L"Escape from Tarkov"}, {L"overwatch.exe", L"Overwatch 2"},
        {L"genshinimpact.exe", L"Genshin Impact"}, {L"wow.exe", L"World of Warcraft"}, {L"osu!.exe", L"osu!"},
    };
    std::wstring file = fileOf(path);
    if (auto it = known.find(file); it != known.end()) return it->second;
    if ((file == L"javaw.exe" || file == L"java.exe") && lower(title).find(L"minecraft") != std::wstring::npos) return L"Minecraft";
    for (auto& name : {steamName(path), versionName(path), title}) {
        std::wstring good = tidy(name);
        if (!good.empty()) return good;
    }
    std::wstring name = path.substr(path.find_last_of(L'\\') + 1);
    return tidy(name.substr(0, name.find_last_of(L'.')));
}

bool GameWatcher::isGame(const Facts& facts) {
    std::wstring path = lower(facts.path), file = fileOf(path);
    if (path.empty()) return false;
    if (file == L"javaw.exe" || file == L"java.exe") return lower(facts.title).find(L"minecraft") != std::wstring::npos;
    if (ordinary().count(file.substr(0, file.rfind(L".exe")))) return false;
    if (inLibrary(path)) return facts.width >= 640 && facts.height >= 400;
    return facts.covers && path.find(L"\\windows\\") == std::wstring::npos;
}

bool GameWatcher::look() {
    const GameInfo before = game_;
    HWND front = GetForegroundWindow();
    const DWORD process = front ? processOf(front) : 0;
    const bool ours = process == GetCurrentProcessId();
    if (!ours) front_ = process;

    if (front && !ours && !(process == process_ && game_.running)) {
        // Somebody else has come to the front: a new game, perhaps.
        HWND window = GetAncestor(front, GA_ROOTOWNER);
        RECT r{};
        GetWindowRect(window, &r);
        MONITORINFO monitor{sizeof monitor};
        GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
        const RECT& m = monitor.rcMonitor;
        LONG style = GetWindowLongW(window, GWL_STYLE);
        Facts facts;
        facts.path = programPath(process);
        facts.title = titleOf(window);
        facts.width = r.right - r.left;
        facts.height = r.bottom - r.top;
        facts.covers = r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom && !(style & WS_THICKFRAME) && (style & WS_CAPTION) != WS_CAPTION;
        if (!isGame(facts)) candidate_ = nullptr;
        else if (candidate_ != window) {
            candidate_ = window;
            candidateSince_ = now();
        } else if (now() - candidateSince_ > kSecond) {  // longer than a splash screen flashing by
            window_ = window;
            process_ = process;
            game_.running = true;
            game_.name = gameName(facts.path, facts.title);
            candidate_ = nullptr;
            logLine("game: %s (%s), %dx%d", utf8(game_.name).c_str(), utf8(fileOf(facts.path)).c_str(), facts.width, facts.height);
        }
    }

    if (game_.running) {
        DWORD owner = 0;
        if (IsWindow(window_)) owner = processOf(window_);
        if (owner != process_) {
            // Games replace their window now and then. The game is over once none is left.
            struct Search { DWORD process; HWND found; int64_t area; } search{process_, nullptr, 0};
            EnumWindows([](HWND w, LPARAM l) -> BOOL {
                auto s = (Search*)l;
                DWORD p = 0;
                RECT r;
                GetWindowThreadProcessId(w, &p);
                if (p != s->process || !IsWindowVisible(w) || !GetWindowRect(w, &r)) return TRUE;
                int64_t area = int64_t(r.right - r.left) * (r.bottom - r.top);
                if (area > s->area) s->found = w, s->area = area;
                return TRUE;
            }, (LPARAM)&search);
            window_ = search.found;
            if (!window_) {
                logLine("game ended: %s", utf8(game_.name).c_str());
                game_.running = game_.inFront = false;
                process_ = 0;
            }
        }
    }
    if (game_.running) {
        if (!IsIconic(window_)) game_.monitor = MonitorFromWindow(window_, MONITOR_DEFAULTTONEAREST);
        if (front && process == process_) game_.inFront = true;
        else if (IsIconic(window_)) game_.inFront = false;
        else if (front && !ours) game_.inFront = MonitorFromWindow(front, MONITOR_DEFAULTTONEAREST) != game_.monitor;  // still visible next to it
    }
    return !(before == game_);
}
