#include "mp4.h"
#include <bit>
#include <ctime>
#include <emmintrin.h>

// ---------------------------------------------------------------- bitstreams

namespace {

struct Unit { const uint8_t* data; size_t size; };

// The next 0 0 1, or the end. Every byte of every picture passes here, so sixteen places are looked at in one go.
const uint8_t* startCode(const uint8_t* p, const uint8_t* end) {
    const __m128i none = _mm_setzero_si128(), one = _mm_set1_epi8(1);
    for (; end - p >= 18; p += 16) {
        const __m128i first = _mm_loadu_si128((const __m128i*)p), second = _mm_loadu_si128((const __m128i*)(p + 1)), third = _mm_loadu_si128((const __m128i*)(p + 2));
        const int found = _mm_movemask_epi8(_mm_and_si128(_mm_cmpeq_epi8(_mm_or_si128(first, second), none), _mm_cmpeq_epi8(third, one)));
        if (found) return p + std::countr_zero(unsigned(found));
    }
    for (; end - p >= 3; p++) if (!p[0] && !p[1] && p[2] == 1) return p;
    return end;
}

template <class Take> void splitAnnexB(const uint8_t* data, size_t size, Take&& take) {
    const uint8_t* end = data + size;
    for (const uint8_t* next = startCode(data, end); next < end;) {
        const uint8_t* unit = next + 3;
        const uint8_t* stop = next = startCode(unit, end);
        // A start code may have more zeros.
        if (next < end) while (stop > unit && !stop[-1]) stop--;
        if (stop > unit) take(Unit{unit, size_t(stop - unit)});
    }
}

int unitType(const Unit& unit, Codec codec) { return codec == Codec::H264 ? unit.data[0] & 31 : unit.data[0] >> 1 & 63; }

struct Obu { int type; const uint8_t* data; size_t size; const uint8_t* body; size_t bodySize; };

std::vector<Obu> splitObus(const uint8_t* data, size_t size) {
    std::vector<Obu> units;
    size_t at = 0;
    while (at < size) {
        size_t begin = at;
        uint8_t head = data[at++];
        if (head & 4) at++;
        uint64_t length = size - at;
        if (head & 2) {
            length = 0;
            for (int i = 0; i < 8 && at < size; i++) {
                uint8_t b = data[at++];
                length |= uint64_t(b & 127) << (7 * i);
                if (!(b & 128)) break;
            }
        }
        if (at > size || length > size - at) break;
        units.push_back({head >> 3 & 15, data + begin, at + (size_t)length - begin, data + at, (size_t)length});
        at += (size_t)length;
    }
    return units;
}

class Bits {
public:
    Bits(const uint8_t* data, size_t size) : data_(data), size_(size * 8) {}
    uint32_t take(int n) {
        uint32_t v = 0;
        while (n--) {
            v = v << 1 | (at_ < size_ ? data_[at_ / 8] >> (7 - at_ % 8) & 1 : 0);
            at_++;
        }
        return v;
    }
private:
    const uint8_t* data_;
    size_t size_, at_ = 0;
};

// ---------------------------------------------------------------- boxes

class Boxes {
public:
    Bytes out;
    void u8(uint32_t v) { out.push_back((uint8_t)v); }
    void u16(uint32_t v) { u8(v >> 8); u8(v); }
    void u24(uint32_t v) { u8(v >> 16); u16(v); }
    void u32(uint32_t v) { u16(v >> 16); u16(v); }
    void u64(uint64_t v) { u32(uint32_t(v >> 32)); u32((uint32_t)v); }
    void zero(int n) { out.insert(out.end(), n, 0); }
    void bytes(const Bytes& b) { out.insert(out.end(), b.begin(), b.end()); }
    void bytes(const uint8_t* p, size_t n) { out.insert(out.end(), p, p + n); }
    void text(const char* s) { while (*s) u8((uint8_t)*s++); }
    void begin(const char* type) {
        open_.push_back(out.size());
        u32(0);
        text(type);
    }
    void begin(const char* type, int version, uint32_t flags) {
        begin(type);
        u8(version);
        u24(flags);
    }
    void end() {
        size_t at = open_.back();
        open_.pop_back();
        put32(at, uint32_t(out.size() - at));
    }
    void put32(size_t at, uint32_t v) { for (int i = 0; i < 4; i++) out[at + i] = uint8_t(v >> (24 - 8 * i)); }
private:
    std::vector<size_t> open_;
};

void unity(Boxes& b) {
    for (uint32_t v : {0x10000u, 0u, 0u, 0u, 0x10000u, 0u, 0u, 0u, 0x40000000u}) b.u32(v);
}

void codecBox(Boxes& b, const VideoFormat& f) {
    if (f.codec == Codec::AV1) {
        Obu sequence{};
        for (auto& unit : splitObus(f.headers.data(), f.headers.size())) if (unit.type == 1) sequence = unit;
        if (!sequence.data) throw Failure{E_INVALIDARG, "AV1 sequence header"};
        Bits bits(sequence.body, sequence.bodySize);
        uint32_t profile = bits.take(3), level = 0, tier = 0;
        bits.take(1);
        if (bits.take(1)) level = bits.take(5);
        else {
            if (bits.take(1)) {
                bits.take(32); bits.take(32);
                if (bits.take(1)) {  // a variable length number follows
                    int zeros = 0;
                    while (zeros < 32 && !bits.take(1)) zeros++;
                    bits.take(zeros);
                }
                if (bits.take(1)) { bits.take(5); bits.take(32); bits.take(5); bits.take(5); }
            }
            bits.take(1); bits.take(5); bits.take(12);
            level = bits.take(5);
            if (level > 7) tier = bits.take(1);
        }
        b.begin("av1C");
        b.u8(0x81);
        b.u8(profile << 5 | level);
        b.u8(tier << 7 | 0x0C | 1);  // 8 bit 4:2:0, chroma level with the left luma column
        b.u8(0);
        b.bytes(sequence.data, sequence.size);
        b.end();
        return;
    }
    std::vector<Unit> units;
    splitAnnexB(f.headers.data(), f.headers.size(), [&](const Unit& unit) { units.push_back(unit); });
    auto listOf = [&](int type) {
        std::vector<Unit> found;
        for (auto& unit : units) if (unitType(unit, f.codec) == type) found.push_back(unit);
        if (found.empty()) throw Failure{E_INVALIDARG, "parameter sets"};
        return found;
    };
    if (f.codec == Codec::H264) {
        auto sps = listOf(7), pps = listOf(8);
        b.begin("avcC");
        b.u8(1);
        b.bytes(sps[0].data + 1, 3);
        b.u8(0xFF);
        b.u8(0xE0 | (uint32_t)sps.size());
        for (auto& s : sps) { b.u16((uint32_t)s.size); b.bytes(s.data, s.size); }
        b.u8((uint32_t)pps.size());
        for (auto& s : pps) { b.u16((uint32_t)s.size); b.bytes(s.data, s.size); }
        if (sps[0].data[1] >= 100) { b.u8(0xFD); b.u8(0xF8); b.u8(0xF8); b.u8(0); }
        b.end();
        return;
    }
    auto sps = listOf(33);
    Bytes plain;  // the first bytes of the SPS without emulation prevention
    for (size_t i = 0, zeros = 0; i < sps[0].size && plain.size() < 16; i++) {
        uint8_t v = sps[0].data[i];
        if (zeros >= 2 && v == 3) { zeros = 0; continue; }
        zeros = v ? 0 : zeros + 1;
        plain.push_back(v);
    }
    if (plain.size() < 15) throw Failure{E_INVALIDARG, "HEVC parameter sets"};
    b.begin("hvcC");
    b.u8(1);
    b.bytes(plain.data() + 3, 12);
    b.u16(0xF000);
    b.u8(0xFC); b.u8(0xFD); b.u8(0xF8); b.u8(0xF8);
    b.u16(0);
    b.u8(0x0F);
    b.u8(3);
    for (int type : {32, 33, 34}) {
        auto list = listOf(type);
        b.u8(0x80 | type);
        b.u16((uint32_t)list.size());
        for (auto& s : list) { b.u16((uint32_t)s.size); b.bytes(s.data, s.size); }
    }
    b.end();
}

Bytes videoEntry(const VideoFormat& f) {
    Boxes b;
    b.begin(f.codec == Codec::H264 ? "avc1" : f.codec == Codec::HEVC ? "hvc1" : "av01");
    b.zero(6); b.u16(1);
    b.zero(16);
    b.u16(f.width); b.u16(f.height);
    b.u32(0x480000); b.u32(0x480000);
    b.u32(0); b.u16(1);
    b.zero(32);
    b.u16(24); b.u16(0xFFFF);
    codecBox(b, f);
    b.begin("colr");  // BT.709, limited range
    b.text("nclx");
    b.u16(1); b.u16(1); b.u16(1); b.u8(0);
    b.end();
    b.begin("pasp"); b.u32(1); b.u32(1); b.end();
    b.end();
    return std::move(b.out);
}

Bytes audioEntry(const AudioFormat& f) {
    Boxes b;
    b.begin("mp4a");
    b.zero(6); b.u16(1);
    b.zero(8);
    b.u16(2); b.u16(16); b.u32(0);
    b.u32(kAudioRate << 16);
    b.begin("esds", 0, 0);
    uint32_t config = (uint32_t)f.config.size();
    b.u8(3); b.u8(3 + 5 + 10 + config + 3);
    b.u16(0); b.u8(0);
    b.u8(4); b.u8(13 + 2 + config);
    b.u8(0x40); b.u8(0x15); b.u24(0);
    b.u32(f.bitrate); b.u32(f.bitrate);
    b.u8(5); b.u8(config); b.bytes(f.config);
    b.u8(6); b.u8(1); b.u8(2);
    b.end();
    b.end();
    return std::move(b.out);
}

constexpr uint32_t kMovieRate = 10'000;

void header(Boxes& b, const char* type, uint32_t flags, uint64_t length, const std::function<void()>& middle) {
    // Seconds since 1904, the epoch of this format.
    uint64_t stamp = (uint64_t)time(nullptr) + 2'082'844'800ull;
    b.begin(type, 1, flags);
    b.u64(stamp); b.u64(stamp);
    middle();
    b.u64(length);
}

void trackBox(Boxes& b, const Mp4Track& t, uint32_t id, bool firstSound, bool fragmented) {
    auto movieTime = [&](int64_t v) { return uint64_t((v * kMovieRate + t.rate / 2) / t.rate); };
    uint64_t shown = fragmented ? 0 : movieTime(t.shown);
    b.begin("trak");
    header(b, "tkhd", t.video || firstSound ? 3 : 2, shown, [&] { b.u32(id); b.u32(0); });
    b.zero(8);
    b.u16(0); b.u16(t.video ? 0 : 1);
    b.u16(t.video ? 0 : 0x100); b.u16(0);
    unity(b);
    b.u32(t.width << 16); b.u32(t.height << 16);
    b.end();

    b.begin("edts");
    b.begin("elst", 1, 0);
    b.u32(1);
    b.u64(shown); b.u64((uint64_t)t.skip); b.u16(1); b.u16(0);
    b.end();
    b.end();

    b.begin("mdia");
    header(b, "mdhd", 0, fragmented ? 0 : (uint64_t)t.length, [&] { b.u32(t.rate); });
    b.u16(0x55C4); b.u16(0);
    b.end();
    b.begin("hdlr", 0, 0);
    b.u32(0); b.text(t.video ? "vide" : "soun"); b.zero(12); b.text(t.name.c_str()); b.u8(0);
    b.end();

    b.begin("minf");
    if (t.video) { b.begin("vmhd", 0, 1); b.zero(8); }
    else { b.begin("smhd", 0, 0); b.zero(4); }
    b.end();
    b.begin("dinf");
    b.begin("dref", 0, 0); b.u32(1);
    b.begin("url ", 0, 1); b.end();
    b.end();
    b.end();

    b.begin("stbl");
    b.begin("stsd", 0, 0); b.u32(1); b.bytes(t.entry); b.end();
    b.begin("stts", 0, 0);
    b.u32((uint32_t)t.durations.size());
    for (auto& r : t.durations) { b.u32(r.count); b.u32((uint32_t)r.value); }
    b.end();
    if (t.video && !fragmented) {
        b.begin("stss", 0, 0);
        b.u32((uint32_t)t.keys.size());
        for (uint32_t k : t.keys) b.u32(k);
        b.end();
    }
    b.begin("stsc", 0, 0);
    size_t count = b.out.size();
    b.u32(0);
    uint32_t entries = 0;
    for (size_t i = 0; i < t.chunks.size(); i++) {
        if (i && t.chunks[i].samples == t.chunks[i - 1].samples) continue;
        b.u32(uint32_t(i + 1)); b.u32(t.chunks[i].samples); b.u32(1);
        entries++;
    }
    b.put32(count, entries);
    b.end();
    b.begin("stsz", 0, 0);
    b.u32(0); b.u32((uint32_t)t.sizes.size());
    for (uint32_t s : t.sizes) b.u32(s);
    b.end();
    b.begin("co64", 0, 0);
    b.u32((uint32_t)t.chunks.size());
    for (auto& c : t.chunks) b.u64(c.offset);
    b.end();
    b.end();

    b.end();
    b.end();
    b.end();
}

Bytes movieBox(const std::vector<Mp4Track>& tracks, bool fragmented) {
    Boxes b;
    uint64_t length = 0;
    if (!fragmented) for (auto& t : tracks) length = std::max(length, uint64_t((t.shown * kMovieRate + t.rate / 2) / t.rate));
    b.begin("moov");
    header(b, "mvhd", 0, length, [&] { b.u32(kMovieRate); });
    b.u32(0x10000); b.u16(0x100); b.zero(10);
    unity(b);
    b.zero(24);
    b.u32(uint32_t(tracks.size() + 1));
    b.end();
    for (size_t i = 0; i < tracks.size(); i++) trackBox(b, tracks[i], uint32_t(i + 1), i == 1, fragmented);
    if (fragmented) {
        b.begin("mvex");
        for (size_t i = 0; i < tracks.size(); i++) {
            b.begin("trex", 0, 0);
            b.u32(uint32_t(i + 1)); b.u32(1); b.zero(12);
            b.end();
        }
        b.end();
    }
    b.end();
    return std::move(b.out);
}

Bytes typeBox(Codec codec) {
    Boxes b;
    b.begin("ftyp");
    b.text("isom"); b.u32(0x200);
    b.text("isom"); b.text("iso6"); b.text("mp42"); b.text("mp41");
    if (codec == Codec::H264) b.text("avc1");
    if (codec == Codec::AV1) b.text("av01");
    b.end();
    return std::move(b.out);
}

std::vector<Mp4Track> makeTracks(const VideoFormat& video, const std::vector<AudioFormat>& audio, const std::vector<int64_t>& audioSkip) {
    std::vector<Mp4Track> tracks(1 + audio.size());
    Mp4Track& v = tracks[0];
    v.video = true;
    v.rate = video.rate;
    v.width = video.width;
    v.height = video.height;
    v.name = "Frame";
    v.entry = videoEntry(video);
    for (size_t i = 0; i < audio.size(); i++) {
        Mp4Track& a = tracks[i + 1];
        a.rate = kAudioRate;
        a.name = audio[i].name;
        a.entry = audioEntry(audio[i]);
        a.skip = audioSkip[i];
    }
    return tracks;
}

// Sound is cut to the length of the picture so that both end together.
void setShown(std::vector<Mp4Track>& tracks, int64_t shownVideo) {
    tracks[0].shown = shownVideo;
    for (size_t i = 1; i < tracks.size(); i++) {
        int64_t wanted = (shownVideo * kAudioRate + tracks[0].rate / 2) / tracks[0].rate;
        tracks[i].shown = std::max<int64_t>(0, std::min(wanted, tracks[i].length - tracks[i].skip));
    }
}

}  // namespace

