#include "clip.h"
#include "decoder.h"
#include "library.h"
#include <optional>
#include "psPicture.h"
#include "vsScreen.h"

namespace {

// Whoever wants to rename, delete or go on writing the file may do so.
Handle openFile(const std::wstring& path) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr));
    if (!file) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "opening the file"};
    return file;
}

}  // namespace

// ---------------------------------------------------------------- pictures on the card

struct ClipPlayer::Card {
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11VertexShader> screen;
    ComPtr<ID3D11PixelShader> picture;
    ComPtr<ID3D11SamplerState> smooth;
    ComPtr<ID3D11Buffer> look;
    LUID luid{};

    explicit Card(IDXGIAdapter* which) : adapter(which) {
        check(D3D11CreateDevice(which, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "graphics device");
        ComPtr<IDXGIDevice> priority;
        if (SUCCEEDED(device.As(&priority))) priority->SetGPUThreadPriority(7);  // a picture is little work, and a game below the menu would let it wait
        check(device->CreateVertexShader(vsScreen, sizeof vsScreen, nullptr, &screen), "shader");
        check(device->CreatePixelShader(psPicture, sizeof psPicture, nullptr, &picture), "shader");
        D3D11_SAMPLER_DESC filter{};
        filter.Filter = D3D11_FILTER_MIN_MAG_LINEAR_MIP_POINT;
        filter.AddressU = filter.AddressV = filter.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        check(device->CreateSamplerState(&filter, &smooth), "sampler");
        D3D11_BUFFER_DESC size{sizeof(VideoDecoder::Look), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
        check(device->CreateBuffer(&size, nullptr, &look), "buffer");
        luid = luidOf(which);
    }

    static LUID luidOf(IDXGIAdapter* which) {
        DXGI_ADAPTER_DESC desc{};
        if (which) which->GetDesc(&desc);
        return desc.AdapterLuid;
    }

    // The clip is over. The driver keeps the memory for the next one unless it is told not to.
    void rest() {
        context->ClearState();
        context->Flush();
        ComPtr<IDXGIDevice3> tidy;
        if (SUCCEEDED(device.As(&tidy))) tidy->Trim();
    }

    void draw(const VideoDecoder& from, const Slot& slot) {
        check(slot.right->AcquireSync(0, 2000), "right to a picture");
        const D3D11_VIEWPORT whole{0, 0, (float)from.width(), (float)from.height(), 0, 1};
        ID3D11ShaderResourceView* planes[] = {from.luma(), from.chroma()};
        context->UpdateSubresource(look.Get(), 0, nullptr, &from.look(), 0, 0);
        context->OMSetRenderTargets(1, slot.target.GetAddressOf(), nullptr);
        context->RSSetViewports(1, &whole);
        context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context->VSSetShader(screen.Get(), nullptr, 0);
        context->PSSetShader(picture.Get(), nullptr, 0);
        context->PSSetShaderResources(1, 2, planes);
        context->PSSetSamplers(0, 1, smooth.GetAddressOf());
        context->PSSetConstantBuffers(1, 1, look.GetAddressOf());
        context->Draw(3, 0);
        context->ClearState();
        slot.right->ReleaseSync(0);
        context->Flush();
    }
};

// ---------------------------------------------------------------- one track of sound

class ClipPlayer::Voice {
public:
    Voice(HANDLE file, const Movie::Track& track) : file_(file), track_(track), decoder_(track.type == "mp4a" ? track.headers : throw Failure{E_NOTIMPL, "sound of the type " + track.type}) {
        // Only the first packets tell for sure what comes out.
        while (ready_.empty() && next_ < std::min<size_t>(8, track.pieces.size())) more();
    }
    int rate() const { return decoder_.rate(); }
    int channels() const { return decoder_.channels(); }

    // Moments of the clip, counted from its beginning. Where there is no sound it is silent.
    void take(int64_t at, float* out, int frames) {
        const int channels = this->channels();
        if (at != at_) {
            // A packet can only be decoded properly after the one before it.
            const auto& pieces = track_.pieces;
            const Ticks time = Ticks(double(at) * kSecond / rate());
            const size_t after = size_t(std::upper_bound(pieces.begin(), pieces.end(), time, [](Ticks t, auto& p) { return t < p.time; }) - pieces.begin());
            next_ = after > 3 ? after - 3 : 0;
            decoder_.restart();
            finished_ = false;
            ready_.clear();
            readyAt_ = next_ < pieces.size() ? momentOf(pieces[next_].time) : 0;
            at_ = at;
        }
        while (frames) {
            const int64_t have = int64_t(ready_.size() / channels), from = at_ - readyAt_;
            int n;
            if (from >= have) {
                if (more()) continue;
                std::fill_n(out, frames * channels, 0.f);
                n = frames;
            } else if (from < 0) {
                n = (int)std::min<int64_t>(frames, -from);
                std::fill_n(out, n * channels, 0.f);
            } else {
                n = (int)std::min<int64_t>(frames, have - from);
                memcpy(out, &ready_[size_t(from) * channels], size_t(n) * channels * 4);
            }
            out += n * channels;
            frames -= n;
            at_ += n;
        }
        if (const int64_t used = at_ - readyAt_; used > rate() && size_t(used) * channels <= ready_.size()) {
            ready_.erase(ready_.begin(), ready_.begin() + size_t(used) * channels);
            readyAt_ = at_;
        }
    }

private:
    int64_t momentOf(Ticks time) const { return std::llround(double(time) * rate() / kSecond); }
    bool more() {
        if (next_ >= track_.pieces.size()) {
            if (std::exchange(finished_, true)) return false;
            decoder_.finish(ready_);
            return true;
        }
        const auto& piece = track_.pieces[next_++];
        data_.resize(piece.size);
        if (!readFrom(file_, piece.at, data_.data(), data_.size())) return false;
        const size_t had = ready_.size();
        decoder_.decode(data_.data(), data_.size(), ready_);
        // The packet before this one has come out. Where the file leaves something out after it, it is silent.
        if (const int64_t came = int64_t((ready_.size() - had) / channels())) {
            const int64_t gap = momentOf(piece.time) - momentOf(track_.pieces[next_ - 2].time) - came;
            if (gap > 64 && gap < rate() * 60ll) ready_.resize(ready_.size() + size_t(gap) * channels());
        }
        return true;
    }
    HANDLE file_;
    const Movie::Track& track_;
    AacDecoder decoder_;
    std::vector<float> ready_;
    int64_t readyAt_ = 0, at_ = INT64_MIN;
    size_t next_ = 0;
    bool finished_ = false;
    Bytes data_;
};

// ---------------------------------------------------------------- what is wanted

ClipPlayer::ClipPlayer(std::function<void()> news) : news_(std::move(news)), soundNews_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    pictureThread_ = std::thread([this] { pictures(); });
    soundThread_ = std::thread([this] { sounds(); });
}

ClipPlayer::~ClipPlayer() {
    {
        std::lock_guard guard(lock_);
        stop_ = true;
    }
    wake();
    pictureThread_.join();
    soundThread_.join();
    forget();
}

void ClipPlayer::wake() {
    pictureNews_.notify_all();
    SetEvent(soundNews_.get());
}

// Whoever names the parts may have rounded: every end lies where a picture begins. Needs the lock.
void ClipPlayer::arrange() {
    parts_.clear();
    if (times_.empty()) return;              // that follows when the file has been read
    auto nearest = [&](Ticks t) {
        auto at = std::lower_bound(times_.begin(), times_.end(), t);
        if (at == times_.end() || (at != times_.begin() && t - at[-1] < *at - t)) --at;
        return *at;
    };
    for (auto& p : asked_) {
        const Span s{nearest(p.from), nearest(p.to)};
        if (s.to <= s.from || (!parts_.empty() && s.from < parts_.back().from)) continue;
        if (!parts_.empty() && s.from <= parts_.back().to) parts_.back().to = std::max(parts_.back().to, s.to);
        else parts_.push_back(s);
    }
}

Ticks ClipPlayer::played(Ticks place) const {
    if (parts_.empty()) return place;
    Ticks sum = 0;
    for (auto& p : parts_) {
        if (place <= p.from) break;
        sum += std::min(place, p.to) - p.from;
    }
    return sum;
}

Ticks ClipPlayer::placeOf(Ticks played) const {
    if (parts_.empty()) return std::min(played, length_);
    for (auto& p : parts_) {
        if (played < p.to - p.from) return p.from + played;
        played -= p.to - p.from;
    }
    return parts_.back().to;
}

// Goes to another place in the clip. Needs the lock.
void ClipPlayer::jump(Ticks to, bool dragging) {
    jumps_++;
    if (playing_) to = placeOf(played(to));  // what was taken out can be looked at, but it is not played
    target_ = held_ = length_ ? std::clamp<Ticks>(to, 0, length_) : std::max<Ticks>(to, 0);  // before the file has been read, nobody knows how long it is
    dragging_ = dragging;
    runs_ = false;
    const Ticks place = std::min(target_, last_);
    auto right = [&](auto& slot) { return slot && slot->opened == opened_ && slot->time <= place && place < slot->end; };
    // Near by, the right picture may be there already: the one that is seen, or one of those that are ready.
    if (settled_ && right(shown_.slot) && (shots_.empty() || !shots_.front().first)) return dragging ? void() : settle();
    if (auto ready = std::ranges::find_if(shots_, [&](auto& s) { return right(s.slot); }); settled_ && ready != shots_.end()) {
        for (auto s = shots_.begin(); s != ready; ++s) free_.push_back(std::move(s->slot));
        shots_.erase(shots_.begin(), ready);
        shots_.front().first = true;
        return dragging ? void() : settle();
    }
    // While the user is dragging, a picture that has just come is still welcome, although it is wanted somewhere else already.
    for (auto& s : shots_) if (!dragging || !s.first) free_.push_back(std::move(s.slot));
    std::erase_if(shots_, [](auto& s) { return !s.slot; });
    work_ = jumps_;
    settled_ = false;
}

// The right picture is there. Needs the lock.
void ClipPlayer::settle() {
    settled_ = true;
    if (!dragging_) arrived_ = jumps_;
}

void ClipPlayer::open(const std::wstring& path, bool still, Graphics& graphics, Ticks from, bool play) {
    ComPtr<IDXGIDevice> device;
    ComPtr<IDXGIAdapter> adapter;
    if (SUCCEEDED(graphics.device()->QueryInterface(IID_PPV_ARGS(&device)))) device->GetAdapter(&adapter);
    close();
    {
        std::lock_guard guard(lock_);
        opened_++;
        path_ = path;
        still_ = still;
        adapter_ = adapter;
        state_ = Status::Opening;
        asked_.clear();
        jump(0, false);
        target_ = held_ = from;              // how long the clip is, turns out later
        playing_ = play && !still;
        openedAt_ = now();
    }
    wake();
}

void ClipPlayer::close() {
    Numbers numbers;
    int width = 0, height = 0;
    {
        std::lock_guard guard(lock_);
        if (state_ == Status::Open && !still_) width = width_, height = height_;
        numbers = numbers_;
        held_ = placeAt(now());
        runs_ = playing_ = false;
        opened_++;
        path_.clear();
        state_ = Status::Closed;
        movie_.reset();
        length_ = last_ = 0;
        times_.clear();
        parts_.clear();
        width_ = height_ = 0;
        hasSound_ = hasVoice_ = odd_ = settled_ = false;
        shots_.clear();
        free_.clear();
        numbers_ = {};
    }
    seen_.clear();
    wake();
    if (width) logLine("clip: %dx%d, first picture after %.0f ms, %lld shown, %lld skipped", width, height, numbers.toFirst, numbers.shown, numbers.late);
}

void ClipPlayer::follow(std::vector<Span> parts) {
    {
        std::lock_guard guard(lock_);
        if (path_.empty() || still_ || parts == asked_) return;
        const Ticks place = placeAt(now());
        const std::vector<Span> before = std::exchange(parts_, {});
        asked_ = std::move(parts);
        arrange();
        if (parts_ == before) return;
        // The pictures that lie ready may not be the next ones any more.
        for (auto& s : shots_) free_.push_back(std::move(s.slot));
        shots_.clear();
        settled_ = false;
        jump(place, false);
    }
    wake();
}

void ClipPlayer::play(bool on) {
    {
        std::lock_guard guard(lock_);
        if (path_.empty() || still_ || playing_ == on) return;
        playing_ = on;
        if (!on) {
            held_ = placeAt(now());
            runs_ = false;
        } else if (length_) {
            const Ticks from = placeOf(held_ >= end() ? 0 : played(held_));
            if (from != held_) jump(from, false);
        }
    }
    wake();
}

void ClipPlayer::seek(Ticks to, bool dragging) {
    {
        std::lock_guard guard(lock_);
        if (path_.empty() || still_) return;
        jump(to, dragging);
    }
    wake();
}

ClipPlayer::Status ClipPlayer::status(Ticks at) {
    std::lock_guard guard(lock_);
    return {state_, playing_, hasSound_, hasVoice_, placeAt(at), length_, width_, height_, odd_};
}

int ClipPlayer::number(Ticks time) {
    std::lock_guard guard(lock_);
    return int(std::ranges::lower_bound(times_, time) - times_.begin());
}

ClipPlayer::Numbers ClipPlayer::numbers() {
    std::lock_guard guard(lock_);
    return numbers_;
}

// ---------------------------------------------------------------- the side that draws

ID2D1Bitmap* ClipPlayer::picture(Graphics& graphics, Ticks at) {
    std::shared_ptr<Slot> next;
    bool old = false, room = false;
    {
        std::lock_guard guard(lock_);
        const Ticks place = placeAt(at);
        // The newest one whose time has come. Those before it are too late.
        while (!shots_.empty() && (shots_.front().first || shots_.front().slot->time <= place)) {
            if (next) free_.push_back(std::move(next)), room = true;
            next = std::move(shots_.front().slot);
            shots_.pop_front();
            numbers_.shown++;
        }
        old = shown_.slot && shown_.slot->opened != opened_ && state_ != Status::Closed;
    }
    if (room) pictureNews_.notify_all();
    if (next) {
        auto known = std::ranges::find_if(seen_, [&](auto& s) { return s.slot == next; });
        Seen seen;
        if (known != seen_.end()) seen = *known;
        else {
            ComPtr<ID3D11Texture2D> texture;
            ComPtr<IDXGISurface> surface;
            seen.slot = next;
            if (SUCCEEDED(graphics.device()->OpenSharedResource(next->shared, IID_PPV_ARGS(&texture))) && SUCCEEDED(texture.As(&surface)) && SUCCEEDED(texture.As(&seen.right)))
                seen.bitmap = graphics.shared(surface.Get());
            if (seen.bitmap) seen_.push_back(seen);
        }
        if (seen.bitmap && seen.right->AcquireSync(0, 100) == S_OK) {
            if (shown_.slot) left_.push_back(std::move(shown_));
            shown_ = std::move(seen);
            old = false;
        } else {
            // The card is too busy to hand it over. Its place is free again, and somebody may be waiting for that.
            std::unique_lock guard(lock_);
            if (next->opened == opened_) free_.push_back(next);
            guard.unlock();
            pictureNews_.notify_all();
        }
    }
    return old ? nullptr : shown_.bitmap.Get();
}

Ticks ClipPlayer::next() {
    std::lock_guard guard(lock_);
    const Ticks soon = now() + 4 * kMs;
    if (shots_.empty()) return playing_ ? soon : INT64_MAX;
    const Shot& shot = shots_.front();
    if (shot.first) return 0;
    if (runs_) return since_ + played(shot.slot->time) - played(held_);
    // It stands still. One that belongs to this place has only come late.
    return shot.slot->time <= held_ ? 0 : playing_ ? soon : INT64_MAX;
}

void ClipPlayer::drawn() {
    if (left_.empty()) return;
    for (auto& s : left_) s.right->ReleaseSync(0);
    {
        std::lock_guard guard(lock_);
        for (auto& s : left_) if (s.slot->opened == opened_) free_.push_back(s.slot);
    }
    left_.clear();
    pictureNews_.notify_all();
}

void ClipPlayer::forget() {
    if (shown_.slot) left_.push_back(std::move(shown_));
    shown_ = {};
    drawn();
    seen_.clear();
}

// ---------------------------------------------------------------- the thread of the pictures

void ClipPlayer::pictures() {
    ComThread com;
    SetThreadDescription(GetCurrentThread(), L"Frame clip pictures");
    uint64_t opened = 0;
    std::optional<Card> card;                // stays for a while, because the next clip often comes at once
    while (true) {
        std::wstring path;
        ComPtr<IDXGIAdapter> adapter;
        bool still = false;
        {
            std::unique_lock guard(lock_);
            auto news = [&] { return stop_ || opened_ != opened; };
            if (card && !pictureNews_.wait_for(guard, std::chrono::seconds(10), news)) {
                guard.unlock();
                card.reset();
                guard.lock();
            }
            pictureNews_.wait(guard, news);
            if (stop_) return;
            opened = opened_;
            path = path_;
            adapter = adapter_;
            still = still_;
        }
        if (path.empty()) continue;
        auto failed = [&](const char* what, HRESULT code) {
            logLine("clip: %s %08lx", what, code);
            std::lock_guard guard(lock_);
            if (opened_ != opened) return;
            state_ = Status::Failed;
            playing_ = runs_ = false;
        };
        try {
            const LUID wanted = Card::luidOf(adapter.Get());
            if (card && (memcmp(&card->luid, &wanted, sizeof wanted) || card->device->GetDeviceRemovedReason() != S_OK)) card.reset();
            if (!card) card.emplace(adapter.Get());
            if (still) showStill(opened, path, *card);
            else showClip(opened, path, *card);
            card->rest();
        } catch (const Failure& f) { failed(f.what.c_str(), f.code); card.reset(); } catch (const std::exception& e) { failed(e.what(), E_FAIL); card.reset(); }
        news_();
    }
}

std::shared_ptr<ClipPlayer::Slot> ClipPlayer::newSlot(uint64_t opened, Card& card, int width, int height) {
    auto slot = std::make_shared<Slot>();
    slot->opened = opened;
    D3D11_TEXTURE2D_DESC desc{(UINT)width, (UINT)height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0,
                              D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX};
    check(card.device->CreateTexture2D(&desc, nullptr, &slot->texture), "picture");
    check(card.device->CreateRenderTargetView(slot->texture.Get(), nullptr, &slot->target), "picture");
    check(slot->texture.As(&slot->right), "picture");
    ComPtr<IDXGIResource> resource;
    check(slot->texture.As(&resource), "picture");
    check(resource->GetSharedHandle(&slot->shared), "picture");
    return slot;
}

void ClipPlayer::showStill(uint64_t opened, const std::wstring& path, Card& card) {
    auto picture = readPicture(path, 8192);
    if (!picture) throw Failure{E_FAIL, "the picture cannot be read"};
    auto slot = newSlot(opened, card, picture->width, picture->height);
    check(slot->right->AcquireSync(0, 2000), "right to a picture");
    card.context->UpdateSubresource(slot->texture.Get(), 0, nullptr, picture->pixels.data(), picture->width * 4, 0);
    slot->right->ReleaseSync(0);
    card.context->Flush();
    std::unique_lock guard(lock_);
    if (opened_ != opened) return;
    shots_.push_back({slot, true});
    width_ = picture->width;
    height_ = picture->height;
    state_ = Status::Open;
    numbers_.toFirst = double(now() - openedAt_) / kMs;
}

void ClipPlayer::showClip(uint64_t opened, const std::wstring& path, Card& card) {
    Handle file = openFile(path);
    auto movie = std::make_shared<const Movie>(readMovie(file.get()));
    const Movie::Track* track = movie->track(true);
    if (!track || track->pieces.empty() || !movie->length) throw Failure{E_FAIL, "there is no video in the file"};
    const auto& pieces = track->pieces;
    std::vector<size_t> keys;
    std::vector<Ticks> times;
    Ticks last = 0, ending = 0;              // when the last picture begins and ends
    for (size_t i = 0; i < pieces.size(); i++) {
        if (pieces[i].key || !i) keys.push_back(i);
        if (pieces[i].time >= movie->length) continue;
        if (pieces[i].time >= last) last = pieces[i].time, ending = last + pieces[i].lasts;
        if (pieces[i].time >= 0) times.push_back(pieces[i].time);
    }
    times.push_back(ending);
    std::ranges::sort(times);
    auto keyFor = [&](Ticks time) {
        auto after = std::upper_bound(keys.begin(), keys.end(), time, [&](Ticks t, size_t k) { return t < pieces[k].time; });
        return after == keys.begin() ? keys.front() : *(after - 1);
    };
    {
        std::lock_guard guard(lock_);
        if (opened_ != opened) return;
        movie_ = movie;
        length_ = movie->length;
        last_ = last;
        times_ = times;
        arrange();
        held_ = std::min(held_, length_);
        if (playing_) target_ = held_ = placeOf(played(held_));
        width_ = track->width;
        height_ = track->height;
    }
    SetEvent(soundNews_.get());
    news_();

    auto decoder = std::make_unique<VideoDecoder>(card.device.Get(), *track);
    uint64_t jump = 0;                       // the one that is being worked on
    Ticks target = 0, since = 0;
    std::vector<Span> parts;                 // what is played, as it was at this jump
    size_t part = 0;                         // where the pictures come from. The number of the parts: from none of them, then they just go on
    Ticks lower = 0, limit = INT64_MAX;      // only the pictures between these two are shown
    size_t stop = pieces.size();             // behind the last piece that is needed for that
    Ticks final = last;                      // when the last picture of all begins
    bool emptying = false;                   // the last pictures of a part are leaving the decoder
    Ticks passed = 0;                        // everything before this has come out of the decoder
    bool rough = false;                      // the user is dragging: pictures on the way there are welcome
    bool fresh = true;                       // no picture has come since the jump
    bool finished = false;
    int silent = 0;                          // pieces that were decoded before the first picture of all came out, -1 since then
    int skipped = 0;
    size_t next = 0;
    std::shared_ptr<Slot> slot;
    int slots = 0;                           // how many there are; they come one by one, because the first picture has to be quick

    // The first pictures of a part can only be decoded after those behind the key frame before them. A second decoder
    // does that in advance, while there is nothing else to do, so that one part follows the other without a pause.
    struct {
        std::unique_ptr<VideoDecoder> decoder;
        Ticks from = -1;                     // the beginning of the part, -1 while there is nothing
        size_t next = 0, stop = 0;           // the pieces that lie before it
    } ahead;
    auto prepare = [&] {
        if (rough || part + 1 >= parts.size()) return false;
        if (const Ticks from = parts[part + 1].from; ahead.from != from) {
            if (!ahead.decoder) ahead.decoder = std::make_unique<VideoDecoder>(card.device.Get(), *track);
            ahead.decoder->wanted = [](size_t) { return false; };
            ahead.decoder->restart();
            ahead.from = from;
            ahead.next = ahead.stop = keyFor(from);
            while (ahead.stop < pieces.size() && pieces[ahead.stop].time < from) ahead.stop++;
        }
        if (ahead.next >= ahead.stop) return false;
        ahead.decoder->feed(file.get(), ahead.next++);
        return true;
    };

    // A newer jump makes the current one pointless, except that something has to be seen while the user is dragging.
    auto outdated = [&] { return stop_ || opened_ != opened || (work_ != jump && !(rough && fresh && dragging_)); };

    auto within = [&](Ticks from, Ticks to) {
        lower = from;
        limit = to;
        stop = pieces.size();
        while (stop && pieces[stop - 1].time >= limit) stop--;
    };
    auto begin = [&] {
        jump = work_;
        target = std::min(target_, last);
        rough = dragging_;
        fresh = true;
        since = now();
        parts = parts_;
        final = parts.empty() ? last : *std::prev(std::lower_bound(times.begin(), times.end(), parts.back().to));
        for (part = 0; part < parts.size() && !(parts[part].from <= target && target < parts[part].to);) part++;
        within(target, part < parts.size() ? parts[part].to : INT64_MAX);
    };
    // Whether this picture is to be shown. If the decoder is on its way to the place of a newer jump already, it just goes on.
    auto useful = [&](const Movie::Piece& p) {
        if (stop_ || opened_ != opened) return false;
        if (outdated()) {
            const Ticks to = std::min(target_, last);
            if (finished || emptying || to < p.time || keyFor(to) >= next) {
                passed = INT64_MAX;          // it is lost
                return false;
            }
            begin();
        }
        return p.time >= 0 && p.time <= last && p.time < limit && (p.time + p.lasts > lower || (rough && now() - since >= 40 * kMs));
    };
    const std::function<bool(size_t)> wanted = [&](size_t number) {
        const auto& p = pieces[number];
        const Ticks end = p.time + p.lasts;
        silent = -1;
        std::unique_lock guard(lock_);
        numbers_.decoded++;
        passed = std::max(passed, end);
        if (runs_ && !fresh && p.time < final && played(end) + 30 * kMs < played(placeAt(now())) && ++skipped % 10) {
            numbers_.late++;                 // nobody would see it any more, but now and then something has to move, and the last one stays
            return false;
        }
        while (useful(p)) {
            if (!free_.empty()) {
                slot = std::move(free_.back());
                free_.pop_back();
                return true;
            }
            const int pixels = decoder->width() * decoder->height();
            if (slots < (pixels > 16'000'000 ? 4 : pixels > 4'100'000 ? 6 : 8)) {
                guard.unlock();
                slot = newSlot(opened, card, decoder->width(), decoder->height());
                slots++;
                return true;
            }
            guard.unlock();
            const bool busy = prepare();
            guard.lock();
            if (!busy) pictureNews_.wait(guard, [&] { return outdated() || !free_.empty(); });
        }
        return false;
    };
    const std::function<void(size_t)> made = [&](size_t number) {
        const auto& p = pieces[number];
        card.draw(*decoder, *slot);
        bool tell = false;
        {
            std::lock_guard guard(lock_);
            numbers_.made++;
            auto done = std::move(slot);
            if (opened_ != opened) return;
            if (!useful(p)) {
                free_.push_back(done);
                return;
            }
            const bool there = p.time + p.lasts > target;
            done->time = p.time;
            done->end = p.time + p.lasts;
            shots_.push_back({done, fresh});
            tell = fresh || !there || !runs_;
            if (state_ == Status::Opening) {
                state_ = Status::Open;
                width_ = decoder->width();
                height_ = decoder->height();
                numbers_.toFirst = double(now() - openedAt_) / kMs;
                odd_ |= decoder->bright();
            }
            fresh = false;
            since = now();
            if (there && !settled_ && work_ == jump) settle();
        }
        if (tell) {
            SetEvent(soundNews_.get());
            news_();
        }
    };

    decoder->wanted = wanted;
    decoder->made = made;
    // Goes on with another part.
    auto enter = [&](size_t which) {
        part = which;
        within(parts[part].from, parts[part].to);
        if (ahead.from == lower) {
            std::swap(decoder, ahead.decoder);
            decoder->wanted = wanted;
            decoder->made = made;
            next = ahead.next;
            ahead.from = -1;
        } else {
            decoder->restart();
            next = keyFor(lower);
        }
        passed = lower;
    };

    while (true) {
        bool moved = false, late = false;
        Ticks place = -1;
        {
            std::unique_lock guard(lock_);
            pictureNews_.wait(guard, [&] { return stop_ || opened_ != opened || work_ != jump || !finished; });
            if (stop_ || opened_ != opened) return;
            if (work_ != jump && (finished || outdated())) {
                begin();
                moved = true;
            }
            if (runs_ && !fresh && next < pieces.size()) {
                place = placeAt(now());
                late = played(place) > played(pieces[next].time) + kSecond;
            }
        }
        if (moved) {
            // What lies ahead among the same pictures is reached without starting anew.
            const size_t key = keyFor(target);
            if (finished || next <= key || passed > target) {
                decoder->restart();
                next = key;
                passed = pieces[key].time;
            }
            finished = false;
        } else if (late) {
            // Far behind, perhaps after a game had taken the card for itself: go on where the sound is.
            while (part + 1 < parts.size() && place >= limit) enter(part + 1);
            if (const size_t key = keyFor(place); key > next) {
                decoder->restart();
                next = key;
            }
        }
        // The driver says nothing about what it does not know, no pictures come, that is all.
        if (silent >= 0 && ++silent > 100) throw Failure{E_NOTIMPL, "the card cannot decode this"};
        if (next < stop) decoder->feed(file.get(), next++);
        else if (part + 1 < parts.size()) {
            emptying = true;
            decoder->finish();
            emptying = false;
            enter(part + 1);
        } else {
            decoder->finish();
            if (silent >= 0) throw Failure{E_NOTIMPL, "the card cannot decode this"};
            finished = true;
            std::lock_guard guard(lock_);
            if (!settled_ && work_ == jump) {
                settle();                    // nothing could be decoded there, but the sound may go on
                SetEvent(soundNews_.get());
            }
        }
    }
}

// ---------------------------------------------------------------- the thread of the sound

void ClipPlayer::sounds() {
    ComThread com;
    ThreadBoost boost(L"Pro Audio", L"Frame clip sound");
    uint64_t opened = 0;
    while (true) {
        std::shared_ptr<const Movie> movie;
        std::wstring path;
        {
            std::lock_guard guard(lock_);
            if (stop_) return;
            if (opened_ != opened && movie_) {
                opened = opened_;
                movie = movie_;
                path = path_;
            }
        }
        if (movie) playSound(opened, path, *movie);
        else WaitForSingleObject(soundNews_.get(), INFINITE);
    }
}

void ClipPlayer::playSound(uint64_t opened, const std::wstring& path, const Movie& movie) {
    Handle file;
    std::unique_ptr<Voice> all, game;        // everything, and the same without the voice
    try {
        file = openFile(path);
        if (auto track = movie.track(false); track && !track->pieces.empty()) {
            all = std::make_unique<Voice>(file.get(), *track);
            auto without = movie.track(false, "Game");
            if (without && without != track && movie.track(false, "Microphone")) game = std::make_unique<Voice>(file.get(), *without);
            if (game && (game->rate() != all->rate() || game->channels() != all->channels())) game.reset();
        }
    } catch (const Failure& f) {
        logLine("clip without sound: %s %08lx", f.what.c_str(), f.code);
        all.reset();
        game.reset();
    }
    {
        std::lock_guard guard(lock_);
        if (opened_ != opened) return;
        hasSound_ = !!all;
        hasVoice_ = !!game;
        odd_ |= !all && movie.track(false);
    }
    news_();

    std::unique_ptr<SoundOut> out;
    std::vector<float> mix, other;
    const int rate = all ? all->rate() : kAudioRate, channels = all ? all->channels() : 2;
    float loud = volume_, voice = voice_ ? 1.f : 0.f;
    uint64_t jump = 0;
    bool started = false;
    int64_t begin = 0, written = 0, before = 0;  // the moment at which the device began, the next one for it, and how far it was when it was started
    Ticks tryAgain = 0, awake = 0;
    HRESULT complaint = S_OK;

    // The parts one after the other. Where two of them meet, both are silent for an instant, so that it does not click.
    struct Stretch { int64_t begin, from; };     // where it begins in what is played, and where that lies in the clip
    std::vector<Stretch> stretches;
    uint64_t arranged = 0;                       // the jump that they belong to
    const int soft = rate / 250;
    auto take = [&](Voice& voice, int64_t at, float* to, int frames) {
        if (stretches.empty()) return voice.take(at, to, frames);
        while (frames) {
            auto next = std::ranges::upper_bound(stretches, at, {}, &Stretch::begin);
            const Stretch& s = next[-1];         // the last one only says where it ends
            const int n = next == stretches.end() ? frames : (int)std::min<int64_t>(frames, next->begin - at);
            if (next == stretches.end()) std::fill_n(to, size_t(n) * channels, 0.f);
            else {
                voice.take(s.from + at - s.begin, to, n);
                const int64_t in = at - s.begin, left = next->begin - at;
                if ((in < soft && &s != &stretches.front()) || left - n < soft)
                    for (int i = 0; i < n; i++) {
                        float v = 1;
                        if (&s != &stretches.front()) v = std::min(v, (in + i) / float(soft));
                        if (next + 1 != stretches.end()) v = std::min(v, (left - i) / float(soft));
                        for (int c = 0; c < channels; c++) to[size_t(i) * channels + c] *= v;
                    }
            }
            at += n;
            to += size_t(n) * channels;
            frames -= n;
        }
    };
    auto momentOf = [&](Ticks time) { return std::llround(double(time) * rate / kSecond); };

    auto fill = [&] {
        const int n = out->room();
        if (n <= 0) return;
        mix.resize(size_t(n) * channels);
        take(*all, written, mix.data(), n);
        if (game) {
            other.resize(mix.size());
            take(*game, written, other.data(), n);
        }
        const float v = volume_, goal = v * v * v, step = 100.f / rate;  // half of the lane is half as loud for the ear
        for (int i = 0; i < n; i++) {
            voice = voice_ ? std::min(1.f, voice + step) : std::max(0.f, voice - step);
            for (int c = 0; c < channels; c++) if (game) mix[i * channels + c] = mix[i * channels + c] * voice + other[i * channels + c] * (1 - voice);
        }
        if (heard) {
            heard(written, mix.data(), n, channels);
            std::fill(mix.begin(), mix.end(), 0.f);
        }
        for (int i = 0; i < n; i++) {
            loud += (goal - loud) * 0.003f;
            for (int c = 0; c < channels; c++) mix[i * channels + c] *= loud;
        }
        out->write(mix.data(), n);
        written += n;
    };

    while (true) {
        uint64_t wanted = 0;
        Ticks place = 0, left = 0;               // in what is played
        bool go = false, over = false, running = false;
        {
            std::lock_guard guard(lock_);
            if (stop_ || opened_ != opened) return;
            wanted = jumps_;
            place = played(placeAt(now()));
            left = played(end()) - place;
            go = playing_ && arrived_ == jumps_;
            if (go && runs_ && left <= 0) {
                held_ = end();
                runs_ = playing_ = go = false;
                over = true;
            }
            running = runs_;
            if (std::exchange(arranged, wanted) != wanted) {
                stretches.clear();
                for (auto& p : parts_) stretches.push_back({momentOf(played(p.from)), momentOf(p.from)});
                if (!parts_.empty()) stretches.push_back({momentOf(played(end())), 0});
            }
        }
        if (over) news_();
        try {
            if (out && out->changed()) out.reset(), started = false;
            if (all && go && !out && now() >= tryAgain) {
                out = std::make_unique<SoundOut>(rate, channels);
                started = false;
                jump = 0;
            }
            if (out && jump != wanted) {
                if (std::exchange(started, false)) out->stop();
                out->clear();
                jump = wanted;
                begin = written = momentOf(place);
                loud = 0;                    // comes in softly
            }
            if (out && go) {
                fill();
                Ticks when = 0;
                if (!started) {
                    before = out->heard(when);
                    out->start();
                    started = true;
                }
                // The sound says where we are. Small differences are evened out slowly, so that the pictures come evenly.
                const int64_t n = out->heard(when);
                if (n > before) {
                    const Ticks at = Ticks(double(begin + n) * kSecond / rate);
                    std::lock_guard guard(lock_);
                    if (opened_ == opened && jumps_ == jump && playing_) {
                        const Ticks error = at - (played(held_) + when - since_);
                        if (!runs_ || std::abs(error) > 80 * kMs) held_ = placeOf(at), since_ = when;
                        else since_ -= error / 16;
                        runs_ = running = true;
                    }
                }
            } else if (started) {
                out->stop();
                started = false;
            }
            complaint = S_OK;
        } catch (const Failure& f) {
            if (f.code != complaint) logLine("clip sound: %s %08lx", f.what.c_str(), f.code);
            complaint = f.code;
            out.reset();
            started = false;
            tryAgain = now() + kSecond;
        }
        if (go && !out) {
            // Nobody can hear it, the clip goes on nevertheless.
            std::lock_guard guard(lock_);
            if (opened_ == opened && jumps_ == wanted && playing_ && !runs_) since_ = now(), runs_ = running = true;
        }
        if (go && now() > awake) {
            SetThreadExecutionState(ES_SYSTEM_REQUIRED | ES_DISPLAY_REQUIRED);  // whoever watches does not touch the mouse
            awake = now() + 20 * kSecond;
        }
        HANDLE list[] = {soundNews_.get(), out ? out->wanted() : nullptr};
        const DWORD wait = !go ? INFINITE : !running ? 2 : (DWORD)std::clamp<Ticks>(left / kMs + 1, 1, 50);
        WaitForMultipleObjects(started ? 2 : 1, list, FALSE, wait);
    }
}
