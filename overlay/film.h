#pragma once
#include "encoder.h"

// The player asks this program for what only the graphics card can do when a film is saved. It shows nothing then and
// talks through pipes: pictures come and go there, and ffmpeg makes the file.

// The simplest container there is: every picture with its size and its number in front. ffmpeg reads it.
class FilmPipe {
public:
    explicit FilmPipe(HANDLE to) : to_(to) {}
    void begin(Codec codec, int width, int height, uint32_t rate, uint32_t frame, const Bytes& headers);
    void picture(const uint8_t* data, size_t size);  // as it lies in an MP4
    void flush();
    int64_t pictures() const { return pictures_; }
private:
    HANDLE to_;
    Codec codec_ = Codec::H264;
    Bytes headers_, buffer_;
    int64_t pictures_ = 0;
};

// Takes parts out of a film without encoding it again. Only the pictures between the beginning of a part and the next key
// frame have to be made anew. The encoder that made the recording does that with the settings of that time, so both fit
// together. False if that is not possible for this film.
struct FilmPart { size_t first = 0, end = 0; };  // numbers of pictures
bool cutFilm(const std::wstring& path, std::vector<FilmPart> parts, FilmPipe& out);

// Makes a film ready for a site that compresses hard, and enlarges it.
class Enlarger {
public:
    struct Plan {
        int width = 0, height = 0, toWidth = 0, toHeight = 0;
        bool improve = true;     // see film.cpp
        bool premiere = false;   // the film is an export of Premiere, which smooths the stored colour and moves it a little
    };
    Enlarger(ID3D11Device* device, const Plan& plan);
    void draw(const uint8_t* picture, ID3D11RenderTargetView* luma, ID3D11RenderTargetView* chroma);  // 4:2:0 in three planes
private:
    struct Layer {
        ComPtr<ID3D11Texture2D> texture;
        ComPtr<ID3D11RenderTargetView> target;
        ComPtr<ID3D11ShaderResourceView> view;
        int width = 0, height = 0;
    };
    struct Settings { float size[2], made[2]; int32_t way[2], band, moved; float gains[21][4], back[25][4]; };
    Layer layer(int w, int h, DXGI_FORMAT format, bool filled = false);
    void set(int32_t x, int32_t y, int band = 0);
    void size(int w, int h, int toW, int toH);
    void pass(const ComPtr<ID3D11PixelShader>& shader, std::initializer_list<const Layer*> to, std::initializer_list<const Layer*> from, bool add = false);

    Plan plan_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<ID3D11VertexShader> screen_;
    ComPtr<ID3D11PixelShader> stored_, begin_, low_, moments_, line_, colour_, missing_, again_, soft_, band_, power_, gain_, same_, lower_, wide_, tallLuma_, tallColour_;
    ComPtr<ID3D11SamplerState> smooth_;
    ComPtr<ID3D11BlendState> add_;
    ComPtr<ID3D11Buffer> buffer_;
    Settings settings_{};
    Layer planes_[3], tint_, work_[2], half_, moment_[2], lines_[2], found_, lost_, now_[2], spread_, part_, strength_, sum_, lowered_, wideLuma_, wideColour_;
};

// What the command line asks for. -1 if that is something else.
int saveFilm(const std::vector<std::wstring>& words);