size_t packForMp4(const uint8_t* data, size_t size, Codec codec, uint8_t* to) {
    const uint8_t* begin = to;
    auto add = [&](const uint8_t* bytes, size_t n) {
        memcpy(to, bytes, n);
        to += n;
    };
    if (codec == Codec::AV1) {
        for (auto& unit : splitObus(data, size)) if (unit.type != 2) add(unit.data, unit.size);
    } else splitAnnexB(data, size, [&](const Unit& unit) {
        const int type = unitType(unit, codec);
        if (codec == Codec::H264 ? type >= 7 && type <= 9 : type >= 32 && type <= 35) return;
        for (int shift : {24, 16, 8, 0}) *to++ = uint8_t(unit.size >> shift);
        add(unit.data, unit.size);
    });
    return size_t(to - begin);
}

void unpackFromMp4(const uint8_t* data, size_t size, Codec codec, Bytes& to) {
    if (codec == Codec::AV1) {
        for (auto& unit : splitObus(data, size)) if (unit.type != 15) to.insert(to.end(), unit.data, unit.data + unit.size);
        return;
    }
    for (size_t at = 0; at + 4 < size;) {
        const Unit unit{data + at + 4, std::min(size - at - 4, size_t(data[at]) << 24 | size_t(data[at + 1]) << 16 | size_t(data[at + 2]) << 8 | data[at + 3])};
        at += 4 + unit.size;
        if (!unit.size || unitType(unit, codec) == (codec == Codec::H264 ? 12 : 38)) continue;
        to.insert(to.end(), {0, 0, 0, 1});
        to.insert(to.end(), unit.data, unit.data + unit.size);
    }
}

