#include "recording.h"
#include <map>

namespace {

int64_t samplesBetween(Ticks from, Ticks to) { return ((to - from) * kAudioRate + kSecond / 2) / kSecond; }

}  // namespace

// ---------------------------------------------------------------- recording

Recording::Recording(std::wstring path, const VideoFormat& video, std::vector<AudioFormat> audio, Ticks from, std::function<void(const Result&)> finished)
    : path_(std::move(path)), format_(video), audio_(std::move(audio)), from_(from), done_(std::move(finished)), sound_(audio_.size()), padding_(video) {
    if (!file_.open(path_)) throw Failure{HRESULT_FROM_WIN32(file_.error()), "cannot create the file"};
    thread_ = std::thread([this] { run(); });
}

Recording::~Recording() {
    sourceEnded();
    thread_.join();
}

void Recording::video(const VideoPacket& packet) {
    std::lock_guard guard(lock_);
    if (packet.time < from_ || (!first_ && !packet.key)) return;
    if (!first_) first_ = packet.time;
    if (packet.time < first_) return;
    frames_.push_back(packet);
    if (packet.key || packet.time > end_) news_.notify_one();
}

void Recording::sound(int track, const SoundPacket& packet, Ticks time) {
    if (track >= (int)sound_.size()) return;
    std::lock_guard guard(lock_);
    soundUntil_ = std::max(soundUntil_, time);
    if (time < from_ - 100 * kMs) return;
    sound_[track].push_back({packet, time});
    if (end_ != INT64_MAX) news_.notify_one();
}

void Recording::stop(Ticks at) {
    std::lock_guard guard(lock_);
    if (end_ == INT64_MAX) stopped_ = now();
    end_ = std::min(end_, at);
    news_.notify_one();
}

void Recording::sourceEnded() {
    std::lock_guard guard(lock_);
    ended_ = true;
    news_.notify_one();
}

// Writes one group of pictures with the sound that has arrived so far. Without a `next` picture the file ends here.
void Recording::writeGroup(std::vector<VideoPacket>& group, const VideoPacket* next) {
    // At the very end sound may be left over without any picture.
    if (group.empty() && (next || !open_)) return;
    std::vector<std::vector<Sample>> runs(1 + audio_.size());
    if (!open_) firstIndex_ = group[0].index;
    for (size_t i = 0; i < group.size(); i++) {
        auto& p = group[i];
        // A picture stays until the following one, which is further away if some had to be skipped.
        int64_t following = i + 1 < group.size() ? group[i + 1].index : next ? next->index : p.index + 1;
        Sample s;
        s.data = std::move(p.data);
        s.key = p.key;
        s.duration = uint32_t((following - p.index) * format_.frame);
        s.padding = padding_.after(s);
        lastIndex_ = p.index;
        runs[0].push_back(std::move(s));
    }

    Ticks ending = first_ + (lastIndex_ - firstIndex_ + 1) * kSecond * format_.frame / format_.rate + 60 * kMs;
    {
        std::lock_guard guard(lock_);
        if (!open_) {
            audioSkip_.assign(audio_.size(), 0);
            for (size_t t = 0; t < sound_.size(); t++) {
                // Start one packet early: a decoder needs it to get going, and nobody hears it.
                auto& queue = sound_[t];
                while (queue.size() > 2 && queue[2].time <= first_) queue.pop_front();
                if (!queue.empty()) audioSkip_[t] = std::max<int64_t>(0, samplesBetween(queue[0].time, first_));
            }
        }
        for (size_t t = 0; t < sound_.size(); t++) {
            auto& queue = sound_[t];
            while (!queue.empty() && (next || queue.front().time < ending)) {
                Sample s;
                s.data = std::move(queue.front().packet.data);
                s.duration = kAudioFrame;
                runs[t + 1].push_back(std::move(s));
                queue.pop_front();
            }
        }
    }
    if (!open_) {
        file_.begin(format_, audio_, audioSkip_);
        open_ = true;
    }
    file_.fragment(runs);
    size_ = file_.size();
    group.clear();
}

