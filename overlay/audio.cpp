#include "audio.h"
#include <audioclient.h>
#include <emmintrin.h>
#include <functiondiscoverykeys_devpkey.h>
#include <mferror.h>
#include <wmcodecdsp.h>
#include <wrl/implements.h>

namespace {

void needMedia() {
    static const HRESULT started = MFStartup(MF_VERSION, MFSTARTUP_LITE);
    check(started, "Windows media features");
}

struct TaskMemory {
    void* p = nullptr;
    ~TaskMemory() { CoTaskMemFree(p); }
};

ComPtr<IMMDeviceEnumerator> enumerator() {
    ComPtr<IMMDeviceEnumerator> e;
    check(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&e)), "sound devices");
    return e;
}

std::wstring nameOf(IMMDevice* device) {
    ComPtr<IPropertyStore> store;
    std::wstring name;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(device->OpenPropertyStore(STGM_READ, &store)) && SUCCEEDED(store->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
        name = value.pwszVal;
    PropVariantClear(&value);
    return name;
}

// Tells a stream that Windows switched to another default device.
class DefaultWatch : public Microsoft::WRL::RuntimeClass<Microsoft::WRL::RuntimeClassFlags<Microsoft::WRL::ClassicCom>, IMMNotificationClient> {
public:
    DefaultWatch(EDataFlow flow, HANDLE event, std::atomic<bool>& changed) : flow_(flow), event_(event), changed_(changed) {}
    STDMETHODIMP OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == flow_ && role == eConsole) {
            changed_ = true;
            SetEvent(event_);
        }
        return S_OK;
    }
    STDMETHODIMP OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    STDMETHODIMP OnDeviceAdded(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    STDMETHODIMP OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
private:
    EDataFlow flow_;
    HANDLE event_;
    std::atomic<bool>& changed_;
};

// Leaves normal levels alone and bends only what would clip when loud sources add up.
void toPcm(const float* from, std::vector<int16_t>& to) {
    constexpr float kCalm = 0.85f, kRest = 1 - kCalm;
    to.resize(kAudioFrame * 2);
    const __m128 size = _mm_castsi128_ps(_mm_set1_epi32(0x7FFFFFFF)), calm = _mm_set1_ps(kCalm), full = _mm_set1_ps(32767);
    for (size_t i = 0; i < to.size(); i += 8) {
        const __m128 a = _mm_loadu_ps(from + i), b = _mm_loadu_ps(from + i + 4);
        if (!_mm_movemask_ps(_mm_or_ps(_mm_cmpnle_ps(_mm_and_ps(a, size), calm), _mm_cmpnle_ps(_mm_and_ps(b, size), calm)))) {
            _mm_storeu_si128((__m128i*)&to[i], _mm_packs_epi32(_mm_cvtps_epi32(_mm_mul_ps(a, full)), _mm_cvtps_epi32(_mm_mul_ps(b, full))));
            continue;
        }
        for (size_t k = i; k < i + 8; k++) {
            const float v = from[k], loud = std::fabs(v);
            to[k] = (int16_t)std::lrintf(32767 * (loud > kCalm ? std::copysign(kCalm + kRest * std::tanh((loud - kCalm) / kRest), v) : v));
        }
    }
}

}  // namespace

// ---------------------------------------------------------------- AAC

