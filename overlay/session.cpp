#include "session.h"

// Measured on an RTX 4070 SUPER with its fastest preset, in 8K and in 4K: HEVC 52 and 184 pictures a second, AV1 46 and 173,
// H.264 144 in 4K. A fifth of that stays free, because a picture that finds no room is lost.
double mostPictures(Codec codec, int width, int height) {
    return std::floor((codec == Codec::H264 ? 955e6 : codec == Codec::HEVC ? 1350e6 : 1220e6) / (double(width) * height));
}

VideoShape shapeOf(const VideoConfig& video, int screenWidth, int screenHeight, double refresh) {
    const double wanted = video.height ? video.height : screenHeight, shape = double(screenWidth) / std::max(1, screenHeight);
    const double most = VideoEncoder::widest(video.codec), height = std::min({wanted, most, std::floor(most / shape + 0.5)});  // very wide monitors reach the limit earlier
    VideoShape s{int(std::lround(height * shape)) & ~1, int(height) & ~1, refresh};
    if (video.fps && video.fps <= refresh * 1.01) s.fps = video.fps;
    s.fps = std::min(s.fps, std::max(1.0, mostPictures(video.codec, s.width, s.height)));
    return s;
}

int suggestedMegabits(Codec codec, int width, int height, double fps) {
    // Twice the frames do not need twice the bits, because neighbours look more alike.
    double value = 13 * std::pow(width * double(height) / 1e6, 0.85) * std::pow(fps / 60, 0.6);
    value *= codec == Codec::H264 ? 1 : codec == Codec::HEVC ? 0.75 : 0.65;
    int step = value > 20 ? 5 : 1;
    return std::max(2, int(std::lround(value / step)) * step);
}

namespace {

// A picture on its way from the card.
struct Grab {
    int width = 0, height = 0;
    ComPtr<ID3D11Texture2D> copy;
};

Grab grab(Desktop& desktop, bool pointer) {
    Grab g{desktop.seenWidth(), desktop.seenHeight()};
    Converter converter(desktop.device(), g.width, g.height);
    converter.setSource(desktop.source());
    converter.setPointer(desktop.shape());
    auto texture = converter.toBgra(desktop.image(), pointer ? desktop.pointer() : nullptr);
    D3D11_TEXTURE2D_DESC desc;
    texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(desktop.device()->CreateTexture2D(&desc, nullptr, &g.copy), "screenshot texture");
    desktop.context()->CopyResource(g.copy.Get(), texture.Get());
    desktop.context()->Flush();
    return g;
}

// False if the card has not finished yet and waiting is not wanted.
bool fetch(ID3D11DeviceContext* context, const Grab& g, bool wait, Picture& picture) {
    D3D11_MAPPED_SUBRESOURCE map;
    HRESULT hr = context->Map(g.copy.Get(), 0, D3D11_MAP_READ, wait ? 0 : D3D11_MAP_FLAG_DO_NOT_WAIT, &map);
    if (hr == DXGI_ERROR_WAS_STILL_DRAWING) return false;
    check(hr, "screenshot");
    picture.width = g.width;
    picture.height = g.height;
    picture.pixels.resize(size_t(g.width) * g.height);
    for (int y = 0; y < g.height; y++)
        memcpy(&picture.pixels[size_t(y) * g.width], (const uint8_t*)map.pData + size_t(y) * map.RowPitch, size_t(g.width) * 4);
    context->Unmap(g.copy.Get(), 0);
    return true;
}

}  // namespace

