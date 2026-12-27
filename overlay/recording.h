#pragma once
#include "session.h"
#include <condition_variable>
#include <deque>

struct SoundPiece {
    SoundPacket packet;
    Ticks time = 0;
};

// A recording in progress. Packets come from the session, a thread of its own writes them,
// so a slow disk never holds up the capture.
class Recording {
public:
    struct Result {
        std::wstring path;
        uint64_t size = 0;
        int64_t milliseconds = 0;
        DWORD error = 0;
    };
    Recording(std::wstring path, const VideoFormat& video, std::vector<AudioFormat> audio, Ticks from, std::function<void(const Result&)> finished);
    ~Recording();
    void video(const VideoPacket& packet);
    void sound(int track, const SoundPacket& packet, Ticks time);
    void stop(Ticks at);    // the file ends at this moment; the rest arrives for a little while
    void sourceEnded();     // nothing more will arrive
    bool finished() const { return finished_; }
    bool started() const { return first_ != 0; }
    Ticks startedAt() const { return first_; }
    uint64_t size() const { return size_; }
    const std::wstring& path() const { return path_; }

private:
    void run();
    void writeGroup(std::vector<VideoPacket>& group, const VideoPacket* next);
    const std::wstring path_;
    const VideoFormat format_;
    const std::vector<AudioFormat> audio_;
    const Ticks from_;
    std::function<void(const Result&)> done_;

    std::mutex lock_;
    std::condition_variable news_;
    std::deque<VideoPacket> frames_;
    std::vector<std::deque<SoundPiece>> sound_;
    Ticks end_ = INT64_MAX;
    Ticks stopped_ = 0;         // when the end was announced
    Ticks soundUntil_ = 0;
    bool ended_ = false;

    // Used by the writing thread only.
    RecordingFile file_;
    Padding padding_;
    bool open_ = false;
    int64_t firstIndex_ = 0, lastIndex_ = 0;
    std::vector<int64_t> audioSkip_;
    std::atomic<Ticks> first_ = 0;
    std::atomic<uint64_t> size_ = 0;
    std::atomic<bool> finished_ = false;
    std::thread thread_;
};

// The last minutes, encoded, in memory. While paused nothing is kept, and a saved clip runs
// straight across the pause.
class Replay {
public:
    Replay(const VideoFormat& video, std::vector<AudioFormat> audio, Ticks interval, int seconds);
    void video(const VideoPacket& packet);
    void sound(int track, const SoundPacket& packet, Ticks time);
    void resume(Ticks at);
    void pause(Ticks at);
    void clear();
    void setSeconds(int seconds);
    double seconds();
    uint64_t bytes();
    bool reached(Ticks moment);  // pictures and sound up to there have arrived
    // The clip up to `until`. Empty if nothing has been captured yet.
    Clip collect(Ticks until);

private:
    struct Part {               // an uninterrupted stretch
        Ticks start = 0, end = INT64_MAX;
        bool keyed = false;     // its first key frame has arrived
        int64_t first = 0, last = 0;
    };
    struct Kept { VideoPacket packet; uint64_t part; };
    Part* partAt(Ticks time, uint64_t* number);
    int64_t frames() const;
    void trim();
    const VideoFormat format_;
    const std::vector<AudioFormat> audio_;
    const Ticks interval_;
    int64_t wanted_;
    std::mutex lock_;
    std::deque<Kept> frames_;
    std::vector<std::deque<SoundPiece>> sound_;
    std::deque<Part> parts_;
    uint64_t firstPart_ = 0;
    uint64_t bytes_ = 0;
};
