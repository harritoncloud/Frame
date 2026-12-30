// What the graphics card does when the player saves a film: cutting without encoding, and pictures for YouTube.
#include "film.h"
#include "decoder.h"
#include <condition_variable>
#include <span>
#include "vsScreen.h"
#include "psBand.h"
#include "psPower.h"
#include "psMore.h"
#include "psStored.h"
#include "psLower.h"
#include "psWide.h"
#include "psTall.h"

// ---------------------------------------------------------------- pipes

void FilmPipe::begin(Codec codec, int width, int height, uint32_t rate, uint32_t frame, const Bytes& headers) {
    codec_ = codec;
    headers_ = codec == Codec::AV1 ? Bytes() : headers;  // AV1 repeats them in every key frame
    auto number = [&](uint32_t v, int bytes) { for (int i = 0; i < bytes; i++) buffer_.push_back(uint8_t(v >> (8 * i))); };
    for (char letter : std::string("DKIF")) number(letter, 1);
    number(0, 2);
    number(32, 2);
    for (char letter : std::string(codec == Codec::H264 ? "H264" : codec == Codec::HEVC ? "HEVC" : "AV01")) number(letter, 1);
    number(width, 2);
    number(height, 2);
    number(rate, 4);
    number(frame, 4);
    number(0, 4);
    number(0, 4);
}

void FilmPipe::picture(const uint8_t* data, size_t size) {
    const size_t head = buffer_.size();
    buffer_.resize(head + 12);
    if (codec_ == Codec::AV1) buffer_.insert(buffer_.end(), {0x12, 0});  // the mark in front of every picture
    buffer_.insert(buffer_.end(), headers_.begin(), headers_.end());
    headers_.clear();
    unpackFromMp4(data, size, codec_, buffer_);
    const uint64_t all = buffer_.size() - head - 12, number = (uint64_t)pictures_++;
    for (int i = 0; i < 4; i++) buffer_[head + i] = uint8_t(all >> (8 * i));
    for (int i = 0; i < 8; i++) buffer_[head + 4 + i] = uint8_t(number >> (8 * i));
    if (buffer_.size() > 1 << 20) flush();
}

void FilmPipe::flush() {
    for (size_t at = 0; at < buffer_.size();) {
        DWORD done = 0;
        if (!WriteFile(to_, buffer_.data() + at, (DWORD)std::min<size_t>(buffer_.size() - at, 1 << 20), &done, nullptr)) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "nobody takes the pictures"};
        at += done;
    }
    buffer_.clear();
}

namespace {

VideoEncoder::Input* room(VideoEncoder& encoder) {
    for (;;) {
        if (auto picture = encoder.input()) return picture;
        if (encoder.failed()) throw Failure{E_FAIL, "the encoder stopped"};
        Sleep(1);
    }
}

void send(VideoEncoder& encoder, VideoEncoder::Input* picture, int64_t index, bool key = false) {
    while (!encoder.submit(picture, index, key)) {
        if (encoder.failed()) throw Failure{E_FAIL, "the encoder stopped"};
        Sleep(1);
    }
}

// ---------------------------------------------------------------- cutting

std::vector<Bytes> unitsOf(const Bytes& headers, Codec codec) {
    std::vector<Bytes> list;
    if (codec == Codec::AV1) return {headers};
    for (size_t at = 0, from = 0; at <= headers.size(); at++) {
        const bool code = at + 3 <= headers.size() && !headers[at] && !headers[at + 1] && headers[at + 2] == 1;
        if (!code && at < headers.size()) continue;
        size_t end = at;
        while (end > from && !headers[end - 1]) end--;
        if (from && end > from) list.emplace_back(headers.begin() + from, headers.begin() + end);
        from = at + 3;
        at += 2;
    }
    return list;
}

bool sameHeaders(const Bytes& a, const Bytes& b, Codec codec) { return unitsOf(a, codec) == unitsOf(b, codec); }

// An encoder that describes its pictures with the very same words as the film, or none.
std::unique_ptr<VideoEncoder> encoderLike(ID3D11Device* device, const Movie::Track& track, Codec codec, const std::function<void(EncodedFrame&&)>& sink) {
    uint64_t bytes = 0;
    for (auto& p : track.pieces) bytes += p.size;
    const double seconds = double(track.pieces.size()) * track.frame / track.rate;
    const int average = std::clamp(int(std::lround(bytes * 8e-6 / seconds)), 1, 400);
    // The rate was a whole number of megabits and shows in the description only as a class. A film with a varying rate stays below it.
    for (int megabits : {average, average * 3 / 2, average * 3, average * 6})
        for (int preset : {4, 2})
            for (RateMode mode : {RateMode::Constant, RateMode::Variable, RateMode::Average}) {
                if (megabits < 1 || megabits > 400) continue;
                try {
                    auto encoder = std::make_unique<VideoEncoder>(device, VideoEncoder::Config{codec, track.width, track.height, track.rate, track.frame, uint32_t(megabits) * 1'000'000, preset, mode}, sink);
                    if (sameHeaders(encoder->format().headers, track.headers, codec)) return encoder;
                } catch (const Failure&) { return nullptr; }
            }
    return nullptr;
}

}  // namespace

