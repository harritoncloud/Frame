#include "encoder.h"
#include "card.h"

namespace {

struct Library {
    HMODULE module = nullptr;
    NV_ENCODE_API_FUNCTION_LIST api{NV_ENCODE_API_FUNCTION_LIST_VER};
    std::string problem;
    Library() {
        module = LoadLibraryExW(L"nvEncodeAPI64.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!module) { problem = "no NVIDIA encoder on this computer"; return; }
        auto newest = (NVENCSTATUS(NVENCAPI*)(uint32_t*))GetProcAddress(module, "NvEncodeAPIGetMaxSupportedVersion");
        auto create = (NVENCSTATUS(NVENCAPI*)(NV_ENCODE_API_FUNCTION_LIST*))GetProcAddress(module, "NvEncodeAPICreateInstance");
        uint32_t version = 0;
        if (!newest || !create || newest(&version) || version < (NVENCAPI_MAJOR_VERSION << 4 | NVENCAPI_MINOR_VERSION))
            problem = "the NVIDIA driver is too old";
        else if (create(&api)) problem = "the NVIDIA encoder does not start";
    }
};

const Library& library() {
    static const Library lib;
    return lib;
}

GUID guidOf(Codec codec) {
    return codec == Codec::H264 ? NV_ENC_CODEC_H264_GUID : codec == Codec::HEVC ? NV_ENC_CODEC_HEVC_GUID : NV_ENC_CODEC_AV1_GUID;
}

void* openSession(ID3D11Device* device) {
    if (!library().problem.empty()) throw Failure{E_NOINTERFACE, library().problem};
    NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS open{NV_ENC_OPEN_ENCODE_SESSION_EX_PARAMS_VER};
    open.device = device;
    open.deviceType = NV_ENC_DEVICE_TYPE_DIRECTX;
    open.apiVersion = NVENCAPI_VERSION;
    void* session = nullptr;
    NVENCSTATUS status = library().api.nvEncOpenEncodeSessionEx(&open, &session);
    if (status) {
        if (session) library().api.nvEncDestroyEncoder(session);
        throw Failure{E_FAIL, "NVENC session " + std::to_string(status)};
    }
    return session;
}

int capability(void* session, GUID codec, NV_ENC_CAPS what) {
    NV_ENC_CAPS_PARAM query{NV_ENC_CAPS_PARAM_VER};
    query.capsToQuery = what;
    int value = 0;
    return library().api.nvEncGetEncodeCaps(session, codec, &query, &value) ? 0 : value;
}

bool hasCodec(void* session, GUID codec) {
    uint32_t n = 0;
    library().api.nvEncGetEncodeGUIDCount(session, &n);
    std::vector<GUID> list(n);
    library().api.nvEncGetEncodeGUIDs(session, list.data(), n, &n);
    return std::find(list.begin(), list.end(), codec) != list.end();
}

}  // namespace

bool VideoEncoder::supports(ID3D11Device* device, Codec codec) {
    try {
        void* session = openSession(device);
        bool found = hasCodec(session, guidOf(codec));
        library().api.nvEncDestroyEncoder(session);
        return found;
    } catch (const Failure&) { return false; }
}

void VideoEncoder::call(NVENCSTATUS status, const char* what) {
    if (!status) return;
    const char* detail = session_ && api_.nvEncGetLastErrorString ? api_.nvEncGetLastErrorString(session_) : "";
    throw Failure{E_FAIL, std::string(what) + " " + std::to_string(status) + " " + (detail ? detail : "")};
}

VideoEncoder::VideoEncoder(ID3D11Device* device, const Config& config, std::function<void(EncodedFrame&&)> sink)
    : device_(device), own_(device), sink_(std::move(sink)), store_(std::make_unique<Store>(std::clamp(config.bitrate / 16, 1u << 20, 1u << 24))) {  // half a second
    device_->GetImmediateContext(&context_);
    if (config.apart) try {
        separate();
        open(config);
    } catch (const Failure& f) {
        logLine("the encoder gets no device of its own: %s %08lx", f.what.c_str(), f.code);
        fence_.Reset();
        own_ = device_;
    }
    if (!session_) open(config);
    collector_ = std::thread([this] { collect(); });
}

// The pictures are in memory that both devices see.
void VideoEncoder::separate() {
    ComPtr<IDXGIDevice> dxgi;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<ID3D11Device5> modern;
    ComPtr<ID3D11DeviceContext> context;
    D3D11_FEATURE_DATA_D3D11_OPTIONS4 able{};
    check(device_.As(&dxgi), "no card");
    check(dxgi->GetAdapter(&adapter), "no card");
    check(device_.As(&modern), "no fences");  // Windows has them since 2017
    if (FAILED(device_->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS4, &able, sizeof able)) || !able.ExtendedNV12SharedTextureSupported) throw Failure{E_NOTIMPL, "pictures cannot be shared"};
    check(modern->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_)), "fence");
    reached_.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    own_ = makeDevice(adapter.Get(), context);
}

