#pragma once
#include "mp4.h"
#include <d3d11_4.h>
#include "nvEncodeAPI.h"

struct EncodedFrame {
    Shared data;
    int64_t index = 0;  // which frame of the output this is
    bool key = false;
};

// How the bits are shared out: every second gets the same (CBR), calm scenes get by with less (VBR), or busy scenes
// borrow from calm ones and the whole comes to what was asked for (ABR). The numbers are those of the settings file.
enum class RateMode { Constant, Variable, Average };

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
        RateMode mode = RateMode::Constant;
        // With a device of its own. Encoding takes four milliseconds and more, and for the driver whatever is drawn on the same
        // device has to wait for it, while Windows waits for both before it hands out the next picture of the monitor.
        bool apart = false;
    };
    // A picture on the card. It is drawn once and can be encoded several times.
    struct Input {
        ComPtr<ID3D11Texture2D> texture, own;  // the same memory for whoever draws and for the encoder
        ComPtr<ID3D11RenderTargetView> luma, chroma;
        NV_ENC_REGISTERED_PTR registered = nullptr;
        NV_ENC_INPUT_PTR mapped = nullptr;  // from its first use until something new is drawn
        NV_ENC_BUFFER_FORMAT kind = NV_ENC_BUFFER_FORMAT_NV12;
        uint64_t drawn = 0;                 // which of all the pictures it holds
        uint64_t busy = 0;                  // the encoder reads it until this many results have come
        uint64_t finished = 0;              // it is drawn when the card has come this far
    };

    VideoEncoder(ID3D11Device* device, const Config& config, std::function<void(EncodedFrame&&)> sink);
    ~VideoEncoder();

    Input* input();   // where to draw the next picture, null while the encoder is behind
    void complete(Input* picture);  // the card may begin with what has been drawn. Without this it does so when the picture is sent
    bool submit(Input* picture, int64_t index, bool key);  // starts what has been drawn, false while the encoder is behind
    // Hands over everything that is still inside, no frames may follow. Gives up when nothing has come for so many milliseconds.
    void drain(DWORD patience = 4000);
    bool failed() const { return failed_; }
    bool apart() const { return !!fence_; }  // it really has a device of its own
    size_t deepest() const { return deepest_; }  // so many pictures were inside at the same time
    size_t buffers() const { return inputs_.size() + outputs_.size(); }  // for the thread that submits
    const VideoFormat& format() const { return format_; }
    static bool supports(ID3D11Device* device, Codec codec);
    static int widest(Codec codec) { return codec == Codec::H264 ? 4096 : 8192; }  // the same on every card

private:
    struct Output {
        NV_ENC_OUTPUT_PTR stream = nullptr;
        Handle ready;
    };
    size_t room_ = 16;                         // so many pictures, and outputs, at most
    static constexpr uint64_t kIdle = 240;     // one that has not been needed for so many pictures goes
    void separate();
    void open(const Config& config);
    void await(const Input& picture);
    void collect();
    void wake();
    void call(NVENCSTATUS status, const char* what);
    void addInput();
    void addOutput();
    void remove(Input& input);
    void remove(Output& output);
    void close();

    ComPtr<ID3D11Device> device_, own_;        // whoever draws, and the encoder
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11Fence> fence_;                // how far the drawing has come, if the encoder has a device of its own
    uint64_t completed_ = 0;
    Handle reached_;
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
