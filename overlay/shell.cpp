#include "shell.h"
#include "session.h"
#include <dwmapi.h>
#include <exdisp.h>
#include <lm.h>
#include <propkey.h>
#include <restartmanager.h>
#include <sddl.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>
#include <thumbnailstreamcache.h>
#include <wincodec.h>

bool runTool(const std::wstring& program, const std::wstring& arguments, DWORD patience) {
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION process{};
    std::wstring line = L"\"" + program + L"\" " + arguments;
    if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | BELOW_NORMAL_PRIORITY_CLASS, nullptr, nullptr, &start, &process)) return false;
    Handle running(process.hProcess), thread(process.hThread);
    if (WaitForSingleObject(running.get(), patience) != WAIT_OBJECT_0) {
        TerminateProcess(running.get(), 1);
        return false;
    }
    DWORD code = 1;
    return GetExitCodeProcess(running.get(), &code) && !code;
}

bool elevated() {
    static const bool result = [] {
        HANDLE raw = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return false;
        Handle token(raw);
        TOKEN_ELEVATION state{};
        DWORD size = 0;
        return GetTokenInformation(token.get(), TokenElevation, &state, sizeof state, &size) && state.TokenIsElevated;
    }();
    return result;
}

bool openAsUser(const std::wstring& target, const std::wstring& arguments) {
    std::wstring folder = target.substr(0, target.find_last_of(L'\\'));
    AllowSetForegroundWindow(ASFW_ANY);
    if (!elevated()) return (INT_PTR)ShellExecuteW(nullptr, nullptr, target.c_str(), arguments.c_str(), folder.c_str(), SW_SHOWNORMAL) > 32;
    // Explorer runs with ordinary rights and starts things for whoever asks.
    ComPtr<IShellWindows> windows;
    if (FAILED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows)))) return false;
    VARIANT desktop{}, nothing{};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    long handle = 0;
    ComPtr<IDispatch> found, background, application;
    if (windows->FindWindowSW(&desktop, &nothing, SWC_DESKTOP, &handle, SWFO_NEEDDISPATCH, &found) != S_OK || !found) return false;
    ComPtr<IServiceProvider> provider;
    ComPtr<IShellBrowser> browser;
    ComPtr<IShellView> view;
    ComPtr<IShellFolderViewDual> items;
    ComPtr<IShellDispatch2> shell;
    if (FAILED(found.As(&provider)) || FAILED(provider->QueryService(SID_STopLevelBrowser, IID_PPV_ARGS(&browser))) || FAILED(browser->QueryActiveShellView(&view)) ||
        FAILED(view->GetItemObject(SVGIO_BACKGROUND, IID_PPV_ARGS(&background))) || FAILED(background.As(&items)) ||
        FAILED(items->get_Application(&application)) || FAILED(application.As(&shell))) return false;
    BSTR file = SysAllocString(target.c_str());
    VARIANT parameters{}, place{}, verb{}, show{};
    parameters.vt = place.vt = VT_BSTR;
    parameters.bstrVal = SysAllocString(arguments.c_str());
    place.bstrVal = SysAllocString(folder.c_str());
    show.vt = VT_I4;
    show.lVal = SW_SHOWNORMAL;
    HRESULT hr = shell->ShellExecute(file, parameters, place, verb, show);
    SysFreeString(file);
    VariantClear(&parameters);
    VariantClear(&place);
    return SUCCEEDED(hr);
}

void showInFolder(const std::wstring& file) {
    PIDLIST_ABSOLUTE item = nullptr;
    if (FAILED(SHParseDisplayName(file.c_str(), nullptr, &item, 0, nullptr))) return;
    AllowSetForegroundWindow(ASFW_ANY);
    SHOpenFolderAndSelectItems(item, 0, nullptr, 0);
    CoTaskMemFree(item);
}

