#include "engine.h"
#include <wincodec.h>

Picture onWhite(Picture picture) {
    if (std::exchange(picture.clear, false))
        for (auto& p : picture.pixels) p += (255 - (p >> 24)) * 0x010101u;  // no colour is larger than the solidity, so nothing runs over
    return picture;
}

Bytes packPicture(const Picture& picture, bool jpeg) {
    if (jpeg && picture.clear) return packPicture(onWhite(picture), true);
    ComPtr<IWICImagingFactory> factory;
    check(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory)), "image support");
    ComPtr<IWICBitmap> bitmap;
    check(factory->CreateBitmapFromMemory(picture.width, picture.height, picture.clear ? GUID_WICPixelFormat32bppPBGRA : GUID_WICPixelFormat32bppBGR, picture.width * 4, UINT(picture.pixels.size() * 4),
                                          (BYTE*)picture.pixels.data(), &bitmap), "image");
    ComPtr<IWICFormatConverter> plain;
    check(factory->CreateFormatConverter(&plain), "image");
    check(plain->Initialize(bitmap.Get(), picture.clear ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom), "image");
    ComPtr<IStream> stream;
    check(CreateStreamOnHGlobal(nullptr, TRUE, &stream), "image file");
    ComPtr<IWICBitmapEncoder> encoder;
    check(factory->CreateEncoder(jpeg ? GUID_ContainerFormatJpeg : GUID_ContainerFormatPng, nullptr, &encoder), "image encoder");
    check(encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache), "image encoder");
    ComPtr<IWICBitmapFrameEncode> frame;
    ComPtr<IPropertyBag2> options;
    check(encoder->CreateNewFrame(&frame, &options), "image encoder");
    if (jpeg) {
        PROPBAG2 name{};
        name.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
        VARIANT value{};
        value.vt = VT_R4;
        value.fltVal = 0.95f;
        options->Write(1, &name, &value);
    }
    check(frame->Initialize(options.Get()), "image encoder");
    check(frame->WriteSource(plain.Get(), nullptr), "image encoder");
    check(frame->Commit(), "image file");
    check(encoder->Commit(), "image file");
    STATSTG size{};
    ULONG read = 0;
    check(stream->Stat(&size, STATFLAG_NONAME), "image file");
    check(stream->Seek({}, STREAM_SEEK_SET, nullptr), "image file");
    Bytes bytes(size.cbSize.LowPart);
    check(stream->Read(bytes.data(), (ULONG)bytes.size(), &read), "image file");
    return bytes;
}

bool savePicture(const Picture& picture, const std::wstring& path, bool jpeg) {
    try {
        const Bytes bytes = packPicture(picture, jpeg);
        Handle file(CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr));
        DWORD written = 0;
        if (!file || !WriteFile(file.get(), bytes.data(), (DWORD)bytes.size(), &written, nullptr) || written != bytes.size()) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "image file"};
        return true;
    } catch (const Failure& f) {
        logLine("screenshot: %s %08lx", f.what.c_str(), f.code);
        DeleteFileW(path.c_str());
        return false;
    }
}

Engine::Engine(std::function<void(const EngineEvent&)> notify, std::function<void(const ScreenNews&)> screen) : notify_(std::move(notify)), screen_(std::move(screen)) {
    control_ = std::thread([this] { run(); });
    filesThread_ = std::thread([this] { runFiles(); });
}

Engine::~Engine() { shutdown(); }

void Engine::post(std::function<void()> task) {
    std::lock_guard guard(taskLock_);
    tasks_.push_back(std::move(task));
    taskNews_.notify_one();
}

void Engine::work(std::function<void()> task) {
    std::lock_guard guard(fileLock_);
    files_.push_back(std::move(task));
    fileNews_.notify_one();
}