bool codecSupported(Codec codec) {
    try {
        Desktop desktop(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
        return desktop.nvidia() && VideoEncoder::supports(desktop.device(), codec);
    } catch (const Failure&) { return false; }
}

Picture copyScreen(HMONITOR monitor, bool pointer) {
    MONITORINFO info{sizeof info};
    if (!GetMonitorInfoW(monitor, &info)) throw Failure{DXGI_ERROR_NOT_FOUND, "the monitor is not connected"};
    const RECT& r = info.rcMonitor;
    Picture picture{r.right - r.left, r.bottom - r.top, {}};
    BITMAPINFO format{{sizeof(BITMAPINFOHEADER), picture.width, -picture.height, 1, 32, BI_RGB}};
    void* bits = nullptr;
    HDC screen = GetDC(nullptr), copy = CreateCompatibleDC(screen);
    HBITMAP bitmap = CreateDIBSection(screen, &format, DIB_RGB_COLORS, &bits, nullptr, 0);
    bool good = false;
    if (copy && bitmap) {
        HGDIOBJ before = SelectObject(copy, bitmap);
        good = BitBlt(copy, 0, 0, picture.width, picture.height, screen, r.left, r.top, SRCCOPY | CAPTUREBLT);
        CURSORINFO cursor{sizeof cursor};
        ICONINFO shape{};
        if (good && pointer && GetCursorInfo(&cursor) && cursor.flags == CURSOR_SHOWING && GetIconInfo(cursor.hCursor, &shape)) {
            DrawIconEx(copy, cursor.ptScreenPos.x - r.left - (int)shape.xHotspot, cursor.ptScreenPos.y - r.top - (int)shape.yHotspot, cursor.hCursor, 0, 0, 0, nullptr, DI_NORMAL);
            DeleteObject(shape.hbmMask);
            if (shape.hbmColor) DeleteObject(shape.hbmColor);
        }
        GdiFlush();
        if (good) picture.pixels.assign((const uint32_t*)bits, (const uint32_t*)bits + size_t(picture.width) * picture.height);
        SelectObject(copy, before);
    }
    if (bitmap) DeleteObject(bitmap);
    if (copy) DeleteDC(copy);
    ReleaseDC(nullptr, screen);
    if (!good) throw Failure{E_FAIL, "the screen gave no picture"};
    return picture;
}

static Picture duplicateOnce(HMONITOR monitor, bool pointer) {
    Desktop desktop(monitor);
    if (!desktop.open()) throw Failure{desktop.problem(), "screen capture"};
    for (const Ticks end = now() + kSecond; now() < end;) {
        if (desktop.wait(100).lost && !desktop.open()) break;
        desktop.accept();
        if (!desktop.image()) {
            desktop.release();
            continue;
        }
        Picture picture;
        fetch(desktop.context(), grab(desktop, pointer), true, picture);
        return picture;
    }
    throw Failure{E_FAIL, "the screen gave no picture"};
}

Picture captureOnce(HMONITOR monitor, bool pointer) {
    try {
        return duplicateOnce(monitor, pointer);
    } catch (const Failure& f) {
        logLine("the screen is copied in the old way: %s %08lx", f.what.c_str(), f.code);
        return copyScreen(monitor, pointer);
    }
}

ScreenWatch::ScreenWatch(HMONITOR monitor, std::function<void(const ScreenNews&)> screen)
    : monitor_(monitor), screen_(std::move(screen)), stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)), thread_([this] { run(); }) {}

ScreenWatch::~ScreenWatch() {
    SetEvent(stop_.get());
    thread_.join();
}

void ScreenWatch::run() {
    SetThreadDescription(GetCurrentThread(), L"Frame screen watch");
    DWORD pause = 0;
    HRESULT last = S_OK;
    std::unique_ptr<Desktop> desktop;
    while (WaitForSingleObject(stop_.get(), pause) == WAIT_TIMEOUT) {
        pause = 0;
        HRESULT problem = S_OK;
        try {
            if (!desktop) desktop = std::make_unique<Desktop>(monitor_);
            if (!desktop->open()) problem = desktop->problem();
        } catch (const Failure& f) { problem = f.code; }
        if (FAILED(problem)) {
            // The lock screen, another resolution or a driver that starts again: all of that passes.
            if (problem != last) logLine("the screen is not watched: %08lx", problem);
            last = problem;
            desktop.reset();
            pause = 1000;
            continue;
        }
        last = S_OK;
        auto news = desktop->wait(100);
        if (news.lost) continue;
        screen_(desktop->news(news));
        desktop->skip();
        if (news.pointer) pause = 3;  // a fast mouse reports a thousand moves a second
    }
}