bool chooseFolder(HWND owner, std::wstring& folder) {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return false;
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    ComPtr<IShellItem> current, chosen;
    if (SUCCEEDED(SHCreateItemFromParsingName(folder.c_str(), nullptr, IID_PPV_ARGS(&current)))) dialog->SetFolder(current.Get());
    if (dialog->Show(owner) != S_OK || FAILED(dialog->GetResult(&chosen))) return false;
    PWSTR path = nullptr;
    if (FAILED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &path))) return false;
    folder = path;
    CoTaskMemFree(path);
    while (folder.size() > 3 && folder.back() == L'\\') folder.pop_back();
    if (folder.size() == 3 && folder.back() == L'\\') folder.pop_back();  // "D:\" becomes "D:", names follow after a backslash
    return true;
}

bool choosePicture(HWND owner, std::wstring& path) {
    ComPtr<IFileSaveDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileSaveDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return false;
    const COMDLG_FILTERSPEC kinds[] = {{L"PNG", L"*.png"}, {L"JPEG", L"*.jpg;*.jpeg"}};
    DWORD options = 0;
    dialog->GetOptions(&options);
    dialog->SetOptions(options | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST | FOS_OVERWRITEPROMPT);
    dialog->SetFileTypes(2, kinds);
    dialog->SetDefaultExtension(L"png");
    const size_t name = path.find_last_of(L'\\');
    dialog->SetFileName(path.c_str() + name + 1);
    ComPtr<IShellItem> folder, chosen;
    if (SUCCEEDED(SHCreateItemFromParsingName(path.substr(0, name).c_str(), nullptr, IID_PPV_ARGS(&folder)))) dialog->SetFolder(folder.Get());
    if (dialog->Show(owner) != S_OK || FAILED(dialog->GetResult(&chosen))) return false;
    PWSTR text = nullptr;
    if (FAILED(chosen->GetDisplayName(SIGDN_FILESYSPATH, &text))) return false;
    path = text;
    CoTaskMemFree(text);
    return true;
}

bool recycle(const std::wstring& file) {
    std::wstring list = file + L'\0';
    SHFILEOPSTRUCTW task{};
    task.wFunc = FO_DELETE;
    task.pFrom = list.c_str();
    task.fFlags = FOF_ALLOWUNDO | FOF_NOCONFIRMATION | FOF_SILENT | FOF_NOERRORUI | FOF_WANTNUKEWARNING;
    return !SHFileOperationW(&task) && !task.fAnyOperationsAborted;
}

void setAutostart(bool on) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Run", 0, nullptr, 0, KEY_SET_VALUE, nullptr, &key, nullptr)) return;
    if (on) {
        std::wstring line = L"\"" + appFolder() + L"\\FrameOverlay.exe\" --background";
        RegSetValueExW(key, L"Frame Overlay", 0, REG_SZ, (const BYTE*)line.c_str(), DWORD((line.size() + 1) * 2));
    } else RegDeleteValueW(key, L"Frame Overlay");
    RegCloseKey(key);
}

bool leaveToOthers(wchar_t letter, bool on, bool* changed, const wchar_t* place) {
    constexpr wchar_t kName[] = L"DisabledHotkeys";
    HKEY raw = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, place, 0, nullptr, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, nullptr, &raw, nullptr)) return false;
    std::unique_ptr<std::remove_pointer_t<HKEY>, decltype(&RegCloseKey)> key(raw, RegCloseKey);
    wchar_t text[92] = L"";  // Explorer reads one less
    DWORD type = REG_SZ, size = sizeof text - sizeof(wchar_t);
    const LSTATUS read = RegQueryValueExW(raw, kName, nullptr, &type, (BYTE*)text, &size);
    if (read && read != ERROR_FILE_NOT_FOUND) return false;
    if (read) type = REG_SZ;
    if (type != REG_SZ && type != REG_EXPAND_SZ) return false;
    std::wstring letters = text;
    const size_t at = letters.find_first_of(std::wstring{letter, (wchar_t)towlower(letter)});  // to Explorer they are the same
    if (changed) *changed = on == (at == std::wstring::npos);
    if (on != (at == std::wstring::npos)) return true;  // as it should be
    if (on) letters += letter;
    else letters.erase(at, 1);
    if (letters.empty()) return !RegDeleteValueW(raw, kName);
    return !RegSetValueExW(raw, kName, 0, type, (const BYTE*)letters.c_str(), DWORD((letters.size() + 1) * sizeof(wchar_t)));
}

