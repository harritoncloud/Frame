#include "convert.h"
#include "vsScreen.h"
#include "vsPointer.h"
#include "psCopy.h"
#include "psCopyHdr.h"
#include "psScale.h"
#include "psScaleHdr.h"
#include "psLuma.h"
#include "psChroma.h"
#include "psPointer.h"

PointerShape decodePointer(const DXGI_OUTDUPL_POINTER_SHAPE_INFO& info, const uint8_t* data) {
    PointerShape shape;
    shape.width = (int)info.Width;
    shape.height = (int)info.Height;
    if (info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MONOCHROME) {
        // Two one bit masks, one above the other: AND decides what stays, XOR what is flipped.
        shape.height /= 2;
        shape.color.assign(size_t(shape.width) * shape.height, 0);
        shape.invert.assign(shape.color.size(), 0);
        for (int y = 0; y < shape.height; y++)
            for (int x = 0; x < shape.width; x++) {
                int bit = 0x80 >> (x & 7);
                bool keep = data[y * info.Pitch + x / 8] & bit, flip = data[(y + shape.height) * info.Pitch + x / 8] & bit;
                size_t at = size_t(y) * shape.width + x;
                if (!keep) shape.color[at] = flip ? 0xFFFFFFFF : 0xFF000000;
                else if (flip) shape.invert[at] = 0xFFFFFFFF;
            }
    } else {
        shape.color.assign(size_t(shape.width) * shape.height, 0);
        bool masked = info.Type == DXGI_OUTDUPL_POINTER_SHAPE_TYPE_MASKED_COLOR;
        if (masked) shape.invert.assign(shape.color.size(), 0);
        for (int y = 0; y < shape.height; y++)
            for (int x = 0; x < shape.width; x++) {
                uint32_t v;
                memcpy(&v, data + y * info.Pitch + x * 4, 4);
                size_t at = size_t(y) * shape.width + x;
                if (masked) {
                    if (!(v >> 24)) shape.color[at] = v | 0xFF000000;
                    else if (v & 0xFFFFFF) shape.invert[at] = 0xFF000000 | v;
                    continue;
                }
                uint32_t a = v >> 24, out = a << 24;
                for (int s : {0, 8, 16}) out |= ((v >> s & 255) * a + 127) / 255 << s;
                shape.color[at] = out;
            }
    }
    if (std::none_of(shape.invert.begin(), shape.invert.end(), [](uint32_t v) { return v != 0; })) shape.invert.clear();
    return shape;
}