Session::Session(HMONITOR monitor, const VideoConfig& video, const SoundConfig& sound, Listener listener)
    : monitor_(monitor), listener_(std::move(listener)), drawPointer_(video.pointer), wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    desktop_ = std::make_unique<Desktop>(monitor);
    if (!desktop_->nvidia()) throw Failure{DXGI_ERROR_UNSUPPORTED, "the monitor is not connected to an NVIDIA card"};
    const double refresh = desktop_->refresh();
    const auto [w, h, fps] = shapeOf(video, desktop_->seenWidth(), desktop_->seenHeight(), refresh);
    frame_ = 1000;
    rate_ = (uint32_t)std::lround(fps * frame_);
    interval_ = double(kSecond) * frame_ / rate_;
    megabits_ = video.megabits ? video.megabits : suggestedMegabits(video.codec, w, h, fps);

    VideoEncoder::Config config;
    config.codec = video.codec;
    config.width = w;
    config.height = h;
    config.rate = rate_;
    config.frame = frame_;
    config.bitrate = (uint32_t)megabits_ * 1'000'000u;
    config.mode = video.mode;
    // A game may keep the card busy, so half of what the encoder can do is the limit for the better preset.
    config.preset = w * double(h) * fps > 600e6 ? 2 : 4;
    config.apart = true;
    converter_ = std::make_unique<Converter>(desktop_->device(), w, h);
    encoder_ = std::make_unique<VideoEncoder>(desktop_->device(), config, [this](EncodedFrame&& f) {
        VideoPacket packet{std::move(f.data), f.index, f.key, momentOf(f.index)};
        listener_.video(packet);
    });
    origin_ = now();
    sound_ = std::make_unique<SoundRecorder>(origin_, sound, [this](int track, SoundPacket&& packet) {
        listener_.sound(track, packet, packetTime(origin_, packet.number));
    });
    static const char *names[] = {"H.264", "HEVC", "AV1"}, *modes[] = {"CBR", "VBR", "ABR"};
    logLine("session: %dx%d at %.3f fps, %s, %s %d Mbit/s, monitor %.3f Hz", w, h, fps, names[(int)video.codec], modes[(int)video.mode], megabits_, refresh);
    thread_ = std::thread([this] { capture(); });
}

Session::~Session() {
    stop_ = true;
    SetEvent(wake_.get());
    if (thread_.joinable()) thread_.join();
    const size_t deepest = encoder_->deepest();
    encoder_.reset();
    sound_.reset();
    auto s = statistics();
    logLine("session ended: %lld screen images, %lld frames, %lld skipped (%lld stalled), %lld repeated, %lld of %lld new with a game or a recording, where Windows left out %lld images, screen delay %.2f ms, longest wait %.1f ms, off the beat %.0f %%, up to %zu pictures in the encoder",
            s.images, s.frames, s.skipped, s.stalled, s.repeated, s.fresh, s.live, s.left, s.delay, s.lateness, s.wander * 100, deepest);
}

void Session::setActive(bool active) {
    if (active_.exchange(active) == active) return;
    if (active) requestKey(now());
    SetEvent(wake_.get());
}

// Pictures leave a few milliseconds after their moment. The next one to leave may belong to a moment
// before the wish, and whoever starts at that moment would throw it away.
void Session::requestKey(Ticks from) {
    Ticks waiting = keyFrom_;
    while (!keyFrom_.compare_exchange_weak(waiting, waiting == INT64_MAX ? from : std::max(waiting, from))) {}
}

void Session::snapshot(std::function<void(Picture&&)> done, bool pointer) {
    std::lock_guard guard(snapshotLock_);
    snapshot_ = {std::move(done), pointer};
}

Session::Statistics Session::statistics() {
    std::lock_guard guard(statisticsLock_);
    return stats_;
}

// Draws for the encoder what the monitor shows. The card begins with it at once, because Windows waits for its picture.
void Session::draw() {
    ID3D11ShaderResourceView* image = desktop_->image();
    VideoEncoder::Input* to = taken_ ? encoder_->input() : picture_;
    if (!image || !to) {
        if (!missed_) missed_ = now();
        return;
    }
    missed_ = 0;
    if (!(applied_ == desktop_->source())) converter_->setSource(applied_ = desktop_->source());
    if (appliedShape_ != desktop_->shapeVersion()) {
        converter_->setPointer(desktop_->shape());
        appliedShape_ = desktop_->shapeVersion();
    }
    converter_->toNv12(image, drawPointer_ ? desktop_->pointer() : nullptr, to->luma.Get(), to->chroma.Get(), sharp_);
    encoder_->complete(to);
    picture_ = to;
    taken_ = false;
}

// This moment looks like the picture that is there now. send() then hands it to the encoder.
void Session::take(double due) {
    int64_t index = std::llround((due - origin_) / interval_);
    if (index <= last_) return;  // the monitor runs a little faster than its stated rate
    {
        std::lock_guard guard(statisticsLock_);
        stats_.repeated += taken_;
        if (!sparing_) stats_.live++, stats_.fresh += !taken_;
    }
    moments_.push_back({picture_, index, due, !taken_});
    taken_ = true;
    last_ = index;
}