AacEncoder::AacEncoder(uint32_t bitrate) {
    needMedia();
    check(CoCreateInstance(CLSID_AACMFTEncoder, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&encoder_)), "Windows AAC encoder");
    ComPtr<IMFMediaType> in, out;
    check(MFCreateMediaType(&in), "sound format");
    check(MFCreateMediaType(&out), "sound format");
    for (auto& type : {in, out}) {
        type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
        type->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kAudioRate);
        type->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
        type->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    }
    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kAudioRate * 4);
    out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, bitrate / 8);
    out->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
    check(encoder_->SetInputType(0, in.Get(), 0), "AAC input format");
    check(encoder_->SetOutputType(0, out.Get(), 0), "AAC output format");

    ComPtr<IMFMediaType> actual;
    check(encoder_->GetOutputCurrentType(0, &actual), "AAC output format");
    UINT32 size = 0;
    actual->GetBlobSize(MF_MT_USER_DATA, &size);
    Bytes data(size);
    if (size) actual->GetBlob(MF_MT_USER_DATA, data.data(), size, nullptr);
    // The decoder description follows twelve bytes of an older structure.
    config_ = size >= 14 ? Bytes(data.begin() + 12, data.end()) : Bytes{0x11, 0x90};
    MFT_OUTPUT_STREAM_INFO info{};
    check(encoder_->GetOutputStreamInfo(0, &info), "AAC output");
    check(MFCreateMemoryBuffer(std::max<DWORD>(info.cbSize, 8192), &space_), "sound buffer");
    check(MFCreateSample(&holder_), "sound buffer");
    holder_->AddBuffer(space_.Get());
    encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    encoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

void AacEncoder::encode(const int16_t* block, const std::function<void(Shared)>& out) {
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    check(MFCreateMemoryBuffer(kAudioFrame * 4, &buffer), "sound buffer");
    BYTE* to = nullptr;
    check(buffer->Lock(&to, nullptr, nullptr), "sound buffer");
    memcpy(to, block, kAudioFrame * 4);
    buffer->Unlock();
    buffer->SetCurrentLength(kAudioFrame * 4);
    check(MFCreateSample(&sample), "sound buffer");
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(blocks_ * kAudioFrame * kSecond / kAudioRate);
    sample->SetSampleDuration(int64_t(kAudioFrame) * kSecond / kAudioRate);
    blocks_++;
    check(encoder_->ProcessInput(0, sample.Get(), 0), "AAC encoding");
    while (true) {
        space_->SetCurrentLength(0);
        MFT_OUTPUT_DATA_BUFFER result{};
        result.pSample = holder_.Get();
        DWORD status = 0;
        HRESULT hr = encoder_->ProcessOutput(0, 1, &result, &status);
        if (result.pEvents) result.pEvents->Release();
        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) return;
        check(hr, "AAC encoding");
        BYTE* data = nullptr;
        DWORD length = 0;
        check(space_->Lock(&data, nullptr, &length), "sound buffer");
        Shared packet(data, length);
        space_->Unlock();
        if (length) out(std::move(packet));
    }
}

Shared silentPacket() {
    static const uint8_t bytes[] = {0x21, 0x00, 0x49, 0x90, 0x02, 0x19, 0x00, 0x23, 0x80};
    static const Shared packet(bytes, sizeof bytes);
    return packet;
}

AacDecoder::AacDecoder(const Bytes& config) {
    needMedia();
    if (config.size() < 2) throw Failure{E_INVALIDARG, "AAC description"};
    check(CoCreateInstance(CLSID_CMSAACDecMFT, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&decoder_)), "Windows AAC decoder");
    static const int rates[] = {96000, 88200, 64000, 48000, 44100, 32000, 24000, 22050, 16000, 12000, 11025, 8000, 7350};
    const int which = (config[0] & 7) << 1 | config[1] >> 7, layout = config[1] >> 3 & 15;
    if (which > 12) throw Failure{E_INVALIDARG, "AAC sample rate"};
    ComPtr<IMFMediaType> in;
    check(MFCreateMediaType(&in), "sound format");
    in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, rates[which]);
    in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, layout == 7 ? 8 : layout ? layout : 2);
    in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    in->SetUINT32(MF_MT_AAC_PAYLOAD_TYPE, 0);
    Bytes data(12);  // an older structure: plain packets, no particular profile
    data[2] = 0xFE;
    data.insert(data.end(), config.begin(), config.end());
    in->SetBlob(MF_MT_USER_DATA, data.data(), (UINT32)data.size());
    check(decoder_->SetInputType(0, in.Get(), 0), "AAC input format");
    chooseOutput();
    decoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    decoder_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
}

