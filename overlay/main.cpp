// The entry of the program: what the command line asks for, and that it runs only once.
#include "app.h"
#include "film.h"
#include "settings.h"
#include "shell.h"
#include <ole2.h>
#include <shellapi.h>

static wchar_t crashLog[MAX_PATH];

// A crash leaves a line in the log that says where it happened. Nothing here takes a lock or memory,
// because the crash may have happened while somebody held them.
static LONG WINAPI crashed(EXCEPTION_POINTERS* e) {
    auto address = (const uint8_t*)e->ExceptionRecord->ExceptionAddress;
    HMODULE module = nullptr;
    char name[MAX_PATH] = "?", text[512];
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)address, &module)) GetModuleFileNameA(module, name, MAX_PATH);
    const char* file = strrchr(name, '\\');
    SYSTEMTIME t;
    GetLocalTime(&t);
    uint64_t offset = address - (const uint8_t*)module;
    int n = wsprintfA(text, "%04d-%02d-%02d %02d:%02d:%02d.%03d  CRASH %08lx in %s at %lx%08lx, thread %lu\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
                      e->ExceptionRecord->ExceptionCode, file ? file + 1 : name, DWORD(offset >> 32), DWORD(offset), GetCurrentThreadId());
    HANDLE log = CreateFileW(crashLog, FILE_APPEND_DATA, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_ALWAYS, 0, nullptr);
    DWORD written = 0;
    if (log != INVALID_HANDLE_VALUE) WriteFile(log, text, n, &written, nullptr);
    return EXCEPTION_CONTINUE_SEARCH;
}

// Asks the running program to finish and waits until it is gone. A recording is saved first.
static bool endOther(HWND other) {
    DWORD id = 0;
    GetWindowThreadProcessId(other, &id);
    Handle process(OpenProcess(SYNCHRONIZE, FALSE, id));
    PostMessageW(other, RegisterWindowMessageW(kQuitRequest), 0, 0);
    if (process) return WaitForSingleObject(process.get(), 30'000) == WAIT_OBJECT_0;
    for (int i = 0; i < 300 && FindWindowW(kAppClass, nullptr); i++) Sleep(100);
    return !FindWindowW(kAppClass, nullptr);
}

// An update may lie in another folder, for example if Frame came with Windows and was installed again for one user.
static bool olderThanThis(HWND other) {
    DWORD id = 0, size = MAX_PATH;
    wchar_t theirs[MAX_PATH] = L"", ours[MAX_PATH] = L"";
    GetWindowThreadProcessId(other, &id);
    Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, id));
    if (!process || !QueryFullProcessImageNameW(process.get(), 0, theirs, &size) || !GetModuleFileNameW(nullptr, ours, MAX_PATH)) return false;
    const uint64_t version = versionOf(theirs);
    return version && version < versionOf(ours);
}

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);

    AppOptions options;
    bool quit = false, uninstall = false;
    std::wstring user;  // who shall be allowed to count frames
    int count = 0;
    LPWSTR* list = CommandLineToArgvW(GetCommandLineW(), &count);
    const std::vector<std::wstring> words(list, list + (list ? count : 0));
    LocalFree(list);
    if (const int saved = saveFilm(words); saved >= 0) return saved;  // the player wants something from the card
    for (size_t i = 1; i < words.size(); i++) {
        if (words[i] == L"--background") options.background = true;
        if (words[i] == L"--quit") quit = true;
        if (words[i] == L"--uninstall") quit = uninstall = true;
        if (words[i] == L"--allow-frames" && i + 1 < words.size()) user = words[++i];
    }

    Handle single(CreateMutexW(nullptr, FALSE, L"Local\\Frame.Overlay"));
    const DWORD state = GetLastError();
    HWND other = state == ERROR_ALREADY_EXISTS || state == ERROR_ACCESS_DENIED ? FindWindowW(kAppClass, nullptr) : nullptr;
    if (uninstall) {
        setAutostart(false);
        Settings settings;
        settings.load();
        for (wchar_t letter : settings.explorerKeys) leaveToOthers(letter, false);
        RemoveDirectoryW(dataFolder().c_str());  // only if it is empty, that is, if looking for the settings has made it
    }
    if (quit) return other && !endOther(other);  // the installer asks for this and wants no new folder

    wcscpy_s(crashLog, (dataFolder() + L"\\overlay.log").substr(0, MAX_PATH - 1).c_str());
    SetUnhandledExceptionFilter(crashed);
    if (!user.empty()) {
        // Started with administrator rights for this one step.
        bool granted = grantFrameCounting(user);
        if (user != currentUser()) {
            // Somebody else's password was used. The program goes on under its own user.
            if (other) PostMessageW(other, RegisterWindowMessageW(kGrantedRequest), granted, 0);
            return !granted;
        }
        // Windows looks at groups only when a user signs in. Until then this instance, which may count anyway, takes over.
        if (other && !endOther(other)) return 1;
        options.statistics = true;
    } else if (other && olderThanThis(other)) {
        if (!endOther(other)) return 1;
    } else if (state == ERROR_ALREADY_EXISTS || state == ERROR_ACCESS_DENIED) {
        if (other && !options.background) {
            DWORD process = 0;
            GetWindowThreadProcessId(other, &process);
            AllowSetForegroundWindow(process);
            PostMessageW(other, RegisterWindowMessageW(kOpenRequest), 0, 0);
        }
        return 0;
    }
    if (FAILED(OleInitialize(nullptr))) return 1;
    int result = runApp(instance, options);
    OleUninitialize();
    return result;
}