void VideoEncoder::open(const Config& config) {
    session_ = openSession(own_.Get());
    api_ = library().api;
    try {
        GUID codec = guidOf(config.codec);
        if (!hasCodec(session_, codec)) throw Failure{E_NOTIMPL, "this card cannot encode the chosen format"};
        if (config.width > capability(session_, codec, NV_ENC_CAPS_WIDTH_MAX) || config.height > capability(session_, codec, NV_ENC_CAPS_HEIGHT_MAX))
            throw Failure{E_NOTIMPL, "this card cannot encode such a large picture in the chosen format"};

        const GUID presets[] = {NV_ENC_PRESET_P1_GUID, NV_ENC_PRESET_P2_GUID, NV_ENC_PRESET_P3_GUID, NV_ENC_PRESET_P4_GUID,
                                NV_ENC_PRESET_P5_GUID, NV_ENC_PRESET_P6_GUID, NV_ENC_PRESET_P7_GUID};
        GUID preset = presets[std::clamp(config.preset, 1, 7) - 1];
        NV_ENC_PRESET_CONFIG defaults{NV_ENC_PRESET_CONFIG_VER, {NV_ENC_CONFIG_VER}};
        call(api_.nvEncGetEncodePresetConfigEx(session_, codec, preset, NV_ENC_TUNING_INFO_HIGH_QUALITY, &defaults), "preset");
        NV_ENC_CONFIG setup = defaults.presetCfg;

        uint32_t second = std::max(1u, (config.rate + config.frame / 2) / config.frame);
        setup.gopLength = second;  // a key frame every second: replays start there and fast trimming can cut there
        // Every picture is built only from earlier ones. Pictures that also look ahead would save a few bits,
        // but they cost FPS in the game, too.
        setup.frameIntervalP = 1;
        auto& rc = setup.rcParams;
        const bool constant = config.mode == RateMode::Constant, average = config.mode == RateMode::Average;
        auto times = [&](int halves) { return uint32_t(std::min<uint64_t>(uint64_t(config.bitrate) * halves / 2, 800'000'000)); };
        rc.rateControlMode = constant ? NV_ENC_PARAMS_RC_CBR : NV_ENC_PARAMS_RC_VBR;
        rc.averageBitRate = config.bitrate;
        rc.maxBitRate = constant ? config.bitrate : times(average ? 5 : 3);
        rc.vbvBufferSize = rc.maxBitRate;  // a second, so that a key frame can take what it needs from the pictures after it
        rc.vbvInitialDelay = 0;
        rc.strictGOPTarget = constant;  // otherwise a second of fast motion may take an eighth more than its share
        rc.enableLookahead = 0;
        rc.lookaheadDepth = 0;
        // Adaptive quantisation and a second pass do not run on the encoder but on the part of the card that draws
        // the game. They take several percent of its FPS and give nothing that could be measured or seen.
        rc.enableAQ = 0;
        rc.multiPass = NV_ENC_MULTI_PASS_DISABLED;
        // Nobody sees what a still finer picture would add. With a variable rate calm scenes get by with a part
        // of the bits, and scenes in motion never come near this limit. A constant rate is spent on every detail.
        const uint32_t finest = config.codec == Codec::AV1 ? 24 : 15;
        rc.enableMinQP = config.mode == RateMode::Variable;
        rc.minQP = {finest, finest, finest};

        auto describe = [](NV_ENC_CONFIG_H264_VUI_PARAMETERS& vui) {
            vui.videoSignalTypePresentFlag = 1;
            vui.videoFormat = NV_ENC_VUI_VIDEO_FORMAT_UNSPECIFIED;
            vui.videoFullRangeFlag = 0;
            vui.colourDescriptionPresentFlag = 1;
            vui.colourPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
            vui.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
            vui.colourMatrix = NV_ENC_VUI_MATRIX_COEFFS_BT709;
        };
        // The encoder does not look at more earlier pictures than these. Left to itself the driver keeps sixteen of them
        // on the card for H.264.
        if (config.codec == Codec::H264) setup.encodeCodecConfig.h264Config.maxNumRefFrames = 4;
        else if (config.codec == Codec::HEVC) setup.encodeCodecConfig.hevcConfig.maxNumRefFramesInDPB = 2;
        else setup.encodeCodecConfig.av1Config.maxNumRefFramesInDPB = 4;
        if (config.codec == Codec::H264) {
            auto& c = setup.encodeCodecConfig.h264Config;
            setup.profileGUID = NV_ENC_H264_PROFILE_HIGH_GUID;
            c.idrPeriod = setup.gopLength;
            c.chromaFormatIDC = 1;
            c.entropyCodingMode = NV_ENC_H264_ENTROPY_CODING_MODE_CABAC;
            c.outputAUD = 0;
            c.repeatSPSPPS = 0;
            describe(c.h264VUIParameters);
            c.h264VUIParameters.bitstreamRestrictionFlag = 1;  // tells players that no picture has to wait for a later one
        } else if (config.codec == Codec::HEVC) {
            auto& c = setup.encodeCodecConfig.hevcConfig;
            setup.profileGUID = NV_ENC_HEVC_PROFILE_MAIN_GUID;
            c.idrPeriod = setup.gopLength;
            c.chromaFormatIDC = 1;
            c.outputAUD = 0;
            c.repeatSPSPPS = 0;
            describe(c.hevcVUIParameters);
        } else {
            auto& c = setup.encodeCodecConfig.av1Config;
            setup.profileGUID = NV_ENC_AV1_PROFILE_MAIN_GUID;
            c.idrPeriod = setup.gopLength;
            c.chromaFormatIDC = 1;
            c.outputAnnexBFormat = 0;
            c.repeatSeqHdr = 1;
            c.colorPrimaries = NV_ENC_VUI_COLOR_PRIMARIES_BT709;
            c.transferCharacteristics = NV_ENC_VUI_TRANSFER_CHARACTERISTIC_BT709;
            c.matrixCoefficients = NV_ENC_VUI_MATRIX_COEFFS_BT709;
            c.colorRange = 0;
            c.chromaSamplePosition = 1;
        }

        NV_ENC_INITIALIZE_PARAMS init{NV_ENC_INITIALIZE_PARAMS_VER};
        init.encodeGUID = codec;
        init.presetGUID = preset;
        init.tuningInfo = NV_ENC_TUNING_INFO_HIGH_QUALITY;
        init.encodeWidth = init.darWidth = init.maxEncodeWidth = config.width;
        init.encodeHeight = init.darHeight = init.maxEncodeHeight = config.height;
        init.frameRateNum = config.rate;
        init.frameRateDen = config.frame;
        init.enableEncodeAsync = 1;
        init.enablePTD = 1;
        init.encodeConfig = &setup;
        call(api_.nvEncInitializeEncoder(session_, &init), "encoder setup");

        Bytes header(4096);
        uint32_t length = 0;
        NV_ENC_SEQUENCE_PARAM_PAYLOAD payload{NV_ENC_SEQUENCE_PARAM_PAYLOAD_VER};
        payload.inBufferSize = (uint32_t)header.size();
        payload.spsppsBuffer = header.data();
        payload.outSPSPPSPayloadSize = &length;
        call(api_.nvEncGetSequenceParams(session_, &payload), "stream header");
        header.resize(length);

        format_.codec = config.codec;
        format_.width = config.width;
        format_.height = config.height;
        format_.rate = config.rate;
        format_.frame = config.frame;
        format_.bitrate = constant ? config.bitrate : 0;
        format_.headers = std::move(header);
        room_ = std::clamp<size_t>(size_t(400e6 / (config.width * config.height * 1.5)), 4, 16);  // one in 8K takes 50 megabytes

        addInput();
        addOutput();
        ended_.reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
        NV_ENC_EVENT_PARAMS event{NV_ENC_EVENT_PARAMS_VER};
        event.completionEvent = ended_.get();
        call(api_.nvEncRegisterAsyncEvent(session_, &event), "end event");
    } catch (...) {
        close();
        throw;
    }
}

