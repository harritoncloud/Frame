#pragma once
#include "mp4.h"
#include <d3d11_4.h>
#include <optional>
#include "dynlink_cuda.h"
#include "dynlink_nvcuvid.h"

// The card for work in the background: whatever else is to be drawn comes first.
ComPtr<ID3D11Device> nvidiaDevice();

// Decodes the video of a file, one picture after the other, with the graphics card. The driver reads what the data say
// and Direct3D has the pictures made. CUDA would do both, but a program that has once started it never gets rid of it
// again, and it takes three times as long to begin.
class VideoDecoder {
public:
    // For the shader: what luma, both chromas and 1 contribute to each colour, and where the picture lies in the textures.
    struct Look { float red[4], green[4], blue[4], first[2], whole[2], last[2], unused[2]; };

    std::function<bool(size_t)> wanted;   // whether this picture is worth being drawn. They come in the order in which they are shown.
    std::function<void(size_t)> made;     // here it is, in the two views, until the call returns

    VideoDecoder(ID3D11Device* device, const Movie::Track& track);
    ~VideoDecoder();
    void restart();                       // what comes next does not follow what was there before
    void feed(HANDLE file, size_t number);
    void finish();                        // everything that is still inside comes out

    int width() const { return width_; }  // of what is to be seen, 0 until the first picture has come
    int height() const { return height_; }
    const Look& look() const { return look_; }
    bool bright() const { return bright_; }  // the colours are made for bright monitors, here they come out dull
    ID3D11ShaderResourceView* luma() const { return shown_->luma.Get(); }
    ID3D11ShaderResourceView* chroma() const { return shown_->chroma.Get(); }
    VideoDecoder(const VideoDecoder&) = delete;

private:
    struct Reader {                       // the part of the driver that reads the data
        HMODULE library;
        tcuvidCreateVideoParser* create = nullptr;
        tcuvidDestroyVideoParser* destroy = nullptr;
        tcuvidParseVideoData* parse = nullptr;
        Reader();
        ~Reader();
    };
    struct Surface {
        ComPtr<ID3D11VideoDecoderOutputView> target;
        ComPtr<ID3D11ShaderResourceView> luma, chroma;
    };
    int guarded(const std::function<int()>& work);
    void send(CUVIDSOURCEDATAPACKET& packet);
    void startCodes(size_t from);
    int begin(const CUVIDEOFORMATEX& format);
    int decode(const CUVIDPICPARAMS& picture);
    int show(const CUVIDPARSERDISPINFO* shown);
    void keepPace();
    bool put(D3D11_VIDEO_DECODER_BUFFER_TYPE type, const void* data, size_t size, size_t padded = 0);

    Reader reader_;
    const Movie::Track& track_;
    cudaVideoCodec codec_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11VideoDevice> video_;
    ComPtr<ID3D11VideoContext> context_;
    ComPtr<ID3D11DeviceContext> drawing_;
    ComPtr<ID3D11VideoDecoder> decoder_;
    CUvideoparser parser_ = nullptr;
    std::vector<Surface> surfaces_;
    std::vector<int> place_;              // in which surface each picture of the parser really lies
    const Surface* shown_ = nullptr;
    // The driver takes new memory for every picture that it has not finished yet, and never gives it back.
    struct Mark { ComPtr<ID3D11Query> query; bool set = false; } marks_[4];
    ComPtr<ID3D11Texture2D> texture_, corner_;
    int last_ = -1;                       // the surface that was filled last
    std::vector<D3D11_VIDEO_DECODER_BUFFER_DESC> parts_;
    Alarm alarm_;
    unsigned codedWidth_ = 0, codedHeight_ = 0, sequenceWidth_ = 0, sequenceHeight_ = 0, pictures_ = 0;
    int width_ = 0, height_ = 0, errors_ = 0;
    Look look_{};
    bool begins_ = true, bright_ = false;
    int kind_ = 0, entries_ = 0;          // HEVC: of the last unit with a picture, and the key frames since the restart, at most 2
    std::vector<uint32_t> order_, rank_;  // the pictures as they are shown, and where each one is among them
    Bytes data_;
    std::optional<Failure> failure_;
};