void AacDecoder::chooseOutput() {
    for (DWORD i = 0;; i++) {
        ComPtr<IMFMediaType> out;
        check(decoder_->GetOutputAvailableType(0, i, &out), "AAC output format");
        GUID kind{};
        out->GetGUID(MF_MT_SUBTYPE, &kind);
        if (kind != MFAudioFormat_Float) continue;
        check(decoder_->SetOutputType(0, out.Get(), 0), "AAC output format");
        UINT32 rate = 0, channels = 0;
        out->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &rate);
        out->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &channels);
        if (!rate || !channels) throw Failure{E_FAIL, "AAC output format"};
        rate_ = (int)rate;
        channels_ = (int)channels;
        break;
    }
    MFT_OUTPUT_STREAM_INFO info{};
    check(decoder_->GetOutputStreamInfo(0, &info), "AAC output");
    outputSize_ = std::max<DWORD>(info.cbSize, 2048 * 4 * channels_);
}

void AacDecoder::restart() { decoder_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0); }

void AacDecoder::finish(std::vector<float>& out) {
    decoder_->ProcessMessage(MFT_MESSAGE_COMMAND_DRAIN, 0);
    collect(out);
}

void AacDecoder::decode(const uint8_t* data, size_t size, std::vector<float>& out) {
    ComPtr<IMFMediaBuffer> buffer;
    ComPtr<IMFSample> sample;
    check(MFCreateMemoryBuffer((DWORD)size, &buffer), "sound buffer");
    BYTE* to = nullptr;
    check(buffer->Lock(&to, nullptr, nullptr), "sound buffer");
    memcpy(to, data, size);
    buffer->Unlock();
    buffer->SetCurrentLength((DWORD)size);
    check(MFCreateSample(&sample), "sound buffer");
    sample->AddBuffer(buffer.Get());
    if (SUCCEEDED(decoder_->ProcessInput(0, sample.Get(), 0))) collect(out);  // a damaged packet is a short silence
}

void AacDecoder::collect(std::vector<float>& out) {
    while (true) {
        ComPtr<IMFMediaBuffer> space;
        ComPtr<IMFSample> holder;
        check(MFCreateMemoryBuffer(outputSize_, &space), "sound buffer");
        check(MFCreateSample(&holder), "sound buffer");
        holder->AddBuffer(space.Get());
        MFT_OUTPUT_DATA_BUFFER result{};
        result.pSample = holder.Get();
        DWORD status = 0;
        const HRESULT hr = decoder_->ProcessOutput(0, 1, &result, &status);
        if (result.pEvents) result.pEvents->Release();
        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            chooseOutput();
            continue;
        }
        if (FAILED(hr)) return;
        BYTE* from = nullptr;
        DWORD length = 0;
        check(space->Lock(&from, nullptr, &length), "sound buffer");
        out.insert(out.end(), (const float*)from, (const float*)from + length / 4);
        space->Unlock();
    }
}

// ---------------------------------------------------------------- playing

SoundOut::SoundOut(int rate, int channels) : rate_(rate), channels_(channels), wanted_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    devices_ = enumerator();
    ComPtr<IMMDevice> device;
    check(devices_->GetDefaultAudioEndpoint(eRender, eConsole, &device), "default device");
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client_), "device activation");
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, (WORD)channels, (DWORD)rate, DWORD(rate * channels * 4), WORD(channels * 4), 32, 0};
    const DWORD flags = AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY;
    check(client_->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 60 * kMs, 0, &format, nullptr), "stream format");
    check(client_->SetEventHandle(wanted_.get()), "stream");
    check(client_->GetBufferSize(&size_), "stream");
    check(client_->GetService(IID_PPV_ARGS(&render_)), "stream");
    check(client_->GetService(IID_PPV_ARGS(&clock_)), "stream");
    check(clock_->GetFrequency(&clockRate_), "stream");
    watch_ = Microsoft::WRL::Make<DefaultWatch>(eRender, wanted_.get(), changed_);
    devices_->RegisterEndpointNotificationCallback(watch_.Get());
}