// ---------------------------------------------------------------- constant rate

Padding::Padding(const VideoFormat& video) : share_(video.bitrate / 8.0 / video.rate), second_(video.bitrate / 8.0), saved_(second_), most_(video.rate) {}

uint32_t Padding::after(const Sample& picture) {
    if (share_ <= 0) return 0;
    // After a long gap nobody wants to have all of it filled up.
    saved_ += share_ * double(std::min<int64_t>(picture.duration, most_)) - double(picture.data.size());
    // A second may be saved for what comes, the rest has to go. The smallest unit takes a few bytes itself.
    if (saved_ < second_ + 16) return 0;
    const uint32_t rest = uint32_t(saved_ - second_);
    saved_ -= rest;
    return rest;
}

// A unit that every decoder skips.
static void writePadding(FileOut& file, Codec codec, uint32_t size) {
    if (!size) return;
    static const Bytes full(1 << 16, 0xFF);
    Bytes head;
    if (codec == Codec::AV1) {
        const uint32_t inside = size - 5;
        head = {0x7A, uint8_t(inside & 127 | 128), uint8_t(inside >> 7 & 127 | 128), uint8_t(inside >> 14 & 127 | 128), uint8_t(inside >> 21 & 127)};
    } else {
        for (int shift : {24, 16, 8, 0}) head.push_back(uint8_t((size - 4) >> shift));
        if (codec == Codec::H264) head.push_back(12);
        else head.insert(head.end(), {38 << 1, 1});
    }
    file.write(head.data(), head.size());
    for (size_t left = size - head.size() - 1; left;) {
        const size_t n = std::min(left, full.size());
        file.write(full.data(), n);
        left -= n;
    }
    const uint8_t end = 0x80;
    file.write(&end, 1);
}