bool cutFilm(const std::wstring& path, std::vector<FilmPart> parts, FilmPipe& out) {
    Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (!file) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "opening the film"};
    const Movie movie = readMovie(file.get());
    const Movie::Track* track = movie.track(true);
    if (!track || !track->frame) return false;
    const Codec codec = track->type == "avc1" ? Codec::H264 : track->type == "hvc1" ? Codec::HEVC : Codec::AV1;
    if ((codec == Codec::AV1 ? track->type != "av01" : track->lengthBytes != 4) || track->headers.empty()) return false;
    const auto& all = track->pieces;
    // Only the pictures that are shown have a number.
    const size_t hidden = size_t(std::ranges::find_if(all, [](auto& p) { return p.time >= 0; }) - all.begin());
    // Where pictures refer to later ones, nothing can be taken out of the middle. And only an even rate stays one.
    for (size_t i = hidden; i + 1 < all.size(); i++) if (std::abs(all[i + 1].time - all[i].time - Ticks(all[0].lasts)) > 1) return false;
    bool anew = false;
    for (auto& part : parts) {
        part.first += hidden;
        part.end += hidden;
        if (part.first >= part.end || part.end > all.size()) throw Failure{E_INVALIDARG, "there is no such part"};
        anew |= !all[part.first].key;
    }

    std::mutex lock;
    std::condition_variable news;
    std::vector<EncodedFrame> made;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    std::unique_ptr<VideoEncoder> encoder;
    std::unique_ptr<VideoDecoder> decoder;
    FilmPart now_;
    if (anew) {
        device = nvidiaDevice();
        device->GetImmediateContext(&context);
        encoder = encoderLike(device.Get(), *track, codec, [&](EncodedFrame&& f) {
            std::lock_guard guard(lock);
            made.push_back(std::move(f));
            news.notify_one();
        });
        if (!encoder) return false;
        decoder = std::make_unique<VideoDecoder>(device.Get(), *track);
        decoder->wanted = [&](size_t n) { return n >= now_.first && n < now_.end; };
        decoder->made = [&](size_t n) {
            VideoEncoder::Input* to = room(*encoder);
            ComPtr<ID3D11Resource> from;
            decoder->luma()->GetResource(&from);
            D3D11_SHADER_RESOURCE_VIEW_DESC view;
            decoder->luma()->GetDesc(&view);
            const UINT x = (UINT)decoder->look().first[0], y = (UINT)decoder->look().first[1];
            const D3D11_BOX box{x, y, 0, x + track->width, y + track->height, 1};
            context->CopySubresourceRegion(to->texture.Get(), 0, 0, 0, 0, from.Get(), view.Texture2DArray.FirstArraySlice, &box);
            send(*encoder, to, (int64_t)n, n == now_.first);
        };
    }

    out.begin(codec, track->width, track->height, track->rate, track->frame, track->headers);
    Bytes data;
    for (auto& part : parts) {
        size_t next = part.first;
        while (next < part.end && !all[next].key) next++;
        if (next > part.first) {
            now_ = {part.first, next};
            made.clear();
            size_t from = part.first;
            while (from && !all[from].key) from--;
            decoder->restart();
            for (; from < next; from++) decoder->feed(file.get(), from);
            decoder->finish();
            std::unique_lock guard(lock);
            if (!news.wait_for(guard, std::chrono::seconds(20), [&] { return made.size() >= next - part.first; })) throw Failure{E_FAIL, "the encoder did not finish"};
            for (auto& f : made) out.picture(f.data.data(), f.data.size());
        }
        for (; next < part.end; next++) {
            data.resize(all[next].size);
            if (!readFrom(file.get(), all[next].at, data.data(), data.size())) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "reading the film"};
            out.picture(data.data(), data.size());
        }
    }
    out.flush();
    return true;
}