SoundOut::~SoundOut() {
    if (watch_) devices_->UnregisterEndpointNotificationCallback(watch_.Get());
    if (client_) client_->Stop();
}

int SoundOut::room() {
    UINT32 waiting = 0;
    check(client_->GetCurrentPadding(&waiting), "stream");
    return int(size_ - waiting);
}

void SoundOut::write(const float* data, int frames) {
    BYTE* to = nullptr;
    check(render_->GetBuffer(frames, &to), "stream");
    memcpy(to, data, size_t(frames) * channels_ * 4);
    check(render_->ReleaseBuffer(frames, 0), "stream");
}

void SoundOut::start() { check(client_->Start(), "stream start"); }
void SoundOut::stop() { client_->Stop(); }
void SoundOut::clear() { check(client_->Reset(), "stream"); }

int64_t SoundOut::heard(Ticks& when) {
    UINT64 position = 0, stamp = 0;
    check(clock_->GetPosition(&position, &stamp), "stream");
    when = (Ticks)stamp;
    return int64_t(position * rate_ / clockRate_);
}

// ---------------------------------------------------------------- devices

std::vector<SoundDevice> microphones() {
    std::vector<SoundDevice> list;
    try {
        ComPtr<IMMDeviceCollection> all;
        check(enumerator()->EnumAudioEndpoints(eCapture, DEVICE_STATE_ACTIVE, &all), "microphones");
        UINT n = 0;
        all->GetCount(&n);
        for (UINT i = 0; i < n; i++) {
            ComPtr<IMMDevice> device;
            TaskMemory id;
            if (SUCCEEDED(all->Item(i, &device)) && SUCCEEDED(device->GetId((LPWSTR*)&id.p))) list.push_back({(LPWSTR)id.p, nameOf(device.Get())});
        }
    } catch (const Failure& f) { logLine("%s: %08lx", f.what.c_str(), f.code); }
    return list;
}

SoundSource::SoundSource(bool microphone, std::wstring device, Ticks origin)
    : microphone_(microphone), device_(std::move(device)), origin_(origin), ring_(kRing * 2), wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)) {
    thread_ = std::thread([this] { run(); });
}

SoundSource::~SoundSource() {
    stop_ = true;
    SetEvent(wake_.get());
    thread_.join();
}

SoundSource::Statistics SoundSource::statistics() {
    std::lock_guard guard(lock_);
    return stats_;
}

void SoundSource::take(int64_t at, float* out, int frames) {
    std::lock_guard guard(lock_);
    for (int done = 0; done < frames;) {
        const int from = int((at + done) % kRing), n = std::min(frames - done, kRing - from);
        const size_t bytes = size_t(n) * 2 * sizeof(float);
        memcpy(out + done * 2, &ring_[size_t(from) * 2], bytes);
        memset(&ring_[size_t(from) * 2], 0, bytes);
        done += n;
    }
    taken_ = at + frames;
}

void SoundSource::write(int64_t at, const float* data, int frames) {
    std::lock_guard guard(lock_);
    float loudest = 0;
    for (int i = 0; i < frames; i++) {
        int64_t n = at + i;
        // Too late to be heard, or so far ahead that the ring would wrap.
        if (n < taken_ || n >= taken_ + kRing) continue;
        float* cell = &ring_[size_t(n % kRing) * 2];
        cell[0] = data[i * 2];
        cell[1] = data[i * 2 + 1];
        loudest = std::max({loudest, std::fabs(cell[0]), std::fabs(cell[1])});
    }
    if (loudest > peak_) peak_ = loudest;
}

void SoundSource::run() {
    ComThread com;
    ThreadBoost boost(L"Pro Audio", microphone_ ? L"Frame microphone" : L"Frame system sound");
    HRESULT last = S_OK;
    while (!stop_) {
        try {
            stream();
            last = S_OK;
        } catch (const Failure& f) {
            if (f.code != last) logLine("%s: %s %08lx", microphone_ ? "microphone" : "system sound", f.what.c_str(), f.code);
            last = f.code;
            WaitForSingleObject(wake_.get(), 700);  // the device may come back
        }
        running_ = false;
    }
}

