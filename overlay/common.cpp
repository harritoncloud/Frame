#include "common.h"
#include <avrt.h>
#include <shlobj.h>
#include <timeapi.h>
#include <cstdarg>
#include <utility>

static const int64_t counterRate = [] {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}();

Ticks fromQpc(int64_t c) { return c / counterRate * kSecond + c % counterRate * kSecond / counterRate; }

int64_t toQpc(Ticks t) { return t / kSecond * counterRate + t % kSecond * counterRate / kSecond; }

Ticks now() {
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return fromQpc(c.QuadPart);
}

void check(HRESULT hr, const char* what) {
    if (FAILED(hr)) throw Failure{hr, what};
}

std::wstring textf(const wchar_t* format, ...) {
    va_list args;
    va_start(args, format);
    int n = _vscwprintf(format, args);
    va_end(args);
    std::wstring text(n > 0 ? n : 0, L'\0');
    va_start(args, format);
    if (n > 0) vswprintf_s(text.data(), text.size() + 1, format, args);
    va_end(args);
    return text;
}

std::string utf8(const std::wstring& text) {
    if (text.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0, nullptr, nullptr);
    std::string out(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring wide(const std::string& text) {
    if (text.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), nullptr, 0);
    std::wstring out(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), (int)text.size(), out.data(), n);
    return out;
}

std::wstring appFolder() {
    static const std::wstring folder = [] {
        std::wstring path(32768, L'\0');
        path.resize(GetModuleFileNameW(nullptr, path.data(), (DWORD)path.size()));
        return path.substr(0, path.find_last_of(L'\\'));
    }();
    return folder;
}

bool makeFolder(const std::wstring& path) {
    int code = SHCreateDirectoryExW(nullptr, path.c_str(), nullptr);
    return code == ERROR_SUCCESS || code == ERROR_ALREADY_EXISTS || code == ERROR_FILE_EXISTS;
}

std::wstring dataFolder() {
    static const std::wstring folder = [] {
        // Tests point this at a scratch folder so they never touch the user's settings.
        wchar_t custom[MAX_PATH];
        DWORD n = GetEnvironmentVariableW(L"FRAME_DATA", custom, MAX_PATH);
        std::wstring path;
        PWSTR roaming = nullptr;
        if (n && n < MAX_PATH) path = custom;
        else if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) path = std::wstring(roaming) + L"\\Frame";
        CoTaskMemFree(roaming);
        makeFolder(path);
        return path;
    }();
    return folder;
}

void logLine(const char* format, ...) {
    static std::mutex lock;
    static FILE* file = nullptr;
    char text[1024];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof text, format, args);
    va_end(args);

    std::lock_guard guard(lock);
    if (!file) {
        std::wstring path = dataFolder() + L"\\overlay.log";
        WIN32_FILE_ATTRIBUTE_DATA info;
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow > 1'000'000)
            MoveFileExW(path.c_str(), (dataFolder() + L"\\overlay.old.log").c_str(), MOVEFILE_REPLACE_EXISTING);
        file = _wfsopen(path.c_str(), L"ab", _SH_DENYNO);
        if (!file) return;
    }
    SYSTEMTIME t;
    GetLocalTime(&t);
    fprintf(file, "%04d-%02d-%02d %02d:%02d:%02d.%03d  %s\r\n", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, text);
    fflush(file);
}

Shared::Shared(const uint8_t* bytes, size_t size) : size_(size) {
    auto own = std::make_shared_for_overwrite<uint8_t[]>(size);
    memcpy(own.get(), bytes, size);
    bytes_ = {own, own.get()};
}

Store::~Store() {
    // The pieces may live on, for example in a clip that is being written.
    std::lock_guard guard(spare_->lock);
    for (void* block : spare_->blocks) VirtualFree(block, 0, MEM_RELEASE);
    spare_->blocks.clear();
    spare_->most = 0;
}

uint8_t* Store::room(size_t most) {
    if (used_ + most <= size_) return open_.get() + used_;
    size_ = used_ = 0;
    open_.reset();
    const size_t size = std::max(block_, most);
    void* memory = nullptr;
    if (size == block_) {
        std::lock_guard guard(spare_->lock);
        if (!spare_->blocks.empty()) {
            memory = spare_->blocks.back();
            spare_->blocks.pop_back();
        }
    }
    if (!memory) memory = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);
    if (!memory) throw Failure{E_OUTOFMEMORY, "memory for pictures"};
    open_.reset((uint8_t*)memory, [spare = size == block_ ? spare_ : nullptr](uint8_t* block) {
        if (spare) {
            std::lock_guard guard(spare->lock);
            if (spare->blocks.size() < spare->most) return spare->blocks.push_back(block);
        }
        VirtualFree(block, 0, MEM_RELEASE);
    });
    size_ = size;
    return open_.get();
}

Shared Store::keep(size_t size) {
    Shared piece({open_, open_.get() + used_}, size);
    used_ += size;
    return piece;
}

ThreadBoost::ThreadBoost(const wchar_t* task, const wchar_t* name) {
    SetThreadDescription(GetCurrentThread(), name);
    DWORD index = 0;
    task_ = AvSetMmThreadCharacteristicsW(task, &index);
}

ThreadBoost::~ThreadBoost() {
    if (task_) AvRevertMmThreadCharacteristics(task_);
}

Alarm::Alarm() : timer_(CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS)) {
    if (timer_) return;
    coarse_ = true;
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    timeBeginPeriod(1);
}

Alarm::~Alarm() {
    if (coarse_) timeEndPeriod(1);
    if (timer_) CloseHandle(timer_);
}

HANDLE Alarm::ring(Ticks moment) {
    LARGE_INTEGER rest;
    rest.QuadPart = std::min<Ticks>(now() - moment, -1);
    return timer_ && SetWaitableTimer(timer_, &rest, 0, nullptr, nullptr, FALSE) ? timer_ : nullptr;
}

void Alarm::sleepUntil(Ticks moment) {
    LARGE_INTEGER rest;
    rest.QuadPart = now() - moment;
    if (rest.QuadPart >= 0) return;
    if (timer_ && SetWaitableTimer(timer_, &rest, 0, nullptr, nullptr, FALSE)) WaitForSingleObject(timer_, INFINITE);
    else Sleep(DWORD(-rest.QuadPart / kMs));
}