// ---------------------------------------------------------------- pictures for YouTube

// The site makes smaller versions of every film, and blurs it a little when it does. A film is enlarged here in just such a
// way that the blur undoes it: what comes out is the picture as it was, also in the version with 1440 lines. For that,
// brightness and colour stay in the sizes in which they were stored. What the site's encoder takes away afterwards is not
// known here, the player has added it to the picture before, see Export.cs.
// What becomes of seven points in a row when there are to be three for each: the weights for the left one, the middle one
// and the right one. The site makes it a third as large with Keys' cubic curve, a = -0.5, drawn out over twelve points.
static const float kThree[3][7] = {
    {-0.00416f, -0.07706f, 0.29958f, 0.95367f, -0.29084f, 0.11164f, 0.00716f},
    {-0.05505f, 0.12880f, -0.20680f, 1.26610f, -0.20680f, 0.12880f, -0.05505f},
    {0.00716f, 0.11164f, -0.29084f, 0.95367f, 0.29958f, -0.07706f, -0.00416f}};
// What is added to the brightness if the film shall look crisper: a share of its detail, which depends on how fine it is and
// on how strong it is around the point. Edges are then as steep on YouTube as they were in the recording, and the finest
// detail is nearly as strong. The faintest stays as it is, next to nothing of it arrives in any case. With twice as much the
// picture is less like the recording and looks sharpened.
static const float kMore[3][7] = {
    {0.0000f, 0.0000f, 0.0000f, 0.0375f, 0.0750f, 0.0875f, 0.0875f},   // details of 1, 2 and 4 points;
    {0.0000f, 0.4000f, 0.3000f, 0.1375f, 0.0625f, 0.0300f, 0.0100f},   // for the strengths 0.2, 0.4, 0.8 to 12.8 of 255
    {0.0000f, 0.1250f, 0.0750f, 0.0375f, 0.0125f, 0.0000f, 0.0000f}};
// Premiere smooths the stored colour of every film it writes and moves it by half a point to the left and a quarter up.
static const float kPremiere[25] = {
    -0.00330f, -0.00435f, 0.00300f, -0.00730f, 0.00115f,
    0.00110f, -0.07515f, 0.06510f, -0.08150f, 0.01500f,
    -0.04575f, 0.23435f, 1.34100f, -0.22415f, 0.03040f,
    0.01600f, -0.09555f, -0.19435f, -0.02765f, 0.01310f,
    0.00005f, 0.00355f, 0.03705f, -0.00915f, 0.00735f};

Enlarger::Enlarger(ID3D11Device* device, const Plan& plan) : plan_(plan), device_(device) {
    device->GetImmediateContext(&context_);
    check(device->CreateVertexShader(vsScreen, sizeof vsScreen, nullptr, &screen_), "vertex shader");
    auto pixel = [&](const BYTE* code, size_t size, ComPtr<ID3D11PixelShader>& to) { check(device->CreatePixelShader(code, size, nullptr, &to), "pixel shader"); };
    pixel(psBand, sizeof psBand, band_);
    pixel(psPower, sizeof psPower, power_);
    pixel(psMore, sizeof psMore, more_);
    pixel(psStored, sizeof psStored, stored_);
    pixel(psLower, sizeof psLower, lower_);
    pixel(psWide, sizeof psWide, wide_);
    pixel(psTall, sizeof psTall, tall_);
    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_ONE, D3D11_BLEND_OP_ADD, 15};
    check(device->CreateBlendState(&blend, &add_), "blend state");
    const D3D11_BUFFER_DESC buffer{sizeof(Settings), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    check(device->CreateBuffer(&buffer, nullptr, &buffer_), "constant buffer");
    for (int i = 0; i < 21; i++) settings_.more[i][0] = kMore[i / 7][i % 7];
    for (int i = 0; i < 25; i++) settings_.back[i][0] = kPremiere[i];
    for (int i = 0; i < 21; i++) settings_.three[i][0] = kThree[i / 7][i % 7];
    settings_.moved = plan.premiere;

    for (int i = 0; i < 3; i++) planes_[i] = layer(i ? plan.width / 2 : plan.width, i ? plan.height / 2 : plan.height, DXGI_FORMAT_R8_UNORM, true);
    if (plan.crisp) {
        for (auto& l : left_) l = layer(plan.width, plan.height, DXGI_FORMAT_R16_UNORM);
        for (Layer* l : {&taken_, &strength_, &added_}) *l = layer(plan.width, plan.height, DXGI_FORMAT_R16_FLOAT);
    }
    colours_ = layer(plan.width / 2, plan.height / 2, DXGI_FORMAT_R16G16_FLOAT);
    lowered_ = layer(plan.width / 2, plan.height / 2, DXGI_FORMAT_R16G16_FLOAT);
    rows_[0] = layer(plan.toWidth, plan.height, DXGI_FORMAT_R16_FLOAT);
    rows_[1] = layer(plan.toWidth / 2, plan.height / 2, DXGI_FORMAT_R16G16_FLOAT);
}