void Engine::shutdown() {
    if (!control_.joinable()) return;
    post([this] {
        stopRecording(now(), true);
        closeSession();
        watch_.reset();
        std::lock_guard guard(taskLock_);
        stop_ = true;
    });
    control_.join();
    recording_.reset();  // its thread still reports to this object
    {
        std::lock_guard guard(fileLock_);
        stopFiles_ = true;
        fileNews_.notify_one();
    }
    filesThread_.join();
}

void Engine::run() {
    ComThread com;
    SetThreadDescription(GetCurrentThread(), L"Frame engine");
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock guard(taskLock_);
            taskNews_.wait_for(guard, std::chrono::milliseconds(250), [&] { return !tasks_.empty(); });
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
        }
        if (task) task();
        {
            std::lock_guard guard(taskLock_);
            if (stop_) return;
            if (!tasks_.empty()) continue;
        }
        update();
    }
}

void Engine::runFiles() {
    ComThread com;
    SetThreadDescription(GetCurrentThread(), L"Frame files");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock guard(fileLock_);
            fileNews_.wait(guard, [&] { return stopFiles_ || !files_.empty(); });
            if (files_.empty()) return;
            task = std::move(files_.front());
            files_.pop_front();
        }
        task();
    }
}

void Engine::tell(EngineEvent::Kind kind, std::string reason, DWORD error) {
    EngineEvent event{kind};
    event.reason = std::move(reason);
    event.error = error;
    notify_(event);
}

void Engine::configure(const Settings& settings) {
    post([this, settings] {
        // Told when somebody switches it on, not with every start of the computer.
        if (configured_ && settings.replay && !settings_.replay) announced_ = false;
        configured_ = true;
        settings_ = settings;
        replayFailed_ = false;
        failures_ = 0;
        retryAt_ = 0;
        if (session_) session_->applySound(settings.sound());
        std::shared_ptr<Replay> replay;
        {
            std::lock_guard guard(sinks_);
            replay = replay_;
        }
        if (replay) replay->setSeconds(settings.replaySeconds);
        lookForMonitor();
    });
}

void Engine::displayChanged() {
    post([this] { lookForMonitor(); });
}

// Listing monitors takes a few milliseconds, so it happens only when something has changed.
void Engine::lookForMonitor() {
    wantedMonitor_ = settings_.monitor > 0 ? target() : game_.running ? game_.monitor : nullptr;
}

void Engine::setGame(const GameInfo& game) {
    post([this, game] {
        if (game_.running && !game.running) gameEnded_ = now();
        bool moved = game_.monitor != game.monitor || game_.running != game.running;
        game_ = game;
        if (moved) lookForMonitor();
    });
}

void Engine::toggleRecording() {
    // The moment of the key press counts, not the one at which its turn comes.
    post([this, at = now()] {
        if (recording_) stopRecording(at, false);
        else startRecording(at);
    });
}

void Engine::suspend(bool asleep) {
    post([this, asleep] {
        asleep_ = asleep;
        if (!asleep) return;
        stopRecording(now(), true);
        closeSession();
    });
}