VideoEncoder::~VideoEncoder() {
    drain();
    close();
}

void VideoEncoder::addInput() {
    auto input = std::make_unique<Input>();
    D3D11_TEXTURE2D_DESC desc{(UINT)format_.width, (UINT)format_.height, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, UINT(fence_ ? D3D11_RESOURCE_MISC_SHARED : 0)};
    check(own_->CreateTexture2D(&desc, nullptr, &input->own), "NV12 texture");
    input->texture = input->own;
    if (fence_) {
        ComPtr<IDXGIResource> resource;
        HANDLE shared = nullptr;
        check(input->own.As(&resource), "shared picture");
        check(resource->GetSharedHandle(&shared), "shared picture");
        check(device_->OpenSharedResource(shared, IID_PPV_ARGS(input->texture.ReleaseAndGetAddressOf())), "shared picture");
    }
    D3D11_RENDER_TARGET_VIEW_DESC view{DXGI_FORMAT_R8_UNORM, D3D11_RTV_DIMENSION_TEXTURE2D};
    check(device_->CreateRenderTargetView(input->texture.Get(), &view, &input->luma), "luma view");
    view.Format = DXGI_FORMAT_R8G8_UNORM;
    check(device_->CreateRenderTargetView(input->texture.Get(), &view, &input->chroma), "chroma view");

    NV_ENC_REGISTER_RESOURCE reg{NV_ENC_REGISTER_RESOURCE_VER};
    reg.resourceType = NV_ENC_INPUT_RESOURCE_TYPE_DIRECTX;
    reg.width = format_.width;
    reg.height = format_.height;
    reg.resourceToRegister = input->own.Get();
    reg.bufferFormat = NV_ENC_BUFFER_FORMAT_NV12;
    reg.bufferUsage = NV_ENC_INPUT_IMAGE;
    call(api_.nvEncRegisterResource(session_, &reg), "picture registration");
    input->registered = reg.registeredResource;
    inputs_.push_back(std::move(input));
}

