#pragma once
#include "audio.h"
#include "desktop.h"
#include "encoder.h"

struct VideoConfig {
    int fps = 120;       // 0: as many as the monitor shows
    int height = 0;      // 0: the size of the monitor
    Codec codec = Codec::H264;
    int megabits = 0;    // 0: chosen from size, rate and format
    bool pointer = true;
    RateMode mode = RateMode::Constant;
    bool operator==(const VideoConfig&) const = default;
};
// What becomes of these wishes on a monitor. It has no more pictures to give than it shows, and the encoder has its limits.
struct VideoShape { int width = 0, height = 0; double fps = 0; };
VideoShape shapeOf(const VideoConfig& video, int screenWidth, int screenHeight, double refresh);
double mostPictures(Codec codec, int width, int height);  // a second, that the encoder makes beside a game
// The bitrate that goes with the settings, in megabits per second.
int suggestedMegabits(Codec codec, int width, int height, double fps);

struct VideoPacket {
    Shared data;
    int64_t index = 0;
    bool key = false;
    Ticks time = 0;
};

struct Picture {
    int width = 0, height = 0;
    std::vector<uint32_t> pixels;  // BGRX
    bool clear = false;            // parts of it are transparent: X tells how solid a pixel is, and the colours are multiplied with it
};

// One running capture: the monitor, the encoder and the sound. Whoever wants to keep the
// result, a recording or the replay buffer, listens to the packets.
class Session {
public:
    struct Listener {
        std::function<void(const VideoPacket&)> video;
        std::function<void(int track, const SoundPacket&, Ticks time)> sound;
        std::function<void(const std::string& reason)> failed;
        std::function<void(const ScreenNews&)> screen;  // while watch() asks for it: every new picture on the monitor, and a word now and then while there is none
    };
    Session(HMONITOR monitor, const VideoConfig& video, const SoundConfig& sound, Listener listener);
    ~Session();

    const VideoFormat& video() const { return encoder_->format(); }
    const std::vector<AudioFormat>& audio() const { return sound_->formats(); }
    double fps() const { return double(rate_) / frame_; }
    int megabits() const { return megabits_; }
    Ticks interval() const { return (Ticks)interval_; }
    void setActive(bool active);  // while inactive nothing is captured
    void watch(bool everyImage) { everyImage_ = everyImage; }  // costs more, because the thread wakes up for each of them
    // For the desktop: the thread looks at the monitor only when it needs a picture. Beside a game that needs all of the card
    // this way loses pictures. Without it every picture of the monitor is taken the moment it comes. The output is as even
    // either way, a picture that is still the same is repeated: programs that edit films want a constant rate.
    void setSparing(bool sparing) { sparing_ = sparing; }
    void setSharp(bool sharp) { sharp_ = sharp; }  // thin coloured lines, see Converter::toNv12
    // The first picture from this moment on can be decoded without the ones before it.
    void requestKey(Ticks from);
    void applySound(const SoundConfig& config) { sound_->apply(config); }
    // Hands the next picture of the monitor to `done` in full size, on the capture thread. The pointer is in it if recordings show it.
    void snapshot(std::function<void(Picture&&)> done, bool pointer = true);
    HMONITOR monitor() const { return monitor_; }

    struct Statistics {
        int64_t images = 0, frames = 0, repeated = 0;
        int64_t live = 0, fresh = 0;  // the frames while somebody played or recorded, and those of them that show something new
        int64_t left = 0;     // images of the monitor that Windows left out in that time, because the card or this program was not done with the last one
        int64_t skipped = 0;  // frames that are missing in the output
        int64_t stalled = 0;  // those of them that passed while this program did not get to run; for the others the encoder had no room
        double delay = 0;     // average time from the screen to this program, ms
        double lateness = 0;  // longest delay of an output frame, ms
        double wander = 1;    // how far the images are off the beat of the monitor on average, as a part of it
    };
    Statistics statistics();

private:
    void capture();
    void draw();
    void take(double due);
    void send();
    Ticks momentOf(int64_t index) const { return origin_ + Ticks(std::llround(index * interval_)); }
    HMONITOR monitor_;
    Listener listener_;
    std::unique_ptr<Desktop> desktop_;
    std::unique_ptr<Converter> converter_;
    std::unique_ptr<VideoEncoder> encoder_;
    std::unique_ptr<SoundRecorder> sound_;
    bool drawPointer_ = true;
    uint32_t rate_ = 0, frame_ = 0;
    double interval_ = 0;
    int megabits_ = 0;
    Ticks origin_ = 0;
    int64_t last_ = -1, key_ = INT64_MIN / 2;  // the newest moment that has its picture, and the newest with a key frame
    Converter::Source applied_;
    int appliedShape_ = 0;
    // The picture for the encoder. It shows the newest that has been seen of the monitor.
    VideoEncoder::Input* picture_ = nullptr;
    bool taken_ = true;                 // it belongs to a moment already and stays as it is
    Ticks missed_ = 0;                  // since when it is out of date, because the encoder was behind
    struct Moment { VideoEncoder::Input* picture; int64_t index; double due; bool fresh; };
    std::vector<Moment> moments_;       // on their way to the encoder
    std::atomic<bool> active_ = true, stop_ = false, everyImage_ = false, sparing_ = false, sharp_ = true;
    std::atomic<Ticks> keyFrom_ = INT64_MAX;
    Handle wake_;
    std::mutex snapshotLock_, statisticsLock_;
    struct Wish { std::function<void(Picture&&)> done; bool pointer = true; } snapshot_;
    Statistics stats_;
    std::thread thread_;
};

// Only tells when the monitor shows something new, for the statistics while nothing is captured.
class ScreenWatch {
public:
    ScreenWatch(HMONITOR monitor, std::function<void(const ScreenNews&)> screen);
    ~ScreenWatch();
    HMONITOR monitor() const { return monitor_; }
private:
    void run();
    HMONITOR monitor_;
    std::function<void(const ScreenNews&)> screen_;
    Handle stop_;
    std::thread thread_;
};

bool codecSupported(Codec codec);  // by the card that drives the main monitor

// A picture of the monitor without a running session.
Picture captureOnce(HMONITOR monitor, bool pointer);
// The same in the old way, which works with any card and even without its driver. It knows nothing of HDR and takes longer.
Picture copyScreen(HMONITOR monitor, bool pointer);