HMONITOR Engine::target() const {
    auto monitors = listMonitors();
    if (settings_.monitor > 0 && settings_.monitor <= (int)monitors.size()) return monitors[settings_.monitor - 1].handle;
    if (game_.running && game_.monitor) return game_.monitor;
    HWND front = GetForegroundWindow();
    return front ? MonitorFromWindow(front, MONITOR_DEFAULTTOPRIMARY) : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

std::wstring Engine::newFile(const wchar_t* extension, bool replay) const {
    // A replay that is saved right after the end of a game still shows the game.
    const bool game = game_.running || (replay && gameEnded_ && now() - gameEnded_ < settings_.replaySeconds * kSecond);
    std::wstring name = game ? game_.name : std::wstring(L"Desktop"), clean;
    for (wchar_t c : name) if (c >= 32 && !wcschr(L"<>:\"/\\|?*", c)) clean += c;
    while (!clean.empty() && (clean.back() == L' ' || clean.back() == L'.')) clean.pop_back();
    if (clean.empty()) clean = L"Frame";
    if (clean.size() > 80) clean.resize(80);
    const std::wstring folder = settings_.clipFolder() + L"\\" + clean;
    if (!makeFolder(folder)) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "cannot create the folder for clips"};
    SYSTEMTIME t;
    GetLocalTime(&t);
    std::wstring stem = folder + L"\\" + clean + textf(L" %04d-%02d-%02d %02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    std::wstring path = stem + extension;
    for (int n = 2; GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES; n++) path = stem + textf(L" (%d)", n) + extension;
    return path;
}

void Engine::openSession() {
    Session::Listener listener;
    listener.video = [this](const VideoPacket& packet) {
        std::lock_guard guard(sinks_);
        if (replay_) replay_->video(packet);
        if (recording_) recording_->video(packet);
    };
    listener.sound = [this](int track, const SoundPacket& packet, Ticks time) {
        std::lock_guard guard(sinks_);
        if (replay_) replay_->sound(track, packet, time);
        if (recording_) recording_->sound(track, packet, time);
    };
    listener.failed = [this](const std::string& reason) {
        post([this, reason] {
            if (!session_) return;
            if (recording_) stopRecording(now(), true);
            closeSession();
            failures_++;
            retryAt_ = now() + std::min(failures_, 10) * 2 * kSecond;
            if (failures_ == 1) tell(EngineEvent::Problem, reason);
        });
    };
    listener.screen = screen_;
    {
        std::lock_guard guard(sinks_);
        replay_.reset();  // it belongs to the clock of the previous session
    }
    watch_.reset();  // Windows hands a monitor to one capture of a program at a time
    sessionVideo_ = settings_.video();
    sessionSeparate_ = settings_.separateTracks;
    session_ = std::make_unique<Session>(target(), sessionVideo_, settings_.sound(), listener);
}

void Engine::closeSession() {
    session_.reset();
}

void Engine::startRecording(Ticks from) {
    try {
        if (session_) session_->setSparing(false);
        std::wstring path = newFile(L".mp4");
        if (!session_) openSession();
        auto tracks = session_->audio();
        if (!settings_.microphone && tracks.size() > 1) tracks.resize(1);
        auto recording = std::make_shared<Recording>(path, session_->video(), tracks, from, [this](const Recording::Result& result) {
            post([this, result] {
                std::shared_ptr<Recording> ended;
                {
                    std::lock_guard guard(sinks_);
                    ended.swap(recording_);
                }
                if (!ended) return;
                EngineEvent event{result.milliseconds ? EngineEvent::RecordingSaved : EngineEvent::RecordingEmpty, result.path, result.milliseconds, result.size, {}, result.error};
                notify_(event);
            });
        });
        {
            std::lock_guard guard(sinks_);
            recording_ = recording;
        }
        session_->setActive(true);
        session_->requestKey(from);
        tell(EngineEvent::RecordingStarted);
    } catch (const Failure& f) {
        logLine("recording did not start: %s %08lx", f.what.c_str(), f.code);
        if (session_ && !replay_) closeSession();
        tell(EngineEvent::Problem, f.what, f.code);
    }
}

void Engine::stopRecording(Ticks at, bool wait) {
    std::shared_ptr<Recording> recording;
    {
        std::lock_guard guard(sinks_);
        recording = recording_;
    }
    if (!recording) return;
    recording->stop(at);
    if (!wait) return;
    for (Ticks end = now() + 3 * kSecond; now() < end && !recording->finished();) Sleep(10);
    recording->sourceEnded();
    for (Ticks end = now() + 10 * kSecond; now() < end && !recording->finished();) Sleep(10);
}

void Engine::saveReplay() {
    post([this, until = now()] {
        if (until - savedAt_ < kSecond) return;  // a key hit twice does not make two clips
        savedAt_ = until;
        std::shared_ptr<Replay> replay;
        {
            std::lock_guard guard(sinks_);
            replay = replay_;
        }
        if (!replay || replay->seconds() < 0.3) {
            tell(EngineEvent::ReplayEmpty, settings_.replay ? "early" : "off");
            return;
        }
        try {
            std::wstring path = newFile(L".mp4", true);
            bool live = session_ != nullptr;
            work([this, replay, path, until, live] {
                // The sound of this moment is still on its way through the mixer.
                for (const Ticks end = now() + 600 * kMs; live && now() < end && !replay->reached(until);) Sleep(10);
                Clip clip = replay->collect(until);
                uint64_t size = 0;
                DWORD error = 0;
                bool ok = !clip.frames.empty() && writeClip(path, clip, &size, &error);
                int64_t ms = clip.shownVideo * 1000 / clip.video.rate;
                logLine("replay: %lld ms, %llu bytes, error %lu", ms, size, error);
                if (!ok) DeleteFileW(path.c_str());
                EngineEvent event{ok ? EngineEvent::ReplaySaved : EngineEvent::Problem, path, ms, size, ok ? "" : "the replay was not saved", error};
                notify_(event);
            });
        } catch (const Failure& f) { tell(EngineEvent::Problem, f.what, f.code); }
    });
}

void Engine::store(const Picture& picture, const std::wstring& path) {
    const std::wstring kind = path.substr(std::min(path.size(), path.find_last_of(L'.')));
    if (savePicture(picture, path, !_wcsicmp(kind.c_str(), L".jpg") || !_wcsicmp(kind.c_str(), L".jpeg"))) notify_({EngineEvent::ScreenshotSaved, path});
    else tell(EngineEvent::Problem, "the screenshot was not saved");
}

void Engine::keep(Picture&& picture, const std::wstring& path) {
    post([this, path, kept = std::make_shared<Picture>(std::move(picture))] {
        try {
            const std::wstring file = !path.empty() ? path : newFile(settings_.shotFormat == 1 && !kept->clear ? L".jpg" : L".png");
            work([this, file, kept] { store(*kept, file); });
        } catch (const Failure& f) { tell(EngineEvent::Problem, f.what, f.code); }
    });
}

std::optional<Picture> Engine::still(HMONITOR monitor) {
    struct Answer {
        std::mutex lock;
        std::condition_variable news;
        bool there = false, late = false;    // late: nobody waits for it any more
        std::optional<Picture> picture;      // none: no session has the monitor, so it can be looked at right here
    };
    auto answer = std::make_shared<Answer>();
    post([this, monitor, answer] {
        auto give = [answer](std::optional<Picture> picture) {
            answer->picture = std::move(picture);
            answer->there = true;
            answer->news.notify_one();
        };
        if (session_ && session_->monitor() == monitor) return session_->snapshot([answer, give](Picture&& picture) {
            std::lock_guard guard(answer->lock);
            give(std::move(picture));
        }, false);
        std::lock_guard guard(answer->lock);
        if (answer->late) return;
        watch_.reset();
        shots_++;
        give({});
    });
    std::unique_lock guard(answer->lock);
    if (!answer->news.wait_for(guard, std::chrono::seconds(1), [&] { return answer->there; })) return answer->late = true, std::nullopt;
    if (answer->picture) return std::move(answer->picture);
    std::optional<Picture> picture;
    try {
        picture = captureOnce(monitor, false);
    } catch (const Failure& f) { logLine("no picture of the screen: %s %08lx", f.what.c_str(), f.code); }
    shots_--;
    return picture;
}

void Engine::screenshot() {
    post([this] {
        try {
            const std::wstring path = newFile(settings_.shotFormat == 1 ? L".jpg" : L".png");
            HMONITOR monitor = target();
            if (session_ && session_->monitor() == monitor) {
                session_->snapshot([this, path](Picture&& picture) {
                    work([this, path, kept = std::make_shared<Picture>(std::move(picture))] { store(*kept, path); });
                });
                return;
            }
            bool pointer = settings_.pointer;
            watch_.reset();
            shots_++;
            work([this, path, monitor, pointer] {
                try {
                    Picture picture = captureOnce(monitor, pointer);
                    shots_--;
                    store(picture, path);
                } catch (const Failure& f) {
                    shots_--;
                    tell(EngineEvent::Problem, f.what, f.code);
                }
            });
        } catch (const Failure& f) { tell(EngineEvent::Problem, f.what, f.code); }
    });
}

// Brings what is running in line with the settings.
void Engine::update() {
    const bool armed = settings_.replay && !asleep_;
    bool changed = session_ && (!(sessionVideo_ == settings_.video()) || sessionSeparate_ != settings_.separateTracks ||
                                (armed && wantedMonitor_ && session_->monitor() != wantedMonitor_));
    if (changed && !recording_) {
        logLine("settings or monitor changed, starting over");
        closeSession();
        std::lock_guard guard(sinks_);
        replay_.reset();
    }
    if (session_ && !armed && !recording_) closeSession();
    {
        std::lock_guard guard(sinks_);
        if (replay_ && !settings_.replay) replay_.reset();
    }
    if (armed && !session_ && now() >= retryAt_) {
        try {
            openSession();
        } catch (const Failure& f) {
            logLine("replay did not start: %s %08lx", f.what.c_str(), f.code);
            failures_++;
            retryAt_ = now() + std::min(failures_, 10) * 3 * kSecond;
            if (failures_ == 1) tell(EngineEvent::Problem, f.what, f.code);
            replayFailed_ = true;
        }
    }
    if (session_) {
        std::shared_ptr<Replay> replay;
        {
            std::lock_guard guard(sinks_);
            if (armed && !replay_) replay_ = std::make_shared<Replay>(session_->video(), session_->audio(), session_->interval(), settings_.replaySeconds);
            replay = replay_;
        }
        bool was = false;
        {
            std::lock_guard guard(statusLock_);
            was = status_.replay == EngineStatus::Running;
        }
        if (replay && armed) {
            const Ticks from = now();
            replay->resume(from);
            if (!was) session_->requestKey(from);
            replayFailed_ = false;
            if (!announced_) {
                announced_ = true;
                tell(EngineEvent::ReplayStarted);
            }
        } else if (replay) replay->pause(now());
        session_->watch(watched_ != nullptr);
        session_->setSparing(!recording_ && !game_.inFront);  // a game in the background is none that anybody plays
        session_->setSharp(settings_.sharpColors);
        session_->setActive(recording_ || armed);
    }
    HMONITOR watched = session_ || asleep_ || shots_ ? nullptr : watched_.load();
    if (watch_ && watch_->monitor() != watched) watch_.reset();
    if (watched && !watch_) watch_ = std::make_unique<ScreenWatch>(watched, screen_);

    EngineStatus s;
    {
        std::lock_guard guard(sinks_);
        if (recording_) {
            s.recording = true;
            s.recordingSince = recording_->startedAt();
            s.recordingBytes = recording_->size();
        }
        if (replay_) {
            s.replaySeconds = replay_->seconds();
            s.replayBytes = replay_->bytes();
        }
    }
    s.replay = !settings_.replay ? EngineStatus::Off : session_ && armed ? EngineStatus::Running : replayFailed_ ? EngineStatus::Failed : EngineStatus::Starting;
    if (session_) {
        s.width = session_->video().width;
        s.height = session_->video().height;
        s.megabits = session_->megabits();
        s.fps = session_->fps();
        s.microphone = settings_.microphone;
    }
    std::lock_guard guard(statusLock_);
    status_ = s;
}

EngineStatus Engine::status() {
    std::lock_guard guard(statusLock_);
    return status_;
}