void SoundSource::stream() {
    auto all = enumerator();
    std::atomic<bool> changed = false;
    EDataFlow flow = microphone_ ? eCapture : eRender;
    ComPtr<IMMDevice> device;
    if (!device_.empty() && FAILED(all->GetDevice(device_.c_str(), &device))) device.Reset();
    if (device) {
        DWORD state = 0;
        if (FAILED(device->GetState(&state)) || state != DEVICE_STATE_ACTIVE) device.Reset();
    }
    if (!device) check(all->GetDefaultAudioEndpoint(flow, eConsole, &device), "default device");
    auto watch = Microsoft::WRL::Make<DefaultWatch>(flow, wake_.get(), changed);
    all->RegisterEndpointNotificationCallback(watch.Get());
    struct Unwatch {
        IMMDeviceEnumerator* all;
        IMMNotificationClient* watch;
        ~Unwatch() { all->UnregisterEndpointNotificationCallback(watch); }
    } unwatch{all.Get(), watch.Get()};

    ComPtr<IAudioClient> client;
    check(device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, &client), "device activation");
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, kAudioRate, kAudioRate * 8, 8, 32, 0};
    DWORD flags = AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY | (microphone_ ? 0 : AUDCLNT_STREAMFLAGS_LOOPBACK);
    check(client->Initialize(AUDCLNT_SHAREMODE_SHARED, flags, 200 * kMs, 0, &format, nullptr), "stream format");
    ComPtr<IAudioCaptureClient> capture;
    check(client->GetService(IID_PPV_ARGS(&capture)), "capture service");
    check(client->Start(), "stream start");
    running_ = true;
    logLine("%s: %s", microphone_ ? "microphone" : "system sound", utf8(nameOf(device.Get())).c_str());

    std::vector<float> stretched;
    int64_t next = 0;
    double drift = 0;
    bool started = false;
    while (!stop_ && !changed) {
        UINT32 waiting = 0;
        check(capture->GetNextPacketSize(&waiting), "stream");
        if (!waiting) {
            WaitForSingleObject(wake_.get(), 20);
            continue;
        }
        BYTE* data = nullptr;
        UINT32 frames = 0;
        DWORD state = 0;
        UINT64 position = 0, stamp = 0;
        check(capture->GetBuffer(&data, &frames, &state, &position, &stamp), "stream");
        double due = double((Ticks)stamp - origin_) * kAudioRate / kSecond, error = due - double(next);
        bool trusted = !(state & AUDCLNT_BUFFERFLAGS_TIMESTAMP_ERROR);
        const float* sound = (const float*)data;
        int count = (int)frames;
        {
            std::lock_guard guard(lock_);
            stats_.packets++;
            if (started && std::fabs(error) < 1440) stats_.worst = std::max(stats_.worst, std::fabs(error));
        }
        if (!started || (trusted && std::fabs(error) > 1440)) {
            // A new start, or more than 30 ms are missing: take the position from the clock.
            next = std::llround(due);
            drift = 0;
            if (started) {
                std::lock_guard guard(lock_);
                stats_.gaps++;
            }
            started = true;
        } else if (trusted) {
            // Follow the device clock one sample at a time, which cannot be heard.
            drift += (error - drift) * 0.01;
            int step = drift > 48 ? 1 : drift < -48 ? -1 : 0;
            if (step && count > 100) {
                stretched.resize(size_t(count + step) * 2);
                for (int i = 0; i < count + step; i++) {
                    double at = double(i) * (count - 1) / (count + step - 1);
                    int a = std::min((int)at, count - 2);
                    float part = float(at - a);
                    for (int c = 0; c < 2; c++) stretched[i * 2 + c] = sound[a * 2 + c] * (1 - part) + sound[a * 2 + 2 + c] * part;
                }
                sound = stretched.data();
                count += step;
                drift -= step;
                std::lock_guard guard(lock_);
                stats_.stretched++;
            }
        }
        if (!(state & AUDCLNT_BUFFERFLAGS_SILENT)) write(next, sound, count);
        next += count;
        capture->ReleaseBuffer(frames);
    }
    client->Stop();
}

