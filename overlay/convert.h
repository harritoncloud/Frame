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
    // `pointer` is in desktop pixels relative to the monitor, null hides it.
    void toNv12(ID3D11ShaderResourceView* image, const POINT* pointer, ID3D11RenderTargetView* luma, ID3D11RenderTargetView* chroma);
    // The same picture as an ordinary BGRA texture, for screenshots.
    ComPtr<ID3D11Texture2D> toBgra(ID3D11ShaderResourceView* image, const POINT* pointer);

private:
    struct Settings {
        float area[4], source[2], ratio[2], turn[4], canvas[2], white, unused;
    };
    ID3D11ShaderResourceView* compose(ID3D11ShaderResourceView* image, const POINT* pointer, bool always);
    void draw(ID3D11PixelShader* shader, ID3D11ShaderResourceView* input, ID3D11RenderTargetView* target, int w, int h);
    void upload(const Settings& settings);
    ComPtr<ID3D11ShaderResourceView> texture(int w, int h, const std::vector<uint32_t>& pixels);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    int width_, height_;
    Source source_;
    Settings base_{};
    bool plain_ = true;  // no scaling, rotation or HDR: the desktop image can be read directly
    ComPtr<ID3D11VertexShader> screen_, pointer_;
    ComPtr<ID3D11PixelShader> copy_, copyHdr_, scale_, scaleHdr_, luma_, chroma_, pointerPixels_;
    ComPtr<ID3D11SamplerState> smooth_;
    ComPtr<ID3D11Buffer> settings_;
    ComPtr<ID3D11BlendState> over_, invert_;
    ComPtr<ID3D11Texture2D> canvas_;
    ComPtr<ID3D11RenderTargetView> canvasTarget_;
    ComPtr<ID3D11ShaderResourceView> canvasView_, shape_, shapeInvert_;
    int shapeWidth_ = 0, shapeHeight_ = 0;
};
