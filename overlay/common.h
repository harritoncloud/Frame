#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using Microsoft::WRL::ComPtr;
using Bytes = std::vector<uint8_t>;

// Every moment in the program is performance counter time in units of 100 ns.
// Windows stamps screen images and sound with the same clock.
using Ticks = int64_t;
constexpr Ticks kSecond = 10'000'000;
constexpr Ticks kMs = 10'000;
Ticks now();
Ticks fromQpc(int64_t counter);
int64_t toQpc(Ticks time);

// What a monitor has just shown.
struct ScreenNews {
    Ticks image = 0;      // when a new picture came, 0 while there is none
    double refresh = 60;  // of the monitor
    RECT changed{};       // where the picture differs from the one before
};

struct Failure {
    HRESULT code;
    std::string what;
};
void check(HRESULT hr, const char* what);

void logLine(const char* format, ...);
std::wstring textf(const wchar_t* format, ...);
std::string utf8(const std::wstring& text);
std::wstring wide(const std::string& text);

std::wstring appFolder();   // where the program lives
std::wstring dataFolder();  // settings, log and previews: %APPDATA%\Frame
bool makeFolder(const std::wstring& path);

// Raises the calling thread through the multimedia scheduler while it lives.
class ThreadBoost {
public:
    explicit ThreadBoost(const wchar_t* task, const wchar_t* name);
    ~ThreadBoost();
    ThreadBoost(const ThreadBoost&) = delete;
private:
    HANDLE task_ = nullptr;
};

// Lets a thread sleep until a moment, to about half a millisecond, without a faster clock for all of Windows.
class Alarm {
public:
    Alarm();
    ~Alarm();
    void sleepUntil(Ticks moment);
    HANDLE ring(Ticks moment);  // signalled from that moment on, for those who wait for other things, too
    Alarm(const Alarm&) = delete;
private:
    HANDLE timer_ = nullptr;
    bool coarse_ = false;  // Windows from before 2018 knows only the clock for all
};

struct ComThread {
    ComThread() { CoInitializeEx(nullptr, COINIT_MULTITHREADED); }
    ~ComThread() { CoUninitialize(); }
    ComThread(const ComThread&) = delete;
};

// A piece of encoded picture or sound. Copies share the bytes.
class Shared {
public:
    Shared() = default;
    Shared(const uint8_t* bytes, size_t size);  // takes a copy of them
    Shared(std::shared_ptr<const uint8_t> bytes, size_t size) : bytes_(std::move(bytes)), size_(size) {}
    const uint8_t* data() const { return bytes_.get(); }
    size_t size() const { return size_; }
    bool operator==(const Shared& other) const { return bytes_ == other.bytes_; }  // the very same bytes
private:
    std::shared_ptr<const uint8_t> bytes_;
    size_t size_ = 0;
};

// Memory for pieces that go in the order in which they came, like the pictures of the replay. They lie one after the
// other in large blocks. The ordinary heap leaves gaps between them, and those add up to a hundred megabytes.
class Store {
public:
    explicit Store(size_t block) : spare_(std::make_shared<Spare>()), block_(block) {}
    ~Store();
    uint8_t* room(size_t most);  // where the next piece goes
    Shared keep(size_t size);    // so much of it has been written
    Store(const Store&) = delete;
private:
    struct Spare {               // blocks whose pieces have all gone. They are filled again before Windows is asked for more.
        std::mutex lock;
        std::vector<void*> blocks;
        size_t most = 3;
    };
    std::shared_ptr<Spare> spare_;
    std::shared_ptr<uint8_t> open_;  // the block that is being filled
    size_t block_, size_ = 0, used_ = 0;
};

class Handle {
public:
    Handle() = default;
    explicit Handle(HANDLE h) : h_(h) {}
    ~Handle() { reset(); }
    Handle(Handle&& other) noexcept : h_(std::exchange(other.h_, nullptr)) {}
    Handle& operator=(Handle&& other) noexcept {
        reset();
        h_ = std::exchange(other.h_, nullptr);
        return *this;
    }
    void reset(HANDLE h = nullptr) {
        if (h_ && h_ != INVALID_HANDLE_VALUE) CloseHandle(h_);
        h_ = h;
    }
    HANDLE get() const { return h_; }
    explicit operator bool() const { return h_ && h_ != INVALID_HANDLE_VALUE; }
private:
    HANDLE h_ = nullptr;
};