// Starts a program that nothing of this one sticks to: a program keeps the folder in use that it was started in.
static bool startProgram(const std::wstring& path, const std::wstring& arguments) {
    wchar_t windows[MAX_PATH] = L"";
    GetWindowsDirectoryW(windows, MAX_PATH);
    std::wstring line = L"\"" + path + L"\" " + arguments;
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION process{};
    if (!CreateProcessW(path.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, windows, &start, &process)) return false;
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    return true;
}

bool restartProgram(DWORD id, const std::function<void()>& between) {
    Handle process(OpenProcess(PROCESS_QUERY_INFORMATION | PROCESS_VM_READ, FALSE, id));
    RM_UNIQUE_PROCESS one{id, {}};
    FILETIME unused[3];
    DWORD session = 0;
    WCHAR name[CCH_RM_SESSION_KEY + 1] = L"";
    if (!process || !GetProcessTimes(process.get(), &one.ProcessStartTime, &unused[0], &unused[1], &unused[2]) || RmStartSession(&session, 0, name)) return false;
    // What it wants to hear when it comes back, for Explorer that is to open its folders again.
    wchar_t path[MAX_PATH] = L"", words[RESTART_MAX_CMD_LINE + 1] = L"";
    DWORD length = MAX_PATH, count = RESTART_MAX_CMD_LINE, flags = 0;
    if (FAILED(GetApplicationRestartSettings(process.get(), words, &count, &flags))) words[0] = 0;
    DWORD error = QueryFullProcessImageNameW(process.get(), 0, path, &length) ? RmRegisterResources(session, 0, nullptr, 1, &one, 0, nullptr) : GetLastError();
    if (!error) error = RmShutdown(session, 0, nullptr);
    if (!error) {
        between();
        error = RmRestart(session, 0, nullptr);
        if (error) {
            // Windows starts it with the token that it had. It refuses that to a program whose own is of another kind, as after an installation.
            logLine("Windows does not start it again: %lu", error);
            if (startProgram(path, words)) error = 0;
        }
    }
    RmEndSession(session);
    if (error) logLine("a program did not restart: %lu", error);
    return !error;
}

bool restartExplorer(const std::function<void()>& between) {
    ComThread com;
    auto bar = [] { return FindWindowW(L"Shell_TrayWnd", nullptr); };
    DWORD id = 0;
    if (HWND now = bar()) GetWindowThreadProcessId(now, &id);
    if (!id) return false;
    const bool good = restartProgram(id, between);
    // Nobody shall be left without a taskbar, whatever went wrong.
    for (int i = 0; i < 150 && !bar(); i++) Sleep(100);
    if (bar()) return good;
    logLine("Explorer has to be started by hand");
    wchar_t windows[MAX_PATH] = L"";
    GetWindowsDirectoryW(windows, MAX_PATH);
    startProgram(std::wstring(windows) + L"\\explorer.exe", {});
    return good;
}

bool restHotkeys(bool on) {
    const RAWINPUTDEVICE keyboard{1, 6, DWORD(on ? RIDEV_NOHOTKEYS : RIDEV_REMOVE), nullptr};
    return RegisterRawInputDevices(&keyboard, 1, sizeof keyboard);
}