void VideoEncoder::remove(Input& input) {
    if (input.mapped) api_.nvEncUnmapInputResource(session_, input.mapped);
    api_.nvEncUnregisterResource(session_, input.registered);
}

void VideoEncoder::addOutput() {
    auto output = std::make_unique<Output>();
    NV_ENC_CREATE_BITSTREAM_BUFFER buffer{NV_ENC_CREATE_BITSTREAM_BUFFER_VER};
    call(api_.nvEncCreateBitstreamBuffer(session_, &buffer), "output buffer");
    output->stream = buffer.bitstreamBuffer;
    output->ready.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    NV_ENC_EVENT_PARAMS event{NV_ENC_EVENT_PARAMS_VER};
    event.completionEvent = output->ready.get();
    const NVENCSTATUS status = api_.nvEncRegisterAsyncEvent(session_, &event);
    outputs_.push_back(std::move(output));
    if (!status) return;
    remove(*outputs_.back());
    outputs_.pop_back();
    call(status, "completion event");
}

void VideoEncoder::remove(Output& output) {
    api_.nvEncDestroyBitstreamBuffer(session_, output.stream);
    NV_ENC_EVENT_PARAMS event{NV_ENC_EVENT_PARAMS_VER};
    event.completionEvent = output.ready.get();
    api_.nvEncUnregisterAsyncEvent(session_, &event);
}