void Session::send() {
    const int64_t second = (rate_ + frame_ / 2) / frame_;
    for (auto& m : moments_) {
        Ticks wanted = keyFrom_;
        const bool asked = momentOf(m.index) >= wanted && keyFrom_.compare_exchange_strong(wanted, INT64_MAX);
        // The encoder makes one every second by itself, but it does not count moments that were skipped.
        const bool key = asked || m.index >= key_ + second;
        const bool sent = encoder_->submit(m.picture, m.index, key);
        if (sent && key) key_ = m.index;
        if (!sent && asked) requestKey(wanted);
        std::lock_guard guard(statisticsLock_);
        if (sent) {
            stats_.frames++;
            if (m.fresh) stats_.lateness = std::max(stats_.lateness, double(now() - m.due) / kMs);
        } else stats_.skipped++;
    }
    moments_.clear();
}

// There are two ways to look at the monitor. The thrifty one is for the desktop: the thread sleeps and looks once for
// every moment of the output, just when the right image is there. That is one piece of work for an output frame, and none
// for images and moves of the mouse in between.
// The other way is to wait for whatever happens. It is for somebody who wants to be told of every image, and for a
// screen on which nothing moves. Then several moments are dealt with at once. Above all it is for games and recordings:
// a game leaves the card little time, and what is drawn here has to be finished before the next image, or Windows leaves
// that one out. Whoever begins only halfway between two images loses every second one. In CS2 that made 72 different
// pictures a second instead of 120. For the same reason the encoder has a device of its own: as long as it shared this
// one, every drawing had to wait for the pictures it was still busy with, and with the card full 40 of 120 were new.
void Session::capture() {
    ComThread com;
    ThreadBoost boost(L"Capture", L"Frame screen capture");
    Alarm alarm;
    // To somebody who waits, an image is known to be the right one for a moment once a newer image has arrived,
    // or once this much time has passed without one.
    constexpr Ticks kPatience = 5 * kMs;
    constexpr int kQuiet = 12;
    const double beat = kSecond / desktop_->refresh();
    const bool locked = std::fabs(interval_ - beat) < beat * 0.01;
    double due = 0;                  // the next moment of the output
    bool clock = false;              // whether that is known
    int quiet = 0;                   // so many moments without any news
    Ticks shown = 0;                 // when the newest image came
    double wander = 1;
    Ticks nextOpen = 0, lostSince = 0, told = 0, wantedAt = 0;
    Grab shot;                       // a screenshot that is being fetched
    Wish wanted;
    std::function<void(Picture&&)> shotDone;
    auto step = [&] {
        take(due);
        due += interval_;
    };
    try {
        while (!stop_) {
            if (!active_) {
                desktop_->close();
                clock = false;
                picture_ = nullptr;
                taken_ = true;
                WaitForSingleObject(wake_.get(), INFINITE);
                continue;
            }
            Ticks t = now();
            if (!desktop_->isOpen() && t >= nextOpen) {
                if (desktop_->open()) {
                    if (lostSince) logLine("screen capture is back after %lld ms", (t - lostSince) / kMs);
                    lostSince = 0;
                } else {
                    if (!lostSince) {
                        lostSince = t;
                        logLine("screen capture is unavailable: %08lx", desktop_->problem());
                    }
                    if (desktop_->problem() == DXGI_ERROR_NOT_FOUND && t - lostSince > 5 * kSecond) throw Failure{DXGI_ERROR_NOT_FOUND, "the monitor is not connected"};
                    if (desktop_->problem() == DXGI_ERROR_DEVICE_REMOVED || desktop_->problem() == DXGI_ERROR_DEVICE_RESET) throw Failure{desktop_->problem(), "the graphics driver restarted"};
                    if (desktop_->problem() == DXGI_ERROR_UNSUPPORTED && !picture_) throw Failure{desktop_->problem(), "Windows does not allow capturing this monitor"};
                    nextOpen = t + 100 * kMs;
                }
            }
            const bool every = everyImage_ && listener_.screen, open = desktop_->isOpen();
            const bool eager = !sparing_ && t - shown < 100 * kMs;  // somebody plays or records, and images keep coming
            const bool follow = every || eager || !clock || quiet >= kQuiet;
            Desktop::Arrival news;
            if (!open) Sleep(sparing_ ? 20 : 5);  // the lock screen can stay for hours
            else if (follow) {
                const Ticks until = clock ? Ticks(due + (sparing_ ? 3 : 2) * interval_) + kPatience : t + 100 * kMs;  // the encoder has room for a few at once
                news = desktop_->wait((DWORD)std::clamp<Ticks>((until - t + kMs - 1) / kMs, 0, 100));
            } else {
                // Images come with the beat of the monitor. Halfway between two of them neither the alarm nor this thread
                // has to be punctual. Where there is no such beat, because the monitor waits for the game, the moment itself counts.
                alarm.sleepUntil(Ticks(wander < 0.1 ? shown + (std::floor((due - shown) / beat) + 0.5) * beat : due));
                news = desktop_->wait(0);
            }
            if (news.lost) {
                if (desktop_->problem() == DXGI_ERROR_DEVICE_REMOVED || desktop_->problem() == DXGI_ERROR_DEVICE_RESET) throw Failure{desktop_->problem(), "the graphics driver restarted"};
                continue;
            }
            t = now();
            if (every && (news.image || t - told > 200 * kMs)) {
                told = t;
                listener_.screen(desktop_->news(news));
            }
            if (clock && t - due > 25 * interval_ + 200 * kMs) {
                const int64_t lost = int64_t((t - due) / interval_);
                due += lost * interval_;
                std::lock_guard guard(statisticsLock_);
                stats_.skipped += lost;
                stats_.stalled += lost;
            }

            const int pointer = desktop_->pointerChanges();
            if (news.image || news.pointer) {
                desktop_->accept();
                quiet = 0;
            } else quiet++;
            if (news.image) {
                // Moments before this image still belong to the previous one, except for the one it was looked for.
                while (clock && due < news.time && (follow || due + interval_ <= t)) step();
                if (clock && locked) {
                    // One output frame per screen refresh: aim between two refreshes, so that
                    // small variations never repeat or lose an image.
                    const double error = std::remainder(news.time + interval_ / 2 - due, interval_);
                    due += std::clamp(error * 0.05, -interval_ * 0.01, interval_ * 0.01);
                }
                if (news.time - shown < kSecond) wander += (std::fabs(std::remainder(double(news.time - shown), beat)) / beat - wander) / 16;
                shown = news.time;
                std::lock_guard guard(statisticsLock_);
                stats_.images++;
                if (!sparing_) stats_.left += news.left;
                stats_.wander = wander;
                if (follow) stats_.delay += (double(t - news.time) / kMs - stats_.delay) / std::min<int64_t>(stats_.images, 200);
            }
            bool changed = news.image || (drawPointer_ && desktop_->pointerChanges() != pointer);
            if (changed && !news.image && eager && (!taken_ || t - shown < 1.5 * beat)) {
                // The next image is about to come and brings the pointer along. If none does, all of the screen is fetched again.
                changed = false;
                if (!missed_) missed_ = t;
            }
            if (changed) draw();
            if (!clock) {
                // The grid of output moments never moves, so frames after a pause fit it too.
                clock = picture_ != nullptr;
                due = origin_ + std::ceil((t - origin_) / interval_) * interval_;
            } else if (open && !follow) step();
            else while (due + kPatience <= t) step();

            if (!wanted.done) {
                std::lock_guard guard(snapshotLock_);
                std::swap(wanted, snapshot_);
                wantedAt = t;
            }
            if (wanted.done && desktop_->image()) {
                shot = grab(*desktop_, drawPointer_ && wanted.pointer);
                shotDone = std::exchange(wanted.done, {});
            }
            // Windows gets its picture back before anything else, and whatever is drawn from it is on its way by now.
            desktop_->release();
            send();
            if (encoder_->failed()) throw Failure{E_FAIL, "the encoder stopped"};
            // Nothing moves, and somebody still needs the picture. Whoever opens the monitor again gets all of it, though it takes a moment.
            if ((wanted.done && t - wantedAt > 15 * kMs) || (missed_ && t - missed_ > 50 * kMs)) {
                desktop_->close();
                wantedAt = t + 150 * kMs;
                if (missed_) missed_ = t + 150 * kMs;
            }
            Picture pixels;
            if (shot.copy && fetch(desktop_->context(), shot, false, pixels)) {
                shot.copy.Reset();
                shotDone(std::move(pixels));
            }
            // A fast mouse reports a thousand moves a second. No image comes before the next beat of the monitor.
            if ((every || eager) && news.pointer) {
                const double next = wander < 0.1 ? shown + std::ceil((t - shown) / beat) * beat : t + beat / 2;
                alarm.sleepUntil(Ticks(std::min(next, t + interval_)));
            }
        }
    } catch (const Failure& f) {
        logLine("session failed: %s %08lx", f.what.c_str(), f.code);
        listener_.failed(f.what);
    }
    desktop_->close();
}