uint64_t versionOf(const std::wstring& program) {
    DWORD unused = 0;
    std::vector<uint8_t> data(GetFileVersionInfoSizeW(program.c_str(), &unused));
    VS_FIXEDFILEINFO* info = nullptr;
    UINT n = 0;
    if (data.empty() || !GetFileVersionInfoW(program.c_str(), 0, (DWORD)data.size(), data.data()) || !VerQueryValueW(data.data(), L"\\", (void**)&info, &n) || n < sizeof *info) return 0;
    return uint64_t(info->dwFileVersionMS) << 32 | info->dwFileVersionLS;
}

bool takesPictures(DWORD id) {
    DWORD size = MAX_PATH;
    wchar_t path[MAX_PATH] = L"";
    Handle process(id ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id) : nullptr);
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, path, &size)) return false;
    static const wchar_t* tools[] = {L"ScreenClippingHost", L"SnippingTool", L"ScreenSketch", L"ShareX", L"Lightshot", L"Greenshot", L"PicPick", L"flameshot", L"ksnip", L"Snagit", L"SnagitCapture",
                                     L"Monosnap", L"Gyazo", L"GyazoReplay", L"Screenpresso", L"FSCapture", L"HprSnap", L"Joxi", L"ScreenshotApp", L"Yandex.Disk.Screenshoter", L"YandexDiskScreenshotEditor", L"PixPin", L"Snipaste"};
    PathRemoveExtensionW(path);
    return std::any_of(std::begin(tools), std::end(tools), [&](auto tool) { return !_wcsicmp(PathFindFileNameW(path), tool); });
}

std::vector<RECT> windowsOn(const RECT& monitor) {
    struct Search { RECT monitor; std::vector<RECT> found; } search{monitor, {}};
    EnumWindows([](HWND window, LPARAM l) -> BOOL {
        auto& s = *(Search*)l;
        DWORD process = 0, hidden = 0;
        GetWindowThreadProcessId(window, &process);
        if (!IsWindowVisible(window) || IsIconic(window) || process == GetCurrentProcessId()) return TRUE;
        if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &hidden, sizeof hidden)) && hidden) return TRUE;
        // Whatever the mouse goes through is a picture above the others, like the overlay of another program.
        const LONG style = GetWindowLongW(window, GWL_EXSTYLE);
        BYTE solid = 255;
        DWORD how = 0;
        if (style & WS_EX_TRANSPARENT || (style & WS_EX_LAYERED && GetLayeredWindowAttributes(window, nullptr, &solid, &how) && how & LWA_ALPHA && !solid)) return TRUE;
        RECT r{}, seen{};
        if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof r)) && !GetWindowRect(window, &r)) return TRUE;
        if (!IntersectRect(&seen, &r, &s.monitor) || seen.right - seen.left < 8 || seen.bottom - seen.top < 8) return TRUE;
        OffsetRect(&seen, -s.monitor.left, -s.monitor.top);
        s.found.push_back(seen);
        return TRUE;
    }, (LPARAM)&search);
    return search.found;
}

bool copyPicture(HWND owner, const Picture& picture, const Bytes& png) {
    auto lend = [](size_t size, auto fill) {
        HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, size);
        if (void* to = memory ? GlobalLock(memory) : nullptr) {
            fill((uint8_t*)to);
            GlobalUnlock(memory);
        }
        return memory;
    };
    // Three bytes for a pixel, from the bottom to the top: that is what every program has always understood.
    const size_t row = (size_t(picture.width) * 3 + 3) & ~size_t(3);
    HGLOBAL plain = lend(sizeof(BITMAPINFOHEADER) + row * picture.height, [&](uint8_t* to) {
        BITMAPINFOHEADER head{sizeof head, picture.width, picture.height, 1, 24, BI_RGB, DWORD(row * picture.height)};
        memcpy(to, &head, sizeof head);
        to += sizeof head;
        for (int y = picture.height - 1; y >= 0; y--, to += row) {
            const uint32_t* from = &picture.pixels[size_t(y) * picture.width];
            for (int x = 0; x < picture.width; x++) memcpy(to + size_t(x) * 3, from + x, 3);
        }
    });
    HGLOBAL packed = png.empty() ? nullptr : lend(png.size(), [&](uint8_t* to) { memcpy(to, png.data(), png.size()); });
    bool open = false;
    for (int i = 0; i < 20 && !(open = OpenClipboard(owner)); i++) Sleep(10);  // somebody else may be looking into it
    bool good = open && plain && EmptyClipboard();
    // What Windows has taken belongs to it.
    if (good && packed && SetClipboardData(RegisterClipboardFormatW(L"PNG"), packed)) packed = nullptr;
    if (good) good = SetClipboardData(CF_DIB, plain) != nullptr;
    if (good) plain = nullptr;
    if (open) CloseClipboard();
    if (plain) GlobalFree(plain);
    if (packed) GlobalFree(packed);
    return good;
}