void VideoEncoder::close() {
    if (!session_) return;
    for (auto& input : inputs_) remove(*input);
    for (auto& output : outputs_) remove(*output);
    inputs_.clear();
    outputs_.clear();
    if (ended_) {
        NV_ENC_EVENT_PARAMS event{NV_ENC_EVENT_PARAMS_VER};
        event.completionEvent = ended_.get();
        api_.nvEncUnregisterAsyncEvent(session_, &event);
    }
    api_.nvEncDestroyEncoder(session_);
    session_ = nullptr;
}

VideoEncoder::Input* VideoEncoder::input() {
    if (failed_ || stopping_) return nullptr;
    const uint64_t done = received_;
    // The newest one is off limits: it is sent again as long as the screen does not change. Of the others the one that
    // was used last is taken again, so that those that are too many are left alone.
    Input* best = nullptr;
    for (size_t i = 0; i < inputs_.size(); i++) {
        Input& one = *inputs_[i];
        if (one.busy > done || (one.drawn && one.drawn == drawn_)) continue;
        if (one.drawn + kIdle < drawn_) {
            remove(one);
            inputs_.erase(inputs_.begin() + i--);
        } else if (!best || one.drawn > best->drawn) best = &one;
    }
    if (!best) {
        if (inputs_.size() >= room_) return nullptr;
        try {
            addInput();
        } catch (const Failure&) { return nullptr; }
        best = inputs_.back().get();
    }
    // Nothing may be drawn while the encoder holds on to a picture.
    if (best->mapped) api_.nvEncUnmapInputResource(session_, best->mapped);
    best->mapped = nullptr;
    best->finished = 0;
    best->drawn = ++drawn_;
    return best;
}

void VideoEncoder::complete(Input* picture) {
    ComPtr<ID3D11DeviceContext4> context;
    if (fence_ && SUCCEEDED(context_.As(&context)) && SUCCEEDED(context->Signal(fence_.Get(), completed_ + 1))) picture->finished = ++completed_;
    context_->Flush();
}

// A device that only encodes does not know what another one is still drawing. Usually that was finished long ago.
void VideoEncoder::await(const Input& picture) {
    while (fence_->GetCompletedValue() < picture.finished) {
        check(fence_->SetEventOnCompletion(picture.finished, reached_.get()), "waiting for a picture");
        if (WaitForSingleObject(reached_.get(), 3000) != WAIT_OBJECT_0) throw Failure{DXGI_ERROR_DEVICE_HUNG, "a picture was not drawn"};
    }
}

