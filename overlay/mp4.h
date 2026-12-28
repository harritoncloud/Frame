#pragma once
#include "common.h"

enum class Codec { H264, HEVC, AV1 };

struct VideoFormat {
    Codec codec = Codec::H264;
    int width = 0, height = 0;
    uint32_t rate = 120'000;  // time units in a second
    uint32_t frame = 1'000;   // time units in a frame
    uint32_t bitrate = 0;     // the same in every second, 0: it varies
    Bytes headers;            // H.264/HEVC parameter sets in Annex B form, or the AV1 sequence header
};

struct AudioFormat {
    std::string name;
    uint32_t bitrate = 192'000;
    Bytes config{0x11, 0x90};  // AAC-LC, 48 kHz, stereo
};
constexpr uint32_t kAudioRate = 48'000;
constexpr uint32_t kAudioFrame = 1'024;

struct Sample {
    Shared data;
    uint32_t duration = 0;
    bool key = true;
    uint32_t padding = 0;     // bytes behind the data that only fill up
    uint32_t size() const { return uint32_t(data.size()) + padding; }
};

// Keeps the rate of a file constant by filling up after pictures that need little. The encoder could do that, too,
// but then its driver spends a tenth of a processor core on it, and the replay keeps all of it in memory.
class Padding {
public:
    explicit Padding(const VideoFormat& video);
    uint32_t after(const Sample& picture);    // to be asked once for every picture, in their order
private:
    double share_, second_, saved_;           // bytes for a unit of time and for a second, and what earlier pictures have left over
    int64_t most_;
};

// Encoder output turned into the form MP4 stores: lengths instead of start codes,
// parameter sets and delimiters removed because the file header carries them.
// There has to be room for size + size / 4 bytes. Returns how many it are in the end.
size_t packForMp4(const uint8_t* data, size_t size, Codec codec, uint8_t* to);
// The way back, added to what is there already. What only fills up stays behind.
void unpackFromMp4(const uint8_t* data, size_t size, Codec codec, Bytes& to);

class FileOut {
public:
    ~FileOut() { close(); }
    bool open(const std::wstring& path);
    void write(const void* data, size_t size);
    void patch(uint64_t at, const void* data, size_t size);
    void flush();       // hands to Windows what has been written so far
    void close();
    uint64_t size() const { return size_; }
    DWORD error() const { return error_; }
private:
    HANDLE file_ = INVALID_HANDLE_VALUE;
    Bytes buffer_;
    uint64_t size_ = 0;
    DWORD error_ = 0;
};

struct Mp4Track {
    bool video = false;
    uint32_t rate = 0;
    int width = 0, height = 0;
    std::string name;
    Bytes entry;         // the sample description box
    int64_t skip = 0;    // media time at which the track becomes audible
    int64_t shown = 0;   // how long it stays so, in units of `rate`

    struct Run { uint32_t count; int64_t value; };
    struct Chunk { uint64_t offset; uint32_t samples; };
    std::vector<uint32_t> sizes, keys;
    std::vector<Run> durations;
    std::vector<Chunk> chunks;
    int64_t length = 0;
    void add(const Sample& sample);
};

// A recording that grows on disk. While it runs the file is fragmented, so a crash or a power
// cut costs about a second. finish() adds one index and rewrites 16 bytes near the start,
// after which players and editors see an ordinary MP4.
class RecordingFile {
public:
    bool open(const std::wstring& path);
    void begin(const VideoFormat& video, const std::vector<AudioFormat>& audio, const std::vector<int64_t>& audioSkip);
    void fragment(const std::vector<std::vector<Sample>>& runs);
    bool finish(int64_t shownVideo);
    uint64_t size() const { return file_.size(); }
    DWORD error() const { return file_.error(); }
private:
    FileOut file_;
    Codec codec_ = Codec::H264;
    std::vector<Mp4Track> tracks_;
    std::vector<int64_t> decoded_;
    uint64_t body_ = 0;
    uint32_t sequence_ = 0;
};

struct Clip {
    VideoFormat video;
    std::vector<AudioFormat> audio;
    std::vector<Sample> frames;
    std::vector<std::vector<Sample>> sound;
    std::vector<int64_t> audioSkip;
    int64_t shownVideo = 0;
};
// Everything is known in advance here, so the index goes to the front of the file.
bool writeClip(const std::wstring& path, const Clip& clip, uint64_t* size, DWORD* error);

// Length of an MP4 in milliseconds, or 0. Reads only the movie header.
int64_t mp4Duration(const std::wstring& path);

// An MP4 that is being read: where every picture and every bit of sound lies, and when its turn comes.
struct Movie {
    struct Piece {
        uint64_t at = 0;                 // in the file
        Ticks time = 0;                  // from the beginning of the movie, less than 0 for what only helps the decoder to get going
        uint32_t size = 0, lasts = 0;
        bool key = false;
    };
    struct Track {
        bool video = false;
        std::string type, name;          // of the data: avc1, hvc1, av01, mp4a and others
        Bytes headers;                   // what the decoder has to know beforehand, as in VideoFormat and AudioFormat
        int lengthBytes = 0;             // of the numbers that H.264 and HEVC have in front of their units
        int width = 0, height = 0;
        uint32_t rate = 1, frame = 0;    // time units in a second and in the first piece
        std::vector<Piece> pieces;       // in the order in which they are decoded
    };
    std::vector<Track> tracks;
    Ticks length = 0;
    const Track* track(bool video, const char* name = nullptr) const;  // the first one, or the one with this name
};
// Also reads recordings that are still running or that have never been finished.
Movie readMovie(HANDLE file);
bool readFrom(HANDLE file, uint64_t at, void* to, size_t size);