// Windows keeps a picture under a number that it makes of the volume, the place of the file there, the ending of its name and the time
// of its last change. For the volume, programs take its identifier. Explorer can take the serial number instead, as seen where the
// service "Shell Hardware Detection" is off, and then it never finds what was kept under the usual number. This is the other one,
// or 0 if this Windows does not make its numbers in the way that is known here.
static uint64_t numberBySerial(const std::wstring& file) {
    Handle opened(CreateFileW(file.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    BY_HANDLE_FILE_INFORMATION about{};
    wchar_t drive[MAX_PATH], volume[64];
    GUID id;
    WORD date = 0, time = 0;
    FILETIME rounded{};
    ComPtr<IShellItem2> item;
    ULONGLONG usual = 0;
    if (!opened || !GetFileInformationByHandle(opened.get(), &about) || !GetVolumePathNameW(file.c_str(), drive, MAX_PATH) ||
        !GetVolumeNameForVolumeMountPointW(drive, volume, 64) || FAILED(CLSIDFromString(std::wstring(volume).substr(10, 38).c_str(), &id)) ||
        !FileTimeToDosDateTime(&about.ftLastWriteTime, &date, &time) || !DosDateTimeToFileTime(date, time, &rounded) ||
        FAILED(SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item))) || FAILED(item->GetUInt64(PKEY_ThumbnailCacheId, &usual))) return 0;
    const uint64_t place = uint64_t(about.nFileIndexHigh) << 32 | about.nFileIndexLow;
    const uint32_t changed = uint32_t(date) << 16 | time, rest = rounded.dwLowDateTime - about.ftLastWriteTime.dwLowDateTime;
    const wchar_t* ending = PathFindExtensionW(file.c_str());
    auto number = [&](const void* of, size_t size) {
        uint64_t sum = 0x95E729BA2C37FD21;
        auto add = [&](const void* data, size_t bytes) { for (auto p = (const uint8_t*)data; bytes--; p++) sum ^= sum * 0x820 + *p + (sum >> 2); };
        add(of, size);
        add(&place, sizeof place);
        add(ending, wcslen(ending) * sizeof *ending);
        add(&changed, sizeof changed);
        if (rest) add(&rest, sizeof rest);
        return sum;
    };
    return number(&id, sizeof id) == usual ? number(&about.dwVolumeSerialNumber, sizeof about.dwVolumeSerialNumber) : 0;
}

bool hasPreview(const std::wstring& file) {
    ComPtr<IShellItemImageFactory> item;
    HBITMAP bitmap = nullptr;
    if (FAILED(SHCreateItemFromParsingName(file.c_str(), nullptr, IID_PPV_ARGS(&item))) || FAILED(item->GetImage({256, 256}, SIIGBF_THUMBNAILONLY | SIIGBF_INCACHEONLY, &bitmap))) return false;
    DeleteObject(bitmap);
    const uint64_t other = numberBySerial(file);
    if (!other) return true;
    ComPtr<IThumbnailCache> store;
    ComPtr<ISharedBitmap> kept;
    WTS_CACHEFLAGS quality{};
    WTS_THUMBNAILID id{};
    memcpy(id.rgbKey, &other, sizeof other);
    return SUCCEEDED(CoCreateInstance(CLSID_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&store))) && SUCCEEDED(store->GetThumbnailByID(id, 256, &kept, &quality));
}