bool VideoEncoder::submit(Input* picture, int64_t index, bool key) {
    if (failed_ || stopping_) return false;
    Output* output;
    {
        std::lock_guard guard(ring_);
        const size_t inside = size_t(sent_ - received_);
        if (inside == outputs_.size()) {
            if (inside >= room_) return false;
            try {
                addOutput();
            } catch (const Failure&) { return false; }
        }
        output = outputs_[inside].get();
        most_ = std::max(most_, inside + 1);
        deepest_ = std::max(deepest_, most_);
        if ((sent_ + 1) % kIdle == 0) {
            if (outputs_.size() > most_) {
                remove(*outputs_.back());
                outputs_.pop_back();
            }
            most_ = 0;
        }
    }
    try {
        if (!picture->mapped) {
            if (fence_) {
                if (!picture->finished) complete(picture);
                await(*picture);
            }
            NV_ENC_MAP_INPUT_RESOURCE map{NV_ENC_MAP_INPUT_RESOURCE_VER};
            map.registeredResource = picture->registered;
            call(api_.nvEncMapInputResource(session_, &map), "picture mapping");
            picture->mapped = map.mappedResource;
            picture->kind = map.mappedBufferFmt;
        }
        NV_ENC_PIC_PARAMS what{NV_ENC_PIC_PARAMS_VER};
        what.inputBuffer = picture->mapped;
        what.bufferFmt = picture->kind;
        what.inputWidth = format_.width;
        what.inputHeight = format_.height;
        what.outputBitstream = output->stream;
        what.completionEvent = output->ready.get();
        what.inputTimeStamp = (uint64_t)index;
        what.inputDuration = 1;
        what.pictureStruct = NV_ENC_PIC_STRUCT_FRAME;
        if (key) what.encodePicFlags = NV_ENC_PIC_FLAG_FORCEIDR;
        picture->busy = ++sent_;  // before it can come out on the other side
        call(api_.nvEncEncodePicture(session_, &what), "encoding");
        return true;
    } catch (const Failure& f) {
        if (!failed_.exchange(true)) logLine("encoder stopped: %s", f.what.c_str());
        return false;
    }
}

// The collecting thread waits for the output that comes next, whether it is being filled or not.
void VideoEncoder::wake() {
    std::lock_guard guard(ring_);
    SetEvent(outputs_.front()->ready.get());
}

void VideoEncoder::drain(DWORD patience) {
    if (stopping_.exchange(true)) return;
    if (!failed_ && sent_) {
        NV_ENC_PIC_PARAMS last{NV_ENC_PIC_PARAMS_VER};
        last.encodePicFlags = NV_ENC_PIC_FLAG_EOS;
        last.completionEvent = ended_.get();
        NVENCSTATUS status = api_.nvEncEncodePicture(session_, &last);
        if (status) logLine("encoder flush: %d", status);
    }
    if (failed_ || received_ == sent_) wake();
    // A game may keep the card busy for a while. As long as something comes now and then, the rest will come, too.
    for (uint64_t before = received_; WaitForSingleObject(collector_.native_handle(), patience) == WAIT_TIMEOUT;) {
        if (const uint64_t now = received_; now != before) {
            before = now;
            continue;
        }
        logLine("encoder output never arrived");
        failed_ = true;
        wake();
        break;
    }
    collector_.join();
}

void VideoEncoder::collect() {
    ThreadBoost boost(L"Capture", L"Frame encoder output");
    while (!stopping_ || received_ < sent_) {
        Output* output;
        {
            std::lock_guard guard(ring_);
            output = outputs_.front().get();
        }
        WaitForSingleObject(output->ready.get(), INFINITE);
        if (failed_ || received_ == sent_) return;
        EncodedFrame frame;
        try {
            NV_ENC_LOCK_BITSTREAM lock{NV_ENC_LOCK_BITSTREAM_VER};
            lock.outputBitstream = output->stream;
            call(api_.nvEncLockBitstream(session_, &lock), "encoder output");
            const size_t size = lock.bitstreamSizeInBytes;
            frame.data = store_->keep(packForMp4((const uint8_t*)lock.bitstreamBufferPtr, size, format_.codec, store_->room(size + size / 4)));
            frame.index = (int64_t)lock.outputTimeStamp;
            frame.key = lock.pictureType == NV_ENC_PIC_TYPE_IDR;
            api_.nvEncUnlockBitstream(session_, output->stream);
        } catch (const Failure& f) {
            if (!failed_.exchange(true)) logLine("encoder stopped: %s", f.what.c_str());
            return;
        }
        {
            std::lock_guard guard(ring_);
            std::rotate(outputs_.begin(), outputs_.begin() + 1, outputs_.end());
            received_++;
        }
        sink_(std::move(frame));
    }
}