void Recording::run() {
    ThreadBoost boost(L"Distribution", L"Frame recording");
    std::vector<VideoPacket> group;
    bool ending = false;
    Ticks end = INT64_MAX, newest = 0, spaceChecked = 0;
    DWORD problem = 0;
    while (!ending) {
        std::vector<VideoPacket> batch;
        {
            std::unique_lock guard(lock_);
            news_.wait_for(guard, std::chrono::milliseconds(200));
            batch.assign(std::make_move_iterator(frames_.begin()), std::make_move_iterator(frames_.end()));
            frames_.clear();
            for (auto& packet : batch) newest = std::max(newest, packet.time);
            // The file is complete once picture and sound have both passed its end.
            end = end_;
            bool complete = newest > end && (audio_.empty() || soundUntil_ >= end);
            ending = ended_ || complete || (end != INT64_MAX && now() > stopped_ + 2 * kSecond);
        }
        for (auto& packet : batch) {
            if (packet.time > end) break;
            if (packet.key) writeGroup(group, &packet);
            group.push_back(std::move(packet));
        }
        Ticks t = now();
        if (!ending && t - spaceChecked > 5 * kSecond) {
            spaceChecked = t;
            ULARGE_INTEGER left;
            if (GetDiskFreeSpaceExW(path_.substr(0, path_.find_last_of(L'\\')).c_str(), &left, nullptr, nullptr) && left.QuadPart < 300'000'000ull) {
                problem = ERROR_DISK_FULL;
                ending = true;
            }
        }
        if (file_.error()) ending = true;
    }
    // The end may have been announced after later pictures had come.
    group.erase(std::find_if(group.begin(), group.end(), [&](auto& p) { return p.time > end; }), group.end());
    writeGroup(group, nullptr);
    int64_t shown = open_ ? (lastIndex_ - firstIndex_ + 1) * format_.frame : 0;
    file_.finish(shown);
    Result result;
    result.path = path_;
    result.size = file_.size();
    result.milliseconds = shown * 1000 / format_.rate;
    result.error = file_.error() ? file_.error() : problem;
    if (!open_) DeleteFileW(path_.c_str());  // not a single picture
    logLine("recording: %lld ms, %llu bytes, error %lu", result.milliseconds, result.size, result.error);
    finished_ = true;
    if (done_) done_(result);
}

// ---------------------------------------------------------------- replay

Replay::Replay(const VideoFormat& video, std::vector<AudioFormat> audio, Ticks interval, int seconds)
    : format_(video), audio_(std::move(audio)), interval_(interval), wanted_(int64_t(seconds) * video.rate / video.frame), sound_(audio_.size()) {}

Replay::Part* Replay::partAt(Ticks time, uint64_t* number) {
    for (size_t i = parts_.size(); i-- > 0;)
        if (time >= parts_[i].start) {
            if (time >= parts_[i].end) return nullptr;
            *number = firstPart_ + i;
            return &parts_[i];
        }
    return nullptr;
}

int64_t Replay::frames() const {
    int64_t n = 0;
    for (auto& p : parts_) if (p.keyed) n += p.last - p.first + 1;
    return n;
}

void Replay::video(const VideoPacket& packet) {
    std::lock_guard guard(lock_);
    uint64_t number = 0;
    Part* part = partAt(packet.time, &number);
    if (!part) return;
    if (!part->keyed) {
        if (!packet.key) return;
        part->keyed = true;
        part->first = packet.index;
    }
    part->last = packet.index;
    frames_.push_back({packet, number});
    bytes_ += packet.data.size();
    if (packet.key) trim();
}

void Replay::trim() {
    while (true) {
        size_t next = 1;
        while (next < frames_.size() && !frames_[next].packet.key) next++;
        if (next >= frames_.size()) break;
        auto& following = frames_[next];
        Part& front = parts_[size_t(frames_[0].part - firstPart_)];
        int64_t gone = following.part == frames_[0].part ? following.packet.index - front.first : front.last - front.first + 1;
        if (frames() - gone < wanted_) break;
        if (following.part == frames_[0].part) front.first = following.packet.index;
        for (size_t i = 0; i < next; i++) {
            bytes_ -= frames_.front().packet.data.size();
            frames_.pop_front();
        }
        while (firstPart_ < frames_[0].part) {
            parts_.pop_front();
            firstPart_++;
        }
    }
    if (frames_.empty()) return;
    Ticks oldest = frames_[0].packet.time - 100 * kMs;
    for (auto& queue : sound_)
        while (!queue.empty() && queue.front().time < oldest) {
            bytes_ -= queue.front().packet.data.size();
            queue.pop_front();
        }
}

void Replay::sound(int track, const SoundPacket& packet, Ticks time) {
    if (track >= (int)sound_.size()) return;
    std::lock_guard guard(lock_);
    // A little margin on both sides lets the clip join two stretches cleanly.
    for (auto& part : parts_) {
        if (time < part.start - 60 * kMs || (part.end != INT64_MAX && time > part.end + 60 * kMs)) continue;
        sound_[track].push_back({packet, time});
        bytes_ += packet.data.size();
        return;
    }
}

void Replay::resume(Ticks at) {
    std::lock_guard guard(lock_);
    if (!parts_.empty() && parts_.back().end == INT64_MAX) return;
    // Forget a stretch that never got a picture.
    if (!parts_.empty() && !parts_.back().keyed) parts_.pop_back();
    parts_.push_back({at});
}

void Replay::pause(Ticks at) {
    std::lock_guard guard(lock_);
    if (!parts_.empty() && parts_.back().end == INT64_MAX) parts_.back().end = at;
}

