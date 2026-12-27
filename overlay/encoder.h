#pragma once
#include "mp4.h"
#include <d3d11_4.h>
#include "nvEncodeAPI.h"

struct EncodedFrame {
    Shared data;
    int64_t index = 0;  // which frame of the output this is
    bool key = false;
};

// Hardware encoding on an NVIDIA card. One thread submits pictures, another collects the result.
// Usually two or three pictures and outputs are enough. More of them come when the card is behind, and go again when
// they have not been needed for some time, because each takes six to nine megabytes.
class VideoEncoder {
public:
    struct Config {
        Codec codec = Codec::H264;
        int width = 0, height = 0;
        uint32_t rate = 120'000, frame = 1'000;
        uint32_t bitrate = 60'000'000;
        int preset = 4;  // 1 is fastest, 7 looks best
        bool constant = true;  // every second gets exactly that much, otherwise calm scenes get by with less
    };
    // A picture on the card. It is drawn once and can be encoded several times.
    struct Input {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> luma, chroma;
        NV_ENC_REGISTERED_PTR registered = nullptr;
        NV_ENC_INPUT_PTR mapped = nullptr;  // from its first use until something new is drawn
        NV_ENC_BUFFER_FORMAT kind = NV_ENC_BUFFER_FORMAT_NV12;
        uint64_t drawn = 0;                 // which of all the pictures it holds
        uint64_t busy = 0;                  // the encoder reads it until this many results have come
    };

    VideoEncoder(ID3D11Device* device, const Config& config, std::function<void(EncodedFrame&&)> sink);
    ~VideoEncoder();

    Input* input();   // where to draw the next picture, null while the encoder is behind
    bool submit(Input* picture, int64_t index, bool key);  // starts what has been drawn, false while the encoder is behind
    void drain();     // hands over everything that is still inside, no frames may follow
    bool failed() const { return failed_; }
    size_t deepest() const { return deepest_; }  // so many pictures were inside at the same time
    size_t buffers() const { return inputs_.size() + outputs_.size(); }  // for the thread that submits
    const VideoFormat& format() const { return format_; }
    static bool supports(ID3D11Device* device, Codec codec);

private:
    struct Output {
        NV_ENC_OUTPUT_PTR stream = nullptr;
        Handle ready;
    };
    static constexpr size_t kMost = 16;        // pictures, and outputs
    static constexpr uint64_t kIdle = 240;     // one that has not been needed for so many pictures goes
    void collect();
    void wake();
    void call(NVENCSTATUS status, const char* what);
    void addInput();
    void addOutput();
    void remove(Input& input);
    void remove(Output& output);
    void close();

    ComPtr<ID3D11Device> device_;
    NV_ENCODE_API_FUNCTION_LIST api_{};
    void* session_ = nullptr;
    VideoFormat format_;
    std::function<void(EncodedFrame&&)> sink_;
    std::vector<std::unique_ptr<Input>> inputs_;
    std::mutex ring_;                          // for the outputs and their order
    std::vector<std::unique_ptr<Output>> outputs_;  // first those that are being filled, the oldest in front
    size_t most_ = 0, deepest_ = 0;
    uint64_t drawn_ = 0;
    std::atomic<uint64_t> sent_ = 0, received_ = 0;
    Handle ended_;
    std::atomic<bool> failed_ = false, stopping_ = false;
    std::unique_ptr<Store> store_;
    std::thread collector_;
};