// ---------------------------------------------------------------- tracks

constexpr uint32_t kSoundRate = 192'000;  // of a track, bits per second

SoundTracks::SoundTracks(bool separate, Sink sink)
    : sink_(std::move(sink)), encoders_(separate ? 3 : 1), made_(encoders_.size()), given_(encoders_.size()), sum_(kAudioFrame * 2) {
    encoders_[0] = std::make_unique<AacEncoder>(kSoundRate);
    const char* names[] = {"All sound", "Game", "Microphone"};
    for (size_t t = 0; t < encoders_.size(); t++) formats_.push_back({names[t], kSoundRate, encoders_[0]->config()});
}

void SoundTracks::add(const float* game, const float* voice) {
    const int64_t block = blocks_++;
    quiet_ = voice ? 0 : quiet_ + 1;
    spoken_.push_back(voice);
    const bool separate = encoders_.size() > 1;
    if (separate && voice && !encoders_[1]) {
        // From here on the game and the voice need encoders of their own. The blocks before are for them to get going,
        // so that nobody hears where one encoder takes over from the other.
        alone_.assign(kAudioFrame * 2, 0);
        for (int t : {1, 2}) {
            encoders_[t] = std::make_unique<AacEncoder>(kSoundRate);
            made_[t] = std::max<int64_t>(0, block - kRunIn);
            for (int64_t b = made_[t]; b < block; b++) encode(t, t == 1 ? recent_[b % kRunIn].data() : alone_.data());
        }
    }
    auto& plain = recent_[block % kRunIn];
    toPcm(game, plain);
    silent_ = voice || std::ranges::any_of(plain, [](int16_t v) { return v != 0; }) ? 0 : silent_ + 1;
    if (silent_ > kRunIn && std::none_of(encoders_.begin() + 1, encoders_.end(), [](auto& e) { return e != nullptr; })) {
        // The encoder has heard nothing for a while, so what it would say is known. It may rest until there is something to hear.
        const int64_t number = made_[0]++;
        for (size_t t = 0; t < encoders_.size(); t++) give(int(t), number, silentPacket());
        forget();
        return;
    }
    if (voice) {
        for (size_t i = 0; i < sum_.size(); i++) sum_[i] = game[i] + voice[i];
        toPcm(sum_.data(), together_);
    }
    encode(0, voice ? together_.data() : plain.data());
    if (separate && encoders_[1]) {
        if (voice) toPcm(voice, alone_);
        else alone_.assign(kAudioFrame * 2, 0);
        encode(1, plain.data());
        encode(2, alone_.data());
        // The microphone has been off for so long that all of them have the same behind them again.
        if (quiet_ >= kRunIn && given_[1] == given_[0] && given_[2] == given_[0]) encoders_[1].reset(), encoders_[2].reset();
    }
    forget();
}

void SoundTracks::forget() {
    for (const int64_t left = given(); firstSpoken_ < left; firstSpoken_++) spoken_.pop_front();
}

void SoundTracks::encode(int track, const int16_t* pcm) {
    encoders_[track]->encode(pcm, [&](Shared data) {
        const int64_t number = made_[track]++;
        give(track, number, data);
        if (track || encoders_.size() == 1 || encoders_[1]) return;
        give(1, number, data);
        give(2, number, silentPacket());
    });
}

void SoundTracks::give(int track, int64_t number, Shared data) {
    if (number < given_[track]) return;  // another encoder has delivered this one
    given_[track] = number + 1;
    const size_t at = size_t(number - firstSpoken_);
    sink_(track, {std::move(data), number, at < spoken_.size() && spoken_[at]});
}

// ---------------------------------------------------------------- mixing