static void writeSample(FileOut& file, Codec codec, const Sample& s) {
    file.write(s.data.data(), s.data.size());
    writePadding(file, codec, s.padding);
}

// ---------------------------------------------------------------- output file

bool FileOut::open(const std::wstring& path) {
    file_ = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file_ == INVALID_HANDLE_VALUE) error_ = GetLastError();
    buffer_.reserve(1 << 20);
    return !error_;
}

void FileOut::flush() {
    if (!buffer_.empty() && !error_) {
        DWORD done = 0;
        if (!WriteFile(file_, buffer_.data(), (DWORD)buffer_.size(), &done, nullptr) || done != buffer_.size())
            error_ = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    }
    buffer_.clear();
}

void FileOut::write(const void* data, size_t size) {
    if (error_) return;
    size_ += size;
    auto p = (const uint8_t*)data;
    if (buffer_.size() + size > buffer_.capacity()) flush();
    if (size < buffer_.capacity()) {
        buffer_.insert(buffer_.end(), p, p + size);
        return;
    }
    while (size && !error_) {
        DWORD part = (DWORD)std::min<size_t>(size, 64 << 20), done = 0;
        if (!WriteFile(file_, p, part, &done, nullptr) || !done) error_ = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
        p += done;
        size -= done;
    }
}

void FileOut::patch(uint64_t at, const void* data, size_t size) {
    flush();
    if (error_) return;
    OVERLAPPED where{};
    where.Offset = (DWORD)at;
    where.OffsetHigh = DWORD(at >> 32);
    DWORD done = 0;
    if (!WriteFile(file_, data, (DWORD)size, &done, &where) || done != size) error_ = GetLastError() ? GetLastError() : ERROR_WRITE_FAULT;
    LARGE_INTEGER end;
    end.QuadPart = (LONGLONG)size_;
    SetFilePointerEx(file_, end, nullptr, FILE_BEGIN);
}

void FileOut::close() {
    if (file_ == INVALID_HANDLE_VALUE) return;
    flush();
    CloseHandle(file_);
    file_ = INVALID_HANDLE_VALUE;
}

void Mp4Track::add(const Sample& s) {
    auto push = [](std::vector<Run>& runs, int64_t value) {
        if (runs.empty() || runs.back().value != value) runs.push_back({0, value});
        runs.back().count++;
    };
    sizes.push_back(s.size());
    push(durations, s.duration);
    if (video && s.key) keys.push_back((uint32_t)sizes.size());
    length += s.duration;
}

// ---------------------------------------------------------------- recording

bool RecordingFile::open(const std::wstring& path) { return file_.open(path); }

void RecordingFile::begin(const VideoFormat& video, const std::vector<AudioFormat>& audio, const std::vector<int64_t>& audioSkip) {
    codec_ = video.codec;
    tracks_ = makeTracks(video, audio, audioSkip);
    decoded_.assign(tracks_.size(), 0);
    Bytes type = typeBox(video.codec);
    file_.write(type.data(), type.size());
    body_ = file_.size();
    Boxes gap;  // becomes the header of one large mdat in finish()
    gap.begin("free");
    gap.zero(8);
    gap.end();
    file_.write(gap.out.data(), gap.out.size());
    Bytes movie = movieBox(tracks_, true);
    file_.write(movie.data(), movie.size());
}

