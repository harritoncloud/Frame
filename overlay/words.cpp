#include "words.h"

std::wstring sizeText(uint64_t bytes) {
    double mb = bytes / 1048576.0;
    if (mb < 0.95) return textf(L"%.0f KB", std::max(1.0, bytes / 1024.0));
    if (mb < 1000) return textf(mb < 10 ? L"%.1f MB" : L"%.0f MB", mb);
    return textf(mb < 102'400 ? L"%.1f GB" : L"%.0f GB", mb / 1024);
}

std::wstring lengthText(int64_t ms) {
    int64_t s = ms / 1000;
    return s >= 3600 ? textf(L"%lld:%02lld:%02lld", s / 3600, s / 60 % 60, s % 60) : textf(L"%lld:%02lld", s / 60, s % 60);
}

std::wstring spanText(int s) {
    if (s < 60) return textf(L"%d s", s);
    if (s % 60) return textf(L"%d:%02d", s / 60, s % 60);
    return textf(L"%d min", s / 60);
}

namespace {

struct Date {
    SYSTEMTIME t{}, today{};
    int64_t ago = 0;  // in days
    explicit Date(uint64_t fileTime) {
        FILETIME file{DWORD(fileTime), DWORD(fileTime >> 32)};
        SYSTEMTIME utc;
        FileTimeToSystemTime(&file, &utc);
        SystemTimeToTzSpecificLocalTime(nullptr, &utc, &t);
        GetLocalTime(&today);
        ago = day(today) - day(t);
    }
    static int64_t day(SYSTEMTIME d) {
        FILETIME f;
        d.wHour = d.wMinute = d.wSecond = d.wMilliseconds = 0;
        SystemTimeToFileTime(&d, &f);
        return int64_t((uint64_t(f.dwHighDateTime) << 32 | f.dwLowDateTime) / 864'000'000'000ull);
    }
    const wchar_t* month() const {
        static const wchar_t* names[] = {L"January", L"February", L"March", L"April", L"May", L"June", L"July", L"August", L"September", L"October", L"November", L"December"};
        return names[std::clamp<int>(t.wMonth, 1, 12) - 1];
    }
    std::wstring clock() const { return textf(L"%02d:%02d", t.wHour, t.wMinute); }
};

}  // namespace

std::wstring dateText(uint64_t fileTime) {
    const Date d(fileTime);
    if (d.ago == 0) return L"Today, " + d.clock();
    if (d.ago == 1) return L"Yesterday, " + d.clock();
    std::wstring date = textf(L"%s %d", d.month(), d.t.wDay);
    if (d.t.wYear != d.today.wYear) date += textf(L" %d", d.t.wYear);
    return date + L", " + d.clock();
}

std::wstring shortDate(uint64_t fileTime) {
    const Date d(fileTime);
    if (d.ago == 0) return d.clock();
    return d.t.wYear == d.today.wYear ? textf(L"%.3s %d", d.month(), d.t.wDay) : std::to_wstring(d.t.wYear);
}

std::wstring explain(const std::string& reason, DWORD error) {
    if (error == ERROR_DISK_FULL || error == (DWORD)HRESULT_FROM_WIN32(ERROR_DISK_FULL)) return L"The disk is full";
    static const struct { const char* reason; const wchar_t* text; } known[] = {
        {"the monitor is not connected to an NVIDIA card", L"The monitor is not connected to an NVIDIA card"},
        {"the monitor is not connected", L"The monitor is not connected"},
        {"the graphics driver restarted", L"The graphics driver restarted"},
        {"this card cannot encode the chosen format", L"The graphics card does not support this codec"},
        {"this card cannot encode such a large picture", L"The picture is too large for this codec, try HEVC"},
        {"the screenshot was not saved", L"The file could not be written"},
        {"the replay was not saved", L"The file could not be written"},
        {"the screen gave no picture", L"The screen gave no picture"},
        {"screen capture", L"Windows does not allow screen capture right now"},
        {"Windows does not allow capturing this monitor", L"Windows does not allow capturing this monitor"},
        {"the encoder stopped", L"The encoder stopped"},
        {"the NVIDIA encoder does not start", L"The NVIDIA encoder does not start"},
        {"NVENC session", L"Other programs use the NVIDIA encoder"},
        {"the NVIDIA driver is too old", L"The NVIDIA driver is too old"},
        {"no NVIDIA encoder on this computer", L"There is no NVIDIA encoder on this computer"},
        {"cannot create the folder for clips", L"The folder for clips cannot be created"},
        {"cannot create the file", L"The file cannot be created"},
    };
    for (auto& k : known) if (!reason.compare(0, strlen(k.reason), k.reason)) return k.text;
    return error ? textf(L"Error %08lX", error) : std::wstring(L"See the log");
}

Message describe(const EngineEvent& e) {
    auto figures = [&] { return lengthText(e.milliseconds) + L"  ·  " + sizeText(e.size); };
    switch (e.kind) {
        case EngineEvent::RecordingStarted: return {Message::Recording, L"Recording", {}, {}, Message::OfRecording};
        case EngineEvent::RecordingSaved:
            if (e.error) return {Message::Warning, L"Recording stopped", explain(e.reason, e.error), e.path};
            return {Message::Done, L"Recording saved", figures(), e.path, Message::OfRecording};
        case EngineEvent::RecordingEmpty: return {Message::Warning, L"Nothing was recorded", e.error ? explain(e.reason, e.error) : std::wstring()};
        case EngineEvent::ReplayStarted: return {Message::Replay, L"Instant replay on", {}, {}, Message::OfReplay};
        case EngineEvent::ReplaySaved: return {Message::Replay, L"Replay saved", figures(), e.path, Message::OfReplay, true};
        case EngineEvent::ReplayEmpty: return {Message::Replay, e.reason == "early" ? L"Nothing to save yet" : L"Instant replay is off", {}, {}, Message::OfReplay};
        case EngineEvent::ScreenshotSaved: return {Message::Picture, L"Screenshot saved", {}, e.path, Message::OfShots};
        case EngineEvent::Problem: break;
    }
    return {Message::Warning, L"Something went wrong", explain(e.reason, e.error)};
}
