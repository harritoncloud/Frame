#pragma once
#include "recording.h"
#include "settings.h"
#include <optional>

struct GameInfo {
    bool running = false;
    bool inFront = false;
    std::wstring name;
    HMONITOR monitor = nullptr;
    bool operator==(const GameInfo&) const = default;
};

struct EngineEvent {
    enum Kind { RecordingStarted, RecordingSaved, RecordingEmpty, ReplayStarted, ReplaySaved, ReplayEmpty, ScreenshotSaved, Problem } kind;
    std::wstring path;
    int64_t milliseconds = 0;
    uint64_t size = 0;
    std::string reason;
    DWORD error = 0;
};

struct EngineStatus {
    bool recording = false;
    Ticks recordingSince = 0;     // 0 while the first picture is on its way
    uint64_t recordingBytes = 0;
    enum Replay { Off, Starting, Running, Failed } replay = Off;
    double replaySeconds = 0;     // how much is in memory
    uint64_t replayBytes = 0;
    int width = 0, height = 0, megabits = 0;
    double fps = 0;
    bool microphone = false;      // a session listens to it right now
};

// Decides when to capture and what happens to the result. All work runs on threads of its own,
// so the interface never waits for the graphics card or the disk.
class Engine {
public:
    // Both are told from other threads: what has happened, and when the monitor shows a new picture.
    explicit Engine(std::function<void(const EngineEvent&)> notify, std::function<void(const ScreenNews&)> screen = {});
    ~Engine();
    void configure(const Settings& settings);
    void setGame(const GameInfo& game);   // files and folders are named after it
    void watchScreen(HMONITOR monitor) { watched_ = monitor; }  // tells of new pictures without a recording, too; null: no need
    void toggleRecording();
    void saveReplay();
    void screenshot();
    std::optional<Picture> still(HMONITOR monitor);  // what it shows at this moment, without the pointer. Waits for it
    void keep(Picture&& picture, const std::wstring& path = {});  // as a file. Without a path it goes to the screenshots
    void suspend(bool asleep);
    void displayChanged();
    EngineStatus status();
    // Ends a recording properly and stops everything.
    void shutdown();

private:
    void post(std::function<void()> task);
    void work(std::function<void()> task);
    void run();
    void runFiles();
    void update();
    void openSession();
    void closeSession();
    void startRecording(Ticks from);
    void stopRecording(Ticks at, bool wait);
    HMONITOR target() const;
    void lookForMonitor();
    std::wstring newFile(const wchar_t* extension, bool replay = false) const;
    void store(const Picture& picture, const std::wstring& path);
    void tell(EngineEvent::Kind kind, std::string reason = {}, DWORD error = 0);

    std::function<void(const EngineEvent&)> notify_;
    std::function<void(const ScreenNews&)> screen_;
    std::atomic<HMONITOR> watched_ = nullptr;
    std::atomic<int> shots_ = 0;          // screenshots that are being taken without a session
    // Control thread only.
    Settings settings_;
    GameInfo game_;
    std::unique_ptr<Session> session_;
    std::unique_ptr<ScreenWatch> watch_;
    VideoConfig sessionVideo_;
    HMONITOR wantedMonitor_ = nullptr;  // null: stay where we are
    bool sessionSeparate_ = false;
    bool asleep_ = false, replayFailed_ = false, announced_ = true, configured_ = false;
    Ticks retryAt_ = 0, gameEnded_ = 0, savedAt_ = 0;
    int failures_ = 0;

    std::mutex sinks_;
    std::shared_ptr<Recording> recording_;
    std::shared_ptr<Replay> replay_;

    std::mutex statusLock_;
    EngineStatus status_;

    std::mutex taskLock_, fileLock_;
    std::condition_variable taskNews_, fileNews_;
    std::deque<std::function<void()>> tasks_, files_;
    bool stop_ = false, stopFiles_ = false;
    std::thread control_, filesThread_;
};

Picture onWhite(Picture picture);                         // nothing of it is transparent any more
Bytes packPicture(const Picture& picture, bool jpeg);     // as a file in memory. A JPEG cannot be transparent
bool savePicture(const Picture& picture, const std::wstring& path, bool jpeg);