Converter::Converter(ID3D11Device* device, int width, int height) : device_(device), width_(width), height_(height) {
    device->GetImmediateContext(&context_);
    auto pixel = [&](const BYTE* code, size_t size, ComPtr<ID3D11PixelShader>& out) { check(device->CreatePixelShader(code, size, nullptr, &out), "pixel shader"); };
    check(device->CreateVertexShader(vsScreen, sizeof vsScreen, nullptr, &screen_), "vertex shader");
    check(device->CreateVertexShader(vsPointer, sizeof vsPointer, nullptr, &pointer_), "vertex shader");
    pixel(psCopy, sizeof psCopy, copy_);
    pixel(psCopyHdr, sizeof psCopyHdr, copyHdr_);
    pixel(psScale, sizeof psScale, scale_);
    pixel(psScaleHdr, sizeof psScaleHdr, scaleHdr_);
    pixel(psLuma, sizeof psLuma, luma_);
    pixel(psChroma, sizeof psChroma, chroma_);
    pixel(psPointer, sizeof psPointer, pointerPixels_);

    D3D11_SAMPLER_DESC sampler{D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP};
    sampler.MaxLOD = D3D11_FLOAT32_MAX;
    check(device->CreateSamplerState(&sampler, &smooth_), "sampler");
    D3D11_BUFFER_DESC buffer{sizeof(Settings), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    check(device->CreateBuffer(&buffer, nullptr, &settings_), "constant buffer");

    D3D11_BLEND_DESC blend{};
    auto& rt = blend.RenderTarget[0];
    rt = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
    check(device->CreateBlendState(&blend, &over_), "blend state");
    // screen * (1 - s) + s * (1 - screen) turns white areas of the mask into their negative.
    rt = {TRUE, D3D11_BLEND_INV_DEST_COLOR, D3D11_BLEND_INV_SRC_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ZERO, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
    check(device->CreateBlendState(&blend, &invert_), "blend state");
}

void Converter::setSource(const Source& s) {
    source_ = s;
    bool side = s.rotation == DXGI_MODE_ROTATION_ROTATE90 || s.rotation == DXGI_MODE_ROTATION_ROTATE270;
    double seenW = side ? s.height : s.width, seenH = side ? s.width : s.height;
    double fit = std::min(width_ / seenW, height_ / seenH);
    double w = seenW * fit, h = seenH * fit;
    // Less than two pixels of border comes from rounding to even sizes. Fill it instead.
    if (width_ - w < 2) w = width_;
    if (height_ - h < 2) h = height_;
    base_ = {};
    base_.area[0] = float((width_ - w) / 2);
    base_.area[1] = float((height_ - h) / 2);
    base_.area[2] = (float)w;
    base_.area[3] = (float)h;
    base_.source[0] = (float)s.width;
    base_.source[1] = (float)s.height;
    double rx = std::max(1.0, seenW / w), ry = std::max(1.0, seenH / h);
    base_.ratio[0] = float(side ? ry : rx);
    base_.ratio[1] = float(side ? rx : ry);
    const float turns[4][4] = {{1, 0, 0, 1}, {0, 1, -1, 0}, {-1, 0, 0, -1}, {0, -1, 1, 0}};
    int quarter = s.rotation <= DXGI_MODE_ROTATION_IDENTITY ? 0 : s.rotation - DXGI_MODE_ROTATION_IDENTITY;
    memcpy(base_.turn, turns[quarter], sizeof base_.turn);
    base_.canvas[0] = (float)width_;
    base_.canvas[1] = (float)height_;
    base_.white = s.white;
    plain_ = s.width == width_ && s.height == height_ && !quarter && s.format != DXGI_FORMAT_R16G16B16A16_FLOAT;
}

ComPtr<ID3D11ShaderResourceView> Converter::texture(int w, int h, const std::vector<uint32_t>& pixels) {
    D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(w * 4)};
    ComPtr<ID3D11Texture2D> tex;
    ComPtr<ID3D11ShaderResourceView> view;
    check(device_->CreateTexture2D(&desc, &data, &tex), "pointer texture");
    check(device_->CreateShaderResourceView(tex.Get(), nullptr, &view), "pointer view");
    return view;
}

void Converter::setPointer(const PointerShape& shape) {
    shape_.Reset();
    shapeInvert_.Reset();
    shapeWidth_ = shape.width;
    shapeHeight_ = shape.height;
    if (shape.color.empty()) return;
    shape_ = texture(shape.width, shape.height, shape.color);
    if (!shape.invert.empty()) shapeInvert_ = texture(shape.width, shape.height, shape.invert);
}

void Converter::upload(const Settings& settings) { context_->UpdateSubresource(settings_.Get(), 0, nullptr, &settings, 0, 0); }

void Converter::draw(ID3D11PixelShader* shader, ID3D11ShaderResourceView* input, ID3D11RenderTargetView* target, int w, int h) {
    D3D11_VIEWPORT view{0, 0, (float)w, (float)h, 0, 1};
    context_->RSSetViewports(1, &view);
    context_->OMSetRenderTargets(1, &target, nullptr);
    context_->PSSetShader(shader, nullptr, 0);
    context_->PSSetShaderResources(0, 1, &input);
    context_->Draw(3, 0);
}

ID3D11ShaderResourceView* Converter::compose(ID3D11ShaderResourceView* image, const POINT* pointer, bool always) {
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(screen_.Get(), nullptr, 0);
    ID3D11Buffer* buffer = settings_.Get();
    context_->VSSetConstantBuffers(0, 1, &buffer);
    context_->PSSetConstantBuffers(0, 1, &buffer);
    ID3D11SamplerState* sampler = smooth_.Get();
    context_->PSSetSamplers(0, 1, &sampler);
    context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    upload(base_);
    if (!shape_) pointer = nullptr;
    if (plain_ && !pointer && !always) return image;

    if (!canvas_) {
        D3D11_TEXTURE2D_DESC desc{(UINT)width_, (UINT)height_, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        check(device_->CreateTexture2D(&desc, nullptr, &canvas_), "canvas");
        check(device_->CreateRenderTargetView(canvas_.Get(), nullptr, &canvasTarget_), "canvas target");
        check(device_->CreateShaderResourceView(canvas_.Get(), nullptr, &canvasView_), "canvas view");
    }
    bool hdr = source_.format == DXGI_FORMAT_R16G16B16A16_FLOAT;
    bool same = source_.width == width_ && source_.height == height_ && source_.rotation <= DXGI_MODE_ROTATION_IDENTITY;
    draw(same ? (hdr ? copyHdr_ : copy_).Get() : (hdr ? scaleHdr_ : scale_).Get(), image, canvasTarget_.Get(), width_, height_);
    if (pointer) {
        bool side = source_.rotation == DXGI_MODE_ROTATION_ROTATE90 || source_.rotation == DXGI_MODE_ROTATION_ROTATE270;
        float zoomX = base_.area[2] / (side ? source_.height : source_.width), zoomY = base_.area[3] / (side ? source_.width : source_.height);
        Settings s = base_;
        s.area[0] = base_.area[0] + pointer->x * zoomX;
        s.area[1] = base_.area[1] + pointer->y * zoomY;
        s.area[2] = shapeWidth_ * zoomX;
        s.area[3] = shapeHeight_ * zoomY;
        upload(s);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        context_->VSSetShader(pointer_.Get(), nullptr, 0);
        context_->PSSetShader(pointerPixels_.Get(), nullptr, 0);
        for (auto [view, blend] : {std::pair(shape_.Get(), over_.Get()), std::pair(shapeInvert_.Get(), invert_.Get())}) {
            if (!view) continue;
            context_->PSSetShaderResources(0, 1, &view);
            context_->OMSetBlendState(blend, nullptr, 0xFFFFFFFF);
            context_->Draw(4, 0);
        }
        context_->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        context_->VSSetShader(screen_.Get(), nullptr, 0);
        upload(base_);
    }
    ID3D11RenderTargetView* none = nullptr;
    context_->OMSetRenderTargets(1, &none, nullptr);
    return canvasView_.Get();
}

void Converter::toNv12(ID3D11ShaderResourceView* image, const POINT* pointer, ID3D11RenderTargetView* luma, ID3D11RenderTargetView* chroma) {
    ID3D11ShaderResourceView* picture = compose(image, pointer, false);
    draw(luma_.Get(), picture, luma, width_, height_);
    draw(chroma_.Get(), picture, chroma, width_ / 2, height_ / 2);
    ID3D11RenderTargetView* noTarget = nullptr;
    ID3D11ShaderResourceView* noImage = nullptr;
    context_->OMSetRenderTargets(1, &noTarget, nullptr);
    context_->PSSetShaderResources(0, 1, &noImage);
}

ComPtr<ID3D11Texture2D> Converter::toBgra(ID3D11ShaderResourceView* image, const POINT* pointer) {
    compose(image, pointer, true);
    ID3D11ShaderResourceView* none = nullptr;
    context_->PSSetShaderResources(0, 1, &none);
    return canvas_;
}