void Replay::clear() {
    std::lock_guard guard(lock_);
    bool running = !parts_.empty() && parts_.back().end == INT64_MAX;
    frames_.clear();
    for (auto& queue : sound_) queue.clear();
    firstPart_ += parts_.size();
    parts_.clear();
    bytes_ = 0;
    if (running) parts_.push_back({now()});
}

void Replay::setSeconds(int seconds) {
    std::lock_guard guard(lock_);
    wanted_ = int64_t(seconds) * format_.rate / format_.frame;
}

double Replay::seconds() {
    std::lock_guard guard(lock_);
    return std::min(frames(), wanted_) * double(format_.frame) / format_.rate;
}

uint64_t Replay::bytes() {
    std::lock_guard guard(lock_);
    return bytes_;
}

bool Replay::reached(Ticks moment) {
    std::lock_guard guard(lock_);
    return !frames_.empty() && frames_.back().packet.time + interval_ >= moment &&
           std::ranges::all_of(sound_, [&](auto& queue) { return !queue.empty() && packetTime(queue.back().time, 1) >= moment; });
}

Clip Replay::collect(Ticks until) {
    Clip clip;
    clip.video = format_;
    std::vector<Kept> frames;
    std::vector<std::vector<SoundPiece>> sound(sound_.size());
    int64_t stays = 1;  // how long the last picture is to be seen
    {
        std::lock_guard guard(lock_);
        for (auto& f : frames_) {
            if (f.packet.time > until) {
                if (!frames.empty() && f.part == frames.back().part)
                    stays = std::min(f.packet.index - frames.back().packet.index, (until - frames.back().packet.time) / interval_ + 1);
                break;
            }
            frames.push_back(f);
        }
        for (size_t t = 0; t < sound_.size(); t++) sound[t].assign(sound_[t].begin(), sound_[t].end());
    }
    if (frames.empty()) return clip;

    // Lay the stretches end to end.
    struct Span { int64_t first, last, base; Ticks start; };  // the first and last picture, and how many are shown before them
    std::vector<Span> spans;
    Padding padding(format_);
    const int64_t frame = format_.frame;
    for (size_t i = 0; i < frames.size(); i++) {
        const VideoPacket& p = frames[i].packet;
        if (!i || frames[i].part != frames[i - 1].part) spans.push_back({p.index, p.index, i ? spans.back().base + spans.back().last - spans.back().first + 1 : 0, p.time});
        const bool last = i + 1 == frames.size(), joined = !last && frames[i + 1].part == frames[i].part;
        const int64_t lasts = joined ? frames[i + 1].packet.index - p.index : last ? stays : 1;
        spans.back().last = p.index + (joined ? 0 : lasts - 1);
        Sample s;
        s.data = p.data;
        s.key = p.key;
        s.duration = uint32_t(lasts * frame);
        s.padding = padding.after(s);
        clip.frames.push_back(std::move(s));
    }
    clip.shownVideo = (spans.back().base + spans.back().last - spans.back().first + 1) * frame;

    // The extra tracks are only worth keeping if the microphone was on.
    bool voice = !sound.empty() && std::any_of(sound[0].begin(), sound[0].end(), [](auto& s) { return s.packet.voice; });
    size_t tracks = voice ? sound.size() : std::min<size_t>(sound.size(), 1);
    double perFrame = double(kAudioRate) * frame / format_.rate;
    for (size_t t = 0; t < tracks; t++) {
        std::map<int64_t, const SoundPiece*> byNumber;
        for (auto& s : sound[t]) byNumber[s.packet.number] = &s;
        std::vector<Sample> samples;
        int64_t skip = 0;
        if (!byNumber.empty()) {
            const SoundPiece& any = sound[t].front();
            auto put = [&](int64_t number) {
                auto found = byNumber.find(number);
                Sample s;
                s.data = found == byNumber.end() ? silentPacket() : found->second->packet.data;
                s.duration = kAudioFrame;
                samples.push_back(std::move(s));
            };
            for (size_t i = 0; i < spans.size(); i++) {
                // Output moments, in sound samples from the start of the picture.
                double from = spans[i].base * perFrame, to = (spans[i].base + spans[i].last - spans[i].first + 1) * perFrame;
                double have = double(samples.size()) * kAudioFrame - skip;
                // The next packet will be heard at `have`: find the one recorded at that moment.
                double wanted = double(spans[i].start - any.time) * kAudioRate / kSecond + (i ? have - from : 0);
                int64_t number = any.packet.number + (i ? std::llround(wanted / kAudioFrame) : (int64_t)std::floor(wanted / kAudioFrame) - 1);
                if (!i) {
                    skip = std::llround(wanted - double(number - any.packet.number) * kAudioFrame);
                    have = -double(skip);
                }
                while (have < to) {
                    put(number++);
                    have += kAudioFrame;
                }
            }
        }
        clip.audio.push_back(audio_[t]);
        clip.sound.push_back(std::move(samples));
        clip.audioSkip.push_back(skip);
    }
    return clip;
}