void RecordingFile::fragment(const std::vector<std::vector<Sample>>& runs) {
    Boxes b;
    std::vector<size_t> places(runs.size());
    b.begin("moof");
    b.begin("mfhd", 0, 0); b.u32(++sequence_); b.end();
    for (size_t t = 0; t < runs.size(); t++) {
        if (runs[t].empty()) continue;
        b.begin("traf");
        b.begin("tfhd", 0, 0x020000); b.u32(uint32_t(t + 1)); b.end();
        b.begin("tfdt", 1, 0); b.u64((uint64_t)decoded_[t]); b.end();
        b.begin("trun", 0, 0x000701);
        b.u32((uint32_t)runs[t].size());
        places[t] = b.out.size();
        b.u32(0);
        for (auto& s : runs[t]) {
            b.u32(s.duration);
            b.u32(s.size());
            b.u32(s.key ? 0x02000000 : 0x01010000);
            decoded_[t] += s.duration;
        }
        b.end();
        b.end();
    }
    b.end();
    uint64_t start = file_.size(), at = b.out.size() + 8;
    for (size_t t = 0; t < runs.size(); t++) {
        if (runs[t].empty()) continue;
        b.put32(places[t], (uint32_t)at);
        tracks_[t].chunks.push_back({start + at, (uint32_t)runs[t].size()});
        for (auto& s : runs[t]) {
            tracks_[t].add(s);
            at += s.size();
        }
    }
    b.u32(uint32_t(at - b.out.size()));
    b.text("mdat");
    file_.write(b.out.data(), b.out.size());
    for (auto& run : runs) for (auto& s : run) writeSample(file_, codec_, s);
    file_.flush();
}

bool RecordingFile::finish(int64_t shownVideo) {
    if (!tracks_.empty() && !file_.error()) {
        setShown(tracks_, shownVideo);
        uint64_t end = file_.size();
        Bytes movie = movieBox(tracks_, false);
        file_.write(movie.data(), movie.size());
        // Until this last write the file is still a valid fragmented MP4.
        Boxes b;
        b.u32(1);
        b.text("mdat");
        b.u64(end - body_);
        if (!file_.error()) file_.patch(body_, b.out.data(), b.out.size());
    }
    file_.close();
    return !file_.error();
}

// ---------------------------------------------------------------- finished clip

bool writeClip(const std::wstring& path, const Clip& clip, uint64_t* size, DWORD* error) {
    auto tracks = makeTracks(clip.video, clip.audio, clip.audioSkip);
    struct Piece { size_t track, first, count; };
    std::vector<Piece> pieces;
    std::vector<size_t> sent(clip.sound.size(), 0);
    size_t first = 0;
    int64_t passed = 0;
    while (first < clip.frames.size()) {
        // Half a second of picture, then the sound that belongs to it.
        size_t last = first;
        for (int64_t until = passed + clip.video.rate / 2; last < clip.frames.size() && passed < until; last++) passed += clip.frames[last].duration;
        pieces.push_back({0, first, last - first});
        bool tail = last == clip.frames.size();
        double seconds = double(passed) / clip.video.rate;
        for (size_t a = 0; a < clip.sound.size(); a++) {
            size_t from = sent[a];
            while (sent[a] < clip.sound[a].size() && (tail || double(sent[a]) * kAudioFrame / kAudioRate < seconds)) sent[a]++;
            if (sent[a] > from) pieces.push_back({a + 1, from, sent[a] - from});
        }
        first = last;
    }
    auto samples = [&](size_t track) -> const std::vector<Sample>& { return track ? clip.sound[track - 1] : clip.frames; };
    for (size_t t = 0; t < tracks.size(); t++) for (auto& s : samples(t)) tracks[t].add(s);
    setShown(tracks, clip.shownVideo);

    Bytes type = typeBox(clip.video.codec);
    for (auto& p : pieces) tracks[p.track].chunks.push_back({0, (uint32_t)p.count});
    uint64_t at = type.size() + movieBox(tracks, false).size() + 16, body = 16;
    std::vector<size_t> next(tracks.size(), 0);
    for (auto& p : pieces) {
        tracks[p.track].chunks[next[p.track]++].offset = at;
        for (size_t i = p.first; i < p.first + p.count; i++) {
            at += samples(p.track)[i].size();
            body += samples(p.track)[i].size();
        }
    }
    FileOut file;
    if (file.open(path)) {
        Bytes movie = movieBox(tracks, false);
        file.write(type.data(), type.size());
        file.write(movie.data(), movie.size());
        Boxes b;
        b.u32(1);
        b.text("mdat");
        b.u64(body);
        file.write(b.out.data(), b.out.size());
        for (auto& p : pieces)
            for (size_t i = p.first; i < p.first + p.count; i++) writeSample(file, clip.video.codec, samples(p.track)[i]);
        file.close();
    }
    if (size) *size = file.size();
    if (error) *error = file.error();
    return !file.error();
}

// ---------------------------------------------------------------- reading back

namespace {

constexpr uint32_t four(const char* s) { return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]); }

