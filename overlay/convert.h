#pragma once
#include "common.h"
#include <d3d11_4.h>
#include <dxgi1_6.h>

// The mouse pointer as the desktop duplication reports it.
struct PointerShape {
    int width = 0, height = 0;
    std::vector<uint32_t> color;   // premultiplied BGRA
    std::vector<uint32_t> invert;  // white where the screen underneath is inverted, may be empty
};
PointerShape decodePointer(const DXGI_OUTDUPL_POINTER_SHAPE_INFO& info, const uint8_t* data);

class Converter {
public:
    struct Source {
        int width = 0, height = 0;                   // of the texture, before rotation
        DXGI_FORMAT format = DXGI_FORMAT_B8G8R8A8_UNORM;
        DXGI_MODE_ROTATION rotation = DXGI_MODE_ROTATION_IDENTITY;
        float white = 1;                             // SDR white level of an HDR desktop, 1 = 80 nits
        bool operator==(const Source&) const = default;
    };
    Converter(ID3D11Device* device, int width, int height);
    void setSource(const Source& source);
    void setPointer(const PointerShape& shape);
    // `pointer` is in desktop pixels relative to the monitor, null hides it. `sharp` keeps thin coloured lines as bright as they are.
    void toNv12(ID3D11ShaderResourceView* image, const POINT* pointer, ID3D11RenderTargetView* luma, ID3D11RenderTargetView* chroma, bool sharp = true);
    // The same picture as an ordinary BGRA texture, for screenshots.
    ComPtr<ID3D11Texture2D> toBgra(ID3D11ShaderResourceView* image, const POINT* pointer);

private:
    struct Settings {
        float area[4], source[2], ratio[2], turn[4], canvas[2], white, unused;
    };
    ID3D11ShaderResourceView* compose(ID3D11ShaderResourceView* image, const POINT* pointer, bool always);
    void drawPointer(const Settings& place, const POINT& pointer);
    void draw(ID3D11PixelShader* shader, ID3D11ShaderResourceView* input, ID3D11RenderTargetView* target, int w, int h, ID3D11ShaderResourceView* tint = nullptr);
    void upload(const Settings& settings);
    ComPtr<ID3D11ShaderResourceView> texture(int w, int h, const std::vector<uint32_t>& pixels);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    int width_, height_;
    Source source_;
    Settings base_{};
    bool plain_ = true;  // no scaling, rotation or HDR: the desktop image can be read directly
    bool larger_ = false, large_ = false;  // than the desktop; so much that there are more points for colour alone than the desktop has at all
    ComPtr<ID3D11VertexShader> screen_, pointer_;
    ComPtr<ID3D11PixelShader> copy_, copyHdr_, scale_, scaleHdr_, enlarge_, luma_, lumaSharp_, lumaLarge_, chroma_, chromaLarge_, tint_, keep_, pointerPixels_;
    ComPtr<ID3D11SamplerState> smooth_;
    ComPtr<ID3D11Buffer> settings_;
    ComPtr<ID3D11BlendState> over_, invert_;
    // Something that is drawn first and read afterwards.
    struct Layer {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> view;
    };
    void need(Layer& layer, int w, int h, DXGI_FORMAT format);
    Layer canvas_, tints_[2];  // the whole picture, and its colours at half the size: as they are and corrected
    Layer desk_;               // the desktop with the pointer in it, in its own size
    D3D11_TEXTURE2D_DESC deskIs_{};
    ComPtr<ID3D11ShaderResourceView> shape_, shapeInvert_;
    int shapeWidth_ = 0, shapeHeight_ = 0;
};