Enlarger::Layer Enlarger::layer(int w, int h, DXGI_FORMAT format, bool filled) {
    Layer l;
    l.width = w;
    l.height = h;
    const D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, format, {1, 0}, filled ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_DEFAULT,
                                    UINT(filled ? D3D11_BIND_SHADER_RESOURCE : D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET), UINT(filled ? D3D11_CPU_ACCESS_WRITE : 0), 0};
    check(device_->CreateTexture2D(&desc, nullptr, &l.texture), "layer");
    check(device_->CreateShaderResourceView(l.texture.Get(), nullptr, &l.view), "layer");
    if (!filled) check(device_->CreateRenderTargetView(l.texture.Get(), nullptr, &l.target), "layer");
    return l;
}

void Enlarger::pass(const ComPtr<ID3D11PixelShader>& shader, std::initializer_list<const Layer*> to, std::initializer_list<const Layer*> from, bool add) {
    ID3D11ShaderResourceView* images[2] = {};
    ID3D11RenderTargetView* targets[2] = {};
    context_->PSSetShaderResources(0, 2, images);  // nothing can be read and drawn at the same time
    UINT n = 0;
    for (auto l : to) targets[n++] = l->target.Get();
    context_->OMSetRenderTargets(n, targets, nullptr);
    context_->OMSetBlendState(add ? add_.Get() : nullptr, nullptr, 0xFFFFFFFF);
    n = 0;
    for (auto l : from) images[n++] = l ? l->view.Get() : nullptr;  // where nothing is, a shader reads 0
    context_->PSSetShaderResources(0, 2, images);
    const D3D11_VIEWPORT view{0, 0, (float)(*to.begin())->width, (float)(*to.begin())->height, 0, 1};
    context_->RSSetViewports(1, &view);
    context_->PSSetShader(shader.Get(), nullptr, 0);
    context_->Draw(3, 0);
}

void Enlarger::draw(const uint8_t* picture, ID3D11RenderTargetView* luma, ID3D11RenderTargetView* chroma) {
    for (auto& plane : planes_) {
        D3D11_MAPPED_SUBRESOURCE map;
        check(context_->Map(plane.texture.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &map), "picture");
        for (int y = 0; y < plane.height; y++, picture += plane.width) memcpy((uint8_t*)map.pData + size_t(y) * map.RowPitch, picture, plane.width);
        context_->Unmap(plane.texture.Get(), 0);
    }
    context_->IASetInputLayout(nullptr);
    context_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context_->VSSetShader(screen_.Get(), nullptr, 0);
    ID3D11Buffer* buffer = buffer_.Get();
    context_->PSSetConstantBuffers(0, 1, &buffer);
    for (const bool colour : {true, false}) {
        Layer to;
        to.width = colour ? plan_.toWidth / 2 : plan_.toWidth;
        to.height = colour ? plan_.toHeight / 2 : plan_.toHeight;
        to.target = colour ? chroma : luma;
        const Layer& from = colour ? lowered_ : planes_[0];
        settings_.size[0] = (float)from.width;
        settings_.size[1] = (float)from.height;
        settings_.made[0] = (float)to.width;
        settings_.made[1] = (float)to.height;
        auto set = [&](int band) {
            settings_.band = band;
            context_->UpdateSubresource(buffer_.Get(), 0, nullptr, &settings_, 0, 0);
        };
        set(0);
        if (colour) {
            pass(stored_, {&colours_}, {&planes_[1], &planes_[2]});
            pass(lower_, {&lowered_}, {&colours_});
        }
        const bool crisp = plan_.crisp && !colour;
        if (crisp) {
            const float nothing[4] = {};
            context_->ClearRenderTargetView(added_.target.Get(), nothing);
            for (int band = 0; band < 3; band++) {
                set(band);
                pass(band_, {&left_[band % 2], &taken_}, {band ? &left_[1 - band % 2] : &from});
                pass(power_, {&strength_}, {&taken_});
                pass(more_, {&added_}, {&strength_, &taken_}, true);
            }
        }
        pass(wide_, {&rows_[colour]}, {&from, crisp ? &added_ : nullptr});
        pass(tall_, {&to}, {&rows_[colour]});
    }
    ID3D11RenderTargetView* none = nullptr;
    context_->OMSetRenderTargets(1, &none, nullptr);
}