// Takes numbers and boxes out of a piece of memory. After its end there are only zeros.
class Reader {
public:
    Reader() = default;
    Reader(const uint8_t* data, size_t size) : at_(data), end_(data + size) {}
    size_t left() const { return size_t(end_ - at_); }
    const uint8_t* here() const { return at_; }
    uint64_t take(int bytes) {
        uint64_t v = 0;
        while (bytes--) v = v << 8 | (at_ < end_ ? *at_++ : 0);
        return v;
    }
    uint32_t u32() { return (uint32_t)take(4); }
    void skip(size_t n) { at_ += std::min(n, left()); }
    Reader part(size_t n) {
        Reader inside(at_, std::min(n, left()));
        skip(n);
        return inside;
    }
    Bytes bytes(size_t n) {
        Reader inside = part(n);
        return Bytes(inside.at_, inside.end_);
    }
    // The next box, or 0.
    uint32_t box(Reader& inside) {
        if (left() < 8) return 0;
        const size_t all = left();
        uint64_t size = take(4), head = 8;
        const uint32_t type = u32();
        if (size == 1) size = take(8), head = 16;
        if (!size) size = all;
        if (size < head || size > all) {
            at_ = end_;
            return 0;
        }
        inside = part(size_t(size - head));
        return type;
    }
    Reader find(const char* type) const {
        Reader rest = *this, inside;
        while (uint32_t t = rest.box(inside)) if (t == four(type)) return inside;
        return {};
    }
private:
    const uint8_t *at_ = nullptr, *end_ = nullptr;
};

void addUnit(Bytes& to, Bytes unit) {
    if (unit.empty()) return;
    to.insert(to.end(), {0, 0, 0, 1});
    to.insert(to.end(), unit.begin(), unit.end());
}

// What the file says about the data of a track.
void readEntry(Movie::Track& t, Reader description) {
    description.skip(8);
    Reader entry;
    const uint32_t type = description.box(entry);
    for (int shift : {24, 16, 8, 0}) t.type += char(type >> shift);
    if (t.video) {
        entry.skip(24);
        t.width = (int)entry.take(2);
        t.height = (int)entry.take(2);
        entry.skip(50);
        if (Reader r = entry.find("avcC"); r.left() > 6) {
            r.skip(4);
            t.lengthBytes = int(r.take(1) & 3) + 1;
            for (int n = int(r.take(1) & 31); n > 0; n--) addUnit(t.headers, r.bytes((size_t)r.take(2)));
            for (int n = (int)r.take(1); n > 0; n--) addUnit(t.headers, r.bytes((size_t)r.take(2)));
        } else if (r = entry.find("hvcC"); r.left() > 22) {
            r.skip(21);
            t.lengthBytes = int(r.take(1) & 3) + 1;
            for (int kinds = (int)r.take(1); kinds > 0; kinds--) {
                r.skip(1);
                for (int n = (int)r.take(2); n > 0; n--) addUnit(t.headers, r.bytes((size_t)r.take(2)));
            }
        } else if (r = entry.find("av1C"); r.left() > 4) {
            r.skip(4);
            t.headers = r.bytes(r.left());
        }
        return;
    }
    entry.skip(8);
    const uint64_t version = entry.take(2);
    entry.skip(18 + (version == 1 ? 16 : version == 2 ? 36 : 0));
    Reader r = entry.find("esds");
    if (!r.left()) r = entry.find("wave").find("esds");   // QuickTime puts it into another box
    r.skip(4);
    // Descriptions inside descriptions, each with a kind and a length of its own.
    while (r.left() > 2) {
        const uint64_t kind = r.take(1);
        size_t size = 0;
        for (int i = 0; i < 4; i++) {
            const uint64_t b = r.take(1);
            size = size << 7 | (b & 127);
            if (!(b & 128)) break;
        }
        if (kind == 3) {
            r.skip(2);
            const uint64_t flags = r.take(1);
            if (flags & 0x80) r.skip(2);
            if (flags & 0x40) r.skip((size_t)r.take(1));
            if (flags & 0x20) r.skip(2);
        } else if (kind == 4) {
            const uint64_t object = r.take(1);
            if (object != 0x40 && (object < 0x66 || object > 0x68)) t.type = "mp4a, but no AAC";
            r.skip(12);
        } else if (kind == 5) {
            t.headers = r.bytes(size);
            return;
        } else r.skip(size);
    }
}

// What is known about a track besides its pieces.
struct Timing {
    uint32_t id = 0, rate = 1;
    int64_t start = 0;                 // media time at which the track begins to be shown
    Ticks wait = 0, shown = 0;         // nothing before it; how long it is shown, 0 if that is not said
    uint32_t lasts = 0, size = 0, flags = 0;  // of pieces that say nothing else
    int64_t reached = 0;               // where the next fragment goes on
    // Rounded down, also below 0. So nothing ever seems to last longer than until the next one begins.
    Ticks at(int64_t units) const {
        const int64_t whole = units / rate - (units % rate < 0);
        return whole * kSecond + (units - whole * rate) * kSecond / rate;
    }
};

