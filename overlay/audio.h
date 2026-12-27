#pragma once
#include "mp4.h"
#include <deque>
#include <mfapi.h>
#include <mftransform.h>
#include <mmdeviceapi.h>

// The moment the first sample of a packet belongs to. The Windows encoder leaves out the usual
// run-in packet, so packet n carries block n. The sync check in tests.cpp guards this.
inline Ticks packetTime(Ticks origin, int64_t number) { return origin + number * kAudioFrame * kSecond / kAudioRate; }

class AacEncoder {
public:
    explicit AacEncoder(uint32_t bitrate);
    // Takes one block of kAudioFrame stereo samples. Packets come out in order, a little later.
    void encode(const int16_t* block, const std::function<void(Shared)>& out);
    const Bytes& config() const { return config_; }
private:
    ComPtr<IMFTransform> encoder_;
    ComPtr<IMFMediaBuffer> space_;  // where a packet comes out
    ComPtr<IMFSample> holder_;
    Bytes config_;
    int64_t blocks_ = 0;
};
Shared silentPacket();  // for moments that have no sound of their own

// The way back, for playing clips.
class AacDecoder {
public:
    explicit AacDecoder(const Bytes& config);
    // Takes one packet and adds the samples of the one before it, all channels of a moment together.
    void decode(const uint8_t* data, size_t size, std::vector<float>& out);
    void finish(std::vector<float>& out);  // that was the last one, now its samples come, too
    void restart();                        // the next packet does not follow the last one
    int rate() const { return rate_; }
    int channels() const { return channels_; }
private:
    void chooseOutput();
    void collect(std::vector<float>& out);
    ComPtr<IMFTransform> decoder_;
    int rate_ = 0, channels_ = 0;
    DWORD outputSize_ = 0;
};

struct IAudioClient;
struct IAudioRenderClient;
struct IAudioClock;

// Plays on the device that Windows uses for sound. Fails when there is none or when it goes away.
class SoundOut {
public:
    SoundOut(int rate, int channels);
    ~SoundOut();
    HANDLE wanted() const { return wanted_.get(); }  // signalled when there is room again
    int room();                                      // how many moments fit in now
    void write(const float* data, int frames);
    void start();
    void stop();                                     // what has not been heard yet stays
    void clear();                                    // and now it does not, only after stop()
    int64_t heard(Ticks& when);                      // how many moments have been heard since clear(), and at what time that was so
    bool changed() const { return changed_; }        // Windows uses another device now
private:
    const int rate_, channels_;
    std::atomic<bool> changed_ = false;
    Handle wanted_;
    ComPtr<IMMDeviceEnumerator> devices_;
    ComPtr<IMMNotificationClient> watch_;
    ComPtr<IAudioClient> client_;
    ComPtr<IAudioRenderClient> render_;
    ComPtr<IAudioClock> clock_;
    uint64_t clockRate_ = 1;
    uint32_t size_ = 0;
};

struct SoundDevice { std::wstring id, name; };
std::vector<SoundDevice> microphones();

// One Windows audio stream laid onto the recording's own clock: sample n belongs to the moment
// origin + n / 48000 s. Silence, gaps and a device clock that runs slightly fast or slow are
// evened out here, so nothing behind this class has to think about them.
class SoundSource {
public:
    SoundSource(bool microphone, std::wstring device, Ticks origin);
    ~SoundSource();
    // Adds `frames` stereo samples starting at `at` to nothing and forgets them.
    void take(int64_t at, float* out, int frames);
    float peak() { return peak_.exchange(0); }
    bool running() const { return running_; }
    struct Statistics { int64_t packets = 0, gaps = 0, stretched = 0; double worst = 0; };
    Statistics statistics();
private:
    void run();
    void stream();
    void write(int64_t at, const float* data, int frames);
    static constexpr int kRing = kAudioRate * 4;
    const bool microphone_;
    const std::wstring device_;
    const Ticks origin_;
    std::mutex lock_;
    std::vector<float> ring_;
    int64_t taken_ = 0;
    Statistics stats_;
    std::atomic<float> peak_ = 0;
    std::atomic<bool> running_ = false, stop_ = false;
    Handle wake_;
    std::thread thread_;
};

struct SoundConfig {
    bool system = true, microphone = true;
    std::wstring device;            // microphone, empty means the Windows default
    bool separate = true;           // extra tracks with the game alone and the voice alone
    int systemVolume = 100, microphoneVolume = 100;
    bool mono = true;               // microphone in the middle even if it fills one channel
    bool operator==(const SoundConfig&) const = default;
};

struct SoundPacket {
    Shared data;
    int64_t number = 0;   // position in the stream, one packet lasts kAudioFrame samples
    bool voice = false;   // the microphone was on
};

// Encodes the tracks. Track 0 holds everything together, so any player lets the voice be heard. Tracks 1 and 2
// hold the game and the voice for editing. While the microphone is off the first two are the same and the third
// is silent, and then a single encoder does for all of them.
class SoundTracks {
public:
    using Sink = std::function<void(int track, SoundPacket&&)>;
    SoundTracks(bool separate, Sink sink);
    const std::vector<AudioFormat>& formats() const { return formats_; }
    // The next block of kAudioFrame stereo samples. There is no voice while the microphone is off.
    void add(const float* game, const float* voice);
    int64_t given() const { return *std::min_element(given_.begin(), given_.end()); }  // so many packets have left on every track
private:
    static constexpr int kRunIn = 8;  // blocks after which it does not matter to an encoder what came before
    void encode(int track, const int16_t* pcm);
    void give(int track, int64_t number, Shared data);
    void forget();                                       // of the past what nobody needs any more
    Sink sink_;
    std::vector<AudioFormat> formats_;
    std::vector<std::unique_ptr<AacEncoder>> encoders_;  // only the first one is always there
    std::vector<int64_t> made_, given_;                  // the packet that comes next from the encoder and on the track
    std::vector<int16_t> recent_[kRunIn], together_, alone_;
    std::vector<float> sum_;
    int64_t blocks_ = 0;
    int quiet_ = 0, silent_ = 0;                         // blocks since the microphone was on, and since there was any sound
    std::deque<bool> spoken_;                            // whether it was, for the blocks that are still inside the encoders
    int64_t firstSpoken_ = 0;
};

// Mixes the sources and has the result encoded.
class SoundRecorder {
public:
    SoundRecorder(Ticks origin, const SoundConfig& config, SoundTracks::Sink sink);
    ~SoundRecorder();
    void apply(const SoundConfig& config);
    const std::vector<AudioFormat>& formats() const;
private:
    void run();
    const Ticks origin_;
    std::mutex lock_;
    SoundConfig config_;
    std::unique_ptr<SoundSource> system_, microphone_;
    std::unique_ptr<SoundTracks> tracks_;
    Handle stop_;
    std::thread thread_;
};