// ---------------------------------------------------------------- the command line

static void complain(const std::string& text) {
    DWORD done = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text.data(), (DWORD)text.size(), &done, nullptr);
}

static bool readPicture(HANDLE from, Bytes& to) {
    for (size_t at = 0; at < to.size();) {
        DWORD done = 0;
        if (!ReadFile(from, to.data() + at, (DWORD)std::min<size_t>(to.size() - at, 4 << 20), &done, nullptr) || !done) return false;
        at += done;
    }
    return true;
}

// --cut <film> <first>-<end>,...                                       the pictures of these parts
// --enlarge <w>x<h> <w>x<h> <rate>/<frame> <megabits> [crisp] [premiere] [cbr|vbr]   4:2:0 pictures come in, HEVC goes out
int saveFilm(const std::vector<std::wstring>& words) {
    if (words.size() < 2 || (words[1] != L"--cut" && words[1] != L"--enlarge")) return -1;
    const HANDLE in = GetStdHandle(STD_INPUT_HANDLE), out = GetStdHandle(STD_OUTPUT_HANDLE);
    try {
        FilmPipe pipe(out);
        if (words[1] == L"--cut" && words.size() >= 4) {
            std::vector<FilmPart> parts;
            const wchar_t* at = words[3].c_str();
            for (wchar_t* end; *at; at = *end == L',' ? end + 1 : end) {
                FilmPart part;
                part.first = wcstoull(at, &end, 10);
                if (*end != L'-') throw Failure{E_INVALIDARG, "parts"};
                part.end = wcstoull(end + 1, &end, 10);
                parts.push_back(part);
                if (*end && *end != L',') throw Failure{E_INVALIDARG, "parts"};
            }
            return cutFilm(words[2], parts, pipe) ? 0 : 2;
        }
        Enlarger::Plan plan;
        unsigned rate = 0, frame = 0;
        if (words.size() < 6 || swscanf_s(words[2].c_str(), L"%dx%d", &plan.width, &plan.height) != 2 || swscanf_s(words[3].c_str(), L"%dx%d", &plan.toWidth, &plan.toHeight) != 2 ||
            swscanf_s(words[4].c_str(), L"%u/%u", &rate, &frame) != 2 || !frame) throw Failure{E_INVALIDARG, "words"};
        RateMode mode = RateMode::Average;
        for (size_t i = 6; i < words.size(); i++) {
            if (words[i] == L"crisp") plan.crisp = true;
            if (words[i] == L"premiere") plan.premiere = true;
            if (words[i] == L"cbr") mode = RateMode::Constant;
            if (words[i] == L"vbr") mode = RateMode::Variable;
        }
        const auto device = nvidiaDevice();
        Enlarger enlarger(device.Get(), plan);
        std::atomic<bool> broken = false;
        VideoEncoder encoder(device.Get(), {Codec::HEVC, plan.toWidth, plan.toHeight, rate, frame, uint32_t(_wtoi(words[5].c_str())) * 1'000'000u, 3, mode}, [&](EncodedFrame&& f) {
            try {
                if (broken) return;
                pipe.picture(f.data.data(), f.data.size());
                pipe.flush();                // at once, because the player shows how far it is
            } catch (const Failure&) { broken = true; }
        });
        pipe.begin(Codec::HEVC, plan.toWidth, plan.toHeight, rate, frame, encoder.format().headers);
        Bytes picture(size_t(plan.width) * plan.height * 3 / 2);
        for (int64_t i = 0; !broken && readPicture(in, picture); i++) {
            VideoEncoder::Input* to = room(encoder);
            enlarger.draw(picture.data(), to->luma.Get(), to->chroma.Get());
            send(encoder, to, i);
        }
        encoder.drain(60'000);  // on a busy computer the program that takes the pictures can be slow
        if (broken || encoder.failed()) throw Failure{E_FAIL, "the pictures did not arrive"};
        pipe.flush();
        return 0;
    } catch (const Failure& f) {
        char code[16];
        sprintf_s(code, " %08lx", f.code);
        complain(f.what + code);
    } catch (const std::exception& e) { complain(e.what()); }
    return 1;
}