void readTrack(Reader box, uint32_t movieRate, Movie::Track& t, Timing& timing) {
    Reader r = box.find("tkhd");
    uint64_t version = r.take(4) >> 24;
    r.skip(version ? 16 : 8);
    timing.id = r.u32();
    r = box.find("edts").find("elst");
    version = r.take(4) >> 24;
    for (uint32_t n = r.u32(); n && r.left(); n--) {
        const uint64_t length = r.take(version ? 8 : 4);
        const int64_t start = version ? (int64_t)r.take(8) : (int32_t)r.u32();
        r.skip(4);
        const Ticks span = Ticks(double(length) / movieRate * kSecond + 0.5);
        if (start < 0) {
            timing.wait += span;
            continue;
        }
        timing.start = start;
        timing.shown = span;
        break;
    }
    const Reader media = box.find("mdia");
    r = media.find("mdhd");
    version = r.take(4) >> 24;
    r.skip(version ? 16 : 8);
    timing.rate = std::max(1u, r.u32());
    r = media.find("hdlr");
    r.skip(8);
    const uint32_t kind = r.u32();
    t.video = kind == four("vide");
    r.skip(12);
    if (r.left() && t.video | (kind == four("soun"))) {
        t.name.assign((const char*)r.here(), r.left());
        t.name.resize(strnlen(t.name.c_str(), t.name.size()));
    } else if (!t.video && kind != four("soun")) t.type = "other";

    const Reader table = media.find("minf").find("stbl");
    if (t.type.empty()) readEntry(t, table.find("stsd"));
    r = table.find("stsz");
    r.skip(4);
    const uint32_t same = r.u32(), count = same ? std::min(r.u32(), 50'000'000u) : (uint32_t)std::min<size_t>(r.u32(), r.left() / 4);
    if (!count) return;
    t.pieces.resize(count);
    for (auto& p : t.pieces) p.size = same ? same : r.u32();
    // Where they are: the table tells from which chunk on how many of them lie together.
    Reader offsets = table.find("co64"), runs = table.find("stsc");
    const int wide = offsets.left() ? 8 : 4;
    if (wide == 4) offsets = table.find("stco");
    offsets.skip(4);
    runs.skip(4);
    const uint32_t chunks = offsets.u32();
    uint32_t lines = runs.u32(), together = 0, until = 1;
    size_t next = 0;
    for (uint32_t chunk = 1; chunk <= chunks && next < count && offsets.left(); chunk++) {
        while (lines && chunk >= until) {
            if (!together) runs.skip(4);
            together = runs.u32();
            runs.skip(4);
            until = --lines ? runs.u32() : UINT32_MAX;
        }
        uint64_t at = offsets.take(wide);
        for (uint32_t i = 0; i < together && next < count; i++) {
            t.pieces[next].at = at;
            at += t.pieces[next++].size;
        }
    }
    t.pieces.resize(next);
    // When they are due.
    Reader lengths = table.find("stts"), delays = table.find("ctts"), keys = table.find("stss");
    const bool all = !keys.left();
    lengths.skip(8);
    delays.skip(8);
    uint32_t alike = 0, lasts = 0, alikeDelay = 0;
    int32_t delay = 0;
    int64_t units = 0;
    for (auto& p : t.pieces) {
        while (!alike && lengths.left()) alike = lengths.u32(), lasts = lengths.u32();
        while (!alikeDelay && delays.left()) alikeDelay = delays.u32(), delay = (int32_t)delays.u32();
        if (alike) alike--;
        if (alikeDelay) alikeDelay--;
        else delay = 0;
        p.time = timing.at(units + delay - timing.start) + timing.wait;
        p.lasts = (uint32_t)std::min<Ticks>(timing.at(lasts), UINT32_MAX);
        if (!t.frame) t.rate = timing.rate, t.frame = lasts;
        p.key = all;
        units += lasts;
    }
    timing.reached = units;
    keys.skip(4);
    for (uint32_t n = keys.u32(); n && keys.left(); n--) if (const uint32_t k = keys.u32(); k && k <= t.pieces.size()) t.pieces[k - 1].key = true;
    if (!t.video || !timing.start) return;
    // Films that were cut elsewhere can begin between two pictures. The next one is shown at once then, as ffmpeg does it.
    Ticks first = INT64_MAX;
    for (auto& p : t.pieces) if (p.time >= timing.wait) first = std::min(first, p.time);
    if (first == INT64_MAX) return;
    first -= timing.wait;
    for (auto& p : t.pieces) p.time -= p.time < timing.wait ? timing.wait + first : first;  // what is not shown is less than 0
    if (timing.shown) timing.shown = std::max<Ticks>(1, timing.shown - first);
}

// A part of a recording that has not been finished.
void readFragment(Reader fragment, uint64_t begin, Movie& movie, std::vector<Timing>& timings) {
    Reader box;
    while (uint32_t type = fragment.box(box)) {
        if (type != four("traf")) continue;
        Reader r = box.find("tfhd");
        const uint32_t has = r.u32() & 0xFFFFFF, id = r.u32();
        const size_t i = size_t(std::ranges::find(timings, id, &Timing::id) - timings.begin());
        if (i == timings.size()) continue;
        Timing& timing = timings[i];
        uint64_t at = has & 1 ? r.take(8) : begin;
        const uint64_t base = at;
        if (has & 2) r.skip(4);
        const uint32_t lasts = has & 8 ? r.u32() : timing.lasts, size = has & 16 ? r.u32() : timing.size, flags = has & 32 ? r.u32() : timing.flags;
        if (r = box.find("tfdt"); r.left()) {
            const uint64_t version = r.take(4) >> 24;
            timing.reached = (int64_t)r.take(version ? 8 : 4);
        }
        Reader run, rest = box;
        while (uint32_t inner = rest.box(run)) {
            if (inner != four("trun")) continue;
            const uint32_t what = run.u32() & 0xFFFFFF;
            uint32_t n = run.u32();
            if (what & 1) at = base + (int32_t)run.u32();
            const uint32_t first = what & 4 ? run.u32() : flags;
            for (bool begins = true; n && (run.left() || !(what & 0xF00)); n--, begins = false) {
                Movie::Piece p;
                const uint32_t units = what & 0x100 ? run.u32() : lasts;
                p.size = what & 0x200 ? run.u32() : size;
                const uint32_t kind = what & 0x400 ? run.u32() : begins ? first : flags;
                const int32_t delay = what & 0x800 ? (int32_t)run.u32() : 0;
                p.at = at;
                p.time = timing.at(timing.reached + delay - timing.start) + timing.wait;
                p.lasts = (uint32_t)std::min<Ticks>(timing.at(units), UINT32_MAX);
                if (!movie.tracks[i].frame) movie.tracks[i].rate = timing.rate, movie.tracks[i].frame = units;
                p.key = !(kind & 0x10000);
                at += p.size;
                timing.reached += units;
                movie.tracks[i].pieces.push_back(p);
                if (movie.tracks[i].pieces.size() > 50'000'000) return;
            }
        }
    }
}

}  // namespace