bool givePreview(const std::wstring& file, const std::wstring& picture) {
    ComPtr<IWICImagingFactory> images;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IThumbnailStreamCache> store;
    ComPtr<IStream> data;
    UINT width = 0, height = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&images))) ||
        FAILED(images->CreateDecoderFromFilename(picture.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&width, &height)) ||
        FAILED(SHCreateStreamOnFileEx(picture.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &data)) ||
        FAILED(CoCreateInstance(__uuidof(ThumbnailStreamCache), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&store)))) return false;
    auto keep = [&](uint64_t number) {
        return SUCCEEDED(data->Seek({}, STREAM_SEEK_SET, nullptr)) && SUCCEEDED(store->SetThumbnailStream(file.c_str(), number, {(LONG)width, (LONG)height}, data.Get()));
    };
    const uint64_t other = numberBySerial(file);
    if (!keep(0) || (other && !keep(other))) return false;  // 0 stands for the usual number
    SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW | SHCNF_FLUSHNOWAIT, file.c_str(), nullptr);  // for the windows of Explorer that show it already
    return true;
}

std::wstring currentUser() {
    HANDLE raw = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &raw)) return {};
    Handle token(raw);
    alignas(TOKEN_USER) BYTE buffer[256];
    DWORD size = 0;
    PWSTR text = nullptr;
    if (!GetTokenInformation(token.get(), TokenUser, buffer, sizeof buffer, &size) || !ConvertSidToStringSidW(((TOKEN_USER*)buffer)->User.Sid, &text)) return {};
    std::wstring result = text;
    LocalFree(text);
    return result;
}

// The name of the group depends on the language of Windows, its identifier does not.
static std::wstring countersName() {
    BYTE group[SECURITY_MAX_SID_SIZE];
    DWORD size = sizeof group, nameSize = 256, domainSize = 256;
    wchar_t name[256], domain[256];
    SID_NAME_USE kind;
    if (!CreateWellKnownSid(WinBuiltinPerfLoggingUsersSid, nullptr, group, &size) || !LookupAccountSidW(nullptr, group, name, &nameSize, domain, &domainSize, &kind)) return {};
    return name;
}

bool grantFrameCounting(const std::wstring& user) {
    PSID who = nullptr;
    if (!ConvertStringSidToSidW(user.c_str(), &who)) return false;
    LOCALGROUP_MEMBERS_INFO_0 member{who};
    NET_API_STATUS result = NetLocalGroupAddMembers(nullptr, countersName().c_str(), 0, (BYTE*)&member, 1);
    LocalFree(who);
    logLine("permission to count frames: %lu", result);
    return result == NERR_Success || result == ERROR_MEMBER_IN_ALIAS;
}

bool mayCountFrames() {
    PSID who = nullptr;
    if (!ConvertStringSidToSidW(currentUser().c_str(), &who)) return false;
    LOCALGROUP_MEMBERS_INFO_0* members = nullptr;
    DWORD read = 0, total = 0;
    bool found = false;
    if (!NetLocalGroupGetMembers(nullptr, countersName().c_str(), 0, (BYTE**)&members, MAX_PREFERRED_LENGTH, &read, &total, nullptr))
        for (DWORD i = 0; i < read; i++) found = found || EqualSid(members[i].lgrmi0_sid, who);
    if (members) NetApiBufferFree(members);
    LocalFree(who);
    return found;
}

bool startElevated(HWND owner, const std::wstring& arguments) {
    std::wstring self = appFolder() + L"\\FrameOverlay.exe";
    SHELLEXECUTEINFOW info{sizeof info};
    info.fMask = SEE_MASK_NOASYNC;
    info.hwnd = owner;
    info.lpVerb = L"runas";
    info.lpFile = self.c_str();
    info.lpParameters = arguments.c_str();
    info.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&info);
}