SoundRecorder::SoundRecorder(Ticks origin, const SoundConfig& config, SoundTracks::Sink sink) : origin_(origin), config_(config), stop_(CreateEventW(nullptr, TRUE, FALSE, nullptr)) {
    try {
        tracks_ = std::make_unique<SoundTracks>(config.separate, std::move(sink));
    } catch (const Failure& f) {
        // Some Windows editions come without media features. The picture is still worth recording.
        logLine("recording without sound: %s %08lx", f.what.c_str(), f.code);
        return;
    }
    if (config.system) system_ = std::make_unique<SoundSource>(false, L"", origin);
    if (config.microphone) microphone_ = std::make_unique<SoundSource>(true, config.device, origin);
    thread_ = std::thread([this] { run(); });
}

SoundRecorder::~SoundRecorder() {
    SetEvent(stop_.get());
    if (thread_.joinable()) thread_.join();
}

const std::vector<AudioFormat>& SoundRecorder::formats() const {
    static const std::vector<AudioFormat> none;
    return tracks_ ? tracks_->formats() : none;
}

void SoundRecorder::apply(const SoundConfig& config) {
    if (!tracks_) return;
    // Streams start and stop outside the lock, because opening a device can take a while.
    std::unique_ptr<SoundSource> oldSystem, oldMicrophone;
    SoundConfig before;
    {
        std::lock_guard guard(lock_);
        before = config_;
    }
    bool newSystem = config.system && !before.system, newMicrophone = config.microphone && (!before.microphone || config.device != before.device);
    auto system = newSystem ? std::make_unique<SoundSource>(false, L"", origin_) : nullptr;
    auto microphone = newMicrophone ? std::make_unique<SoundSource>(true, config.device, origin_) : nullptr;
    std::lock_guard guard(lock_);
    if (!config.system || newSystem) {
        oldSystem = std::move(system_);
        system_ = std::move(system);
    }
    if (!config.microphone || newMicrophone) {
        oldMicrophone = std::move(microphone_);
        microphone_ = std::move(microphone);
    }
    config_ = config;
}

void SoundRecorder::run() {
    ComThread com;
    ThreadBoost boost(L"Audio", L"Frame sound mixer");
    // Windows delivers sound in steps of 10 to 20 ms. Waiting this long gives every source time.
    constexpr Ticks kPatience = 180 * kMs;
    // Some blocks one after the other: the encoder finds what it needs still in the cache and takes a fifth less time.
    constexpr int kTogether = 4;
    std::vector<float> system(kAudioFrame * 2), voice(kAudioFrame * 2);
    int64_t block = 0;
    try {
        while (true) {
            const Ticks wait = packetTime(origin_, block + kTogether) + kPatience - now();
            if (WaitForSingleObject(stop_.get(), wait > 0 ? DWORD(wait / kMs + 1) : 0) == WAIT_OBJECT_0) return;
            for (int i = 0; i < kTogether; i++, block++) {
                bool speaking = false;
                {
                    std::lock_guard guard(lock_);
                    if (system_) {
                        system_->take(block * kAudioFrame, system.data(), kAudioFrame);
                        const float volume = config_.systemVolume / 100.0f;
                        for (float& v : system) v *= volume;
                    } else std::fill(system.begin(), system.end(), 0.0f);
                    if (microphone_) {
                        speaking = true;
                        microphone_->take(block * kAudioFrame, voice.data(), kAudioFrame);
                        const float volume = config_.microphoneVolume / 100.0f;
                        for (size_t k = 0; k < voice.size(); k += 2) {
                            float left = voice[k] * volume, right = voice[k + 1] * volume;
                            if (config_.mono) left = right = (left + right) / 2;
                            voice[k] = left;
                            voice[k + 1] = right;
                        }
                    }
                }
                tracks_->add(system.data(), speaking ? voice.data() : nullptr);
            }
        }
    } catch (const Failure& f) { logLine("sound: %s %08lx", f.what.c_str(), f.code); }
}