bool readFrom(HANDLE file, uint64_t at, void* to, size_t size) {
    for (auto p = (uint8_t*)to; size;) {
        OVERLAPPED where{};
        where.Offset = (DWORD)at;
        where.OffsetHigh = DWORD(at >> 32);
        DWORD done = 0;
        if (!ReadFile(file, p, (DWORD)std::min<size_t>(size, 64 << 20), &done, &where) || !done) return false;
        p += done;
        at += done;
        size -= done;
    }
    return true;
}

const Movie::Track* Movie::track(bool video, const char* name) const {
    for (auto& t : tracks) if (t.video == video && t.type != "other" && (!name || t.name == name)) return &t;
    return nullptr;
}

Movie readMovie(HANDLE file) {
    Movie movie;
    std::vector<Timing> timings;
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(file, &length)) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "file size"};
    const uint64_t end = (uint64_t)length.QuadPart;
    Bytes data;
    for (uint64_t at = 0; at + 8 <= end;) {
        uint8_t head[16];
        const size_t begin = (size_t)std::min<uint64_t>(16, end - at);
        if (!readFrom(file, at, head, begin)) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "reading the file"};
        Reader r(head, begin);
        uint64_t size = r.take(4), skip = 8;
        const uint32_t type = r.u32();
        if (size == 1) size = r.take(8), skip = 16;
        if (!size || size > end - at) size = end - at;  // the last one may still be growing
        if (size < skip) break;
        if (type == four("moov") || type == four("moof")) {
            if (size > 512 << 20) throw Failure{E_FAIL, "the index of the file is too large"};
            data.resize(size_t(size - skip));
            if (!readFrom(file, at + skip, data.data(), data.size())) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "reading the file"};
            Reader inside(data.data(), data.size()), box;
            if (type == four("moof")) readFragment(inside, at, movie, timings);
            else {
                r = inside.find("mvhd");
                const uint64_t version = r.take(4) >> 24;
                r.skip(version ? 16 : 8);
                const uint32_t rate = std::max(1u, r.u32());
                Reader rest = inside;
                while (uint32_t t = rest.box(box)) if (t == four("trak")) readTrack(box, rate, movie.tracks.emplace_back(), timings.emplace_back());
                rest = inside.find("mvex");
                while (uint32_t t = rest.box(box)) {
                    if (t != four("trex")) continue;
                    box.skip(4);
                    const uint32_t id = box.u32();
                    box.skip(4);
                    for (auto& timing : timings) if (timing.id == id) timing.lasts = box.u32(), timing.size = box.u32(), timing.flags = box.u32();
                }
            }
        }
        at += size;
    }
    if (movie.tracks.empty()) throw Failure{E_FAIL, "no MP4 index"};
    // While a recording runs, or after a crash, the last pieces may be known but not there yet.
    for (auto& t : movie.tracks) while (!t.pieces.empty() && t.pieces.back().at + t.pieces.back().size > end) t.pieces.pop_back();
    // What comes before the first key frame refers to pictures that are not there.
    for (auto& t : movie.tracks) {
        const auto key = std::ranges::find_if(t.pieces, &Movie::Piece::key);
        if (!t.video || key == t.pieces.end()) continue;
        const Ticks begins = key->time;
        for (auto& p : t.pieces) if (p.time >= 0 && p.time < begins) p.time -= begins;
    }
    // The picture says how long it all lasts.
    for (bool video : {true, false}) {
        for (size_t i = 0; i < movie.tracks.size(); i++) {
            auto& t = movie.tracks[i];
            if (t.video != video || t.type == "other") continue;
            Ticks last = 0;
            for (auto& p : t.pieces) last = std::max(last, p.time + p.lasts);
            if (timings[i].shown) last = std::min(last, timings[i].wait + timings[i].shown);
            movie.length = std::max(movie.length, last);
        }
        if (movie.length) break;
    }
    return movie;
}

int64_t mp4Duration(const std::wstring& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    LARGE_INTEGER length{};
    if (!file || !GetFileSizeEx(file.get(), &length)) return 0;
    uint64_t at = 0, end = (uint64_t)length.QuadPart;
    for (int guard = 0; at + 8 <= end && guard < 100'000; guard++) {
        uint8_t head[48];
        if (!readFrom(file.get(), at, head, 8)) return 0;
        Reader r(head, 16);
        uint64_t size = r.take(4), skip = 8;
        const uint32_t type = r.u32();
        if (size == 1) {
            if (!readFrom(file.get(), at + 8, head + 8, 8)) return 0;
            size = r.take(8);
            skip = 16;
        }
        if (!size) size = end - at;
        if (size < skip) return 0;
        if (type == four("moov")) {
            at += skip;
            continue;
        }
        if (type == four("mvhd")) {
            if (!readFrom(file.get(), at + skip, head, 32)) return 0;
            r = Reader(head, 32);
            const bool large = r.take(4) >> 24 == 1;
            r.skip(large ? 16 : 8);
            const uint64_t rate = r.take(4), units = r.take(large ? 8 : 4);
            return rate ? int64_t(units * 1000 / rate) : 0;
        }
        at += size;
    }
    return 0;
}
