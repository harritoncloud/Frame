// Console checks of the recording core. They open no windows, play no sound and register no hotkeys that anybody could press.
#include "app.h"
#include "canvas.h"
#include "clip.h"
#include "decoder.h"
#include "desktop.h"
#include "engine.h"
#include "film.h"
#include "games.h"
#include "hud.h"
#include "panel.h"
#include "sensors.h"
#include "shell.h"
#include "snip.h"
#include <evntcons.h>
#include <exdisp.h>
#include <iterator>
#include <mmreg.h>
#include <ole2.h>
#include <psapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <thumbcache.h>
#include <thumbnailstreamcache.h>
#include <tlhelp32.h>
#include <winternl.h>

static std::wstring root, scratch;
static int failures = 0;

static void expect(bool good, const char* format, ...) {
    va_list args;
    va_start(args, format);
    printf(good ? "  ok    " : "  FAIL  ");
    vprintf(format, args);
    printf("\n");
    va_end(args);
    if (!good) failures++;
}

// What lies in a folder and in those of its games, by the end of the name.
static std::vector<std::wstring> filesIn(const std::wstring& folder, const wchar_t* end) {
    std::vector<std::wstring> list;
    WIN32_FIND_DATAW data;
    HANDLE search = FindFirstFileW((folder + L"\\*").c_str(), &data);
    if (search == INVALID_HANDLE_VALUE) return list;
    do {
        const std::wstring name = data.cFileName;
        if (name[0] == L'.') continue;
        if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) for (auto& f : filesIn(folder + L"\\" + name, end)) list.push_back(f);
        else if (name.ends_with(end)) list.push_back(folder + L"\\" + name);
    } while (FindNextFileW(search, &data));
    FindClose(search);
    return list;
}
// Only what a check has made itself and has emptied.
static void removeFolders(const std::wstring& folder) {
    for (auto name : {L"\\Some Game", L"\\Desktop", L""}) RemoveDirectoryW((folder + name).c_str());
}

// Runs a console tool without a window and returns what it prints, complaints included if asked.
static std::string tool(const std::wstring& name, const std::wstring& arguments, bool complaints = false) {
    SECURITY_ATTRIBUTES inherit{sizeof inherit, nullptr, TRUE};
    HANDLE read = nullptr, write = nullptr;
    CreatePipe(&read, &write, &inherit, 1 << 20);
    SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW start{sizeof start};
    start.dwFlags = STARTF_USESTDHANDLES;
    start.hStdOutput = write;
    start.hStdError = complaints ? write : GetStdHandle(STD_ERROR_HANDLE);
    PROCESS_INFORMATION process{};
    std::wstring line = L"\"" + root + L"\\bin\\" + name + L"\" " + arguments;
    BOOL ok = CreateProcessW(nullptr, line.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &process);
    CloseHandle(write);
    std::string out;
    if (ok) {
        std::vector<char> part(1 << 20);
        DWORD n = 0;
        while (ReadFile(read, part.data(), (DWORD)part.size(), &n, nullptr) && n) out.append(part.data(), n);
        WaitForSingleObject(process.hProcess, INFINITE);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
    }
    CloseHandle(read);
    return out;
}

static std::string readAll(const std::wstring& path) {
    FILE* file = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
    if (!file) return {};
    std::string text(4 << 20, '\0');
    text.resize(fread(text.data(), 1, text.size(), file));
    fclose(file);
    return text;
}

struct Bench {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    Bench() {
        ComPtr<IDXGIFactory1> factory;
        CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        ComPtr<IDXGIAdapter1> adapter;
        for (UINT i = 0; factory->EnumAdapters1(i, &adapter) == S_OK; i++, adapter.Reset()) {
            DXGI_ADAPTER_DESC1 desc;
            adapter->GetDesc1(&desc);
            if (desc.VendorId == 0x10DE) break;
        }
        check(D3D11CreateDevice(adapter.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context), "device");
        ComPtr<ID3D11Multithread> safe;
        context.As(&safe);
        safe->SetMultithreadProtected(TRUE);
    }
    ComPtr<ID3D11ShaderResourceView> image(int w, int h, const std::function<uint32_t(int, int)>& color) {
        std::vector<uint32_t> pixels(size_t(w) * h);
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) pixels[size_t(y) * w + x] = color(x, y);
        D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA data{pixels.data(), UINT(w * 4)};
        ComPtr<ID3D11Texture2D> texture;
        check(device->CreateTexture2D(&desc, &data, &texture), "texture");
        ComPtr<ID3D11ShaderResourceView> view;
        check(device->CreateShaderResourceView(texture.Get(), nullptr, &view), "view");
        return view;
    }
};

static const char* kCodecs[] = {"H.264", "HEVC", "AV1"};

static void submit(VideoEncoder& encoder, VideoEncoder::Input* picture, int64_t index, bool key = false) {
    while (!encoder.submit(picture, index, key)) {
        if (encoder.failed()) throw Failure{E_FAIL, "the encoder stopped"};
        std::this_thread::yield();
    }
}

// Sends one picture through the conversion into the encoder as soon as there is room.
static VideoEncoder::Input* feed(VideoEncoder& encoder, Converter& converter, ID3D11ShaderResourceView* view, int64_t index, bool key = false,
                                 const std::function<void(ID3D11Texture2D*)>& look = {}, bool sharp = true) {
    VideoEncoder::Input* picture;
    while (!(picture = encoder.input()) && !encoder.failed()) std::this_thread::yield();
    if (!picture) throw Failure{E_FAIL, "the encoder stopped"};
    converter.toNv12(view, nullptr, picture->luma.Get(), picture->chroma.Get(), sharp);
    if (look) look(picture->texture.Get());
    submit(encoder, picture, index, key);
    return picture;
}

// Pictures through conversion, encoder and file, the way a recording takes. Tells the size of the pictures in bytes.
static size_t film(Bench& bench, const std::wstring& path, Codec codec, int w, int h, int fps, uint32_t rate, int frames, bool sharp, const std::function<ComPtr<ID3D11ShaderResourceView>(int)>& picture) {
    std::vector<VideoPacket> packets;
    VideoFormat format;
    {
        VideoEncoder encoder(bench.device.Get(), {codec, w, h, uint32_t(fps * 1000), 1'000, rate, 4}, [&](EncodedFrame&& f) { packets.push_back({std::move(f.data), f.index, f.key, f.index * kSecond / fps}); });
        format = encoder.format();
        Converter converter(bench.device.Get(), w, h);
        converter.setSource({w, h});
        for (int i = 0; i < frames; i++) feed(encoder, converter, picture(i).Get(), i, false, {}, sharp);
        encoder.drain();
    }
    Replay replay(format, {}, kSecond / fps, 60);
    replay.resume(0);
    size_t bytes = 0;
    for (auto& p : packets) bytes += p.data.size(), replay.video(p);
    DeleteFileW(path.c_str());
    writeClip(path, replay.collect(kSecond * 100), nullptr, nullptr);
    return bytes;
}

static std::vector<double> numbers(const std::string& text) {
    std::vector<double> list;
    for (size_t at = 0; at < text.size();) {
        size_t end = std::min(text.find('\n', at), text.size());
        if (end > at) list.push_back(atof(text.c_str() + at));
        at = end + 1;
    }
    return list;
}

// Eight known colours have to come back from the file as they went in.
static void colors() {
    puts("colours through conversion, encoder and file");
    Bench bench;
    const uint32_t palette[] = {0xFF000000, 0xFFFFFFFF, 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFF808080, 0xFFE0A070, 0xFF205090};
    const int w = 1280, h = 720;
    auto view = bench.image(w, h, [&](int x, int y) { return palette[x / 320 + (y / 360) * 4]; });
    for (int way = 0; way < 6; way++) {
        const int c = way % 3;
        const bool apart = way > 2;  // as recordings do it
        std::vector<VideoPacket> packets;
        VideoFormat format;
        {
            VideoEncoder::Config config{(Codec)c, w, h, 60'000, 1'000, 20'000'000, 4};
            config.apart = apart;
            VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) { packets.push_back({std::move(f.data), f.index, f.key, f.index * kSecond / 60}); });
            format = encoder.format();
            Converter converter(bench.device.Get(), w, h);
            converter.setSource({w, h});
            for (int i = 0; i < 30; i++) feed(encoder, converter, view.Get(), i);
            encoder.drain();
        }
        Replay replay(format, {}, kSecond / 60, 60);
        replay.resume(0);
        for (auto& p : packets) replay.video(p);
        std::wstring path = scratch + textf(apart ? L"\\colors-apart%d.mp4" : L"\\colors%d.mp4", c);
        DeleteFileW(path.c_str());
        writeClip(path, replay.collect(kSecond * 100), nullptr, nullptr);
        std::string rgb = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -frames:v 1 -vf scale=in_color_matrix=bt709:in_range=tv:out_range=pc:flags=accurate_rnd+full_chroma_int,format=rgb24 -f rawvideo -");
        int worst = 0;
        if (rgb.size() == size_t(w) * h * 3)
            for (int i = 0; i < 8; i++) {
                size_t at = (size_t(180 + 360 * (i / 4)) * w + 160 + 320 * (i % 4)) * 3;
                for (int k = 0; k < 3; k++) worst = std::max(worst, std::abs(int((uint8_t)rgb[at + k]) - int(palette[i] >> (16 - 8 * k) & 255)));
            }
        else worst = 999;
        expect(worst <= 4, "%s%s: largest colour error %d of 255", kCodecs[c], apart ? ", the encoder on its own device" : "", worst);
    }
}

// How bright a point looks, 0 to 255.
static double brightness(double r, double g, double b) {
    auto light = [](double v) { return std::pow(v / 255, 2.2); };
    return 255 * std::pow(0.2126 * light(r) + 0.7152 * light(g) + 0.0722 * light(b), 1 / 2.2);
}

// Frames of one and two points around messages, as games draw them, in four colours on three grounds, and a slanted line in each.
static uint32_t thinLines(int x, int y) {
    static const uint32_t lines[] = {0xFFE00000, 0xFF2040FF, 0xFF00C000, 0xFFE000E0}, grounds[] = {0xFF101010, 0xFF606060, 0xFFE0E0E0};
    const int u = x % 320, v = y % 240, inset = std::min({u, v, 319 - u, 239 - v});
    const bool frame = inset >= 12 && inset < 100 && (inset - 12) % 17 < 1 + (inset - 12) / 17 % 2, slanted = inset > 100 && std::abs(u - 150 - (v - 120) * 0.6) < 0.8;
    return frame || slanted ? lines[x / 320] : grounds[y / 240];
}

// Colour is stored at half the size, so a red line loses its light in it. What is stored for the brightness has to make up for that.
static void sharpColors() {
    puts("thin coloured lines through conversion, encoder and file");
    Bench bench;
    const int w = 1280, h = 720;
    auto view = bench.image(w, h, thinLines);
    for (int c = 0; c < 3; c++) {
        double off[2] = {}, tone[2] = {};
        for (bool sharp : {false, true}) {
            const std::wstring path = scratch + textf(L"\\sharp%d%d.mp4", c, (int)sharp);
            film(bench, path, (Codec)c, w, h, 60, 20'000'000, 30, sharp, [&](int) { return view; });
            // The last picture, with the colours spread as players do it.
            const std::string rgb = tool(L"ffmpeg.exe", L"-v error -sseof -0.1 -i \"" + path + L"\" -frames:v 1 -vf scale=in_color_matrix=bt709:in_range=tv:out_range=pc:flags=bilinear+accurate_rnd+full_chroma_int+full_chroma_inp,format=rgb24 -f rawvideo -");
            if (rgb.size() != size_t(w) * h * 3) {
                expect(false, "%s: the picture comes back", kCodecs[c]);
                break;
            }
            // The eye sees brightness point by point, but mixes the colour of about 5 x 5 points.
            auto light = [](int v) { return std::pow(v / 255.0, 2.2); };
            double sum = 0, mixed = 0;
            int points = 0;
            for (int y = 2; y < h - 2; y++)
                for (int x = 2; x < w - 2; x++) {
                    const uint32_t is = thinLines(x, y);
                    if (is == thinLines(x - 1, y) && is == thinLines(x + 1, y) && is == thinLines(x, y - 1) && is == thinLines(x, y + 1)) continue;
                    const uint8_t* got = (const uint8_t*)rgb.data() + (size_t(y) * w + x) * 3;
                    const double wrong = brightness(got[0], got[1], got[2]) - brightness(is >> 16 & 255, is >> 8 & 255, is & 255);
                    sum += wrong * wrong;
                    points++;
                    if (points % 7) continue;  // enough of them to know
                    for (int k = 0; k < 3; k++) {
                        double less = 0, more = 0;
                        for (int v = -2; v <= 2; v++)
                            for (int u = -2; u <= 2; u++) {
                                less += light(thinLines(x + u, y + v) >> (16 - 8 * k) & 255) / 25;
                                more += light(got[(v * w + u) * 3 + k]) / 25;
                            }
                        mixed += std::pow(255 * (std::pow(more, 1 / 2.2) - std::pow(less, 1 / 2.2)), 2) * 7 / 3;
                    }
                }
            off[sharp] = std::sqrt(sum / points);
            tone[sharp] = std::sqrt(mixed / points);
        }
        expect(off[1] < off[0] * 0.45 && tone[1] < tone[0] * 0.65, "%s: at the lines the brightness is off by %.1f of 255 instead of %.1f, the colour by %.1f instead of %.1f", kCodecs[c], off[1], off[0], tone[1], tone[0]);
    }
}

// What a converter makes of a picture, as the encoder gets it: first all of the brightness, then the colours.
struct Made {
    int w = 0, h = 0;
    Bytes data;
    int luma(int x, int y) const { return data[size_t(y) * w + x]; }
    int chroma(int x, int y, int k) const { return data[size_t(h + y) * w + 2 * x + k]; }
};
static Made convert(Bench& bench, Converter& converter, int w, int h, ID3D11ShaderResourceView* view, const POINT* pointer = nullptr, bool sharp = true) {
    D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> picture, copy;
    ComPtr<ID3D11RenderTargetView> luma, chroma;
    check(bench.device->CreateTexture2D(&desc, nullptr, &picture), "NV12 texture");
    D3D11_RENDER_TARGET_VIEW_DESC target{DXGI_FORMAT_R8_UNORM, D3D11_RTV_DIMENSION_TEXTURE2D};
    check(bench.device->CreateRenderTargetView(picture.Get(), &target, &luma), "luma view");
    target.Format = DXGI_FORMAT_R8G8_UNORM;
    check(bench.device->CreateRenderTargetView(picture.Get(), &target, &chroma), "chroma view");
    converter.toNv12(view, pointer, luma.Get(), chroma.Get(), sharp);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(bench.device->CreateTexture2D(&desc, nullptr, &copy), "copy");
    bench.context->CopyResource(copy.Get(), picture.Get());
    D3D11_MAPPED_SUBRESOURCE map;
    check(bench.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "copy");
    Made made{w, h, Bytes(size_t(w) * h * 3 / 2)};
    for (int y = 0; y < h * 3 / 2; y++) memcpy(&made.data[size_t(y) * w], (const uint8_t*)map.pData + size_t(y) * map.RowPitch, w);
    bench.context->Unmap(copy.Get(), 0);
    return made;
}

// A recording may be larger than the monitor. What the card makes of a picture then has to be what the arithmetic says.
static void enlarging() {
    puts("recordings that are larger than the monitor");
    Bench bench;
    const int w = 640, h = 360;
    uint32_t dice = 7;
    std::vector<uint32_t> pixels(size_t(w) * h);
    for (auto& p : pixels) p = 0xFF000000 | (dice = dice * 1664525 + 1013904223) >> 8;  // nothing is harder than noise
    const auto view = bench.image(w, h, [&](int x, int y) { return pixels[size_t(y) * w + x]; });
    // The colour at a point of the large picture, between those of the small one. The weights are those of Catmull and Rom.
    auto between = [&](double u, double v) {
        std::array<double, 3> sum{};
        auto weights = [](double f) { return std::array{f * (-0.5 + f * (1 - 0.5 * f)), 1 + f * f * (-2.5 + 1.5 * f), f * (0.5 + f * (2 - 1.5 * f)), f * f * (-0.5 + 0.5 * f)}; };
        const int x = (int)std::floor(u - 0.5), y = (int)std::floor(v - 0.5);
        const auto across = weights(u - 0.5 - x), down = weights(v - 0.5 - y);
        for (int j = 0; j < 4; j++)
            for (int i = 0; i < 4; i++) {
                const uint32_t p = pixels[size_t(std::clamp(y + j - 1, 0, h - 1)) * w + std::clamp(x + i - 1, 0, w - 1)];
                for (int k = 0; k < 3; k++) sum[k] += across[i] * down[j] * (p >> (16 - 8 * k) & 255) / 255;
            }
        for (double& s : sum) s = std::clamp(s, 0.0, 1.0);
        return sum;
    };
    auto grey = [](const std::array<double, 3>& c) { return 0.2126 * c[0] + 0.7152 * c[1] + 0.0722 * c[2]; };
    for (double times : {1.5, 2.0, 3.0}) {
        Converter converter(bench.device.Get(), int(w * times), int(h * times));
        converter.setSource({w, h});
        const Made made = convert(bench, converter, int(w * times), int(h * times), view.Get(), nullptr, false);
        double worst = 0, sum = 0, tint = 0;
        int n = 0;
        for (int y = 0; y < made.h; y += 3)
            for (int x = y / 3 % 5; x < made.w; x += 5, n++) {
                const double off = std::fabs(made.luma(x, y) - 16 - 219 * grey(between((x + 0.5) / times, (y + 0.5) / times)));
                worst = std::max(worst, off), sum += off;
            }
        for (int y = 0; y < made.h / 2 && times >= 2; y += 3)
            for (int x = y / 3 % 5; x < made.w / 2; x += 5) {
                const auto c = between((2 * x + 0.5) / times, (2 * y + 1.0) / times);
                const double g = grey(c);
                tint = std::max({tint, std::fabs(made.chroma(x, y, 0) - 128 - 224 * (c[2] - g) / 1.8556), std::fabs(made.chroma(x, y, 1) - 128 - 224 * (c[0] - g) / 1.5748)});
            }
        expect(worst < 3 && sum / n < 0.5 && tint < 3, "%.1f times as large: the brightness is off by %.2f of 255 on average and %.1f at most, the colour by %.1f", times, sum / n, worst, tint);
    }
    // The pointer: a white square on black, at its place and in its size.
    const auto night = bench.image(w, h, [](int, int) { return 0xFF000000; });
    for (double times : {1.5, 3.0}) {
        const int width = int(w * times), height = int(h * times);
        Converter converter(bench.device.Get(), width, height);
        converter.setSource({w, h});
        converter.setPointer({16, 16, std::vector<uint32_t>(256, 0xFFFFFFFF), {}});
        const POINT at{100, 200};
        const Made made = convert(bench, converter, width, height, night.Get(), &at), without = convert(bench, converter, width, height, night.Get());
        double light = 0, x = 0, y = 0, rest = 0;
        for (int v = 0; v < height; v++) for (int u = 0; u < width; u++) {
            const double one = (made.luma(u, v) - 16) / 219.0;
            light += one, x += one * (u + 0.5), y += one * (v + 0.5), rest += without.luma(u, v) - 16;
        }
        expect(std::fabs(x / light / times - 108) < 0.05 && std::fabs(y / light / times - 208) < 0.05 && std::fabs(std::sqrt(light) / times - 16) < 0.1 && rest == 0,
               "%.1f times as large the pointer is at %.2f, %.2f and %.2f wide", times, x / light / times - 8, y / light / times - 8, std::sqrt(light) / times);
    }
}

// A film in raw BGRA becomes two clips beside it, plainly and with sharp colours, to see what each keeps at the same bit rate.
static void filmBoth(const std::wstring& source, int w, int h, int fps, int codec, int megabits) {
    Bench bench;
    FILE* file = _wfsopen(source.c_str(), L"rb", _SH_DENYNO);
    if (!file) throw Failure{E_FAIL, "no such film"};
    std::vector<uint32_t> pixels(size_t(w) * h);
    std::vector<ComPtr<ID3D11ShaderResourceView>> pictures;
    while (fread(pixels.data(), 4, pixels.size(), file) == pixels.size()) pictures.push_back(bench.image(w, h, [&](int x, int y) { return pixels[size_t(y) * w + x]; }));
    fclose(file);
    for (bool sharp : {false, true}) {
        const size_t bytes = film(bench, source + (sharp ? L".sharp.mp4" : L".plain.mp4"), (Codec)codec, w, h, fps, megabits * 1'000'000u, (int)pictures.size(), sharp, [&](int i) { return pictures[i]; });
        printf("  %s, %d pictures, %s: %.1f Mbit/s\n", kCodecs[codec], (int)pictures.size(), sharp ? "sharp" : "plain", bytes * 8.0 * fps / pictures.size() / 1e6);
    }
}

// Flashes and beeps are generated for the same moments. After recording they must still coincide.
struct Studio {
    Bench bench;
    static constexpr int w = 1280, h = 720;
    ComPtr<ID3D11ShaderResourceView> dark, bright;
    Studio() {
        dark = bench.image(w, h, [](int x, int y) { return 0xFF000000 | ((x * 7 ^ y * 3) & 63) * 0x010101; });
        bright = bench.image(w, h, [](int, int) { return 0xFFFFFFFF; });
    }
    // Calls the listeners the way a session does: sound arrives about 0.2 s after the picture.
    VideoFormat run(Codec codec, double seconds, const std::vector<double>& flashes, Ticks origin, Ticks pictureStart,
                    const std::function<void(const VideoFormat&, const std::vector<AudioFormat>&)>& begin,
                    const std::function<void(const VideoPacket&)>& video, const std::function<void(int, const SoundPacket&, Ticks)>& sound,
                    const std::function<bool(int)>& skipFrame = {}, const std::function<bool(int)>& key = {}) {
        const double fps = 120;
        std::mutex lock;
        std::vector<VideoPacket> made;
        VideoEncoder::Config config{codec, w, h, 120'000, 1'000, 20'000'000, 4};
        auto encoder = std::make_unique<VideoEncoder>(bench.device.Get(), config, [&](EncodedFrame&& f) {
            std::lock_guard guard(lock);
            made.push_back({std::move(f.data), f.index, f.key, pictureStart + Ticks(f.index * kSecond / fps)});
        });
        VideoFormat format = encoder->format();
        AacEncoder all(192'000), game(192'000), voice(192'000);
        begin(format, {{"All sound", 192'000, all.config()}, {"Game", 192'000, game.config()}, {"Microphone", 192'000, voice.config()}});
        Converter converter(bench.device.Get(), w, h);
        converter.setSource({w, h});
        int64_t block = 0, numbersOut[3] = {};
        AacEncoder* encoders[] = {&all, &game, &voice};
        auto soundUpTo = [&](Ticks until) {
            while (packetTime(origin, block + 1) <= until) {
                std::vector<int16_t> pcm(kAudioFrame * 2);
                for (uint32_t i = 0; i < kAudioFrame; i++) {
                    Ticks t = origin + ((block * kAudioFrame + i) * kSecond) / kAudioRate;
                    double at = double(t - pictureStart) / kSecond, v = 0;
                    for (double f : flashes) if (at >= f && at < f + 0.03) v = 0.7 * std::sin((at - f) * 6283.2 + 1.2);
                    pcm[i * 2] = pcm[i * 2 + 1] = int16_t(v * 32767);
                }
                for (int e = 0; e < 3; e++)
                    encoders[e]->encode(pcm.data(), [&](Shared data) {
                        SoundPacket packet{std::move(data), numbersOut[e]++, true};
                        sound(e, packet, packetTime(origin, packet.number));
                    });
                block++;
            }
        };
        auto deliver = [&] {
            std::vector<VideoPacket> batch;
            {
                std::lock_guard guard(lock);
                batch.swap(made);
            }
            for (auto& p : batch) video(p);
        };
        VideoEncoder::Input* last = nullptr;
        bool lit = false;
        for (int i = 0; i < seconds * fps; i++) {
            if (!(skipFrame && skipFrame(i))) {
                double at = i / fps;
                bool flash = std::any_of(flashes.begin(), flashes.end(), [&](double f) { return at >= f - 1e-6 && at < f + 0.025; });
                // A picture that has not changed goes to the encoder again without being drawn, up to 40 times here.
                bool again = last && flash == lit && i % 40;
                if (again) submit(*encoder, last, i, key && key(i));
                else last = feed(*encoder, converter, flash ? bright.Get() : dark.Get(), i, key && key(i));
                lit = flash;
            }
            deliver();
            soundUpTo(pictureStart + Ticks(i * kSecond / fps) - 200 * kMs);
        }
        encoder->drain();
        deliver();
        soundUpTo(pictureStart + Ticks(seconds * kSecond) + 100 * kMs);
        return format;
    }
};

struct Heard { std::vector<double> flashes, beeps; };

static Heard analyse(const std::wstring& path, int track) {
    Heard result;
    auto times = numbers(tool(L"ffprobe.exe", L"-v error -select_streams v:0 -show_entries frame=pts_time -of csv=p=0 \"" + path + L"\""));
    std::string gray = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -map 0:v:0 -fps_mode passthrough -vf scale=16:9:flags=area,format=gray -f rawvideo -");
    bool lit = false;
    for (size_t i = 0; i * 144 + 144 <= gray.size() && i < times.size(); i++) {
        int sum = 0;
        for (int k = 0; k < 144; k++) sum += (uint8_t)gray[i * 144 + k];
        bool now = sum / 144 > 150;
        if (now && !lit) result.flashes.push_back(times[i]);
        lit = now;
    }
    std::string pcm = tool(L"ffmpeg.exe", L"-v error -i \"" + path + textf(L"\" -map 0:a:%d -ac 1 -ar 48000 -f s16le -", track));
    auto s = (const int16_t*)pcm.data();
    size_t n = pcm.size() / 2, quiet = 48000;
    for (size_t i = 0; i < n; i++) {
        if (std::abs(s[i]) > 6000) {
            if (quiet > 9600) result.beeps.push_back(i / 48000.0);
            quiet = 0;
        } else quiet++;
    }
    return result;
}

static void compare(const char* name, const Heard& h, const std::vector<double>& expected, double allowed = 0.009) {
    double worst = 0, moved = 0;
    bool counts = h.flashes.size() == expected.size() && h.beeps.size() == expected.size();
    for (size_t i = 0; counts && i < expected.size(); i++) {
        double late = h.beeps[i] - h.flashes[i];
        if (std::fabs(late) > std::fabs(worst)) worst = late;
        moved = std::max(moved, std::fabs(h.flashes[i] - expected[i]));
    }
    expect(counts && std::fabs(worst) < 0.012 && moved < allowed, "%s: %zu flashes, %zu beeps, sound is late by at most %.1f ms, flashes moved by %.1f ms",
           name, h.flashes.size(), h.beeps.size(), worst * 1000, moved * 1000);
}

static void structure(const std::wstring& path, double seconds, int sounds, double allowed = 0.03) {
    std::string info = tool(L"ffprobe.exe", L"-v error -show_entries stream=codec_name,avg_frame_rate,duration,nb_frames,start_time:format=duration -of compact \"" + path + L"\"");
    std::string problems = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -map 0 -f null -", true);
    expect(problems.empty(), "every picture and sound decodes without complaints");
    if (!problems.empty()) printf("%s\n", problems.substr(0, 600).c_str());
    auto times = numbers(tool(L"ffprobe.exe", L"-v error -select_streams v:0 -show_entries packet=dts_time -of csv=p=0 \"" + path + L"\""));
    bool rising = std::is_sorted(times.begin(), times.end()) && std::adjacent_find(times.begin(), times.end()) == times.end();
    int streams = 0;
    for (size_t at = 0; (at = info.find("codec_name=", at)) != std::string::npos; at++) streams++;
    double length = mp4Duration(path) / 1000.0;
    expect(streams == 1 + sounds && std::fabs(length - seconds) < allowed && rising, "file: %d tracks, %.3f s, decode times %s", streams, length, rising ? "rise" : "DO NOT RISE");
    if (streams != 1 + sounds || !rising || std::fabs(length - seconds) >= allowed) printf("%s\n", info.c_str());
}

// The microphone comes and goes. Without it one encoder does for all tracks, and nothing may be heard where another one takes over.
static void tracks() {
    puts("tracks of the sound while the microphone comes and goes");
    ComThread com;
    constexpr int kBlocks = 600;
    const std::pair<int, int> spoken[] = {{100, 200}, {300, 306}, {311, 400}, {500, 501}};  // the last ones are shorter than the run-in
    const std::pair<int, int> still[] = {{0, 30}, {40, 45}, {230, 290}, {490, 520}};
    auto among = [](auto& list, int64_t b) { return std::ranges::any_of(list, [&](auto& s) { return b >= s.first && b < s.second; }); };
    auto speaking = [&](int64_t b) { return among(spoken, b); };
    std::vector<float> wanted[3];
    for (auto& track : wanted) track.resize(size_t(kBlocks) * kAudioFrame * 2);
    uint32_t noise = 7;
    for (int64_t i = 0; i < kBlocks * int64_t(kAudioFrame); i++) {
        // A chord that swells, with a hit every 0.4 s, for which the encoder changes the length of its windows.
        const double t = double(i) / kAudioRate * 6.283185;
        noise = noise * 1103515245 + 12345;
        const double hit = std::exp(-std::fmod(t / 6.283185, 0.4) * 60) * (int(noise >> 16) % 2000 - 1000) / 1000.0;
        const double chord = (std::sin(t * 220) + std::sin(t * 277.2) + std::sin(t * 329.6)) * (1 + 0.5 * std::sin(t / 3));
        const double voice = speaking(i / kAudioFrame) ? 0.3 * std::sin(t * 150) * (0.6 + 0.4 * std::sin(t * 3)) : 0;
        for (int c = 0; c < 2; c++) {
            const float game = among(still, i / kAudioFrame) ? 0.f : float((c ? 0.1 : 0.13) * chord + (c ? 0.2 : 0.3) * hit);
            wanted[0][i * 2 + c] = game + (float)voice, wanted[1][i * 2 + c] = game, wanted[2][i * 2 + c] = (float)voice;
        }
    }
    std::vector<SoundPacket> got[3];
    SoundTracks ours(true, [&](int t, SoundPacket&& p) { got[t].push_back(std::move(p)); });
    for (int64_t b = 0; b < kBlocks; b++) ours.add(&wanted[1][b * kAudioFrame * 2], speaking(b) ? &wanted[2][b * kAudioFrame * 2] : nullptr);
    bool numbered = got[0].size() > kBlocks - 6 && got[1].size() == got[0].size() && got[2].size() == got[0].size(), flagged = true;
    size_t shared = 0, resting = 0;
    for (auto& track : got)
        for (size_t n = 0; n < track.size(); n++) numbered = numbered && track[n].number == (int64_t)n, flagged = flagged && track[n].voice == speaking(n);
    for (size_t n = 0; numbered && n < got[0].size(); n++) shared += got[0][n].data == got[1][n].data && got[2][n].data == silentPacket(), resting += got[0][n].data == silentPacket();
    expect(numbered && flagged, "%zu packets on every track, one after the other, each knows whether the microphone was on (%d)", got[0].size(), flagged);
    expect(shared > 330 && shared < 400, "one encoder did for %zu of them", shared);
    expect(resting > 70 && resting < 90, "and rested during %zu, when there was nothing to hear", resting);

    // How far the sound is from what went in, block by block, against an encoder for each track all along.
    auto errors = [&](int t, const std::vector<Shared>& packets) {
        AacDecoder decoder(ours.formats()[t].config);
        std::vector<float> heard;
        for (auto& p : packets) decoder.decode(p.data(), p.size(), heard);
        decoder.finish(heard);
        std::vector<double> best;
        double least = 1e9;
        for (int64_t shift = 0; shift < 4; shift++) {
            std::vector<double> list;
            double sum = 0;
            for (int64_t b = 0; b < kBlocks - 8; b++) {
                double e = 0;
                for (int64_t i = b * kAudioFrame * 2; i < (b + 1) * kAudioFrame * 2; i++) {
                    const size_t at = size_t(i + shift * kAudioFrame * 2);
                    e += std::pow((at < heard.size() ? heard[at] : 0) - wanted[t][i], 2);
                }
                list.push_back(std::sqrt(e / kAudioFrame / 2));
                sum += e;
            }
            if (sum < least) least = sum, best = list;
        }
        return best;
    };
    for (int t = 0; t < 3; t++) {
        AacEncoder usual(192'000);
        std::vector<int16_t> pcm(kAudioFrame * 2);
        std::vector<Shared> alone, own;
        for (int64_t b = 0; b < kBlocks; b++) {
            for (size_t i = 0; i < pcm.size(); i++) pcm[i] = (int16_t)std::lrintf(std::clamp(wanted[t][b * kAudioFrame * 2 + i], -1.f, 1.f) * 32767);
            usual.encode(pcm.data(), [&](Shared d) { alone.push_back(std::move(d)); });
        }
        for (auto& p : got[t]) own.push_back(p.data);
        const auto a = errors(t, alone), b = errors(t, own);
        double worstAlone = 0, worstOwn = 0, most = 0;
        size_t where = 0;
        for (size_t i = 2; i < a.size(); i++) {
            worstAlone = std::max(worstAlone, a[i]), worstOwn = std::max(worstOwn, b[i]);
            if (b[i] - a[i] > most) most = b[i] - a[i], where = i;
        }
        expect(worstOwn < worstAlone * 1.1 + 1e-4 && most < 0.003, "%s: at most %.5f away from the original, with an encoder of its own %.5f; at one place (%zu) %.5f more", ours.formats()[t].name.c_str(), worstOwn, worstAlone, where, most);
    }

    // What it costs. The last blocks are repeated, half a minute of sound.
    for (bool voice : {false, true}) {
        SoundTracks measured(true, [](int, SoundPacket&&) {});
        ULONG64 before = 0, after = 0;
        const Ticks from = now();
        const uint64_t clock = __rdtsc();
        QueryThreadCycleTime(GetCurrentThread(), &before);
        for (int64_t b = 0; b < 1400; b++) measured.add(&wanted[1][b % kBlocks * kAudioFrame * 2], voice ? &wanted[2][b % kBlocks * kAudioFrame * 2] : nullptr);
        QueryThreadCycleTime(GetCurrentThread(), &after);
        const double hz = double(__rdtsc() - clock) / (double(now() - from) / kSecond);
        printf("  with the microphone %s: %.0f us of work for a block, %.2f %% of a core\n", voice ? "on" : "off", (after - before) / hz * 1e6 / 1400, (after - before) / hz / (1400.0 * kAudioFrame / kAudioRate) * 100);
    }
}

static const std::vector<double> kFlashes = {0.5, 1.25, 2.5, 3.75};

static void sync(int c) {
    // The end is announced either in time or only after later pictures have come.
    const bool late = c == 0;
    printf("recording: flash and beep, stopped %s\n", late ? "late" : "in time");
    Studio studio;
    {
        std::wstring path = scratch + textf(L"\\sync%d.mp4", c);
        DeleteFileW(path.c_str());
        std::unique_ptr<Recording> recording;
        const Ticks origin = 5000 * kSecond + 12345, start = origin + 1234567;
        std::atomic<bool> finished = false;
        studio.run((Codec)c, 4.5, kFlashes, origin, start,
            [&](const VideoFormat& f, const std::vector<AudioFormat>& a) { recording = std::make_unique<Recording>(path, f, a, start, [&](auto&) { finished = true; }); },
            [&](const VideoPacket& p) {
                if (!late && p.time > start + Ticks(4.26 * kSecond)) recording->stop(start + Ticks(4.3 * kSecond));
                recording->video(p);
            },
            [&](int t, const SoundPacket& p, Ticks time) { recording->sound(t, p, time); });
        recording->stop(start + Ticks(4.3 * kSecond));
        for (int i = 0; i < 300 && !finished; i++) Sleep(10);
        recording.reset();
        compare(kCodecs[c], analyse(path, 0), kFlashes);
        structure(path, 4.3 + 1 / 120.0, 3);
    }
}

static void middle() {
    puts("recording that starts in the middle of a stream, with lost frames");
    Studio studio;
    {
        std::wstring path = scratch + L"\\middle.mp4";
        DeleteFileW(path.c_str());
        std::unique_ptr<Recording> recording;
        const Ticks origin = 7000 * kSecond, start = origin + 2345678, from = start + Ticks(1.5 * kSecond) - 5000;
        studio.run(Codec::H264, 4.5, kFlashes, origin, start,
            [&](const VideoFormat& f, const std::vector<AudioFormat>& a) { recording = std::make_unique<Recording>(path, f, a, from, nullptr); },
            [&](const VideoPacket& p) { recording->video(p); }, [&](int t, const SoundPacket& p, Ticks time) { recording->sound(t, p, time); },
            [](int i) { return (i > 230 && i < 238) || i % 97 == 0; }, [](int i) { return i == 180; });
        recording.reset();
        compare("H.264", analyse(path, 1), {1.0, 2.25});
        structure(path, 3.0, 3);
    }
}

static void crash() {
    puts("recording cut off by a crash");
    Studio studio;
    {
        std::wstring path = scratch + L"\\crash.mp4", copy = scratch + L"\\crash-copy.mp4";
        DeleteFileW(path.c_str());
        DeleteFileW(copy.c_str());
        std::unique_ptr<Recording> recording;
        const Ticks origin = 9000 * kSecond, start = origin + 1111111;
        studio.run(Codec::H264, 4.5, kFlashes, origin, start,
            [&](const VideoFormat& f, const std::vector<AudioFormat>& a) { recording = std::make_unique<Recording>(path, f, a, start, nullptr); },
            [&](const VideoPacket& p) { recording->video(p); }, [&](int t, const SoundPacket& p, Ticks time) { recording->sound(t, p, time); });
        Sleep(400);
        CopyFileW(path.c_str(), copy.c_str(), FALSE);  // what is on disk at this moment
        recording.reset();
        compare("everything but the last second", analyse(copy, 0), kFlashes);
    }
}

static void replay(int c) {
    puts("instant replay across two pauses");
    Studio studio;
    // Flashes at these moments of the stream. The buffer sleeps from 1.4 to 2.0 and from 3.0 to 3.31 s.
    const std::vector<double> flashes = {0.5, 1.1, 1.7, 2.3, 3.15, 3.6, 4.2};
    {
        std::unique_ptr<Replay> buffer;
        const Ticks origin = 3000 * kSecond + 777, start = origin + 987654;
        auto at = [&](double s) { return start + Ticks(s * kSecond); };
        int paused = 0;
        VideoFormat format;
        studio.run((Codec)c, 4.6, flashes, origin, start,
            [&](const VideoFormat& f, const std::vector<AudioFormat>& a) {
                format = f;
                buffer = std::make_unique<Replay>(f, a, kSecond / 120, 60);
                buffer->resume(start);
            },
            [&](const VideoPacket& p) {
                // Packets trail the clock by a few frames, so a pause always comes before them.
                if (!paused && p.time > at(1.36)) { buffer->pause(at(1.4)); paused = 1; }
                if (paused == 1 && p.time > at(1.9)) { buffer->resume(at(2.0) - 100); paused = 2; }
                if (paused == 2 && p.time > at(2.96)) { buffer->pause(at(3.0)); paused = 3; }
                if (paused == 3 && p.time > at(3.2)) { buffer->resume(at(3.3)); paused = 4; }
                buffer->video(p);
            },
            [&](int t, const SoundPacket& p, Ticks time) { buffer->sound(t, p, time); }, {}, [](int i) { return i == 240 || i == 397; });
        std::wstring path = scratch + textf(L"\\replay%d.mp4", c);
        DeleteFileW(path.c_str());
        Clip clip = buffer->collect(at(100));
        writeClip(path, clip, nullptr, nullptr);
        // Without the pauses: 0..1.4, then 2.0..3.0, then 3.308..4.6.
        double second = 168 / 120.0 - 2.0, third = 168 / 120.0 + 1.0 - 397 / 120.0;
        compare(kCodecs[c], analyse(path, 2), {0.5, 1.1, 2.3 + second, 3.6 + third, 4.2 + third}, 0.001);
        structure(path, 168 / 120.0 + 1.0 + (552 - 397) / 120.0, 3, 0.001);
    }
}

static void length() {
    puts("replay length");
    Studio studio;
    {
        std::unique_ptr<Replay> buffer;
        const Ticks origin = 100 * kSecond, start = origin + 500000;
        studio.run(Codec::H264, 8, {}, origin, start,
            [&](const VideoFormat& f, const std::vector<AudioFormat>& a) { buffer = std::make_unique<Replay>(f, a, kSecond / 120, 3); buffer->resume(start); },
            [&](const VideoPacket& p) { buffer->video(p); }, [&](int t, const SoundPacket& p, Ticks time) { buffer->sound(t, p, time); });
        Clip clip = buffer->collect(start + 100 * kSecond);
        double seconds = clip.shownVideo / 120000.0;
        expect(seconds >= 3 && seconds < 4.01, "3 s wanted from 8 s: the clip has %.2f s, %.1f MB in memory", seconds, buffer->bytes() / 1e6);
        // Pictures that stay for longer, as on a desktop where nothing moves.
        Replay sparing(clip.video, {}, kSecond / 120, 60);
        sparing.resume(start);
        const uint8_t nothing[100] = {};
        for (int i : {0, 1, 2, 3, 33, 63, 93, 123, 124, 125, 155, 185}) sparing.video({Shared(nothing, sizeof nothing), i, i == 0 || i == 123, start + i * kSecond / 120});
        auto lasting = [&](double until) {
            const Clip some = sparing.collect(start + Ticks(until * kSecond / 120));
            int64_t sum = 0;
            for (auto& f : some.frames) sum += f.duration / some.video.frame;
            return sum == some.shownVideo / some.video.frame ? sum : -1;
        };
        const int64_t inside = lasting(110.5), right = lasting(125.2), between = lasting(154.9), all = lasting(1000);
        expect(inside == 111 && right == 126 && between == 155 && all == 186, "pictures that stay for longer end when the key was pressed: %lld, %lld, %lld and %lld frames", inside, right, between, all);
        Clip early = buffer->collect(start + Ticks(6.5 * kSecond));
        expect(!early.frames.empty() && std::fabs(early.shownVideo / 120000.0 - seconds + 1.5) < 0.05, "a clip ends at the moment the key was pressed: %.2f s", early.shownVideo / 120000.0);
    }
}

static uint64_t ownMemory() {
    PROCESS_MEMORY_COUNTERS_EX memory{sizeof memory};
    GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&memory, sizeof memory);
    return memory.PrivateUsage;
}

static uint64_t fingerprint(const Shared& piece) {
    uint64_t sum = piece.size();
    for (size_t i = 0; i < piece.size(); i++) sum = (sum ^ piece.data()[i]) * 0x100000001B3;
    return sum;
}

// Room for pictures and packets comes when it is needed and goes when it is not, and nothing gets lost on the way.
static void memory() {
    puts("memory for packets and for the encoder");
    {
        const uint64_t before = ownMemory();
        auto store = std::make_unique<Store>(4 << 20);
        std::deque<std::pair<Shared, uint64_t>> kept;
        size_t bytes = 0, wrong = 0;
        uint64_t most = 0;
        uint32_t seed = 1;
        for (int i = 0; i < 20'000; i++) {
            seed = seed * 1103515245 + 12345;
            const size_t size = i % 5'000 == 4'999 ? 9 << 20 : 1 + (seed >> 8) % 50'000;  // one does not even fit into a block
            uint8_t* to = store->room(size + size / 4);
            for (size_t k = 0; k < size; k += 61) to[k] = uint8_t(seed >> (k & 15));
            Shared piece = store->keep(size);
            bytes += size;
            const uint64_t sum = fingerprint(piece);
            kept.push_back({std::move(piece), sum});
            for (; bytes > 100'000'000; kept.pop_front()) {
                wrong += fingerprint(kept.front().first) != kept.front().second;
                bytes -= kept.front().first.size();
            }
            if (i % 50 == 0) most = std::max(most, ownMemory());
        }
        expect(!wrong && most - before < 125'000'000, "100 MB of pieces take %.0f MB, %zu are damaged", (most - before) / 1e6, wrong);
        store.reset();
        for (auto& [piece, sum] : kept) wrong += fingerprint(piece) != sum;
        expect(!wrong, "they live on without the place they came from");
        kept.clear();
        const double left = (double(ownMemory()) - double(before)) / 1e6;
        expect(left < 5, "nothing is left behind: %.1f MB", left);
    }
    Bench bench;
    const int w = 1280, h = 720;
    std::vector<ComPtr<ID3D11ShaderResourceView>> pictures;
    for (int i = 0; i < 4; i++) pictures.push_back(bench.image(w, h, [&](int x, int y) { return 0xFF000000 | uint32_t(((x + i * 5) * 31 + y * 17) ^ ((x + i * 3) * y >> 6)) % 0xFFFFFF; }));
    std::vector<VideoPacket> packets;
    std::vector<uint64_t> sums;
    std::atomic<int> come = 0;
    VideoFormat format;
    {
        VideoEncoder encoder(bench.device.Get(), {Codec::H264, w, h, 120'000, 1'000, 20'000'000, 1}, [&](EncodedFrame&& f) {
            sums.push_back(fingerprint(f.data));
            packets.push_back({std::move(f.data), f.index, f.key, f.index * kSecond / 120});
            come++;
        });
        format = encoder.format();
        Converter converter(bench.device.Get(), w, h);
        converter.setSource({w, h});
        const size_t first = encoder.buffers();
        int sent = 0;
        auto hurry = [&] {
            for (int i = 0; i < 200; i++, sent++) feed(encoder, converter, pictures[sent % 4].Get(), sent);
            return encoder.buffers();
        };
        const size_t many = hurry();
        for (int i = 0; i < 240 * 5; i++, sent++) {
            feed(encoder, converter, pictures[sent % 4].Get(), sent);
            while (come <= sent && !encoder.failed()) SwitchToThread();
        }
        const size_t later = encoder.buffers(), again = hurry();
        encoder.drain();
        expect(come == sent, "%d of %d pictures came out", come.load(), sent);
        expect(first == 2 && many > 20 && later < many - 14 && again > 20, "pictures and outputs: %zu at first, %zu in a hurry, %zu a little later, %zu in a hurry", first, many, later, again);
    }
    size_t wrong = 0;
    for (size_t i = 0; i < packets.size(); i++) wrong += packets[i].index != (int64_t)i || fingerprint(packets[i].data) != sums[i];
    expect(!wrong, "all in order and as they came");
    Replay replay(format, {}, kSecond / 120, 600);
    replay.resume(0);
    for (auto& p : packets) replay.video(p);
    const std::wstring path = scratch + L"\\memory.mp4";
    DeleteFileW(path.c_str());
    writeClip(path, replay.collect(kSecond * 1000), nullptr, nullptr);
    const std::string said = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -f null -", true);
    expect(said.empty(), "ffmpeg reads all of them without complaints %s", said.substr(0, 300).c_str());
}

// How fast the card encodes, to choose settings that leave room for 144 frames a second.
static void speed(int height, int first, int last) {
    const int w = height * 16 / 9, h = height;
    printf("encoding speed at %dx%d\n", w, h);
    Bench bench;
    auto a = bench.image(w, h, [](int x, int y) { return 0xFF000000 | uint32_t((x * 31 + y * 17) ^ (x * y >> 6)) % 0xFFFFFF; });
    auto b = bench.image(w, h, [](int x, int y) { return 0xFF000000 | uint32_t(((x + 9) * 31 + y * 17) ^ ((x + 9) * y >> 6)) % 0xFFFFFF; });
    for (int c = 0; c < 3; c++)
        for (int preset = first; preset <= last; preset++) {
            VideoEncoder::Config config{(Codec)c, w, h, 120'000, 1'000, 60'000'000, preset};
            std::atomic<int64_t> bytes = 0;
            try {
                VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) { bytes += f.data.size(); });
                Converter converter(bench.device.Get(), w, h);
                converter.setSource({w, h});
                Ticks begin = now();
                const int frames = h > 2160 ? 120 : 300;
                for (int i = 0; i < frames; i++) feed(encoder, converter, (i / 3 & 1 ? a : b).Get(), i);
                encoder.drain();
                double s = double(now() - begin) / kSecond;
                printf("  %s preset %d: %.0f frames a second, %.0f Mbit/s\n", kCodecs[c], preset, frames / s, bytes * 8 / 1e6 / (frames / 120.0));
            } catch (const Failure& f) { printf("  %s preset %d: %s\n", kCodecs[c], preset, f.what.c_str()); }
        }
}

// The real monitor and the real sound for a few seconds. Only figures are looked at. A screenshot from the
// middle has to be found again in the recording.
static void screen(int seconds, int fps, int codec, int height) {
    printf("real screen: %d s at %d fps, %s, %d lines\n", seconds, fps, kCodecs[codec], height);
    Settings settings;
    settings.fps = fps;
    settings.codec = codec;
    settings.height = height;
    settings.replay = false;
    settings.microphone = false;
    settings.folder = scratch + textf(L"\\screen%d-%d", codec, height);
    int width = 0, lines = 0;
    std::mutex lock;
    std::vector<EngineEvent> events;
    {
        Engine engine([&](const EngineEvent& e) {
            std::lock_guard guard(lock);
            events.push_back(e);
        });
        engine.configure(settings);
        engine.toggleRecording();
        Sleep(seconds * 500);
        engine.screenshot();  // must not disturb the recording
        Sleep(seconds * 500 + 500);
        auto s = engine.status();
        printf("  %dx%d, %.3f fps, %d Mbit/s planned\n", s.width, s.height, s.fps, s.megabits);
        width = s.width, lines = s.height;
        engine.toggleRecording();
        for (int i = 0; i < 300; i++) {
            Sleep(10);
            std::lock_guard guard(lock);
            if (std::any_of(events.begin(), events.end(), [](auto& e) { return e.kind != EngineEvent::RecordingStarted && e.kind != EngineEvent::ScreenshotSaved; })) break;
        }
    }
    std::wstring shot;
    for (auto& e : events) {
        if (e.kind == EngineEvent::Problem) expect(false, "%s %08lx", e.reason.c_str(), e.error);
        if (e.kind == EngineEvent::ScreenshotSaved) {
            WIN32_FILE_ATTRIBUTE_DATA file{};
            GetFileAttributesExW(e.path.c_str(), GetFileExInfoStandard, &file);
            expect(file.nFileSizeLow > 10'000, "screenshot: %.1f MB", file.nFileSizeLow / 1e6);
            shot = e.path;
        }
        if (e.kind != EngineEvent::RecordingSaved) continue;
        printf("  %lld ms, %.1f MB\n", e.milliseconds, e.size / 1e6);
        auto times = numbers(tool(L"ffprobe.exe", L"-v error -select_streams v:0 -show_entries frame=pts_time -of csv=p=0 \"" + e.path + L"\""));
        double longest = 0;
        for (size_t i = 1; i < times.size(); i++) longest = std::max(longest, times[i] - times[i - 1]);
        expect(times.size() > size_t(seconds * 20) && longest < 0.05, "%zu frames, longest step %.1f ms", times.size(), longest * 1000);
        printf("%s", tool(L"ffprobe.exe", L"-v error -show_entries stream=codec_name,profile,level,avg_frame_rate,nb_frames,duration,color_space,color_range -of compact \"" + e.path + L"\"").c_str());
        std::string likeness = tool(L"ffmpeg.exe", L"-v error -i \"" + e.path + L"\" -i \"" + shot + textf(L"\" -lavfi \"[1:v]scale=%d:%d:out_color_matrix=bt709:out_range=tv:flags=bicubic+accurate_rnd+full_chroma_int,", width, lines) +
                                                   L"format=yuv420p[s];[0:v][s]psnr=stats_file=-:repeatlast=1\" -f null -");
        double best = 0;
        for (size_t at = 0; (at = likeness.find("psnr_avg:", at)) != std::string::npos; at += 9) best = std::max(best, likeness.compare(at + 9, 3, "inf") ? atof(likeness.c_str() + at + 9) : 99.0);
        expect(best > 34, "the screenshot is in the recording: %.1f dB", best);
        // Nobody needs these pictures of the desktop.
        DeleteFileW(e.path.c_str());
        DeleteFileW(shot.c_str());
    }
}

// A first person view that the card draws by itself: a walk through an alley of brick, sand and crates
// with fast turns, muzzle flashes and figures on the screen. As hard for an encoder as a real game.
struct Scene {
    static constexpr int w = 2560, h = 1440;
    Bench& bench;
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    ComPtr<ID3D11Buffer> settings;
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    ComPtr<ID3D11ShaderResourceView> view;
    explicit Scene(Bench& b) : bench(b) {
        const char* code = R"(
cbuffer c : register(b0) { float time; }
float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }
float hash(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float noise(float2 p) { float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f);
  return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x), lerp(hash(i + float2(0, 1)), hash(i + 1), f.x), f.y); }
// Details finer than a pixel fade out, as mip maps do it.
float detail(float2 p, float footprint) { float v = 0, a = 0.5, size = 1;
  for (int i = 0; i < 9; i++) { v += a * saturate(size / footprint * 0.4 - 0.4) * (noise(p / size + 13.7 * i) - 0.5); size *= 0.5; a *= 0.68; } return v; }
float4 ps(float4 at : SV_Position) : SV_Target {
  float2 uv = (at.xy - float2(1280, 720)) / 1440;
  float beat = time / 0.8, turn = floor(beat);
  float yaw = lerp(hash(float2(turn, 3)), hash(float2(turn + 1, 3)), smoothstep(0.84, 1, frac(beat))) * 1.5 - 0.75 + 0.06 * sin(time * 2.3);
  float pitch = 0.05 * sin(time * 1.7) - 0.04;
  float3 d = normalize(float3(uv.x * 1.25, -uv.y * 1.25, 1));
  d.yz = float2(d.y * cos(pitch) + d.z * sin(pitch), d.z * cos(pitch) - d.y * sin(pitch));
  d.xz = float2(d.x * cos(yaw) + d.z * sin(yaw), d.z * cos(yaw) - d.x * sin(yaw));
  float3 o = float3(0.5 * sin(time), 1.7 + 0.03 * sin(time * 9), time * 4.5);
  float best = 1e6; float3 n = 0; int kind = 0;
  if (d.y < 0) { best = -o.y / d.y; n = float3(0, 1, 0); kind = 1; }
  float side = d.x > 0 ? 5 : -5, t = (side - o.x) / d.x;
  if (t > 0 && t < best && o.y + d.y * t < 6) { best = t; n = float3(-sign(side), 0, 0); kind = 2; }
  for (int k = 0; k < 7; k++) {
    float cell = floor(o.z / 5) + k; float3 b = float3(hash(float2(cell, 7)) * 7 - 3.5, 0.8, cell * 5 + 2.5), r = float3(0.8, 0.8, 0.8);
    float3 m = 1 / d, q = m * (o - b), e = abs(m) * r, lo = -q - e, hi = -q + e;
    float near = max(max(lo.x, lo.y), lo.z), far = min(min(hi.x, hi.y), hi.z);
    if (near < far && near > 0 && near < best) { best = near; n = -sign(d) * step(lo.yzx, lo.xyz) * step(lo.zxy, lo.xyz); kind = 3; }
  }
  float3 color;
  if (!kind) { float2 s = d.xz / max(d.y, 0.05); color = lerp(float3(0.36, 0.56, 0.80), float3(0.86, 0.91, 0.95), saturate(detail(s * 1.5, 0.004) * 2 + 0.35)); }
  else {
    float3 p = o + d * best; float foot = best * 0.00087 / max(0.15, abs(dot(n, d)));
    if (kind == 1) { float v = detail(p.xz, foot); color = float3(0.66, 0.55, 0.38) * (0.85 + 1.1 * v); }
    else if (kind == 2) {
      float2 b = float2(p.z / 0.42, p.y / 0.16); b.x += 0.5 * fmod(floor(b.y), 2); float2 f = frac(b), g = floor(b);
      float blur = foot / 0.16, joint = smoothstep(0, 0.06 + blur, min(min(f.x, 1 - f.x) * 2.6, min(f.y, 1 - f.y)));
      color = lerp(float3(0.62, 0.58, 0.50), float3(0.60, 0.38, 0.26) * (0.75 + 0.5 * hash(g)), joint) * (0.9 + 0.9 * detail(p.zy * 1.7, foot * 1.7));
      if (abs(frac(p.z / 6) - 0.5) < 0.12 && p.y > 2.2 && p.y < 3.8) color = float3(0.12, 0.15, 0.18) + 0.1 * noise(p.zy * 3);
    } else {
      float2 q = abs(n.x) > 0.5 ? p.zy : abs(n.y) > 0.5 ? p.xz : p.xy; float plank = frac(q.y / 0.2);
      color = float3(0.55, 0.40, 0.22) * (0.8 + 0.3 * hash(float2(floor(q.y / 0.2), 1)) + 0.9 * detail(q * float2(0.6, 5), foot * 5)) * smoothstep(0, 0.08, min(plank, 1 - plank));
    }
    color *= 0.45 + 0.75 * saturate(dot(n, normalize(float3(0.5, 0.8, -0.35))));
    color = lerp(color, float3(0.78, 0.82, 0.85), 1 - exp(-best * 0.018));
  }
  // The weapon in the hand, and its flash.
  float2 g = uv - float2(0.30 + 0.008 * sin(time * 9), 0.36 + 0.006 * cos(time * 9)); g = float2(g.x * 0.85 + g.y * 0.52, g.y * 0.85 - g.x * 0.52);
  if (abs(g.x) < 0.30 && abs(g.y) < 0.045 + 0.03 * step(0.05, g.x)) color = float3(0.13, 0.135, 0.14) + 0.10 * detail(g * 22, 0.02) + 0.12 * smoothstep(0.01, 0, abs(g.y + 0.03));
  if (frac(time * 10) < 0.25 && frac(time / 1.6) > 0.5) color += float3(1, 0.75, 0.35) * 0.9 * exp(-length(uv - float2(0.06, 0.19)) * 14);
  // Figures and the crosshair stand still.
  float2 cell = floor(at.xy / 5), box = floor(cell / float2(7, 9)), in_ = cell - box * float2(7, 9);
  bool text = (at.y > 1340 && at.y < 1385 && (at.x < 420 || at.x > 2140)) || (at.y > 45 && at.y < 90 && abs(at.x - 1280) < 200);
  if (text && in_.x < 5 && in_.y < 7 && hash(in_ + box * 3.1) > 0.45) color = float3(0.93, 0.95, 0.90);
  float2 x = abs(at.xy - float2(1280, 720)); if ((x.x < 1.5 && x.y > 6 && x.y < 18) || (x.y < 1.5 && x.x > 6 && x.x < 18)) color = float3(0.2, 1, 0.3);
  return float4(sqrt(saturate(color * color * 0.9 + 0.02)), 1);
})";
        using Compile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
        auto compile = (Compile)GetProcAddress(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile");
        ComPtr<ID3DBlob> vs, ps, errors;
        compile(code, strlen(code), nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, nullptr);
        if (FAILED(compile(code, strlen(code), nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, &errors))) throw Failure{E_FAIL, (const char*)errors->GetBufferPointer()};
        bench.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex);
        bench.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel);
        D3D11_BUFFER_DESC size{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
        bench.device->CreateBuffer(&size, nullptr, &settings);
        D3D11_TEXTURE2D_DESC desc{w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        check(bench.device->CreateTexture2D(&desc, nullptr, &texture), "scene");
        check(bench.device->CreateRenderTargetView(texture.Get(), nullptr, &target), "scene");
        check(bench.device->CreateShaderResourceView(texture.Get(), nullptr, &view), "scene");
    }
    void draw(double time) {
        auto c = bench.context.Get();
        float data[4] = {(float)time};
        c->UpdateSubresource(settings.Get(), 0, nullptr, data, 0, 0);
        D3D11_VIEWPORT area{0, 0, w, h, 0, 1};
        c->RSSetViewports(1, &area);
        c->IASetInputLayout(nullptr);
        c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        c->VSSetShader(vertex.Get(), nullptr, 0);
        c->PSSetShader(pixel.Get(), nullptr, 0);
        c->PSSetConstantBuffers(0, 1, settings.GetAddressOf());
        c->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
        c->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
        c->Draw(3, 0);
        ID3D11RenderTargetView* none = nullptr;
        c->OMSetRenderTargets(1, &none, nullptr);
    }
};

// What it costs the card to turn one picture into the one for the encoder, plainly and with sharp colours.
static void conversionCost(int h) {
    Bench bench;
    Scene scene(bench);
    scene.draw(1);
    const int w = h * 16 / 9;
    printf("conversion of a picture of %d x %d to %d x %d\n", scene.w, scene.h, w, h);
    uint32_t dice = 1;
    const auto edges = bench.image(scene.w, scene.h, [&](int x, int y) { return thinLines(x % 1280, y % 720) ^ ((dice = dice * 1664525 + 1013904223) >> 8 & 0x0F0F0F); });
    D3D11_TEXTURE2D_DESC desc{(UINT)w, (UINT)h, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> picture;
    check(bench.device->CreateTexture2D(&desc, nullptr, &picture), "NV12 texture");
    ComPtr<ID3D11RenderTargetView> luma, chroma;
    D3D11_RENDER_TARGET_VIEW_DESC target{DXGI_FORMAT_R8_UNORM, D3D11_RTV_DIMENSION_TEXTURE2D};
    check(bench.device->CreateRenderTargetView(picture.Get(), &target, &luma), "luma view");
    target.Format = DXGI_FORMAT_R8G8_UNORM;
    check(bench.device->CreateRenderTargetView(picture.Get(), &target, &chroma), "chroma view");
    ComPtr<ID3D11Query> clock, from, to;
    const D3D11_QUERY_DESC disjoint{D3D11_QUERY_TIMESTAMP_DISJOINT, 0}, stamp{D3D11_QUERY_TIMESTAMP, 0};
    check(bench.device->CreateQuery(&disjoint, &clock), "query");
    check(bench.device->CreateQuery(&stamp, &from), "query");
    check(bench.device->CreateQuery(&stamp, &to), "query");
    auto wait = [&](ID3D11Query* query, void* out, UINT size) { while (bench.context->GetData(query, out, size, 0) == S_FALSE) std::this_thread::yield(); };
    Converter converter(bench.device.Get(), w, h);
    converter.setSource({scene.w, scene.h});
    for (int round = 0; round < 4; round++)  // the first one wakes the card up
        for (ID3D11ShaderResourceView* view : {scene.view.Get(), edges.Get()})
            for (bool sharp : {false, true}) {
                const int times = 500 * 1440 / h;
                bench.context->Begin(clock.Get());
                bench.context->End(from.Get());
                for (int i = 0; i < times; i++) converter.toNv12(view, nullptr, luma.Get(), chroma.Get(), sharp);
                bench.context->End(to.Get());
                bench.context->End(clock.Get());
                D3D11_QUERY_DATA_TIMESTAMP_DISJOINT rate{};
                uint64_t begun = 0, ended = 0;
                wait(clock.Get(), &rate, sizeof rate);
                wait(from.Get(), &begun, sizeof begun);
                wait(to.Get(), &ended, sizeof ended);
                const double each = double(ended - begun) / rate.Frequency * 1e6 / times;
                if (round) printf("        %s, %s: %5.1f us, %.2f %% of the card at 120 pictures a second%s\n", view == edges.Get() ? "nothing but edges" : "like a game      ", sharp ? "sharp" : "plain", each, each * 120 / 1e4, rate.Disjoint ? " (its clock changed)" : "");
            }
}

// How much of the picture survives the encoder. The reference is what the encoder was given.
static const char* kModes[] = {"CBR", "VBR", "ABR"};  // the numbers of RateMode

static void quality(int codec, int megabits, int fps, int preset, int mode) {
    constexpr int kFrames = 240;
    Bench bench;
    Scene scene(bench);
    std::wstring reference = scratch + textf(L"\\reference%d.nv12", fps), path = scratch + textf(L"\\quality-%d-%d.mp4", codec, GetCurrentProcessId());
    WIN32_FILE_ATTRIBUTE_DATA old{};
    const uint64_t whole = uint64_t(kFrames) * scene.w * scene.h * 3 / 2;
    const bool known = GetFileAttributesExW(reference.c_str(), GetFileExInfoStandard, &old) && (uint64_t(old.nFileSizeHigh) << 32 | old.nFileSizeLow) == whole;
    FILE* raw = known ? nullptr : _wfsopen(reference.c_str(), L"wb", _SH_DENYNO);
    D3D11_TEXTURE2D_DESC desc{scene.w, scene.h, 1, 1, DXGI_FORMAT_NV12, {1, 0}, D3D11_USAGE_STAGING, 0, D3D11_CPU_ACCESS_READ, 0};
    ComPtr<ID3D11Texture2D> copy;
    check(bench.device->CreateTexture2D(&desc, nullptr, &copy), "copy");
    std::vector<VideoPacket> packets;
    VideoFormat format;
    int64_t bytes = 0;
    {
        VideoEncoder::Config config{(Codec)codec, scene.w, scene.h, uint32_t(fps * 1000), 1'000, uint32_t(megabits) * 1'000'000u, preset, (RateMode)mode};
        VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) {
            bytes += f.data.size();
            packets.push_back({std::move(f.data), f.index, f.key, f.index * kSecond / fps});
        });
        format = encoder.format();
        Converter converter(bench.device.Get(), scene.w, scene.h);
        converter.setSource({scene.w, scene.h});
        for (int i = 0; i < kFrames; i++) {
            scene.draw(i / double(fps));
            feed(encoder, converter, scene.view.Get(), i, false, [&](ID3D11Texture2D* picture) {
                if (!raw) return;
                bench.context->CopyResource(copy.Get(), picture);
                D3D11_MAPPED_SUBRESOURCE map;
                check(bench.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "copy");
                for (int y = 0; y < scene.h * 3 / 2; y++) fwrite((const uint8_t*)map.pData + size_t(y) * map.RowPitch, 1, scene.w, raw);
                bench.context->Unmap(copy.Get(), 0);
            });
        }
        encoder.drain();
    }
    if (raw) fclose(raw);
    Replay replay(format, {}, kSecond / fps, 60);
    replay.resume(0);
    for (auto& p : packets) replay.video(p);
    writeClip(path, replay.collect(kSecond * 100), nullptr, nullptr);
    std::string report = tool(L"ffmpeg.exe", L"-hide_banner -nostats -i \"" + path + textf(L"\" -f rawvideo -pix_fmt nv12 -s %dx%d -r %d -i \"", scene.w, scene.h, fps) + reference +
                              textf(L"\" -lavfi \"[0:v]settb=1/%d,setpts=N,split[a][b];[1:v]settb=1/%d,setpts=N,split[c][d];[a][c]libvmaf=n_threads=10:n_subsample=3;[b][d]psnr\" -f null -", fps, fps), true);
    auto figure = [&](const char* name) {
        size_t at = report.find(name);
        return at == std::string::npos ? -1.0 : atof(report.c_str() + at + strlen(name));
    };
    printf("  %s %d Mbit/s, %s: VMAF %.2f, PSNR %.2f dB, really %.1f Mbit/s\n", kCodecs[codec], megabits, kModes[mode], figure("VMAF score: "), figure("average:"), bytes * 8.0 * fps / kFrames / 1e6);
    if (figure("VMAF score: ") < 0) printf("%s", report.substr(report.size() > 1500 ? report.size() - 1500 : 0).c_str());
    DeleteFileW(path.c_str());
}

// How many pictures ffmpeg finds in a file, or less than 0 if it has something to complain about. The decoder of the
// card is many times faster than one in software, but it does not look as closely.
static int decoded(const std::wstring& path, bool card, std::string& complaint) {
    const std::string said = tool(L"ffmpeg.exe", std::wstring(L"-v warning -stats ") + (card ? L"-hwaccel cuda -hwaccel_output_format cuda -c:v " : L"") +
                                                     (!card ? L"" : path.find(L"rate-2") != std::wstring::npos ? L"av1" : path.find(L"rate-1") != std::wstring::npos ? L"hevc" : L"h264") + L" -i \"" + path + L"\" -map 0:v -f null -", true);
    complaint = said.substr(0, said.find("frame="));
    while (!complaint.empty() && isspace((unsigned char)complaint.back())) complaint.pop_back();
    const size_t last = said.rfind("frame=");
    return last == std::string::npos || !complaint.empty() ? -1 : atoi(said.c_str() + last + 6);
}

// A constant rate means that every second of a file has the size that was asked for, whatever the picture does.
static void rate(int c, int megabits, int fps) {
    printf("%s, %d Mbit/s, constant\n", kCodecs[c], megabits);
    constexpr int kSeconds = 4;
    Bench bench;
    Scene scene(bench);
    for (int moving : {1, 0}) {
        std::vector<VideoPacket> packets;
        std::vector<double> real(kSeconds), size(kSeconds);
        VideoFormat format;
        {
            VideoEncoder::Config config{(Codec)c, scene.w, scene.h, uint32_t(fps * 1000), 1'000, uint32_t(megabits) * 1'000'000u, 4};
            VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) {
                real[f.index / fps] += f.data.size() * 8 / 1e6;
                packets.push_back({std::move(f.data), f.index, f.key, kSecond + f.index * kSecond / fps});
            });
            format = encoder.format();
            Converter converter(bench.device.Get(), scene.w, scene.h);
            converter.setSource({scene.w, scene.h});
            scene.draw(0.4);
            for (int i = 0; i < kSeconds * fps; i++) {
                if (moving) scene.draw(i / double(fps));
                feed(encoder, converter, scene.view.Get(), i);
            }
            encoder.drain();
        }
        // The same from the memory of the replay and from a recording that is written while it runs.
        Replay replay(format, {}, kSecond / fps, 60);
        replay.resume(0);
        for (auto& p : packets) replay.video(p);
        const std::wstring path = scratch + textf(L"\\rate-%d-%d.mp4", c, moving), other = scratch + textf(L"\\rate-%d-%d-recorded.mp4", c, moving);
        for (auto& name : {path, other}) DeleteFileW(name.c_str());
        writeClip(path, replay.collect(kSecond * 100), nullptr, nullptr);
        {
            Recording recording(other, format, {}, 0, nullptr);
            for (auto& p : packets) recording.video(p);
        }
        std::string text, needed;
        double worst = 0;
        for (auto& name : {path, other}) {
            std::ranges::fill(size, 0);
            Handle file(CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            const Movie movie = readMovie(file.get());
            if (auto video = movie.track(true)) for (auto& piece : video->pieces) if (const size_t n = size_t(piece.time / kSecond); n < size.size()) size[n] += piece.size * 8 / 1e6;
            text.clear(), needed.clear();
            for (int i = 0; i < kSeconds; i++) {
                char part[40];
                snprintf(part, sizeof part, " %.1f", size[i]);
                text += part;
                snprintf(part, sizeof part, " %.1f", real[i]);
                needed += part;
                // At very high rates the first second of H.264 in motion may take more.
                if (i || !moving) worst = std::max(worst, std::fabs(size[i] / megabits - 1));
            }
        }
        expect(worst < (moving ? 0.06 : 0.01), "%s: seconds of%s Mbit, the pictures needed%s, %.1f MB in memory", moving ? "in motion" : "standing still", text.c_str(), needed.c_str(), replay.bytes() / 1e6);
        for (auto& name : {path, other}) {
            std::string complaint;
            const bool card = (moving == 1) == (name == path);
            const int frames = decoded(name, card, complaint);
            expect(frames == kSeconds * fps, "ffmpeg reads the %s without complaints %s: %d pictures %s", name == path ? "replay" : "recording", card ? "on the card" : "in software", frames, complaint.substr(0, 400).c_str());
        }
    }
}

// An encoder on a device of its own gets pictures that another one has drawn, and does not know by itself when they are finished.
// The other way round nobody who draws may have to wait for the encoder: Windows hands out no new picture of the monitor meanwhile.
static void apart(int c) {
    printf("the encoder on its own device, %s\n", kCodecs[c]);
    constexpr int kFrames = 480, kField = 200;
    Bench bench;
    Scene scene(bench);
    ComPtr<ID3D11DeviceContext4> context;
    ComPtr<ID3D11Device5> device;
    ComPtr<ID3D11Fence> fence;
    check(bench.context.As(&context), "context");
    check(bench.device.As(&device), "device");
    check(device->CreateFence(0, D3D11_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "fence");
    Handle done(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    double wait[2] = {};
    std::vector<VideoPacket> packets;
    std::atomic<int> come = 0;
    VideoFormat format;
    uint64_t marks = 0;
    for (bool own : {false, true}) {
        packets.clear();
        come = 0;
        VideoEncoder::Config config{(Codec)c, scene.w, scene.h, 120'000, 1'000, 60'000'000, 4};
        config.apart = own;
        VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) {
            packets.push_back({std::move(f.data), f.index, f.key, f.index * kSecond / 120});
            come++;
        });
        expect(encoder.apart() == own, own ? "it has one" : "it shares the one of whoever draws");
        format = encoder.format();
        Converter converter(bench.device.Get(), scene.w, scene.h);
        converter.setSource({scene.w, scene.h});
        // Every picture carries its number in twelve fields.
        auto number = [&](int i) {
            std::vector<D3D11_RECT> fields[2];
            for (int b = 0; b < 12; b++) fields[i >> b & 1].push_back({b * kField, 0, (b + 1) * kField, kField});
            for (int k = 0; k < 2; k++) {
                const float value = float(k), color[4] = {value, value, value, 1};
                if (!fields[k].empty()) context->ClearView(scene.target.Get(), color, fields[k].data(), (UINT)fields[k].size());
            }
        };
        int sent = 0;
        // First an encoder with nothing else to do, that could begin before the picture is drawn, and then one that is behind.
        for (; own && sent < kFrames; sent++) {
            const bool calm = sent < kFrames / 2;
            while (calm && come < sent && !encoder.failed()) SwitchToThread();
            for (int n = 0; n <= (calm ? 12 : sent % 5); n++) scene.draw(sent / 120.0 + n);
            number(sent);
            feed(encoder, converter, scene.view.Get(), sent);
        }
        // The encoder has several pictures to do, and the next one is drawn. How long is the device of whoever draws busy with that?
        for (int round = 0; round < 12; round++) {
            scene.draw(round);
            number(sent);
            auto last = feed(encoder, converter, scene.view.Get(), sent++);
            for (int n = 0; n < 7; n++) submit(encoder, last, sent++);
            auto next = encoder.input();
            if (!next) break;
            converter.toNv12(scene.view.Get(), nullptr, next->luma.Get(), next->chroma.Get());
            encoder.complete(next);
            const Ticks begin = now();
            context->Signal(fence.Get(), ++marks);
            context->Flush();
            check(fence->SetEventOnCompletion(marks, done.get()), "event");
            WaitForSingleObject(done.get(), 1000);
            wait[own] += double(now() - begin) / kMs / 12;
            submit(encoder, next, sent++);
            Sleep(60);
        }
        encoder.drain();
        if (own) expect(packets.size() == (size_t)sent, "%zu of %d pictures came out", packets.size(), sent);
    }
    expect(wait[1] < 5, "with eight pictures waiting for the encoder whoever draws is done after %.1f ms, on the same device after %.1f ms", wait[1], wait[0]);
    Replay replay(format, {}, kSecond / 120, 60);
    replay.resume(0);
    for (auto& p : packets) replay.video(p);
    const std::wstring path = scratch + textf(L"\\apart%d.mp4", c);
    DeleteFileW(path.c_str());
    writeClip(path, replay.collect(kSecond * 100), nullptr, nullptr);
    const std::string fields = tool(L"ffmpeg.exe", L"-v error -i \"" + path + textf(L"\" -vf crop=%d:%d:0:0,scale=12:1:flags=area,format=gray -f rawvideo -", 12 * kField, kField));
    int wrong = 0, first = -1;
    for (int i = 0; i < kFrames && fields.size() >= size_t(kFrames) * 12; i++) {
        int n = 0;
        for (int b = 0; b < 12; b++) n |= ((uint8_t)fields[size_t(i) * 12 + b] > 127) << b;
        if (n != i && !wrong++) first = i;
    }
    expect(fields.size() >= size_t(kFrames) * 12 && !wrong, "every one of %d pictures is the one that was drawn: %d are not, the first is %d", kFrames, wrong, first);
    DeleteFileW(path.c_str());
}

// The other two ways to spend the bits: fast scenes between calm ones.
static void modes(int c, int megabits) {
    printf("%s, %d Mbit/s, the average and what calm scenes save\n", kCodecs[c], megabits);
    constexpr int kSeconds = 12, kFps = 60;
    Bench bench;
    Scene scene(bench);
    for (int mode : {2, 1}) {
        std::vector<double> size(kSeconds);
        {
            VideoEncoder::Config config{(Codec)c, scene.w, scene.h, kFps * 1000, 1'000, uint32_t(megabits) * 1'000'000u, 4, (RateMode)mode};
            VideoEncoder encoder(bench.device.Get(), config, [&](EncodedFrame&& f) { size[f.index / kFps] += f.data.size() * 8 / 1e6; });
            Converter converter(bench.device.Get(), scene.w, scene.h);
            converter.setSource({scene.w, scene.h});
            double at = 0.4;
            for (int i = 0; i < kSeconds * kFps; i++) {
                const int part = i / kFps % 6;                                 // two seconds each: standing still, a slow look around, running
                at += (part < 2 ? 0 : part < 4 ? 0.15 : 1.0) / kFps;
                scene.draw(at);
                feed(encoder, converter, scene.view.Get(), i);
            }
            encoder.drain();
        }
        std::string text;
        double mean[3] = {}, all = 0;
        for (int i = 0; i < kSeconds; i++) {
            char part[20];
            snprintf(part, sizeof part, " %.0f", size[i]);
            text += part;
            mean[i % 6 / 2] += size[i] / (kSeconds / 3);
            all += size[i] / kSeconds;
        }
        const bool good = mode == (int)RateMode::Average ? std::fabs(all / megabits - 1) < 0.15 && mean[2] > 1.2 * megabits : all < 0.7 * megabits && mean[0] < 0.2 * megabits;
        expect(good, "%s: seconds of%s Mbit, %.0f on average, %.0f standing still, %.0f walking, %.0f running", kModes[mode], text.c_str(), all, mean[0], mean[1], mean[2]);
    }
}

static void pictureScene() {
    Bench bench;
    Scene scene(bench);
    ComPtr<ID3D11Texture2D> copy;
    D3D11_TEXTURE2D_DESC desc;
    scene.texture->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(bench.device->CreateTexture2D(&desc, nullptr, &copy), "copy");
    for (double t : {0.1, 1.4}) {
        scene.draw(t);
        bench.context->CopyResource(copy.Get(), scene.texture.Get());
        D3D11_MAPPED_SUBRESOURCE map;
        check(bench.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "copy");
        Picture picture{scene.w, scene.h, std::vector<uint32_t>(size_t(scene.w) * scene.h)};
        for (int y = 0; y < scene.h; y++) memcpy(&picture.pixels[size_t(y) * scene.w], (const uint8_t*)map.pData + size_t(y) * map.RowPitch, scene.w * 4);
        bench.context->Unmap(copy.Get(), 0);
        savePicture(picture, scratch + textf(L"\\scene-%.0f.jpg", t * 10), true);
    }
}

// Keeps the graphics card as busy as a game does, without any window, and writes down when each
// picture was finished.
static void burden(int milliseconds, int n, int draws) {
    using Compile = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);
    auto compile = (Compile)GetProcAddress(LoadLibraryW(L"d3dcompiler_47.dll"), "D3DCompile");
    const char code[] = "cbuffer c : register(b0) { uint steps; }"
                        "float4 vs(uint i : SV_VertexID) : SV_Position { return float4(i == 2 ? 3 : -1, i == 1 ? 3 : -1, 0, 1); }"
                        "float4 ps(float4 p : SV_Position) : SV_Target { float v = p.x * 0.001; for (uint i = 0; i < steps; i++) v = sin(v * 1.7 + p.y * 0.001) + cos(v); return v; }";
    Bench bench;
    // Windows puts the program in front on level 15 of the card. Without a window this has to be asked for.
    ComPtr<IDXGIDevice> place;
    if (SUCCEEDED(bench.device.As(&place)) && FAILED(place->SetGPUThreadPriority(0x40000000 | 15))) puts("  the load is not on the level of a game in front");
    ComPtr<ID3DBlob> vs, ps;
    check(compile(code, sizeof code - 1, nullptr, nullptr, nullptr, "vs", "vs_5_0", 0, 0, &vs, nullptr), "shader");
    check(compile(code, sizeof code - 1, nullptr, nullptr, nullptr, "ps", "ps_5_0", 0, 0, &ps, nullptr), "shader");
    ComPtr<ID3D11VertexShader> vertex;
    ComPtr<ID3D11PixelShader> pixel;
    bench.device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &vertex);
    bench.device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &pixel);
    D3D11_TEXTURE2D_DESC desc{2560, 1440, 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> texture;
    ComPtr<ID3D11RenderTargetView> target;
    check(bench.device->CreateTexture2D(&desc, nullptr, &texture), "target");
    check(bench.device->CreateRenderTargetView(texture.Get(), nullptr, &target), "target");
    D3D11_BUFFER_DESC size{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER};
    ComPtr<ID3D11Buffer> settings;
    bench.device->CreateBuffer(&size, nullptr, &settings);
    // Waiting by event: a driver that is asked all the time begins to sleep between its answers.
    ComPtr<IDXGIDevice2> queue;
    check(bench.device.As(&queue), "device");
    Handle done[3];
    for (auto& d : done) d.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    D3D11_VIEWPORT view{0, 0, 2560, 1440, 0, 1};
    auto c = bench.context.Get();
    c->RSSetViewports(1, &view);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(vertex.Get(), nullptr, 0);
    c->PSSetShader(pixel.Get(), nullptr, 0);
    c->PSSetConstantBuffers(0, 1, settings.GetAddressOf());
    c->OMSetRenderTargets(1, target.GetAddressOf(), nullptr);
    auto finish = [&](int i) { WaitForSingleObject(done[i % 3].get(), 1000); };
    auto show = [&](int i) {
        for (int d = 0; d < draws; d++) c->Draw(3, 0);
        queue->EnqueueSetEvent(done[i % 3].get());
        c->Flush();
    };
    auto steps = [&](uint32_t n) {
        uint32_t data[4] = {n};
        c->UpdateSubresource(settings.Get(), 0, nullptr, data, 0, 0);
    };
    steps((uint32_t)n);
    std::vector<Ticks> times;
    for (int i = 0; times.empty() || times.back() - times.front() < milliseconds * kMs; i++) {
        show(i);
        if (i < 2) continue;
        finish(i - 2);  // two pictures in the queue, as games keep them
        times.push_back(now());
    }
    FILE* file = _wfsopen((scratch + L"\\burden.bin").c_str(), L"wb", _SH_DENYNO);
    fwrite(times.data(), sizeof(Ticks), times.size(), file);
    fclose(file);
}

// What a capture costs a game that uses all of the card: it is switched on and off next to such a load.
static void cost(int fps, int codec, int weight, int height, int rounds) {
    constexpr int kStretch = 300, kSettle = 100;
    std::wstring line = L"\"" + appFolder() + L"\\tests.exe\" burden " + std::to_wstring(2 * rounds * kStretch + 2500) + L" " + std::to_wstring(weight);
    STARTUPINFOW start{sizeof start};
    PROCESS_INFORMATION load{};
    if (!CreateProcessW(nullptr, line.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &start, &load)) return expect(false, "no load");
    Session::Listener listener;
    std::atomic<int64_t> frames = 0;
    listener.video = [&](const VideoPacket&) { frames++; };
    listener.sound = [](int, const SoundPacket&, Ticks) {};
    listener.failed = [](const std::string& reason) { expect(false, "%s", reason.c_str()); };
    VideoConfig video;
    video.fps = fps;
    video.codec = (Codec)codec;
    video.height = height;
    Session session(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), video, {}, listener);
    session.setActive(false);
    Sleep(900);
    std::vector<std::pair<Ticks, Ticks>> on, off;
    for (int i = 0; i <= 2 * rounds; i++) {
        session.setActive(i % 2);
        Ticks from = now() + kSettle * kMs;
        Sleep(kStretch);
        (i % 2 ? on : off).push_back({from, now()});
    }
    session.setActive(false);
    WaitForSingleObject(load.hProcess, 20'000);
    CloseHandle(load.hProcess);
    CloseHandle(load.hThread);
    std::string data = readAll(scratch + L"\\burden.bin");
    std::vector<Ticks> times(data.size() / sizeof(Ticks));
    memcpy(times.data(), data.data(), times.size() * sizeof(Ticks));
    auto rate = [&](std::pair<Ticks, Ticks> stretch) {
        auto a = std::lower_bound(times.begin(), times.end(), stretch.first), b = std::lower_bound(times.begin(), times.end(), stretch.second);
        return b - a < 3 ? 0.0 : double(b - a - 1) * kSecond / double(*(b - 1) - *a);
    };
    // Every stretch with the capture is compared with the ones around it. Other programs draw on the same card,
    // so only those count that lie between two undisturbed ones. Their differences tell how far to trust the result.
    std::vector<double> alone, losses;
    for (auto& stretch : off) alone.push_back(rate(stretch));
    std::vector<double> sorted = alone;
    std::ranges::sort(sorted);
    const double top = sorted[sorted.size() * 9 / 10];
    for (size_t i = 0; i < on.size(); i++)
        if (std::min(alone[i], alone[i + 1]) > top * 0.98) losses.push_back(100 * (1 - 2 * rate(on[i]) / (alone[i] + alone[i + 1])));
    if (losses.size() < 5) return expect(false, "the card is too busy for a measurement");
    std::ranges::sort(losses);
    double sum = 0, square = 0;
    for (double l : losses) sum += l / losses.size();
    for (double l : losses) square += (l - sum) * (l - sum);
    auto s = session.statistics();
    printf("  %.0f pictures a second without; the capture takes %.1f %% +- %.1f (middle %.1f, %zu of %zu stretches), %.2f ms for each of %.0f fps; %lld skipped, longest wait %.1f ms\n", top, sum,
           2 * std::sqrt(square / losses.size() / (losses.size() - 1)), losses[losses.size() / 2], losses.size(), on.size(), 10 * losses[losses.size() / 2] / session.fps(), session.fps(), s.skipped, s.lateness);
}

// How many new pictures of the monitor a recording gets beside whatever runs just now. For a person to start while a real
// game is in front, and to read. The other checks open no window, so nothing keeps the card and the monitor as busy as a
// game does. That is how the versions 1.6.0 to 1.8.0 lost two of five pictures in CS2 and passed all of them.
static void smooth(int seconds, int rounds) {
    puts("new pictures of the monitor in a recording");
    Session::Listener listener;
    listener.video = [](const VideoPacket&) {};
    listener.sound = [](int, const SoundPacket&, Ticks) {};
    listener.failed = [](const std::string& reason) { expect(false, "%s", reason.c_str()); };
    VideoConfig video;
    video.codec = Codec::HEVC;
    Session session(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), video, {}, listener);
    for (int i = 0; i < 2 * rounds; i++) {
        session.setSparing(i % 2);
        Sleep(400);
        const auto a = session.statistics();
        const Ticks from = now();
        Sleep(seconds * 1000);
        const auto b = session.statistics();
        const double span = double(now() - from) / kSecond;
        printf("  %s: %.1f taken from the monitor a second, %.1f of %.1f in the recording are new, Windows left out %lld\n", i % 2 ? "as on the desktop" : "as beside a game ",
               (b.images - a.images) / span, (b.frames - a.frames - b.repeated + a.repeated) / span, (b.frames - a.frames) / span, b.left - a.left);
    }
}

static bool until(double seconds, const std::function<bool()>& good);

// The figures for the statistics.
static void sensors() {
    puts("sensors");
    Sensors sensors;
    sensors.run({.on = true, .frames = false, .view = false});
    Sleep(1500);
    Readings r = sensors.read();
    printf("  GPU %.0f%% %.0f C %.0f MHz %.0f W %.0f RPM, %.1f GiB; CPU %.0f%% %.0f MHz; RAM %.1f GiB; permission to count frames: %lu\n",
           r.gpuLoad, r.gpuTemperature, r.gpuClock, r.gpuPower, r.gpuFan, r.vram, r.cpuLoad, r.cpuClock, r.ram, Sensors::tryCounting());
    expect(r.known && r.card && r.gpuTemperature > 10 && r.gpuPower > 1 && r.vram > 0.1, "graphics card answers");
    expect(r.clock && r.cpuClock > 500 && r.cpuClock < 9000 && r.ram > 1, "processor and memory answer");
    // Whoever presses the key does not want to wait.
    sensors.run({});
    const bool gone = until(1, [&] { return !sensors.read().known; });
    Ticks asked = now();
    sensors.run({.on = true, .frames = false, .view = false});
    const bool back = until(1, [&] { return sensors.read().known; });
    const Ticks again = now() - asked;
    expect(gone && back && again < 60 * kMs, "hidden and wanted again: the figures are there after %.0f ms", double(again) / kMs);
    Sensors fresh;
    asked = now();
    fresh.run({.on = true, .frames = false, .view = false});
    const bool there = until(1, [&] { return fresh.read().known; });
    const Ticks first = now() - asked;
    expect(there && first < 200 * kMs, "for the first time after %.0f ms", double(first) / kMs);
}

// Which windows count as games.
static void games() {
    puts("games");
    struct Case { const wchar_t *path, *title; bool covers; int w, h; bool game; } cases[] = {
        {L"D:\\SteamLibrary\\steamapps\\common\\Counter-Strike Global Offensive\\game\\bin\\win64\\cs2.exe", L"Counter-Strike 2", true, 2560, 1440, true},
        {L"D:\\SteamLibrary\\steamapps\\common\\Hades\\x64\\Hades.exe", L"Hades", false, 1280, 720, true},
        {L"D:\\SteamLibrary\\steamapps\\common\\wallpaper_engine\\wallpaper64.exe", L"Wallpaper", true, 2560, 1440, false},
        {L"C:\\Program Files (x86)\\Steam\\steam.exe", L"Steam", true, 2560, 1440, false},
        {L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe", L"Video", true, 2560, 1440, false},
        {L"C:\\Program Files\\Epic Games\\Launcher\\EpicGamesLauncher.exe", L"Epic", false, 1200, 800, false},
        {L"C:\\Riot Games\\VALORANT\\live\\ShooterGame\\Binaries\\Win64\\VALORANT-Win64-Shipping.exe", L"VALORANT", true, 1920, 1080, true},
        {L"C:\\Users\\a\\AppData\\Local\\Roblox\\Versions\\version-1\\RobloxPlayerBeta.exe", L"Roblox", false, 1024, 768, true},
        {L"C:\\Users\\a\\AppData\\Local\\Roblox\\Versions\\version-1\\RobloxStudioBeta.exe", L"Studio", true, 2560, 1440, false},
        {L"C:\\Java\\bin\\javaw.exe", L"Minecraft 1.21.4", false, 854, 480, true},
        {L"C:\\Java\\bin\\javaw.exe", L"IDE", true, 2560, 1440, false},
        {L"E:\\Games\\Some Game\\game.exe", L"Some Game", true, 2560, 1440, true},
        {L"E:\\Games\\Some Game\\game.exe", L"Some Game", false, 1280, 720, false},
        {L"C:\\Windows\\System32\\Magnify.exe", L"", true, 2560, 1440, false},
    };
    int wrong = 0;
    for (auto& c : cases)
        if (GameWatcher::isGame({c.path, c.title, c.covers, c.w, c.h}) != c.game) {
            printf("        wrong: %s\n", utf8(c.path).c_str());
            wrong++;
        }
    expect(!wrong, "%zu kinds of windows told apart", std::size(cases));
}

// Follows whatever the user is playing at the moment. For a person to read.
static void watch(int seconds) {
    puts("watch");
    GameWatcher watcher;
    Ticks spent = 0;
    int looks = 0;
    for (Ticks end = now() + seconds * kSecond; now() < end; Sleep(250)) {
        Ticks from = now();
        bool changed = watcher.look();
        spent += now() - from;
        looks++;
        if (!changed) continue;
        const GameInfo& game = watcher.game();
        RECT r{};
        GetWindowRect(watcher.window(), &r);
        printf("  %5.1f s: %s, %s, %ldx%ld at %ld,%ld\n", double(now() - end) / kSecond + seconds, game.running ? utf8(game.name).c_str() : "no game",
               game.inFront ? "in front" : "not in front", r.right - r.left, r.bottom - r.top, r.left, r.top);
    }
    printf("  %.3f ms for a look\n", double(spent) / looks * 1000 / kSecond);
}

// Pictures that are told of in portions, as Windows and NVIDIA's service do it. The figures stay just as far
// behind that there is never a gap, and no further.
static void lateness() {
    struct { FrameCounter::Origin origin; int portion, late; double least, most; } cases[] = {{FrameCounter::Runtime, 100, 10, 0.12, 0.45}, {FrameCounter::View, 400, 900, 1.3, 2.5}};
    for (auto& way : cases) {
        FrameCounter frames;
        frames.follow(77, true);
        const Ticks begin = now();
        Ticks told = begin - 5 * kSecond, portion = begin;
        double behind = 0, step = 0;
        int gaps = 0, looks = 0;
        Ticks before = 0;
        while (now() < begin + 4 * kSecond) {
            for (; now() >= portion; portion += way.portion * kMs)
                for (; told < portion - way.late * kMs; told += kSecond / 200) frames.add(77, 0xF, way.origin, told, 5);
            auto line = frames.timeline(kSecond);
            if (now() > begin + 5 * kSecond / 2) {
                looks++;
                gaps += line.shots.empty() || line.shots.back().at < line.shown;
                behind = std::max(behind, double(now() - line.shown) / kSecond);
                if (before) step = std::max(step, std::fabs(double(line.shown - before) / kMs));
            }
            before = line.shown;
            Sleep(20);
        }
        expect(looks > 20 && !gaps && behind > way.least && behind < way.most && step < 120, "told every %d ms, %d ms late: shown %.2f s later without gaps, at most %.0f ms at a time", way.portion, way.late, behind, step);
    }
}

// Made-up events of a game at 200 frames a second, of which every 40th takes 25 ms.
static void counter() {
    puts("figures from frame events");
    LARGE_INTEGER rate, end;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&end);
    const GUID dxgi = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}}, kernel = {0x802EC45A, 0x1E99, 0x4B83, {0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D}},
               old = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
    auto send = [&](FrameCounter& frames, const GUID& provider, DWORD process, double secondsAgo, uint64_t chain, uint32_t flags, USHORT id) {
        struct { uint64_t chain; uint32_t flags, interval; } data{chain, flags, 0};
        EVENT_RECORD e{};
        e.EventHeader.ProviderId = provider;
        e.EventHeader.ProcessId = process;
        e.EventHeader.EventDescriptor.Id = id;
        e.EventHeader.TimeStamp.QuadPart = end.QuadPart - int64_t(secondsAgo * rate.QuadPart);
        e.UserData = &data;
        e.UserDataLength = sizeof data;
        frames.take(e);
    };
    auto send9 = [&](FrameCounter& frames, double ago) { send(frames, old, 77, ago, 0xABC, 1, 1); };  // Direct3D 9 means something else by the same flag
    for (int runtime = 0; runtime < 3; runtime++) {
        FrameCounter frames;
        frames.follow(77, true);
        double t = 20;
        for (int i = 0; t > 0; i++) {
            if (runtime == 1) send(frames, dxgi, 77, t, 0xABC, 0, 42);
            if (runtime == 2) send9(frames, t);
            send(frames, kernel, 77, t - 0.0003, 0, 0, 184);
            if (runtime == 1) send(frames, dxgi, 77, t - 0.0005, 0xABC, 0, 43);           // the end of the same picture
            if (runtime == 1) send(frames, dxgi, 77, t - 0.001, 0xABC, 1, 42);            // only a question, not a picture
            if (runtime && i % 10 == 0) send(frames, dxgi, 77, t - 0.002, 0xDEF, 0, 42);  // a second, slower window
            send(frames, dxgi, 78, t - 0.0015, 0x123, 0, 42);                             // another program
            t -= i % 40 == 39 ? 0.025 : 0.005;
        }
        Readings r;
        frames.measure(r, kSecond);
        auto graph = frames.timeline(kSecond).shots;
        double worst = 0;
        for (auto& shot : graph) worst = std::max<double>(worst, shot.ms);
        expect(r.source == Readings::Program && !frames.needsScreen() && std::fabs(r.fps - 181.8) < 6 && std::fabs(r.low1 - 40) < 0.5 && std::fabs(r.low01 - 40) < 0.5 && graph.size() > 170 && std::fabs(worst - 25) < 0.1 && std::fabs(r.longest - 25) < 0.1,
               "%s: %.1f fps, %.2f ms, lows %.1f and %.1f, longest in the graph %.1f ms", runtime == 1 ? "DXGI" : runtime ? "Direct3D 9" : "kernel only", r.fps, r.frameTime, r.low1, r.low01, worst);
    }

    {
        FrameCounter frames;
        frames.follow(77, true);
        for (int i = 400; i > 0; i -= 2) for (int back : {1, 0}) send(frames, dxgi, 77, (i - back) / 200.0, 0xABC, 0, 42);
        Readings r;
        frames.measure(r, kSecond);
        auto graph = frames.timeline(kSecond).shots;
        expect(std::fabs(r.fps - 200) < 0.5 && graph.size() > 200 && std::ranges::is_sorted(graph, {}, &Shot::at) && std::ranges::all_of(graph, [](auto& s) { return std::fabs(s.ms - 5) < 0.01f; }), "events that arrive in the wrong order: %.1f fps", r.fps);
    }

    // Without the permission, and on the desktop, only the pictures on the monitor are known.
    const RECT whole{0, 0, 2560, 1440}, own{16, 16, 280, 260};
    auto pictures = [&](FrameCounter& frames, double seconds, double fps, const RECT& changed = {0, 0, 2560, 1440}) {
        const Ticks last = now();
        for (int i = int(seconds * fps); i >= 0; i--) frames.screen({last - Ticks(i * kSecond / fps), 144, changed});
    };
    auto read = [](FrameCounter& frames) {
        Readings r;
        frames.measure(r, kSecond);
        return r;
    };
    {
        FrameCounter frames;
        frames.follow(77, true);
        expect(frames.needsScreen() && read(frames).source == Readings::Nothing, "a game that says nothing: the screen is asked");
        pictures(frames, 3, 90);
        Readings r = read(frames);
        expect(r.source == Readings::Screen && r.game && std::fabs(r.fps - 90) < 1, "a game known by the screen only: %.1f fps", r.fps);
        send(frames, dxgi, 77, 0.5, 0xABC, 0, 42);
        r = read(frames);
        expect(!frames.needsScreen() && r.source == Readings::Program && r.fps == 0, "once it is heard, the screen is not needed, and a hanging game shows nothing: %.1f", r.fps);
    }
    {
        FrameCounter frames;
        frames.follow(5, false);
        frames.screen({0, 144, {}});
        Sleep(400);  // nothing has moved since
        frames.screen({0, 144, {}});
        Readings r = read(frames);
        expect(frames.needsScreen() && r.source == Readings::Screen && !r.game && std::fabs(r.fps - 144) < 2, "a desktop at rest: %.1f fps", r.fps);
        auto graph = frames.timeline(5 * kSecond).shots;
        expect(graph.size() > 40 && std::ranges::is_sorted(graph, {}, &Shot::at) && std::ranges::all_of(graph, [](auto& s) { return std::fabs(s.ms - 1000 / 144.f) < 0.1f; }), "with a level line of %zu points", graph.size());
    }
    {
        FrameCounter frames;
        frames.follow(5, false);
        pictures(frames, 2, 60);
        Readings r = read(frames);
        expect(std::fabs(r.fps - 60) < 2, "a video on the desktop: %.1f fps", r.fps);
    }
    {
        FrameCounter frames;
        frames.follow(77, true);
        frames.ignore(own);
        const Ticks last = now();
        for (int i = 180; i >= 0; i--) {
            frames.screen({last - i * kSecond / 60, 144, whole});
            if (i % 6 == 1) frames.screen({last - i * kSecond / 60 + 5 * kMs, 144, {20, 40, 270, 250}});
        }
        Readings r = read(frames);
        expect(std::fabs(r.fps - 60) < 1, "the statistics do not count themselves: %.1f fps", r.fps);
    }
    {
        FrameCounter frames;
        frames.follow(5, false);
        for (int i = 300; i > 0; i--) send(frames, dxgi, 5, i / 200.0, 0xABC, 0, 42);
        Readings r = read(frames);
        expect(r.source == Readings::Program && !r.game && std::fabs(r.fps - 200) < 2, "any program that draws steadily: %.1f fps", r.fps);
    }

    // NVIDIA's service tells how long every frame took. That counts, not when the line about it was written.
    {
        FrameCounter frames;
        frames.follow(77, true);
        const Ticks last = now();
        for (int i = 2400; i > 0; i--) frames.add(77, 0xF, FrameCounter::View, last - i * kSecond / 240 + (i % 7) * kMs / 4, i % 60 ? 4.f : 20.f);
        Readings r = read(frames);
        expect(r.source == Readings::Program && !frames.needsScreen() && std::fabs(r.fps - 60 / (59 * 0.004 + 0.02)) < 8 && std::fabs(r.low1 - 50) < 0.5, "a game told by NVIDIA's service: %.1f fps, low %.1f", r.fps, r.low1);
        expect(!frames.deaf(), "a game that has only just come may still be heard by Windows");
        for (int i = 400; i > 0; i--) send(frames, dxgi, 77, i / 150.0, 0xABC, 0, 42);
        r = read(frames);
        expect(std::fabs(r.fps - 150) < 2, "what Windows tells comes first: %.1f fps", r.fps);
    }
    lateness();
}

// The number under which the Explorer that runs here looks for the picture of a file. Programs may go by another one. 0 if it does not run.
static uint64_t explorersNumber(const std::wstring& path) {
    const size_t cut = path.find_last_of(L'\\');
    VARIANT desktop{}, nothing{}, folder{}, number{};
    desktop.vt = VT_I4;
    desktop.lVal = CSIDL_DESKTOP;
    folder.vt = VT_BSTR;
    folder.bstrVal = SysAllocString(path.substr(0, cut).c_str());
    BSTR name = SysAllocString(path.c_str() + cut + 1), property = SysAllocString(L"System.ThumbnailCacheId");
    long handle = 0;
    ComPtr<IShellWindows> windows;
    ComPtr<IDispatch> found, document, application;
    ComPtr<IWebBrowser2> browser;
    ComPtr<IShellFolderViewDual> view;
    ComPtr<IShellDispatch> shell;
    ComPtr<Folder> place;
    ComPtr<FolderItem> file;
    ComPtr<FolderItem2> item;
    const bool told = SUCCEEDED(CoCreateInstance(CLSID_ShellWindows, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&windows))) &&
        windows->FindWindowSW(&desktop, &nothing, SWC_DESKTOP, &handle, SWFO_NEEDDISPATCH, &found) == S_OK && SUCCEEDED(found.As(&browser)) &&
        SUCCEEDED(browser->get_Document(&document)) && SUCCEEDED(document.As(&view)) && SUCCEEDED(view->get_Application(&application)) && SUCCEEDED(application.As(&shell)) &&
        shell->NameSpace(folder, &place) == S_OK && place->ParseName(name, &file) == S_OK && SUCCEEDED(file.As(&item)) &&
        item->ExtendedProperty(property, &number) == S_OK && SUCCEEDED(VariantChangeType(&number, &number, 0, VT_UI8));
    SysFreeString(name);
    SysFreeString(property);
    VariantClear(&folder);
    return told ? number.ullVal : 0;
}

// Explorer shows a picture of every clip, also of those that Windows cannot decode.
static void explorer() {
    puts("previews for Explorer");
    wchar_t system[MAX_PATH] = L"";
    GetSystemDirectoryW(system, MAX_PATH);
    const uint64_t windows = versionOf(std::wstring(system) + L"\\kernel32.dll"), ours = versionOf(root + L"\\bin\\FrameOverlay.exe");
    expect(windows >> 48 == 10 && ours > 1ull << 48 && ours < windows && !versionOf(appFolder() + L"\\tests.exe") && !versionOf(L"C:\\nothing.exe"), "programs tell their version: %llu.%llu.%llu", ours >> 48, ours >> 32 & 0xFFFF, ours >> 16 & 0xFFFF);
    const std::wstring folder = scratch + L"\\explorer", game = folder + L"\\A game";
    makeFolder(game);
    struct { const wchar_t *name, *color, *codec; uint32_t rgb; } made[] = {
        {L"\\A game\\first.mp4", L"red", L"libx265 -x265-params log-level=none", 0xFF0000}, {L"\\A game\\second.mp4", L"blue", L"libaom-av1 -cpu-used 8", 0x0000FF},
        {L"\\third.mp4", L"yellow", L"libx264", 0xFFFF00}, {L"\\late.mp4", L"white", L"libx265 -x265-params log-level=none", 0xFFFFFF}};
    auto encode = [&](const auto& m) {
        const std::wstring path = folder + m.name;
        DeleteFileW(path.c_str());
        // Every run gets files of its own: Windows would still know the pictures of the last one.
        return runTool(root + L"\\bin\\ffmpeg.exe", textf(L"-v error -nostdin -f lavfi -i color=%s:s=320x180:r=30:d=1 -threads 2 -c:v %s -pix_fmt yuv420p -y \"", m.color, m.codec) + path + L"\"", 20'000);
    };
    // What Explorer asks for, and the colour in the middle of the answer.
    auto look = [&](const std::wstring& path, int size) {
        ComPtr<IShellItemImageFactory> item;
        HBITMAP bitmap = nullptr;
        if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) || FAILED(item->GetImage({size, size}, SIIGBF_THUMBNAILONLY, &bitmap))) return -1;
        BITMAP shape{};
        GetObjectW(bitmap, sizeof shape, &shape);
        BITMAPINFO format{{sizeof(BITMAPINFOHEADER), shape.bmWidth, -shape.bmHeight, 1, 32, BI_RGB}};
        std::vector<uint32_t> pixels(size_t(shape.bmWidth) * shape.bmHeight);
        HDC screen = GetDC(nullptr);
        GetDIBits(screen, bitmap, 0, shape.bmHeight, pixels.data(), &format, DIB_RGB_COLORS);
        ReleaseDC(nullptr, screen);
        DeleteObject(bitmap);
        return shape.bmWidth == size && shape.bmHeight == size * 9 / 16 ? int(pixels[pixels.size() / 2 + shape.bmWidth / 2] & 0xFFFFFF) : -2;
    };
    auto alike = [](int a, uint32_t b) {
        for (int s = 0; s < 24; s += 8) if (a < 0 || std::abs(int(a >> s & 255) - int(b >> s & 255)) > 12) return false;
        return true;
    };
    // What the Explorer that runs here finds for a clip.
    ComPtr<IThumbnailCache> kept;
    check(CoCreateInstance(CLSID_LocalThumbnailCache, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&kept)), "LocalThumbnailCache");
    auto finds = [&](const std::wstring& path) {
        ComPtr<ISharedBitmap> picture;
        WTS_CACHEFLAGS quality{};
        WTS_THUMBNAILID id{};
        const uint64_t number = explorersNumber(path);
        memcpy(id.rgbKey, &number, sizeof number);
        return number && SUCCEEDED(kept->GetThumbnailByID(id, 96, &picture, &quality));
    };
    // Replaces a file by an exact copy, which Windows has never seen.
    auto renew = [](const std::wstring& path) {
        CopyFileW(path.c_str(), (path + L".copy").c_str(), FALSE);
        MoveFileExW((path + L".copy").c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING);
    };
    for (auto name : {L"\\A game\\other name.mp4", L"\\late.mp4"}) DeleteFileW((folder + name).c_str());
    for (int i = 0; i < 3; i++) expect(encode(made[i]), "a clip in %s", utf8(made[i].codec).substr(0, 9).c_str());
    const bool before[] = {hasPreview(folder + made[0].name), hasPreview(folder + made[1].name), hasPreview(folder + made[2].name)};
    const int alone[] = {look(folder + made[0].name, 256), look(folder + made[1].name, 256)};
    printf("  Windows alone: HEVC %s, AV1 %s\n", alone[0] < 0 ? "nothing" : "a picture", alone[1] < 0 ? "nothing" : "a picture");
    const bool runs = explorersNumber(folder + made[0].name) != 0;
    if (!runs) puts("  Explorer does not run here");
    expect(!before[0] && !before[1] && !before[2] && !(runs && finds(folder + made[0].name)), "at first there is nothing");
    PROCESS_MEMORY_COUNTERS_EX memory{sizeof memory};
    auto privately = [&] { GetProcessMemoryInfo(GetCurrentProcess(), (PROCESS_MEMORY_COUNTERS*)&memory, sizeof memory); return memory.PrivateUsage / 1048576.0; };
    const double bare = privately();
    {
        std::atomic<int> told = 0;
        Library library([&] { told++; });
        Ticks begin = now();
        library.open(folder);
        const bool all = until(15, [&] { return hasPreview(folder + made[0].name) && hasPreview(folder + made[1].name) && hasPreview(folder + made[2].name); });
        expect(all && library.files()->size() == 3, "all three have one after %.0f ms", double(now() - begin) / kMs);
        printf("  the program is %.1f MB larger now\n", privately() - bare);
        for (auto& m : made) if (&m != &made[3]) for (int size : {48, 96, 256}) {
            const int got = look(folder + m.name, size);
            expect(alike(got, m.rgb), "%s at %d: %06X", utf8(m.name + 1).c_str(), size, got);
        }
        if (runs) expect(finds(folder + made[0].name) && finds(folder + made[1].name) && finds(folder + made[2].name), "the Explorer that runs here finds them");
        // One that is saved later.
        encode(made[3]);
        begin = now();
        library.open(folder);
        const bool own = until(10, [&] { return hasPreview(folder + made[3].name); });
        expect(own, "a new clip has its own after %.0f ms", double(now() - begin) / kMs);
        // Another name.
        const std::wstring from = folder + made[0].name, to = game + L"\\other name.mp4";
        MoveFileExW(from.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING);
        expect(alike(look(to, 256), made[0].rgb), "another name takes it along");
        if (runs) expect(finds(to) && finds(folder + made[3].name), "Explorer finds these, too");
        // Somebody cleans up the disk. Here the files themselves are new ones for Windows.
        for (auto& path : {folder + made[3].name, folder + made[1].name}) renew(path);
        const bool gone = !hasPreview(folder + made[3].name) && !hasPreview(folder + made[1].name);
        library.open(folder);
        expect(gone && until(10, [&] { return hasPreview(folder + made[3].name) && hasPreview(folder + made[1].name); }), "after a clean-up they come back");
        // The versions before 1.8 gave Windows only the number that programs go by.
        const std::wstring late = folder + made[3].name, drawn = scratch + L"\\white.jpg";
        ComPtr<IThumbnailStreamCache> store;
        ComPtr<IStream> data;
        renew(late);
        const bool half = savePicture({320, 180, std::vector<uint32_t>(320 * 180, 0xFFFFFFFF)}, drawn, true) &&
            SUCCEEDED(SHCreateStreamOnFileEx(drawn.c_str(), STGM_READ | STGM_SHARE_DENY_WRITE, 0, FALSE, nullptr, &data)) &&
            SUCCEEDED(CoCreateInstance(__uuidof(ThumbnailStreamCache), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&store))) &&
            SUCCEEDED(store->SetThumbnailStream(late.c_str(), 0, {320, 180}, data.Get())) && alike(look(late, 256), made[3].rgb) && !hasPreview(late);
        library.open(folder);
        expect(half && until(10, [&] { return hasPreview(late); }) && (!runs || finds(late)), "one with the usual number alone gets the other one");
    }
    for (auto name : {L"\\A game\\other name.mp4", L"\\A game\\second.mp4", L"\\third.mp4", L"\\late.mp4"}) DeleteFileW((folder + name).c_str());
}

// NVIDIA's service, if this computer has it.
static void view() {
    puts("NVIDIA FrameView");
    if (!FrameView::installed()) return void(puts("  is not on this computer"));
    FrameCounter counter;
    counter.follow(GetCurrentProcessId(), true);
    auto view = std::make_unique<FrameView>(counter);
    const Ticks begin = now();
    view->run(true, true);
    // Pictures at a known pace, without any window.
    Graphics graphics;
    DXGI_SWAP_CHAIN_DESC1 desc{64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    ComPtr<IDXGISwapChain1> chain;
    check(graphics.factory()->CreateSwapChainForComposition(graphics.device(), &desc, nullptr, &chain), "swap chain");
    Readings r;
    double told = 0;
    for (int shown = 0; now() < begin + 8 * kSecond && !(told && now() > begin + Ticks((told + 1.5) * kSecond)); shown++) {
        while (now() < begin + shown * kSecond / 200) Sleep(1);
        chain->Present(0, 0);
        if (shown % 20) continue;
        view->read(r);
        if (!told && r.cpuTemperature > 0 && r.cpuPower > 0 && r.gpuVoltage > 0) told = double(now() - begin) / kSecond;
    }
    printf("  after %.1f s: processor %.0f C %.1f W, card %.0f mV\n", told, r.cpuTemperature, r.cpuPower, r.gpuVoltage);
    expect(r.view && r.cpuTemperature > 15 && r.cpuTemperature < 115 && r.cpuPower > 1 && r.cpuPower < 500 && r.gpuVoltage > 400 && r.gpuVoltage < 1500, "temperature, power and voltage");
    counter.measure(r, 2 * kSecond);
    printf("  %.1f fps of 200; %s\n", r.fps, counter.summary().c_str());
    const Ticks end = now();
    view.reset();
    expect(now() - end < 2 * kSecond, "it closes in %.0f ms", double(now() - end) / kMs);
}

// Shows pictures at a known pace, without any window, and expects the counter to find it. Needs the permission.
static void frames(int rate) {
    printf("counting frames at %d a second\n", rate);
    Graphics graphics;
    DXGI_SWAP_CHAIN_DESC1 desc{64, 64, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, 0};
    ComPtr<IDXGISwapChain1> chain;
    check(graphics.factory()->CreateSwapChainForComposition(graphics.device(), &desc, nullptr, &chain), "swap chain");
    FrameCounter counter;
    counter.follow(GetCurrentProcessId(), true);
    DWORD error = counter.start();
    expect(!error, "Windows allows it (%lu)", error);
    if (error) return;
    Ticks begin = now();
    int shown = 0;
    for (; now() < begin + 4 * kSecond; shown++) {
        while (now() < begin + shown * kSecond / rate) Sleep(0);
        chain->Present(0, shown % 50 == 25 ? DXGI_PRESENT_TEST : 0);
    }
    double real = shown * 49 / 50.0 / (double(now() - begin) / kSecond);
    counter.flush();
    Sleep(150);
    Readings r;
    counter.measure(r, 2 * kSecond);
    printf("  %.1f fps, %.2f ms, 1%% low %.1f, 0.1%% low %.1f, %zu points for the graph\n", r.fps, r.frameTime, r.low1, r.low01, counter.timeline(kSecond).shots.size());
    expect(std::fabs(r.fps - real) < real * 0.03, "%.1f were shown", real);
}

// ---------------------------------------------------------------- pictures of the interface, without any window

static Readings madeUpReadings() {
    Readings r;
    r.known = r.card = r.game = r.fan = r.clock = true;
    r.source = Readings::Program;
    r.gpuLoad = 97; r.gpuTemperature = 66; r.gpuClock = 2745; r.gpuPower = 187; r.vram = 6.3;
    r.gpuFan = 1480; r.gpuVoltage = 1065;
    r.cpuLoad = 41; r.cpuClock = 4985; r.cpuTemperature = 71; r.cpuPower = 78; r.ram = 14.2;
    r.view = true;
    r.fps = 241; r.frameTime = 4.1; r.low1 = 178; r.low01 = 121;
    r.time = (22 * 60 + 26) * 60 + 36;
    r.shortest = 3.7; r.longest = 13.2;
    return r;
}

// Ten seconds of a game that ended at this moment.
static std::vector<Shot> madeUpGraph(Ticks end, float usual = 3.7f, float stutter = 9) {
    std::vector<Shot> list;
    uint32_t noise = 7;
    for (Ticks at = end - 10 * kSecond; at < end;) {
        noise = noise * 1103515245 + 12345;
        const size_t i = list.size();
        const float ms = usual + (noise >> 16 & 255) * usual / 1100 + (i % 500 == 499 ? stutter : i % 733 == 700 ? stutter / 2 : 0);
        list.push_back({at += Ticks(ms * kMs), ms});
    }
    return list;
}

// The statistics as they lie on the screen, together with everything that moves in them.
// `box` tells how far they have come, from 0 to 1.
static Size paintStatistics(Canvas& c, const Readings& r, const std::vector<Shot>& shots, Ticks end, const Settings& s, float x, float y, Size room = {1200, 675}, float box = 1) {
    const Statistics what = arrangeStatistics(c, r, s, room);
    if (what.size.w <= 0) return {};
    c.shift(x, y);
    c.push({0, 0, what.size.w, what.size.h * box});
    drawStatistics(c, what, s);
    writeStatistics(c, what, s);
    if (what.graph.w > 0) {
        const Rect in = graphInside(c, what);
        const float speed = in.w / s.graphSpan;
        c.push(in);
        drawCurve(c, in, shots, end - s.graphSpan * kSecond, speed, curveTop(shots, end - s.graphSpan * kSecond, end), s, what.k);
        c.pop();
    }
    c.pop();
    c.shift(-x, -y);
    return what.size;
}

// A message some seconds after it has begun to come or to go. x is the edge of the screen.
static void paintMessage(Canvas& c, const Message& m, Color accent, float x, float y, bool right, double second, bool goes = false) {
    const Size size = messageSize(c, m);
    const float rim = 3, edge = 12, wide = size.w + rim + edge;
    const MessagePlace place = right ? MessagePlace{0, rim, wide, wide} : MessagePlace{edge, edge, -size.w - rim, -size.w};
    const MessageWay way = goes ? messageGoes(place) : messageComes(place, m.turns);
    const Color color = messageColor(m, accent);
    const float left = right ? x - wide : x, d = 2 * c.line();
    c.shift(left, y);
    c.push({0, 0, wide, size.h});
    const float strip = way.strip.at(second), box = way.box.at(second);
    c.fill({strip, 0, size.w + rim, size.h}, shade(color, 10), shade(color, -30));
    c.shift(box, 0);
    drawMessage(c, m, accent, size);
    if (m.turns) {
        auto context = c.graphics().context();
        D2D1_MATRIX_3X2_F before;
        context->GetTransform(&before);
        const float side = symbolSide(1 / c.pixel()) * c.pixel(), sx = d + 24, sy = 2 * d + (size.h - 3 * d) / 2;
        const Rect r = c.snap({sx - side / 2, sy - side / 2, side, side});
        context->SetTransform(D2D1::Matrix3x2F::Rotation(way.turn.at(second), {r.x + side / 2, r.y + side / 2}) * *D2D1::Matrix3x2F::ReinterpretBaseType(&before));
        drawSymbol(c, m, accent, {r.x, r.y, side, side});
        context->SetTransform(before);
    }
    c.shift(-box, 0);
    c.pop();
    c.shift(-left, -y);
}

// A daylight scene, the hardest background for light text.
static void scene(Canvas& c, float w, float h) {
    c.fill({0, 0, w, h * 0.55f}, rgb(0x5C9BD6), rgb(0xD9ECF7));
    c.fill({0, h * 0.55f, w, h * 0.45f}, rgb(0xB79A66), rgb(0x5D4A2F));
    for (int i = 0; i < 14; i++) c.fill({w * (i * 73 % 100) / 100, h * (0.28f + i % 5 * 0.05f), 90.f + i * 9, h * 0.35f}, rgb(0x8C7B5F + i * 0x050403), rgb(0x55472F));
}

static void savePainted(const wchar_t* name, int w, int h, float scale, const std::function<void(Canvas&)>& draw) {
    Graphics graphics(false);
    std::wstring path = scratch + L"\\" + name + L".png";
    savePicture(paint(graphics, w, h, scale, draw), path, false);
    printf("  %s\n", utf8(path).c_str());
}

static void pictureHud() {
    savePainted(L"hud", 1600, 900, 1.3333f, [&](Canvas& c) {
        scene(c, 1200, 675);
        Settings s;
        const Ticks end = 100 * kSecond;
        auto graph = madeUpGraph(end);
        auto r = madeUpReadings();
        paintStatistics(c, r, graph, end, s, 16, 16);
        s.statsLayout = Settings::Line;
        paintStatistics(c, r, graph, end, s, 16, 400);
        r.view = false;                                    // without NVIDIA's service
        s.gpuFan = s.lows01 = false;
        paintStatistics(c, r, graph, end, s, 16, 446);
        s.statsLayout = Settings::Vertical;
        s.color = 0x37A7F0;
        paintStatistics(c, r, graph, end, s, 250, 16);
        s.statsBack = 0;
        r.game = false;                                    // the desktop
        r.fps = 144, r.frameTime = 6.9, r.low1 = r.low01 = 144;
        paintStatistics(c, r, madeUpGraph(end, 6.95f, 0), end, s, 484, 16);
        s = {};
        s.statsScale = 150;
        s.ram = s.vram = s.gpuClock = s.gpuPower = s.gpuFan = s.cpuClock = s.graph = false;
        r = madeUpReadings();
        r.fps = r.low1 = r.low01 = r.frameTime = r.gpuVoltage = r.cpuPower = 0;  // nothing known yet
        paintStatistics(c, r, {}, end, s, 16, 490);
        drawIndicator(c, 83, 430, 520, true);
        drawIndicator(c, 3726, 530, 520, true);
        EngineEvent events[] = {{EngineEvent::RecordingStarted}, {EngineEvent::RecordingSaved, L"C:\\a.mp4", 95'000, 640'000'000}, {EngineEvent::ReplaySaved, L"C:\\a.mp4", 180'000, 1'350'000'000}, {EngineEvent::ReplayStarted},
                                {EngineEvent::ScreenshotSaved, L"C:\\Counter-Strike 2 2026-12-26 21-43-10.png"}, {EngineEvent::Problem, L"", 0, 0, "screen capture", 5}, {EngineEvent::ReplayEmpty, L"", 0, 0, "off"}};
        float y = 60;
        for (auto& e : events) {
            Message m = describe(e);
            const Color accent = rgb(e.kind == EngineEvent::ScreenshotSaved ? 0x37A7F0 : Settings().color);
            paintMessage(c, m, accent, 1200, y, true, 9);
            y += messageSize(c, m).h + 12;
        }
    });
    // Every arrangement, with what can be changed about it.
    savePainted(L"layouts", 2560, 1440, 1.3333f, [&](Canvas& c) {
        scene(c, 1920, 1080);
        const Ticks end = 100 * kSecond;
        const auto graph = madeUpGraph(end);
        const auto r = madeUpReadings();
        const Size room{1896, 1056};
        Settings s;
        float x = 12;
        for (int n : {1, 2, 3, 0}) {
            s.statsPerLine = n;
            s.graphStyle = n % 3;
            s.graphFirst = s.statsFramesFirst = n == 3;
            x += paintStatistics(c, r, graph, end, s, x, 60, room).w + 14;
        }
        s = {};
        s.statsLayout = Settings::Horizontal;
        float y = 60;
        for (int n : {2, 1, 3, 0}) {
            s.statsPerLine = n;
            s.graphStyle = (n + 1) % 3;
            s.graphFirst = n == 3;
            s.graph = n != 1;
            s.graphSize = n ? 100 : 150;
            y += paintStatistics(c, r, graph, end, s, 1000, y, room).h + 14;
        }
        s = {};
        s.statsLayout = Settings::Line;
        for (int style : {Settings::Curve, Settings::Area, Settings::Bars}) {
            s.graphStyle = style;
            s.graphFirst = s.statsFramesFirst = style == Settings::Area;
            y += paintStatistics(c, r, graph, end, s, 12, 700 + style * 50.f, room).h + 14;
        }
        s.statsScale = 200;                                // more than the screen has room for
        paintStatistics(c, r, graph, end, s, 12, 860, room);
        s = {};
        s.statsLayout = Settings::Bar;
        s.graphStyle = Settings::Area;
        paintStatistics(c, r, graph, end, s, 0, 0, {1920, 1080});
        s.statsX = 5000;
        s.card = false;
        paintStatistics(c, r, graph, end, s, 0, 940, {1920, 1080});
        s.statsX = 10000;
        s.statsBack = 40;
        s.card = true;
        s.processor = s.ram = false;
        paintStatistics(c, r, graph, end, s, 0, 990, {1920, 1080});
    });
}

// The strip of one line: next to its model at the same size, and as it lies on bright and dark games.
static void pictureLine() {
    Settings s;
    s.statsLayout = Settings::Line;
    s.statsFramesFirst = true;
    s.graph = false;
    Readings r = madeUpReadings();
    r.fps = 368;
    savePainted(L"line-model", 320, 102, 1.0667f, [&](Canvas& c) {
        c.fill({0, 0, 400, 102}, rgb(0x1B0C13));
        Settings few = s;
        few.lows = few.vram = few.ram = few.gpuTemperature = few.gpuClock = few.gpuPower = few.gpuVoltage = few.gpuFan = few.cpuTemperature = few.cpuClock = few.cpuPower = false;
        few.frameTime = false;
        few.lows01 = false;
        paintStatistics(c, r, {}, 0, few, 30, 5.625f);
        few.statsGlass = 0;
        paintStatistics(c, r, {}, 0, few, 30, 37.5f);
        few.statsGlass = 100;
        paintStatistics(c, r, {}, 0, few, 30, 69.375f);
    });
    savePainted(L"line", 1600, 700, 1.3333f, [&](Canvas& c) {
        scene(c, 1200, 525);
        const Ticks end = 100 * kSecond;
        const auto graph = madeUpGraph(end);
        c.fill({0, 262, 1200, 263}, rgb(0x1B0C13));
        for (float y : {10.f, 270.f}) {
            Settings mine = s;                             // as the user has it
            mine.statsScale = 80;
            mine.gpuTemperature = mine.gpuClock = mine.gpuVoltage = mine.gpuFan = mine.cpuClock = mine.ram = false;
            y += paintStatistics(c, r, graph, end, mine, 10, y).h + 10;
            mine.statsGlass = 0;
            y += paintStatistics(c, r, graph, end, mine, 10, y).h + 10;
            mine.statsGlass = 50;
            mine.graph = true;
            y += paintStatistics(c, r, graph, end, mine, 10, y).h + 10;
            mine.statsScale = 100;
            mine.color = 0x37A7F0;
            mine.graphFirst = true;
            mine.graphStyle = Settings::Area;
            y += paintStatistics(c, r, graph, end, mine, 10, y).h + 10;
            Settings all = s;                              // everything there is
            y += paintStatistics(c, r, graph, end, all, 10, y).h + 10;
            all.statsLayout = Settings::Bar;
            all.statsX = 5000;
            y += paintStatistics(c, r, graph, end, all, 0, y).h + 10;
            all.statsName = all.statsTime = false;
            all.statsLayout = Settings::Line;
            all.gpu = false;
            all.statsScale = 150;
            all.processor = false;
            y += paintStatistics(c, r, graph, end, all, 10, y).h + 10;
        }
    });
    savePainted(L"line-motion", 1000, 400, 1.3333f, [&](Canvas& c) {
        scene(c, 750, 300);
        float y = 10;
        for (double t : {0.03, 0.08, 0.15, 0.22, 0.3}) y += paintStatistics(c, r, {}, 0, s, 10, y, {1200, 675}, statisticsCome().at(t)).h + 10;
    });
}

// What the pictures cannot show: that everything fits, whatever is switched on, and how figures and pictures move.
static void statistics() {
    puts("statistics");
    Graphics graphics(false);
    int tried = 0, wrong = 0;
    std::string where;
    paint(graphics, 64, 64, 1.3333f, [&](Canvas& c) {
        Readings r = madeUpReadings();
        r.gpuLoad = 100, r.gpuTemperature = 104, r.fps = 1240, r.frameTime = 101.3, r.gpuFan = 10'400, r.vram = 100.4;
        for (int layout = 0; layout < 4; layout++)
            for (int n : {0, 1, 2, 3, 4})
                for (int what = 0; what < 64; what++) {
                    Settings s;
                    s.statsLayout = layout, s.statsPerLine = n;
                    s.frames = what & 1, s.graph = what & 2, s.card = what & 4, s.processor = what & 8, s.ram = what & 16;
                    s.graphFirst = s.statsFramesFirst = what & 32;
                    s.statsScale = what % 3 * 50 + 100, s.graphSize = what % 4 * 50 + 50, s.statsX = what * 157;
                    const Size room = layout == Settings::Bar ? Size{1280, 720} : Size{1256, 696};
                    const Statistics made = arrangeStatistics(c, r, s, room);
                    const bool any = s.frames || s.card || s.processor || s.ram;
                    tried++;
                    bool good = any == (made.size.w > 0) && made.size.w <= room.w + 0.01f && made.size.h <= room.h && made.held.x >= -0.01f && made.held.right() <= made.size.w + 0.01f;
                    good = good && (made.graph.w > 0) == (s.frames && s.graph) && (made.graph.w <= 0 || (made.graph.x >= 0 && made.graph.right() <= made.size.w && made.graph.y >= 0 && made.graph.bottom() <= made.size.h && made.graph.h > 8));
                    for (size_t i = 0; good && i < made.words.size(); i++) {
                        auto box = [&](const Statistics::Word& w) {  // the letters themselves
                            const float tall = 0.75f * w.font.size;
                            return Rect{w.place.x, w.place.y + c.baseline(w.font, w.place.h) - tall, c.measure(w.text, w.font), tall};
                        };
                        const Rect a = box(made.words[i]);
                        good = a.x >= 0 && a.right() <= made.size.w && a.y >= 0 && a.bottom() <= made.size.h;
                        auto apart = [&](const Rect& b) { return a.right() <= b.x + 0.5f || b.right() <= a.x + 0.5f || a.bottom() <= b.y + 0.5f || b.bottom() <= a.y + 0.5f; };
                        for (size_t j = i + 1; good && j < made.words.size(); j++) good = apart(box(made.words[j]));
                        if (good && made.graph.w > 0) good = apart(made.graph);
                    }
                    if (!good && !wrong++) where = "layout " + std::to_string(layout) + ", " + std::to_string(n) + " in a row, " + std::to_string(what);
                }
    });
    expect(!wrong, "%d arrangements, %d of them wrong %s", tried, wrong, where.c_str());

    // In one line everything has a neighbour that it could push aside.
    paint(graphics, 64, 64, 1.0667f, [&](Canvas& c) {
        Settings s;
        s.statsLayout = Settings::Line;
        Readings r = madeUpReadings();
        Rooms rooms;
        auto end = [&](double fps, double second) {
            r.fps = fps;
            return arrangeStatistics(c, r, s, {1900, 1000}, &rooms, Ticks(second * kSecond)).words.back().place.x;
        };
        const float two = end(99, 1), three = end(100, 1.05), still = end(99, 1.1), later = end(99, 4.9), back = end(99, 5.2), again = end(100, 5.3);
        expect(three > two + 4 && still == three && later == three && back == two && again == three, "a digit more moves the line once, not to and fro: %.1f %.1f %.1f %.1f %.1f %.1f", two, three, still, later, back, again);
        int names = 0, blurred = 0;
        for (auto& word : arrangeStatistics(c, r, s, {1900, 1000}).words)
            if (word.font.face == Face::Tiny) names++, blurred += !c.graphics().words(word.text, {7 / 1.0667f, Face::Tiny}, 1.0667f).dots;
        expect(names == 16 && !blurred, "the %d small names have letters of their own at this size", names);
        s.statsName = s.statsTime = false;
        const Statistics bare = arrangeStatistics(c, r, s, {1900, 1000});
        expect(bare.words.front().text == L"97%" && bare.words.back().text != L"22:26:36", "without the name and the time");
    });

    Readings shown, measured = madeUpReadings();
    approach(shown, measured, 0.05);
    const bool atOnce = shown == measured;
    measured.fps = 100, measured.gpuPower = 187.4, measured.cpuTemperature = 0;
    double last = shown.fps, longest = 0;
    int steps = 0;
    for (; steps < 100 && std::fabs(shown.fps - 100) >= 0.65; steps++) {
        approach(shown, measured, 0.05);
        longest = std::max(longest, last - shown.fps);
        if (shown.fps > last) longest = 1000;
        last = shown.fps;
    }
    expect(atOnce && steps > 5 && steps < 25 && longest < 60 && shown.gpuPower == 187 && shown.cpuTemperature == 0, "from 241 to 100 fps in %d steps, none over %.0f; a flicker of 0.4 W is not shown", steps, longest);

    const Motion way = Motion(10).to(50, 0.5, 1).to(0, 2, 1, Motion::Even);
    auto alike = [](float a, float b) { return std::fabs(a - b) < 0.01f; };
    expect(alike(way.at(0), 10) && alike(way.at(0.5), 10) && alike(way.at(1), 45) && alike(way.at(1.7), 50) && alike(way.at(2.25), 37.5f) && alike(way.at(9), 0) && alike(float(way.end()), 3), "a value on its way");
    const Motion rest = way.rest(2.25), other = way.times(-2, 100);
    expect(alike(rest.at(0), 37.5f) && alike(rest.at(0.375), 18.75f) && alike(rest.at(1), 0) && alike(other.at(1), 10) && alike(other.at(9), 100), "what is left of it, and the same way with other numbers");
    // Windows takes all of it, in a window that nobody ever sees.
    Graphics real;
    Layer layer(real, false);
    layer.place({0, 0, 300, 100});
    Sprite outer(real, layer.root()), inner(real, outer.visual());
    for (int i = 0; i < 3; i++) {
        outer.draw(300, 100 + i, 1.3333f, [&](Canvas& c) { drawBox(c, {0, 0, 225, 75}, 1); });
        inner.draw(200, 40, 1.3333f, [&](Canvas& c) { drawCurve(c, {0, 0, 150, 30}, madeUpGraph(now()), now() - 5 * kSecond, 30, 12, {}, 1); });
        outer.move(way, 0);
        outer.cut(0, way, 300, statisticsCome().times(100));
        inner.move(Motion(0).to(-80, 0, 2, Motion::Even), 0, now() - kSecond);
        inner.turn(Motion(0).to(-360, 0.2, 0.9), 100, 20);
        inner.fade(Motion(1).to(0.5f, 0.25, 0.3));
        real.commit();
        Sleep(30);
    }
    expect(!real.lost && !IsWindowVisible(layer.window()), "Windows takes the moving pictures");

    // The file of version 1.3 knows one line or a column only.
    const std::wstring file = dataFolder() + L"\\settings.ini";
    auto load = [&](const char* text) {
        FILE* f = _wfsopen(file.c_str(), L"wb", _SH_DENYNO);
        if (f) fputs(text, f), fclose(f);
        Settings s;
        s.load();
        return s;
    };
    const Settings old = load("statsLine=1\r\nstatsInterval=500\r\n"), column = load("statsLine=0\r\n");
    Settings made;
    made.statsLayout = Settings::Bar, made.graphStyle = Settings::Area, made.graphSpan = 10, made.panelPage = 4, made.panelTab = 1, made.panelCard = 2, made.megabits = 45, made.statsPerLine = 0, made.graphFirst = made.statsFramesFirst = true, made.graphSize = 150;
    made.save();
    Settings again;
    again.load();
    const Settings high = load("quality=2\r\nmegabits=60\r\n"), custom = load("quality=3\r\nmegabits=60\r\n");
    expect(old.statsLayout == Settings::Line && column.statsLayout == Settings::Vertical && !high.megabits && custom.megabits == 60 && again == made, "settings of the versions before, and those of this one");
    DeleteFileW(file.c_str());
}

// Single moments of what moves: a message that comes and goes, and the statistics that open and close.
static void pictureMotion() {
    const double comes[] = {0.05, 0.12, 0.18, 0.25, 0.35, 0.5, 0.7, 1.2}, goes[] = {0.05, 0.12, 0.2, 0.28};
    const Message saved = describe({EngineEvent::ReplaySaved, L"C:\\a.mp4", 180'000, 1'350'000'000});
    savePainted(L"motion-message", 1400, 960, 1.6f, [&](Canvas& c) {
        scene(c, 875, 600);
        const Color accent = rgb(Settings().color);
        float y = 8;
        for (bool right : {true, false}) {
            y = 8;
            for (bool leaves : {false, true})
                for (double t : leaves ? std::vector<double>(goes, std::end(goes)) : std::vector<double>(comes, std::end(comes))) {
                    const float edge = right ? 860.f : 15.f;
                    c.fill({right ? edge : edge - 2, y - 4, 2, 49}, rgb(0xFF00FF));   // the edge of the screen
                    paintMessage(c, saved, accent, edge, y, right, t, leaves);
                    c.text(textf(leaves ? L"-%.2f" : L"%.2f", t), {400, y, 70, 20}, {12, Face::Bold}, gray(255), Align::Center, Shadow::Around);
                    y += 49;
                }
        }
    });
    savePainted(L"motion-statistics", 1600, 900, 1.3333f, [&](Canvas& c) {
        scene(c, 1200, 675);
        const Ticks end = 100 * kSecond;
        const auto graph = madeUpGraph(end);
        float x = 10;
        for (double t : {0.03, 0.08, 0.15, 0.22, 0.3}) x += paintStatistics(c, madeUpReadings(), graph, end, {}, x, 12, {1200, 675}, statisticsCome().at(t)).w + 12;
        x = 10;
        for (double t : {0.04, 0.08, 0.12, 0.16, 0.18}) x += paintStatistics(c, madeUpReadings(), graph, end, {}, x, 345, {1200, 675}, statisticsGo().at(t)).w + 12;
    });
}

// A card and a monitor that can do everything.
static NvidiaState madeUpNvidia() {
    NvidiaState s;
    s.there = s.known = s.canScale = s.canSync = s.canColor = s.canVibrance = true;
    s.modes = std::make_shared<std::vector<ScreenMode>>(std::vector<ScreenMode>{{2560, 1440, 144}, {2560, 1440, 120}, {2560, 1440, 60}, {1920, 1080, 144}, {1920, 1080, 120}, {1920, 1080, 60}, {1680, 1050, 60},
                                                                                {1280, 960, 144}, {1280, 960, 75}, {1280, 960, 60}, {1280, 720, 60}, {800, 600, 75}, {800, 600, 60}});
    s.now.mode = s.modes->front();
    return s;
}

// Stands in for the program around the menu and writes down what is asked of it.
struct FakeHost : PanelHost {
    Settings now;
    PanelData shown;
    std::string calls;
    bool listening = false, watching = false;
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> previews;
    Graphics* graphics = nullptr;
    float width = 1920, height = 1080;
    FakeHost() {
        auto list = std::make_shared<std::vector<ClipFile>>();
        const wchar_t* games[] = {L"Counter-Strike 2", L"Counter-Strike 2", L"Roblox", L"Counter-Strike 2", L"Desktop", L"Minecraft", L"Roblox", L"Counter-Strike 2"};
        FILETIME t;
        GetSystemTimeAsFileTime(&t);
        uint64_t time = uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime;
        for (int i = 0; i < 27; i++) {
            ClipFile f;
            f.game = games[i % 8];
            f.name = f.game + L" 2026-12-24 18-20-11";
            f.path = textf(L"C:\\Clips\\%d.mp4", i);
            f.size = 1'350'000'000ull * (i * 37 % 11 + 1) / 8;
            f.milliseconds = 1000 * (30 + i * 53 % 240);
            f.time = time - i * 9ull * 3600 * 10'000'000;
            f.picture = i % 5 == 3;
            list->push_back(f);
        }
        shown.clips = list;
        shown.engine.replay = EngineStatus::Running;
        shown.engine.replaySeconds = 161;
        shown.engine.replayBytes = 1'200'000'000;
        shown.microphones = {{L"a", L"Microphone (TE-C)"}, {L"b", L"Microphone (Realtek High Definition Audio)"}};
        shown.screenWidth = 2560;
        shown.screenHeight = 1440;
        shown.refresh = 143.973;
        shown.freeBytes = 743'000'000'000;
        shown.microphoneLevel = 0.2f;
        shown.nvidia = madeUpNvidia();
    }
    const Settings& settings() override { return now; }
    PanelData look() override {
        shown.statistics = {};
        if (now.stats) {
            const float w = 214, h = 236, margin = 14;
            shown.room = {margin, margin, width - 2 * margin - w, height - 2 * margin - h};
            shown.statistics = {margin + shown.room.w * now.statsX / 10000, margin + shown.room.h * now.statsY / 10000, w, h};
        }
        return shown;
    }
    ID2D1Bitmap* preview(const ClipFile& f) override {
        int n = _wtoi(f.path.c_str() + 9);
        if (n % 9 == 7) return nullptr;
        auto& b = previews[f.path];
        if (!b) {
            std::vector<uint32_t> pixels(320 * 180);
            for (int y = 0; y < 180; y++) for (int x = 0; x < 320; x++) {
                uint32_t v = uint32_t((x / 20 + y / 20 + n) % 3 * 14 + y / 3);
                pixels[y * 320 + x] = (60 + n * 23 % 90 + v) << 16 | (70 + n * 41 % 80 + v / 2) << 8 | (80 + n * 59 % 100);
            }
            b = graphics->bitmap(320, 180, pixels.data());
        }
        return b.Get();
    }
    void change(const Settings& s) override { now = s; calls += "change "; }
    void record() override { calls += "record "; }
    void saveReplay() override { calls += "save "; }
    void play(const ClipFile&, bool cut) override { calls += cut ? "cut " : "play "; }
    void reveal(const ClipFile&) override { calls += "reveal "; }
    void remove(const ClipFile&) override { calls += "remove "; }
    void openFolder() override { calls += "folder "; }
    void chooseFolder() override { calls += "choose "; }
    void allowCounting() override { calls += "counting "; }
    void listen(bool on) override { listening = on; }
    void grabKeys(bool on) override { calls += on ? "grab " : "ungrab "; }
    void takeKeys(int) override { calls += "take "; }
    void close() override { calls += "close "; }
    // A clip that is played by the hand of the clock in the check.
    ComPtr<ID2D1Bitmap1> still;
    float dragged = 0;
    std::wstring watched;
    bool deleted = false;
    bool watch(const ClipFile& f, Ticks from, bool play) override {
        calls += play ? "watch " : "back ";
        watched = f.path;
        if (!deleted) shown.clip = {ClipPlayer::Status::Open, play && !f.picture, !f.picture, !f.picture, from, f.picture ? 0 : f.milliseconds * kMs, 2560, 1440};
        return !deleted;
    }
    void leave() override {
        calls += "leave ";
        shown.clip = {};
    }
    ID2D1Bitmap* picture() override { return still.Get(); }
    void run(bool on) override {
        calls += on ? "run " : "stop ";
        shown.clip.playing = on;
    }
    void seek(Ticks to, bool dragging) override {
        if (!dragging) calls += "seek ";
        shown.clip.position = to;
        dragged += dragging;
    }
    void voice(bool on) override { calls += on ? "voice " : "silence "; }
    void watchNvidia(bool on) override { watching = on; }
    void setNvidia(const NvidiaSettings& s) override { shown.nvidia.now = s, calls += "nvidia "; }
    void keepMode(bool keep) override { calls += keep ? "keep " : "undo "; }
};

static const std::wstring kFirstClip = L"C:\\Clips\\0.mp4";  // where the newest file of the gallery is

// The menu without a window, and a hand that finds its controls by their names.
struct Desk {
    const float w, h, scale;
    Graphics graphics{false};
    FakeHost host;
    Panel panel{host};
    Ticks time = kSecond;
    explicit Desk(float width = 1920, float height = 1080, float scale = 1) : w(width), h(height), scale(scale) {
        host.graphics = &graphics;
        host.width = w;
        host.height = h;
        host.now.replay = true;
        panel.opened(Panel::Page::Capture);
        draw(2);
    }
    Picture draw(int times, const std::function<void(Canvas&)>& behind = {}) {
        Picture picture = paint(graphics, (int)std::lround(w * scale), (int)std::lround(h * scale), scale, [&](Canvas& c) {
            for (int i = 0; i < times; i++) {
                if (behind) behind(c);
                panel.frame(c, w, h, time += kSecond / 60);
            }
        });
        panel.settle();
        return picture;
    }
    void drag(float x, float y, float toX, float toY) {
        panel.move(x, y);
        draw(3);
        panel.button(true);
        draw(1);
        panel.move(toX, toY);
        draw(3);
    }
    void release(int times = 30) {
        panel.button(false);
        draw(1);  // what was clicked is done after the picture
        draw(times);
    }
    void press(float x, float y) {
        drag(x, y, x, y);
        release();
    }
    template <class More = uint32_t> POINTFLOAT click(const char* name, More more = {}, uint32_t part = 0) {
        Rect r = panel.place(name, more, part);
        if (r.w <= 0) expect(false, "there is no %s in the menu", name);
        press(r.cx(), r.cy());
        return {r.cx(), r.cy()};
    }
    // Opens a list and takes one of its lines.
    void choose(const char* name, uint32_t line) {
        click(name);
        click("list", line);
    }
    bool there(const char* name, uint32_t more = 0) const { return panel.place(name, more).w > 0; }
    // A page anew, and one of its chapters if it has any.
    void open(Panel::Page page, int chapter = 0) {
        panel.opened(page, page == Panel::Page::Settings ? (Panel::Tab)chapter : Panel::Tab::Video);
        draw(3);
        if (page == Panel::Page::Nvidia) click("nv.page", (uint32_t)chapter);
    }
};

// Every gear, something in the box that it opens, and the page on which it is.
struct Gear { const char *name, *inside; Panel::Page page; int chapter = 0; };
static const Gear kGears[] = {
    {"replay.more", "length", Panel::Page::Capture}, {"mic.more", "mic.volume", Panel::Page::Capture}, {"sound.more", "sound.volume", Panel::Page::Capture},
    {"stats.more", "stats.scale", Panel::Page::Interface}, {"graph.more", "graph.span", Panel::Page::Interface}, {"messages.more", "messages.of", Panel::Page::Interface}, {"indicator.more", "indicator.corner", Panel::Page::Interface},
    {"nv.scaling.more", "nv.scaler", Panel::Page::Nvidia, (int)Panel::Card::Display}, {"nv.limit.more", "nv.quiet", Panel::Page::Nvidia, (int)Panel::Card::Games}, {"nv.sync.more", "nv.triple", Panel::Page::Nvidia, (int)Panel::Card::Games},
    {"nv.power.more", "nv.threads", Panel::Page::Nvidia, (int)Panel::Card::Games}, {"nv.textures.more", "nv.fxaa", Panel::Page::Nvidia, (int)Panel::Card::Games}, {"color", "color.bar", Panel::Page::Settings, (int)Panel::Tab::Menu}};

static void panel() {
    puts("menu");
    Desk d;
    auto& host = d.host;
    auto did = [&](const char* what, const std::string& expected) {
        expect(host.calls == expected, "%s: %s", what, host.calls.empty() ? "nothing" : host.calls.c_str());
        host.calls.clear();
    };
    d.click("replay");
    expect(!host.now.replay, "the replay can be switched off");
    did("replay", "change ");
    for (auto [name, call] : {std::pair{"save", "save "}, {"record", "record "}}) d.click(name), did(name, call);
    expect(!d.there("shot") && !d.there("snip"), "screenshots and the scissors have only their keys");

    // What lies behind the gears.
    for (auto& gear : kGears) {
        d.open(gear.page, gear.chapter);
        const bool before = d.there(gear.inside);
        d.click(gear.name);
        const bool opened = d.there(gear.inside);
        d.click(gear.name);
        const bool closed = !d.there(gear.inside);
        d.click(gear.name);
        d.panel.key(VK_ESCAPE, 0);
        d.draw(2);
        expect(!before && opened && closed && !d.there(gear.inside), "%s opens, closes and leaves with Esc", gear.name);
    }
    did("nothing else happened", "");
    d.panel.opened(Panel::Page::Capture);
    d.draw(3);
    d.click("replay.more");
    Rect bar = d.panel.place("length");
    d.drag(bar.x + 5, bar.cy(), bar.x + bar.w * 0.25f, bar.cy() + 30);
    did("dragging tells nothing yet", "");
    d.release();
    expect(host.now.replaySeconds >= 270 && host.now.replaySeconds <= 330 && host.now.replaySeconds % 15 == 0, "the replay keeps %d s", host.now.replaySeconds);
    did("letting go", "change ");
    d.click("mic");
    expect(!d.there("length") && !host.now.microphone, "a click elsewhere closes the box and still does its work");
    d.click("mic");
    d.click("mic.more");
    const bool heard = host.listening;
    d.click("sound");
    expect(heard && !host.listening && !host.now.systemSound, "the microphone is only listened to while its level is shown");
    host.calls.clear();
    d.click("replay.more");
    d.draw(40);
    const bool silent = d.panel.explained().empty();
    Rect inside = d.panel.place("length");
    d.panel.move(inside.cx(), inside.cy());
    d.draw(40);
    expect(silent && !d.panel.explained().empty(), "an open box explains itself, and what lies under it does not");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(2);

    // Whatever is pressed can be seen to be pressed, and comes to rest again.
    {
        Rect one = d.panel.place("save");
        auto look = [&](int frames) {
            const Picture p = d.draw(frames);
            uint64_t sum = 0;
            for (int y = int(one.y); y < int(one.bottom()); y++) for (int x = int(one.x); x < int(one.right()); x++) sum = sum * 31 + p.pixels[size_t(y) * p.width + x];
            return sum;
        };
        d.panel.move(one.cx(), one.cy());
        const uint64_t calm = look(30);
        d.panel.button(true);
        const uint64_t pressed = look(6);
        d.panel.button(false);
        look(1);
        const bool moves = d.panel.wait() == 0;
        const uint64_t after = look(40);
        expect(pressed != calm && moves && after == calm && d.panel.wait() > 0, "a pressed button looks pressed, springs back and comes to rest");
        // Both within one picture, as with a touch pad.
        d.panel.button(true);
        d.panel.button(false);
        look(1);
        expect(look(1) != calm && look(40) == calm, "the shortest click can be seen, too");
        host.calls.clear();
    }

    // Words that explain something come after a moment and go with a click.
    Rect at = d.panel.place("replay");
    d.panel.move(at.cx(), at.cy());
    d.draw(12);
    const bool early = !d.panel.explained().empty();
    d.draw(20);
    const bool late = !d.panel.explained().empty();
    d.panel.move(at.cx(), at.cy() - 60);
    d.draw(1);
    expect(!early && late && d.panel.explained().empty(), "explanations come after 0.4 s and go again");

    // The other pages move in.
    at = d.panel.place("tab", 1);
    d.drag(at.cx(), at.cy(), at.cx(), at.cy());
    d.panel.button(false);
    d.draw(2);
    const bool moving = d.panel.wait() == 0 && d.there("game") && !d.there("record");
    d.draw(18);
    expect(moving && d.panel.wait() > 0, "the next page moves in and comes to rest");

    // The gallery.
    const std::wstring roblox = L"C:\\Clips\\2.mp4", strike = L"C:\\Clips\\0.mp4";
    d.choose("game", 2);
    expect(d.panel.place("clip", roblox).w > 0 && !d.panel.place("clip", strike).w, "only the clips of one game");
    d.click("folder");
    did("the symbol opens the folder", "folder ");
    d.click("clip", roblox, 1);
    did("the clip in its folder", "reveal ");
    d.click("clip", roblox, 2);
    d.panel.key(VK_ESCAPE, 0);
    d.click("clip", roblox, 2);
    did("Esc keeps the clip", "");
    d.click("clip", roblox, 2);
    did("the second click deletes it", "remove ");
    d.click("clip", roblox, 2);
    at = d.panel.place("clip", roblox);
    d.panel.move(at.right() + 40, at.y);
    d.draw(3);
    d.click("clip", roblox, 2);
    did("whoever leaves has changed their mind", "");

    // A clip opens in the place of the list.
    d.click("clip", roblox);
    did("a click opens the clip", "watch ");
    expect(d.there("clip.play") && d.there("clip.time") && !d.there("game") && d.panel.wait() < 0.05, "it takes the place of the list");
    d.panel.key(VK_SPACE, 0);
    did("Space", "stop ");
    at = d.panel.place("clip.screen");
    d.press(at.cx(), at.cy());
    did("a click on the picture", "run ");
    bar = d.panel.place("clip.time");
    host.dragged = 0;
    d.drag(bar.x + 10, bar.cy(), bar.x + bar.w * 0.5f, bar.cy() + 60);
    expect(host.dragged == 2 && std::fabs(double(host.shown.clip.position) / host.shown.clip.length - 0.5) < 0.02, "the picture follows the hand on the timeline: %.0f places, now at %.2f", host.dragged, double(host.shown.clip.position) / host.shown.clip.length);
    did("the sound waits", "");
    d.release(2);
    did("letting go", "seek ");
    const Ticks was = host.shown.clip.position;
    d.panel.key(VK_LEFT, 0);
    d.panel.key(VK_LEFT, 0);
    expect(host.shown.clip.position == was - 10 * kSecond, "the arrow keys: %.1f s", double(host.shown.clip.position - was) / kSecond);
    did("two of them before the next picture", "seek seek ");
    d.panel.move(at.cx(), at.cy());
    d.panel.wheel(-2);
    d.draw(2);
    d.panel.key(VK_DOWN, 0);
    expect(host.now.clipVolume == 85, "wheel and keys change the volume: %d", host.now.clipVolume);
    d.click("clip.mute");
    const bool muted = host.now.clipMuted;
    d.click("clip.volume");
    expect(muted && !host.now.clipMuted && std::abs(host.now.clipVolume - 50) < 5, "silence, and with a click on the lane %d %%", host.now.clipVolume);
    host.calls.clear();
    d.click("clip.voice");
    d.click("clip.voice");
    did("the voice", "silence voice ");
    d.click("clip.cut");
    d.click("clip.folder");
    did("cutting and the folder", "cut reveal ");
    d.click("clip.bin");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(2);
    did("Esc keeps the clip", "");
    // Over the whole screen.
    auto quick = [&] {
        d.panel.button(true);
        d.draw(1);
        d.panel.button(false);
        d.draw(1);
    };
    d.panel.move(at.cx(), at.cy());
    d.draw(1);
    quick();
    quick();
    d.draw(30);
    did("two clicks: it goes on playing", "stop run ");
    expect(!d.there("tab") && d.there("clip.play") && d.panel.place("clip.screen").w == d.w, "the clip fills the screen");
    d.draw(int(60 * 2.5));
    const bool alone = !d.there("clip.play") && d.panel.pointer() == Panel::Pointer::None;
    d.panel.move(at.cx() + 3, at.cy());
    d.draw(12);
    expect(alone && d.there("clip.play") && d.panel.pointer() == Panel::Pointer::Arrow, "after a while of rest there is only the clip, until the mouse moves");
    d.panel.key(VK_SPACE, 0);
    d.draw(int(60 * 3));
    expect(d.there("clip.play") && d.panel.pointer() == Panel::Pointer::Arrow, "while it stands still, everything stays");
    host.calls.clear();
    d.press(10, 10);
    did("beside the bar is the picture, not the way out", "run ");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    const bool back = d.there("tab") && d.there("clip.play");
    d.panel.key('F', 0);
    d.draw(30);
    const bool again = !d.there("tab");
    d.panel.key(VK_F11, 0);
    d.draw(30);
    expect(back && again && d.there("tab"), "Esc, F and F11 leave the whole screen and come back to it");
    d.click("tab", 0);
    did("on another page it waits", "stop ");
    d.click("tab", 1);
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    did("Esc goes back to the list", "leave ");
    expect(d.there("game") && !d.there("clip.play"), "the list is there again");
    d.click("clip", std::wstring(L"C:\\Clips\\18.mp4"));
    expect(!d.there("clip.play") && !d.there("clip.cut") && d.there("clip.bin") && d.there("clip.screen"), "a screenshot has nothing to play and nothing to cut");
    host.calls.clear();
    d.click("clip.bin");
    d.click("clip.bin");
    d.draw(30);
    did("the second click deletes it", "leave remove ");
    d.panel.opened(Panel::Page::Capture);
    d.draw(2);
    d.click("latest");
    did("a click on the first page", "watch ");
    expect(d.there("clip.play") && !d.there("record"), "leads to the clip in the gallery");
    host.shown.clip.state = ClipPlayer::Status::Failed;
    host.shown.clip.playing = false;
    d.draw(2);
    d.click("clip.other");
    did("what cannot be shown opens in the player", "play ");
    d.click("clip.back");
    did("the arrow leads back", "leave ");

    // From clip to clip, in the order of the gallery.
    std::vector<std::wstring> every, one;
    for (auto& f : *host.shown.clips) {
        every.push_back(f.path);
        if (f.game == (*host.shown.clips)[2].game) one.push_back(f.path);
    }
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);
    d.click("clip", every[0]);
    d.panel.move(1, 1);
    d.draw(12);
    host.calls.clear();
    expect(!d.there("clip.way", 0) && d.there("clip.way", 1), "the newest clip has nothing before it");
    d.click("clip.way", 1u);
    did("the right arrow", "watch ");
    const bool second = host.watched == every[1] && d.there("clip.way", 0);
    d.panel.key(VK_NEXT, 0);
    d.draw(2);
    const bool third = host.watched == every[2];
    d.panel.key(VK_PRIOR, 0);
    d.draw(2);
    expect(second && third && host.watched == every[1], "one further with the arrow, one with Page Down, and Page Up goes back");
    d.click("clip.way", 0u);
    expect(host.watched == every[0], "the left arrow");
    host.calls.clear();
    d.panel.key(VK_PRIOR, 0);
    did("nothing before the first", "");
    at = d.panel.place("clip.way", 1);
    d.panel.move(at.cx(), at.cy());
    d.draw(40);
    expect(d.panel.explained() == dateText((*host.shown.clips)[1].time) + L"\nPage Down", "it tells where it leads: %s", utf8(d.panel.explained()).c_str());
    d.panel.key('F', 0);
    d.draw(30);
    at = d.panel.place("clip.way", 1);
    d.panel.move(at.cx(), at.cy());
    d.draw(int(60 * 3));
    expect(!d.there("tab") && d.there("clip.play") && at.right() < d.w && d.w - at.right() < 40, "in full screen it lies at the edge and stays while the pointer is on it");
    d.panel.button(true);
    d.draw(1);
    d.panel.button(false);
    d.draw(3);
    expect(host.watched == every[1] && !d.there("tab"), "the next one fills the screen, too");
    d.panel.move(d.w / 2, d.h / 3);
    d.draw(int(60 * 3));
    expect(!d.there("clip.play") && d.panel.pointer() == Panel::Pointer::None, "and goes away like everything else");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    // Only among the clips that are shown.
    d.choose("game", 2);
    d.click("clip", one[0]);
    d.draw(2);
    std::vector<std::wstring> went{host.watched};
    for (int i = 0; i < (int)every.size() + 3; i++) {
        d.panel.key(VK_NEXT, 0);
        d.draw(1);
        if (host.watched != went.back()) went.push_back(host.watched);
    }
    expect(went == one && !d.there("clip.way", 1), "of one game: %zu of %zu, and nothing behind the last", went.size(), one.size());
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    d.panel.key(VK_ESCAPE, 0);
    d.click("tab", 0);
    d.draw(30);
    host.calls.clear();
    d.click("latest");
    d.panel.key(VK_NEXT, 0);
    d.draw(2);
    expect(host.watched == every[1], "from the first page through all of them");
    // Screenshots have no time that the arrow keys could move.
    while (!(*host.shown.clips)[std::ranges::find(every, host.watched) - every.begin()].picture) d.panel.key(VK_NEXT, 0), d.draw(1);
    const auto shot = std::ranges::find(every, host.watched);
    d.panel.key(VK_RIGHT, 0);
    d.draw(1);
    const bool on = host.watched == shot[1];
    d.panel.key(VK_PRIOR, 0);
    d.draw(1);
    d.panel.key(VK_LEFT, 0);
    d.draw(1);
    expect(on && host.watched == shot[-1], "from a screenshot on with the arrow keys");
    host.calls.clear();
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);

    // The menu comes back as it was left.
    d.choose("game", 1);
    d.panel.move(d.w / 2, d.h / 2);
    d.panel.wheel(-1);
    d.draw(40);
    std::wstring low;
    for (auto& f : *host.shown.clips) if (f.game == L"Counter-Strike 2" && d.panel.place("clip", f.path).w > 0) low = f.path;
    const Rect place = d.panel.place("clip", low);
    auto reopen = [&] {
        d.panel.closed();
        host.shown.clip = {};
        d.panel.opened();
        d.draw(3);
    };
    reopen();
    expect(d.panel.place("clip", low) == place && !d.panel.place("clip", roblox).w, "the gallery opens at the same place, with the same game");
    d.click("clip", low);
    host.shown.clip.position = 7 * kSecond;
    d.draw(2);
    host.calls.clear();
    reopen();
    did("the clip is there again", "back ");
    expect(host.watched == low && d.there("clip.play") && host.shown.clip.position == 7 * kSecond && !host.shown.clip.playing, "and waits where it was stopped");
    d.click("tab", (uint32_t)Panel::Page::Settings);
    d.click("page", (uint32_t)Panel::Tab::Files);
    host.calls.clear();
    reopen();
    did("another page", "change ");
    Panel later(host);
    later.opened();
    paint(d.graphics, 1920, 1080, 1, [&](Canvas& c) { later.frame(c, 1920, 1080, kSecond), later.frame(c, 1920, 1080, 2 * kSecond); });
    expect(d.there("folder.change") && later.place("folder.change").w > 0, "the settings open where they were, and so they do after a restart of the program");
    d.click("tab", 1);
    did("the clip is still waiting in the gallery", "back ");
    d.panel.closed();
    host.shown.clip = {};
    host.deleted = true;
    d.panel.opened();
    d.draw(3);
    d.draw(30);
    expect(!d.there("clip.play") && d.there("game"), "a clip that has been deleted meanwhile leaves the list behind");
    host.deleted = false;
    d.panel.opened(Panel::Page::Capture);
    d.draw(2);
    d.click("sound.more");
    reopen();
    expect(d.there("sound.volume"), "even the box of a gear is open again");
    host.calls.clear();
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);

    // The statistics. Nothing in the menu switches them on, that is what the key is for.
    d.click("tab", 2);
    d.choose("stats.corner", 5);
    expect(host.now.statsX == 10000 && host.now.statsY == 10000 && !host.now.stats, "a corner for the statistics");
    d.choose("stats.layout", 1);
    d.click("stats.more");
    d.choose("stats.line", 4);
    d.click("stats.first");
    expect(host.now.statsLayout == Settings::Horizontal && host.now.statsPerLine == 0 && host.now.statsFramesFirst, "side by side, everything of a kind in one row, FPS first");
    d.choose("stats.layout", 2);
    d.click("stats.more");
    const int solid = host.now.statsBack;
    const Rect glass = d.panel.place("stats.back");
    d.press(glass.x + glass.w * 0.8f, glass.cy());
    d.release(2);
    d.click("stats.name");
    d.click("stats.time");
    expect(!d.there("stats.line") && host.now.statsBack == solid && host.now.statsGlass > 60 && !host.now.statsName && !host.now.statsTime, "one line has a background of its own (%d), a name and a time", host.now.statsGlass);
    d.choose("stats.layout", 1);
    d.choose("graph", 0);
    const bool none = !host.now.graph;
    d.choose("graph", 3);
    d.click("graph.more");
    d.choose("graph.span", 2);
    expect(none && host.now.graph && host.now.graphStyle == Settings::Bars && host.now.graphSpan == 10, "no graph, then bars over ten seconds");
    host.now.stats = true;
    d.panel.move(-1, -1);
    d.draw(2);
    at = d.panel.place("statistics");
    d.drag(at.cx(), at.cy(), at.cx() - 600, at.cy() - 300);
    const Rect dragged = d.panel.place("statistics");
    expect(std::fabs(at.x - dragged.x - 600) < 1.5f && std::fabs(at.y - dragged.y - 300) < 1.5f && d.panel.pointer() == Panel::Pointer::Move, "they follow the mouse: %.0f and %.0f", dragged.x - at.x, dragged.y - at.y);
    d.panel.move(dragged.cx() - 5000, dragged.cy() - 100);
    d.release(3);
    expect(host.now.statsX == 0 && host.now.statsY > 0, "to the edge and no further");
    host.now.stats = false;
    d.click("frames");
    expect(!host.now.frames, "a line less");
    host.now.frames = true;
    d.draw(2);
    host.calls.clear();
    d.click("card.parts");
    d.click("list", 4);
    d.click("list", 5);
    expect(!host.now.gpuVoltage && !host.now.gpuFan && host.now.gpuPower && d.there("list"), "a list of several stays open");
    did("two figures less", "change change ");
    host.shown.view = false;
    d.click("list", 4);
    d.panel.key(VK_ESCAPE, 0);
    d.draw(2);
    expect(!host.now.gpuVoltage && !d.there("list"), "without NVIDIA's service there is no voltage");
    did("Esc closes the list", "");
    host.shown.view = true;
    host.shown.counting = false;
    d.draw(2);
    d.click("counting");
    did("the button for the permission", "counting ");

    // What NVIDIA's driver is set to.
    auto& nv = host.shown.nvidia;
    auto& g = nv.now.games;
    const bool before = host.watching;
    d.click("tab", (uint32_t)Panel::Page::Nvidia);
    d.click("nv.page", (uint32_t)Panel::Card::Display);
    expect(!before && host.watching && d.there("nv.gsync"), "the driver is asked while its page is seen");
    host.calls.clear();
    d.choose("nv.size", 1);
    const bool same = nv.now.mode == ScreenMode{1920, 1080, 144};
    d.choose("nv.rate", 1);
    const bool slower = nv.now.mode == ScreenMode{1920, 1080, 120};
    d.choose("nv.size", 2);
    const bool only = nv.now.mode == ScreenMode{1680, 1050, 60};
    d.choose("nv.size", 3);
    expect(same && slower && only && nv.now.mode == ScreenMode{1280, 960, 60}, "another size keeps the rate if it can, otherwise it takes the highest");
    did("each of them once", "nvidia nvidia nvidia nvidia ");
    expect(!d.there("nv.keep"), "there is nothing to decide");
    nv.trial = 15;
    d.draw(3);
    d.click("nv.keep");
    d.click("nv.undo");
    d.click("nv.gsync");
    expect(!d.there("list"), "a new resolution waits for an answer, and G-SYNC waits for that");
    did("both answers", "keep undo ");
    nv.trial = 0;
    d.draw(3);
    d.choose("nv.gsync", 2);
    d.choose("nv.scaling", 3);
    d.click("nv.scaling.more");
    d.click("nv.scaler");
    const bool whole = nv.now.gsync == 2 && nv.now.scaling == 3 && !d.there("list");
    d.choose("nv.scaling", 1);
    d.click("nv.scaling.more");
    d.choose("nv.scaler", 1);
    expect(whole && nv.now.scaling == 1 && nv.now.scaler == 1, "only the card can enlarge by whole pixels, the rest the monitor does, too");
    nv.canSync = false;
    nv.now.scaling = -1;
    d.draw(3);
    d.click("nv.gsync");
    const bool shut = !d.there("list");
    d.click("nv.scaling");
    expect(shut && d.there("list", 4) && nv.now.scaling == -1, "what the monitor does not offer cannot be chosen, and what another program has chosen has a name, too");
    d.click("list", 0);
    expect(nv.now.scaling == 0, "from there it is one click to the others");
    nv.canSync = true;

    d.click("nv.page", (uint32_t)Panel::Card::Color);
    host.calls.clear();
    bar = d.panel.place("nv.vibrance");
    d.drag(bar.x + 5, bar.cy(), bar.x + bar.w * 0.8f, bar.cy());
    expect(std::abs(nv.now.colors.vibrance - 80) < 3 && !host.calls.empty(), "the colours follow the mouse at once: %d", nv.now.colors.vibrance);
    d.release();
    bar = d.panel.place("nv.gamma");
    d.press(bar.right() - 1, bar.cy());
    expect(nv.now.colors.gamma == 280, "gamma up to %d", nv.now.colors.gamma);
    d.click("nv.color.reset");
    expect(nv.now.colors == NvidiaColors{}, "and all of them go back");
    host.calls.clear();

    d.click("nv.page", (uint32_t)Panel::Card::Games);
    g.limit = 10;
    g.sync = -1;
    d.draw(30);
    expect(host.calls.empty() && g.limit == 10, "what the menu cannot show stays as it is until it is touched");
    bar = d.panel.place("nv.limit");
    d.drag(bar.x + 5, bar.cy(), bar.x + bar.w * 0.5f, bar.cy());
    did("dragging tells nothing yet", "");
    d.release();
    expect(g.limit > 120 && g.limit < 140, "a limit of %d FPS", g.limit);
    did("letting go", "nvidia ");
    d.drag(bar.x + 5, bar.cy(), bar.x - 20, bar.cy());
    d.release();
    expect(!g.limit, "to the left there is none");
    d.click("nv.limit.more");
    bar = d.panel.place("nv.quiet");
    d.press(bar.right() - 1, bar.cy());
    expect(g.quietLimit == 60, "and one for games in the background: %d", g.quietLimit);
    d.choose("nv.latency", 2);
    d.choose("nv.sync", 4);
    d.choose("nv.power", 1);
    d.choose("nv.textures", 3);
    d.choose("nv.cache", 6);
    d.click("nv.sync.more");
    d.click("nv.triple");
    d.click("nv.power.more");
    d.choose("nv.threads", 2);
    d.click("nv.textures.more");
    d.choose("nv.filter", 4);
    d.click("nv.fxaa");
    expect(g == NvidiaGames{.latency = 2, .quietLimit = 60, .sync = 4, .triple = true, .power = 1, .threads = 2, .textures = 20, .anisotropy = 16, .fxaa = true, .cache = -1}, "everything for games can be chosen");
    d.click("nv.games.reset");
    expect(g == NvidiaGames{}, "and goes back at once");
    d.panel.closed();
    d.panel.opened();
    d.draw(3);
    expect(host.now.panelCard == (int)Panel::Card::Games && d.there("nv.latency"), "the menu opens at the same chapter");
    nv.known = false;
    d.draw(3);
    const bool empty = d.there("nv.page") && !d.there("nv.latency");
    const Rect lower = d.panel.place("tab", (uint32_t)Panel::Page::Settings);
    nv.there = false;
    d.draw(30);
    expect(empty && d.there("record") && !d.there("tab", (uint32_t)Panel::Page::Nvidia) && d.panel.place("tab", (uint32_t)Panel::Page::Settings).y < lower.y && !host.watching, "without the driver there is no page for it");
    nv = madeUpNvidia();
    d.draw(3);
    host.calls.clear();

    // Settings.
    d.click("tab", (uint32_t)Panel::Page::Settings);
    auto type = [&](const char* text) {
        for (; *text; text++) d.panel.key(*text, 0);
        d.draw(2);
    };
    d.click("fps");
    type("75");
    did("typing tells nothing yet", "");
    d.panel.key(VK_RETURN, 0);
    d.draw(2);
    expect(host.now.fps == 75, "75 frames typed in: %d", host.now.fps);
    did("once", "change ");
    d.click("fps");
    type("2");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(2);
    expect(host.now.fps == 75 && host.calls.empty(), "Esc leaves it as it was, and the menu open");
    d.click("fps");
    d.panel.key(VK_END, 0);
    d.panel.key(VK_BACK, 0);
    for (int code : {VK_NUMPAD6, VK_NUMPAD1, VK_BACK, VK_NUMPAD0}) d.panel.key(code, 0);
    d.click("rate.mode");
    expect(host.now.fps == 60 && d.there("list"), "a click elsewhere takes it and does its own work: %d", host.now.fps);
    d.panel.key(VK_ESCAPE, 0);
    d.click("fps");
    type("500");
    d.panel.key(VK_RETURN, 0);
    d.draw(2);
    const bool most = host.now.fps == 0;
    d.click("fps");
    type("1");
    d.panel.key(VK_RETURN, 0);
    d.draw(2);
    expect(most && host.now.fps == 5, "more than the monitor shows means as many as it shows, and %d is the least", host.now.fps);
    host.now.fps = 90;
    d.draw(2);
    host.calls.clear();
    d.click("fps", 0u, 1);
    d.click("fps", 0u, 1);
    d.click("fps", 0u, 2);
    did("the little arrows wait for the last click", "");
    d.draw(60);
    expect(host.now.fps == 91, "and then it is %d", host.now.fps);
    did("told once", "change ");
    at = d.panel.place("fps", 0u, 2);
    d.drag(at.cx(), at.cy(), at.cx(), at.cy());
    d.draw(48);  // held down
    d.release(60);
    expect(host.now.fps < 85 && host.now.fps > 70, "held down it runs: %d", host.now.fps);
    d.click("fps");
    d.panel.key(VK_UP, 0);
    d.panel.wheel(1);
    d.draw(2);
    d.panel.wheel(1);
    d.draw(2);
    const int had = host.now.fps;
    d.panel.key(VK_RETURN, 0);
    d.draw(2);
    expect(host.now.fps == had + 3, "arrow keys and the wheel: %d after %d", host.now.fps, had);
    d.click("fps");
    type("48");
    d.panel.closed();
    expect(host.now.fps == 48, "what has been typed counts when the menu is closed, too");
    d.panel.opened();
    d.draw(3);
    host.now.fps = 120;
    host.now.codec = 1;
    d.choose("height", 0);
    d.panel.move(-1, -1);
    d.draw(30);
    const VideoShape huge = shapeOf(host.now.video(), 2560, 1440, 143.973);
    d.click("fps");
    type("60");
    d.panel.key(VK_RETURN, 0);
    d.draw(2);
    expect(host.now.height == 4320 && huge.width == 7680 && huge.height == 4320 && huge.fps == 40 && host.now.fps == 120, "8K is there, with as many pictures as the card manages: %.0f", huge.fps);
    d.choose("height", 1);
    const bool ultra = host.now.height == 2160;
    d.choose("height", 2);
    expect(ultra && host.now.height == 0, "4K, and the size of the monitor");
    host.now.codec = 0;
    const VideoShape wide_ = shapeOf({120, 4320, Codec::H264}, 2560, 1440, 144), long_ = shapeOf({0, 4320, Codec::HEVC}, 3440, 1440, 100), small_ = shapeOf({0, 720, Codec::H264}, 2560, 1440, 60);
    expect(wide_.width == 4096 && wide_.height == 2304 && long_.width == 8192 && long_.height == 3428 && small_.width == 1280 && small_.height == 720 && small_.fps == 60, "each codec has its own end: %d x %d, %d x %d", wide_.width, wide_.height, long_.width, long_.height);
    d.draw(2);
    host.calls.clear();
    d.click("height");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(2);
    expect(!d.there("list"), "Esc closes the list and not the menu");
    did("so far", "");
    d.click("height");
    at = d.panel.place("tab", 0);
    d.press(at.cx(), at.cy());
    expect(!d.there("list") && d.there("height"), "a click elsewhere closes the list, too, and does nothing else");
    bar = d.panel.place("megabits");
    d.drag(bar.x + 20, bar.cy(), bar.x + bar.w * 0.6f, bar.cy() + 30);
    d.release();
    expect(host.now.megabits > 110 && host.now.megabits < 135, "the bit rate dragged to %d", host.now.megabits);
    did("once", "change ");
    d.choose("rate.mode", 1);
    const bool average = host.now.video().mode == RateMode::Average;
    d.choose("rate.mode", 2);
    const bool variable = host.now.video().mode == RateMode::Variable;
    d.choose("rate.mode", 0);
    expect(average && variable && host.now.video().mode == RateMode::Constant, "ABR, VBR and CBR");
    const bool crisp = host.now.sharpColors;
    d.click("sharp");
    expect(crisp && !host.now.sharpColors, "sharp colors are there at first and can be switched off");
    host.calls.clear();

    d.click("page", (uint32_t)Panel::Tab::Keys);
    d.click("key", (uint32_t)kSaveKey);
    did("choosing a key", "grab ");
    d.panel.key('Q', 0);
    did("a letter alone is refused", "");
    d.panel.key(VK_MENU, MOD_ALT);
    d.panel.key(VK_F1, MOD_ALT);
    d.draw(2);
    expect(host.now.hotkeys[kSaveKey] == Hotkey{MOD_ALT, VK_F1} && !host.now.hotkeys[kShotKey].key, "the new key moved over from the screenshot");
    did("chosen", "ungrab change ");
    d.click("key", (uint32_t)kSaveKey);
    d.panel.key(VK_ESCAPE, 0);
    did("Esc only stops choosing", "grab ungrab ");
    d.draw(2);
    d.click("clear", (uint32_t)kSaveKey);
    expect(!host.now.hotkeys[kSaveKey].key, "a key can be taken away");
    did("taken away", "change ");
    d.click("key", (uint32_t)kSnipKey);
    d.panel.key(VK_LWIN, MOD_WIN);
    d.panel.key('S', MOD_WIN | MOD_SHIFT);
    d.draw(2);
    expect(host.now.hotkeys[kSnipKey] == Hotkey{MOD_WIN | MOD_SHIFT, 'S'} && !d.there("take", kSnipKey), "Win+Shift+S can be chosen");
    host.shown.taken[kSnipKey] = true;
    d.draw(2);
    expect(!d.there("take", kSnipKey), "what another program holds cannot be taken");
    host.shown.explorers[kSnipKey] = true;
    d.draw(2);
    host.calls.clear();
    at = d.panel.place("take", kSnipKey);
    d.panel.move(at.cx(), at.cy());
    d.draw(60);
    expect(d.panel.explained().find(L"Win+S goes") != std::wstring::npos, "the menu tells what it costs to take it from Windows");
    d.click("take", (uint32_t)kSnipKey);
    did("taken from Windows", "take ");
    host.shown.taken[kSnipKey] = host.shown.explorers[kSnipKey] = false;

    d.click("page", (uint32_t)Panel::Tab::Files);
    d.click("folder.change");
    d.click("folder.open");
    did("folders", "choose folder ");

    d.click("page", (uint32_t)Panel::Tab::Menu);
    d.click("color");
    at = d.panel.place("color.square");
    bar = d.panel.place("color.bar");
    d.drag(at.x + 5, at.cy(), at.right() + 50, at.y - 50);  // the strongest shade
    d.release(3);
    d.press(bar.cx(), bar.y + 1);
    expect((host.now.color >> 16) == 255 && (host.now.color & 0xFFFF) < 0x0F0F, "red: %06X", host.now.color);
    d.press(bar.cx(), bar.y + bar.h * 2 / 3);
    expect((host.now.color & 255) == 255 && (host.now.color >> 8) < 0x0F0F, "blue: %06X", host.now.color);
    d.press(at.x + 1, at.cy());
    const int gray = host.now.color;
    d.press(at.right() - 1, at.y + 1);
    expect(std::abs((gray & 255) - 128) < 6 && std::abs((gray >> 16) - 128) < 6 && (host.now.color & 255) > 250 && (host.now.color >> 8) < 0x0F0F, "gray %06X does not forget which colour it was: %06X", gray, host.now.color);
    d.panel.key(VK_ESCAPE, 0);
    host.calls.clear();

    // The window can be taken anywhere between the groups, changes its size at the corner, and stays on the screen.
    const Rect window = d.panel.area();
    d.press(window.x - 20, 500);
    did("beside the window", "close ");
    d.panel.key(VK_ESCAPE, 0);
    did("Esc", "close ");
    d.drag(window.cx(), window.y + 14, window.cx() + 120, window.y + 74);
    did("dragging tells nothing yet", "");
    d.release(2);
    Rect moved = d.panel.area();
    expect(std::fabs(moved.x - window.x - 120) < 1.5f && std::fabs(moved.y - window.y - 60) < 1.5f, "the window follows: %.0f and %.0f", moved.x - window.x, moved.y - window.y);
    did("letting go", "change ");
    d.drag(moved.cx(), moved.y + 14, 5000, 5000);
    d.release(2);
    moved = d.panel.area();
    expect(moved.right() <= d.w && moved.bottom() <= d.h, "but not over the edge of the screen");
    host.now.panelX = host.now.panelY = 0;
    host.calls.clear();
    d.draw(2);
    d.drag(window.right() - 6, window.bottom() - 6, window.right() + 94, window.bottom() + 74);
    expect(d.panel.pointer() == Panel::Pointer::Size, "the corner has a pointer of its own");
    did("nothing is told yet", "");
    d.release(2);
    Rect sized = d.panel.area();
    expect(std::fabs(sized.x - window.x) < 1.5f && std::fabs(sized.y - window.y) < 1.5f && std::fabs(sized.w - window.w - 100) < 2 && std::fabs(sized.h - window.h - 80) < 2, "the corner makes it larger: %.0f x %.0f", sized.w, sized.h);
    did("letting go", "change ");
    d.drag(sized.right() - 6, sized.bottom() - 6, sized.x, sized.y);
    d.release(2);
    sized = d.panel.area();
    expect(sized.w == Panel::kMinWidth && sized.h == Panel::kMinHeight && std::fabs(sized.x - window.x) < 1.5f, "or smaller, down to %.0f x %.0f", sized.w, sized.h);

    // Every word has room, also in the smallest window. Names that the user has chosen may be cut.
    std::vector<std::wstring> cut;
    Canvas::shortened = &cut;
    host.now = {};
    host.shown.taken[kShotKey] = true;
    nv.trial = 15;
    nv.now.gsync = 2;
    g.textures = 20;
    for (bool least : {true, false}) {
        if (least) host.now.panelWidth = (int)Panel::kMinWidth, host.now.panelHeight = (int)Panel::kMinHeight;
        else host.now = {};
        for (auto page : {Panel::Page::Capture, Panel::Page::Gallery, Panel::Page::Interface}) d.panel.opened(page), d.draw(3);
        for (int tab = 0; tab < (int)Panel::Tab::Count; tab++) d.open(Panel::Page::Settings, tab);
        for (int card = 0; card < (int)Panel::Card::Count; card++) d.open(Panel::Page::Nvidia, card);
        for (int i : {0, 3}) {
            d.panel.opened(Panel::Page::Gallery);
            d.draw(3);
            d.click("clip", textf(L"C:\\Clips\\%d.mp4", i));
        }
    }
    for (auto& gear : kGears) d.open(gear.page, gear.chapter), d.click(gear.name);
    host.now.statsLayout = Settings::Line;
    d.panel.opened(Panel::Page::Interface);
    d.draw(3);
    d.click("stats.more");
    Canvas::shortened = nullptr;
    std::erase_if(cut, [&](auto& s) { return s.starts_with(L"Microphone (") || s.starts_with(L"Counter-Strike") || s == host.now.clipFolder(); });
    std::ranges::sort(cut);
    cut.erase(std::ranges::unique(cut).begin(), cut.end());
    for (auto& s : cut) printf("        cut: %s\n", utf8(s).c_str());
    expect(cut.empty(), "every word has room");
}

// ---------------------------------------------------------------- NVIDIA's settings

// A driver that only remembers what it is told.
struct FakeDriver final : NvidiaDriver {
    std::atomic<int> slow = 0, writes = 0;   // so many ms a change takes, so often something was changed
    std::atomic<bool> stubborn = false, kept = false, resting = false;
    std::function<void()> changed;           // the resolution
    bool there() override { return true; }
    NvidiaState read(const std::wstring&) override {
        NvidiaState s = madeUpNvidia();
        s.now = look();
        return s;
    }
    bool write(const std::wstring&, const NvidiaSettings& from, const NvidiaSettings& to) override {
        Sleep(slow);
        if (stubborn) return false;
        const bool blinks = !(from.mode == to.mode);
        {
            std::lock_guard guard(lock_);
            if (blinks) has_.mode = to.mode;
            if (from.scaling != to.scaling) has_.scaling = to.scaling;
            if (from.scaler != to.scaler) has_.scaler = to.scaler;
            if (from.gsync != to.gsync) has_.gsync = to.gsync;
            if (!(from.colors == to.colors)) has_.colors = to.colors;
            if (!(from.games == to.games)) has_.games = to.games;
        }
        writes++;
        if (blinks && changed) changed();
        return true;
    }
    bool keep() override { return kept = true; }
    void rest() override { resting = true; }
    NvidiaSettings look() {
        std::lock_guard guard(lock_);
        return has_;
    }
private:
    std::mutex lock_;
    NvidiaSettings has_ = madeUpNvidia().now;
};

static void nvidia() {
    puts("NVIDIA's settings");
    bool good = true;
    for (int latency : {0, 1, 2}) for (int sync : {0, 1, 2, 3, 4}) for (int limit : {0, 60, 1000}) for (int textures : {-10, 0, 10, 20}) for (int filter : {0, 2, 16}) for (int cache : {0, 0x1400, -1}) {
        const NvidiaGames g{latency, limit, limit / 10, sync, sync == 2, cache ? 1 : 5, latency, textures, filter, filter > 0, cache};
        good &= gamesOf(numbersOf(g)) == g;
    }
    expect(good && gamesOf({}) == NvidiaGames{}, "what is chosen for games goes into the numbers of the driver and back, and without any it is as NVIDIA delivers it");
    const NvidiaGames odd = gamesOf({{0x00A879CF, 0x12345678}, {0x007BA09E, 3}});
    expect(odd.sync == -1 && odd.latency == -1 && !numbersOf(odd).contains(0x00A879CF) && !numbersOf(odd).contains(0x007BA09E), "what the menu has no name for is not written back");

    FakeDriver driver;
    std::atomic<int> news = 0;
    const std::wstring screen = L"\\\\.\\DISPLAY1";
    const ScreenMode usual{2560, 1440, 144}, other{1920, 1080, 144}, third{800, 600, 60};
    Nvidia::patience = 600 * kMs;
    {
        Nvidia nv(driver, [&] { news++; });
        const bool before = nv.state().known;
        nv.look(screen);
        expect(!before && until(2, [&] { return nv.state().known && news > 0; }) && nv.state().now == driver.look(), "the driver is asked on another thread, which tells when it knows");

        driver.slow = 30;
        bool followed = true;
        for (int v = 0; v <= 100; v++) {
            NvidiaSettings s = nv.state().now;
            s.colors.vibrance = v;
            nv.set(s);
            followed &= nv.state().now.colors.vibrance == v;
            Sleep(2);
        }
        expect(followed && until(2, [&] { return driver.look().colors.vibrance == 100; }) && driver.writes < 90, "while something is dragged the menu sees all 101 steps, the driver %d of them and the last one", driver.writes.load());

        driver.slow = 100;
        auto want = [&](const ScreenMode& mode) {
            NvidiaSettings s = nv.state().now;
            s.mode = mode;
            nv.set(s);
        };
        auto trial = [&] { return nv.state().trial > 0; };
        auto shows = [&](const ScreenMode& mode) { return until(3, [&] { return driver.look().mode == mode && nv.state().now.mode == mode && !nv.state().busy; }); };
        want(other);
        const bool busy = nv.state().busy && nv.changing(), tried = until(2, trial) && driver.look().mode == other;
        expect(busy && tried && shows(usual) && !trial() && !driver.kept, "a new resolution goes again if nobody answers");
        want(other);
        until(2, trial);
        nv.decide(true);
        const bool kept = until(2, [&] { return driver.kept.load(); });
        Sleep(800);
        expect(kept && shows(other) && !trial(), "it stays if the user wants it to");
        driver.kept = false;
        want(third);
        until(2, trial);
        want(usual);
        const bool next = until(2, [&] { return driver.look().mode == usual && !nv.state().busy; }) && trial();
        nv.decide(false);
        expect(next && shows(other) && !trial() && !driver.kept, "two of them one after the other: the answer is about both");
        want(third);
        until(2, trial);
        want(other);
        expect(shows(other) && !trial(), "whoever goes back needs no answer");
        driver.stubborn = true;
        want(usual);
        const bool refused = until(2, [&] { return nv.refused(); });
        expect(refused && !nv.refused() && shows(other) && !trial(), "what the driver refuses is told once, and the menu shows what there is");
        driver.stubborn = driver.resting = false;
        nv.rest();
        expect(until(2, [&] { return driver.resting.load(); }), "when nobody looks nothing stays in memory");
        nv.look(screen);
        want(third);
        until(2, trial);
    }
    expect(driver.look().mode == other, "the end of the program takes back what nobody has confirmed");
    Nvidia::patience = 15 * kSecond;

    // The real one goes every way but the last step, so that nothing changes on this computer. While somebody plays, the screen is not even asked.
    NvidiaDriver& real = NvidiaDriver::real();
    if (!real.there()) return void(puts("        this computer has no driver of NVIDIA"));
    const std::wstring log = dataFolder() + L"\\overlay.log", here = deviceOf(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const size_t lines = readAll(log).size();
    NvidiaDriver::rehearsal = true;
    const Ticks asked = now();
    const NvidiaState first = real.read(here);
    const double took = double(now() - asked) / kMs;
    const NvidiaSettings& s = first.now;
    auto tell = [](const NvidiaState& n) {
        const auto& [mode, scaling, scaler, gsync, c, g] = n.now;
        printf("        %zu resolutions, now %d x %d at %d Hz, scaling %d by %d%s\n", n.modes->size(), mode.width, mode.height, mode.hertz, scaling, scaler, n.canScale ? "" : " (fixed)");
        printf("        G-SYNC %d%s, brightness %d, contrast %d, gamma %d%s, vibrance %d, hue %d%s\n", gsync, n.canSync ? "" : " (not offered)", c.brightness, c.contrast, c.gamma, n.canColor ? "" : " (fixed)", c.vibrance, c.hue, n.canVibrance ? "" : " (fixed)");
        printf("        latency %d, limit %d and %d, V-Sync %d, triple %d, power %d, threads %d, textures %d, anisotropic %d, FXAA %d, cache %d\n", g.latency, g.limit, g.quietLimit, g.sync, g.triple, g.power, g.threads, g.textures, g.anisotropy, g.fxaa, g.cache);
    };
    tell(first);
    expect(first.known && first.there && std::ranges::find(*first.modes, s.mode) != first.modes->end(), "the real driver answers after %.0f ms", took);
    NvidiaSettings to = s;
    to.games = {2, 100, 30, 4, true, 1, 2, 20, 16, true, 0x1400};
    to.gsync = s.gsync ? 0 : 2;
    if (first.canColor) to.colors.brightness = 110, to.colors.contrast = 90, to.colors.gamma = 150;
    if (first.canVibrance) to.colors.vibrance = 70, to.colors.hue = 180;
    if (!Graphics::gentle) to.mode = first.modes->back();
    if (!Graphics::gentle && first.canScale) to.scaling = s.scaling == 1 ? 0 : 1, to.scaler = !s.scaler;
    expect(real.write(here, s, to) && (Graphics::gentle || real.keep()), "it would take everything that the menu can ask for");
    const NvidiaState last = real.read(here);
    expect(last.now == s, "and nothing has really changed");
    if (!(last.now == s)) tell(last);
    real.rest();
    NvidiaDriver::rehearsal = false;
    if (failures) printf("%s", readAll(log).substr(lines).c_str());
}

// ---------------------------------------------------------------- the scissors

// The scissors without a window, over a picture in which every pixel tells where it is.
struct Cutter : SnipHost {
    static constexpr int kWidth = 1600, kHeight = 900;
    static constexpr float kScale = 1.1667f;
    Graphics graphics{false};
    Settings now;
    std::string calls;
    std::unique_ptr<Snip> snip;
    Ticks time = kSecond;
    static uint32_t pixel(int x, int y) { return uint32_t(x << 12 | y); }
    explicit Cutter(std::vector<RECT> windows = {}, Picture still = {}) {
        if (still.pixels.empty()) {
            still = {kWidth, kHeight, std::vector<uint32_t>(size_t(kWidth) * kHeight)};
            for (int y = 0; y < kHeight; y++) for (int x = 0; x < kWidth; x++) still.pixels[size_t(y) * kWidth + x] = pixel(x, y);
        }
        snip = std::make_unique<Snip>(*this, graphics, std::move(still), std::move(windows), kScale);
        draw(10);
    }
    const Settings& settings() override { return now; }
    void change(const Settings& s) override { now = s; }
    void taken() override { calls += "taken ", snip->copied(); }
    void keep(bool ask) override { calls += ask ? "ask " : "keep "; }
    void again(int seconds) override { calls += "again" + std::to_string(seconds) + " "; }
    void close() override { calls += "close "; }

    Picture draw(int times = 2) {
        Picture picture = paint(graphics, kWidth, kHeight, kScale, [&](Canvas& c) {
            for (int i = 0; i < times; i++) snip->frame(c, kWidth / kScale, kHeight / kScale, time += kSecond / 60);
        });
        snip->settle();
        return picture;
    }
    void to(int x, int y) { snip->move((x + 0.5f) / kScale, (y + 0.5f) / kScale); }
    // The button goes down at the first place and up at the last one. A picture is drawn now and then, as in real life.
    void drag(std::initializer_list<POINT> way) {
        POINT last = *way.begin();
        to(last.x, last.y);
        draw();
        snip->button(true);
        for (POINT p : way) {
            const int steps = std::max(1l, std::max(std::abs(p.x - last.x), std::abs(p.y - last.y)) / 5);
            for (int i = 1; i <= steps; i++) to(last.x + (p.x - last.x) * i / steps, last.y + (p.y - last.y) * i / steps);
            draw(1);
            last = p;
        }
        snip->button(false);
        draw(8);
    }
    void press(int x, int y) { drag({{x, y}}); }
    void click(const char* name, uint32_t more = 0) {
        const Rect r = snip->place(name, more);
        if (r.w <= 0) return expect(false, "there is no %s", name);
        press(int(r.cx() * kScale), int(r.cy() * kScale));
    }
    bool there(const char* name) const { return snip->place(name).w > 0; }
    // How many pixels differ from the picture, not counting those closer than that to a line.
    static int strange(const Picture& p, int left, int top, D2D1_POINT_2F a = {-9999, -9999}, D2D1_POINT_2F b = {-9999, -9999}, float near_ = 0) {
        int n = 0;
        for (int y = 0; y < p.height; y++)
            for (int x = 0; x < p.width; x++) {
                if ((p.pixels[size_t(y) * p.width + x] & 0xFFFFFF) == pixel(left + x, top + y)) continue;
                const float px = left + x + 0.5f, py = top + y + 0.5f, dx = b.x - a.x, dy = b.y - a.y, length = dx * dx + dy * dy, t = length > 0 ? std::clamp(((px - a.x) * dx + (py - a.y) * dy) / length, 0.f, 1.f) : 0;
                if (std::hypot(px - a.x - dx * t, py - a.y - dy * t) > near_) n++;
            }
        return n;
    }
};

static void snipping() {
    puts("scissors");
    using B = Cutter;
    auto did = [&](B& b, const char* what, const std::string& expected) {
        expect(b.calls == expected, "%s: %s", what, b.calls.empty() ? "nothing" : b.calls.c_str());
        b.calls.clear();
    };
    auto sized = [](const Picture& p, int w, int h) { return p.width == w && p.height == h; };
    B b;
    expect(b.there("snip.close") && b.snip->pointer() == Controls::Pointer::Cross && !b.snip->chosen(), "nothing is chosen yet");
    b.press(300, 300);
    expect(!b.snip->chosen(), "a click alone takes nothing");
    b.drag({{100, 50}, {400, 90}, {739, 409}});
    Picture piece = b.snip->piece();
    expect(b.snip->chosen() && sized(piece, 640, 360) && !piece.clear && !B::strange(piece, 100, 50), "a rectangle, %d x %d, every pixel is right", piece.width, piece.height);
    did(b, "it is taken at once", "taken ");
    expect(b.there("snip.copy") && !b.there("snip.delay"), "now there is something to draw with");
    b.drag({{1500, 899}, {1599, 700}, {900, 500}});
    piece = b.snip->piece();
    expect(sized(piece, 601, 400) && !B::strange(piece, 900, 500), "beside it another one begins, in any direction: %d x %d", piece.width, piece.height);
    b.drag({{1000, 600}, {1400, 800}});
    expect(sized(b.snip->piece(), 601, 400) && b.snip->changed(), "but not from inside, there it draws");
    b.calls.clear();

    // Drawing.
    B c;
    c.drag({{100, 100}, {699, 499}});
    c.calls.clear();
    expect(!c.snip->changed(), "the clipboard has it");
    c.click("snip.ink", 4);
    expect(c.now.penColor == 0x2F9BFF, "another colour");
    c.drag({{200, 200}, {500, 200}});
    piece = c.snip->piece();
    const D2D1_POINT_2F from{200.5f, 200.5f}, until_{500.5f, 200.5f};
    expect(c.snip->changed() && !B::strange(piece, 100, 100, from, until_, 2 + 1.5f), "a line, and nothing else has changed");
    auto at = [&](const Picture& p, int x, int y) { return p.pixels[size_t(y - 100) * p.width + x - 100] & 0xFFFFFF; };
    expect(at(piece, 350, 200) == 0x2F9BFF && at(piece, 350, 199) == 0x2F9BFF, "in the colour of the pen: %06X", at(piece, 350, 200));
    c.click("snip.tool", 1);
    c.drag({{200, 300}, {500, 300}});
    piece = c.snip->piece();
    const uint32_t below = B::pixel(350, 300), mark = at(piece, 350, 300);
    bool mixed = true, least = true;
    for (int k = 0; k < 24; k += 8) {
        mixed = mixed && std::abs(int(mark >> k & 255) - int(std::lround((below >> k & 255) * 0.55 + (0xFFEB3B >> k & 255) * 0.45))) <= 1;
        least = least && (mark >> k & 255) == std::min(below >> k & 255, 0xFFEB3Bu >> k & 255);
    }
    expect(mixed || least, "the marker lets the picture through: %06X on %06X", mark, below);
    c.snip->key('Z', MOD_CONTROL);
    piece = c.snip->piece();
    const bool undone = at(piece, 350, 300) == below && at(piece, 350, 200) == 0x2F9BFF;
    c.snip->key('Y', MOD_CONTROL);
    expect(undone && at(c.snip->piece(), 350, 300) == mark, "undo and redo");
    c.click("snip.tool", 2);
    c.drag({{350, 180}, {350, 240}});
    piece = c.snip->piece();
    const bool rubbed = at(piece, 250, 200) == B::pixel(250, 200) && at(piece, 350, 300) == mark;
    c.click("snip.undo");
    expect(rubbed && at(c.snip->piece(), 250, 200) == 0x2F9BFF, "the eraser takes a whole line away, and undo brings it back");
    c.drag({{350, 180}, {350, 320}});
    expect(!B::strange(c.snip->piece(), 100, 100), "it takes everything on its way");
    c.snip->key('Z', MOD_CONTROL);
    c.click("snip.tool", 0);
    c.snip->straight(true);
    c.drag({{200, 400}, {350, 460}, {500, 400}});
    c.snip->straight(false);
    piece = c.snip->piece();
    expect(at(piece, 350, 400) == 0x2F9BFF && at(piece, 350, 455) == B::pixel(350, 455), "with Shift the line is straight");
    c.press(1400, 800);
    expect(sized(c.snip->piece(), 600, 400) && c.snip->pointer() == Controls::Pointer::Arrow, "a slip beside the piece does not cost the drawing");
    c.drag({{699, 499}, {719, 529}});
    piece = c.snip->piece();
    expect(sized(piece, 620, 430) && at(piece, 350, 200) == 0x2F9BFF, "a corner makes the piece larger, the drawing stays: %d x %d", piece.width, piece.height);
    c.drag({{99, 300}, {149, 300}});
    expect(sized(c.snip->piece(), 570, 430), "an edge makes it smaller");
    c.snip->copied();
    expect(!c.snip->changed(), "copied as it is");
    c.calls.clear();
    c.snip->key('S', MOD_CONTROL);
    c.snip->key('S', MOD_CONTROL | MOD_SHIFT);
    c.snip->key('N', MOD_CONTROL);
    c.snip->key(VK_RETURN, 0);
    c.snip->key('C', MOD_CONTROL);
    did(c, "the keys", "keep ask again0 close close ");
    for (auto name : {"snip.save", "snip.saveas", "snip.new", "snip.copy", "snip.close"}) c.click(name);
    did(c, "and the symbols", "keep ask again0 close close ");
    c.to(300, 300);
    c.snip->button(true);
    c.to(400, 300);
    c.snip->key(VK_ESCAPE, 0);
    c.snip->button(false);
    c.draw();
    did(c, "Esc stops a line that has begun", "");
    c.snip->key(VK_ESCAPE, 0);
    did(c, "and closes otherwise", "close ");
    c.snip->back();
    c.draw(10);
    expect(!c.snip->chosen() && c.there("snip.delay"), "the right button goes back to choosing");
    c.snip->back();
    did(c, "and out", "close ");
    expect(Settings().penWidth == 4 && c.now.penColor == 0x2F9BFF, "the colour is remembered");

    // Any shape.
    B f;
    f.click("snip.mode", 1);
    f.drag({{400, 100}, {700, 500}, {100, 500}, {400, 100}});
    piece = f.snip->piece();
    auto solid = [&](int x, int y) { return piece.pixels[size_t(y) * piece.width + x] >> 24; };
    expect(piece.clear && std::abs(piece.width - 601) < 4 && std::abs(piece.height - 401) < 4, "a triangle, in a box of %d x %d", piece.width, piece.height);
    expect(!solid(5, 5) && !solid(piece.width - 5, 5) && solid(300, 300) == 255 && (piece.pixels[size_t(300) * piece.width + 300] & 0xFFFFFF) == B::pixel(400 + 300 - piece.width / 2, 100 + 300), "transparent around it, untouched in it");
    const Picture white = onWhite(piece);
    expect((white.pixels[size_t(5) * piece.width + 5] & 0xFFFFFF) == 0xFFFFFF && (white.pixels[size_t(300) * piece.width + 300] & 0xFFFFFF) == (piece.pixels[size_t(300) * piece.width + 300] & 0xFFFFFF) && !white.clear, "white for those who know nothing of that");
    // The files, read by somebody else.
    const std::wstring file = scratch + L"\\snip.png";
    auto read = [&](const Picture& p, const wchar_t* format, int bytes) {
        savePicture(p, file, false);
        const std::string raw = tool(L"ffmpeg.exe", L"-v error -i \"" + file + L"\" -f rawvideo -pix_fmt " + format + L" -");
        DeleteFileW(file.c_str());
        return raw.size() == size_t(p.width) * p.height * bytes ? raw : std::string();
    };
    std::string raw = read(piece, L"bgra", 4);
    int off = raw.empty() ? -1 : 0;
    for (size_t i = 0; i < raw.size() / 4 && off >= 0; i++) {
        const uint8_t* q = (const uint8_t*)&raw[i * 4];
        const uint32_t p = piece.pixels[i], a = p >> 24;
        off = std::max(off, std::abs(int(q[3]) - int(a)));
        for (int k = 0; k < 3; k++) off = std::max(off, std::abs(int(std::lround(q[k] * a / 255.0)) - int(p >> 8 * k & 255)));
    }
    expect(off >= 0 && off <= 1, "the PNG knows what is transparent (off by %d)", off);
    f.now.snipMode = Snip::Rectangle;

    // Windows.
    B w({{200, 100, 700, 500}, {400, 300, 1200, 800}, {0, 0, 1600, 900}});
    w.click("snip.mode", 2);
    w.to(450, 350);
    w.draw();
    w.press(450, 350);
    expect(sized(w.snip->piece(), 500, 400) && !B::strange(w.snip->piece(), 200, 100), "the window on top");
    w.press(1100, 700);
    expect(sized(w.snip->piece(), 800, 500) && !B::strange(w.snip->piece(), 400, 300), "the one behind it");
    w.snip->back();
    w.draw(10);
    w.calls.clear();
    w.click("snip.full");
    w.draw(3);
    expect(sized(w.snip->piece(), 1600, 900) && !B::strange(w.snip->piece(), 0, 0), "the whole screen");
    raw = read(w.snip->piece(), L"bgr0", 4);
    int wrong = raw.empty() ? -1 : 0;
    for (size_t i = 0; i < raw.size() / 4 && wrong >= 0; i++) wrong += (*(const uint32_t*)&raw[i * 4] & 0xFFFFFF) != B::pixel(int(i % 1600), int(i / 1600));
    expect(!wrong, "and its PNG has every pixel (%d wrong)", wrong);
    did(w, "taken once", "taken ");

    // Without drawing, and after a while.
    B q;
    q.click("snip.edit");
    q.drag({{10, 10}, {200, 200}});
    did(q, "without drawing it closes by itself", "taken close ");
    B delay;
    delay.click("snip.delay");
    delay.click("list", 2);
    did(delay, "the delay", "again3 ");
    delay.click("snip.delay");
    delay.press(800, 500);
    expect(!delay.snip->chosen() && !delay.there("list"), "a click beside the list only closes it");
    const Rect symbol_ = delay.snip->place("snip.delay");
    delay.snip->move(symbol_.cx(), symbol_.cy());
    delay.snip->button(true);
    delay.snip->button(false);
    delay.draw();
    expect(delay.there("list"), "a click faster than a picture opens it, too");
    // Over the whole screen and at its edges the symbols stay where they can be reached.
    for (auto way : {std::pair{POINT{0, 0}, POINT{1599, 899}}, {{0, 0}, {60, 40}}, {{1500, 860}, {1599, 899}}, {{0, 860}, {40, 899}}, {{800, 0}, {860, 899}}}) {
        B e;
        e.drag({way.first, way.second});
        const Rect left = e.snip->place("snip.tool", 0), right = e.snip->place("snip.close");
        const bool in = left.x >= 4 && right.right() <= B::kWidth / B::kScale - 4 && left.y >= 4 && left.bottom() <= B::kHeight / B::kScale - 4;
        if (!in) expect(false, "the symbols are out of reach: %.0f %.0f %.0f", left.x, left.y, right.right());
    }
}

// What other programs find in the clipboard. It is that of a window station of its own, so that the user's stays as it is.
static void clipboard() {
    puts("clipboard");
    const HWINSTA apart = CreateWindowStationW(nullptr, 0, WINSTA_ALL_ACCESS, nullptr);
    wchar_t name[128] = L"";
    DWORD size = 0;
    if (!apart || !SetProcessWindowStation(apart) || !GetUserObjectInformationW(GetProcessWindowStation(), UOI_NAME, name, sizeof name, &size) || !_wcsicmp(name, L"WinSta0")) return expect(false, "no place for the check: %lu", GetLastError());
    const HDESK desk = CreateDesktopW(L"Checks", nullptr, nullptr, 0, GENERIC_ALL, nullptr);
    if (!desk || !SetThreadDesktop(desk)) return expect(false, "no desktop for the check: %lu", GetLastError());
    const HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
    constexpr int kWidth = 333, kHeight = 201;  // rows that have to be filled up
    Picture picture{kWidth, kHeight, std::vector<uint32_t>(size_t(kWidth) * kHeight)};
    for (int i = 0; i < kWidth * kHeight; i++) picture.pixels[i] = Cutter::pixel(i % kWidth, i / kWidth);
    const Bytes png = packPicture(picture, false);
    const Ticks begin = now();
    expect(owner && copyPicture(owner, picture, png), "it takes the picture in %.1f ms", double(now() - begin) / kMs);
    if (!OpenClipboard(owner)) return expect(false, "it does not open: %lu", GetLastError());
    HGLOBAL packed = GetClipboardData(RegisterClipboardFormatW(L"PNG"));
    expect(packed && GlobalSize(packed) >= png.size() && !memcmp(GlobalLock(packed), png.data(), png.size()), "the PNG for the programs of today");
    // What a program gets that asks for an ordinary bitmap, as Paint does.
    HBITMAP bitmap = (HBITMAP)GetClipboardData(CF_BITMAP);
    BITMAPINFO format{{sizeof(BITMAPINFOHEADER), kWidth, -kHeight, 1, 32, BI_RGB}};
    std::vector<uint32_t> pixels(picture.pixels.size());
    HDC screen = CreateCompatibleDC(nullptr);
    const int rows = bitmap ? GetDIBits(screen, bitmap, 0, kHeight, pixels.data(), &format, DIB_RGB_COLORS) : 0;
    DeleteDC(screen);
    int wrong = 0;
    for (size_t i = 0; i < pixels.size(); i++) wrong += (pixels[i] & 0xFFFFFF) != picture.pixels[i];
    expect(rows == kHeight && !wrong, "the bitmap for all others: %d rows, %d pixels wrong", rows, wrong);
    CloseClipboard();
    DestroyWindow(owner);
}

static bool until(double seconds, const std::function<bool()>& good) {
    for (Ticks end = now() + Ticks(seconds * kSecond); now() < end; Sleep(15)) if (good()) return true;
    return good();
}

// How long every thread of this process has been working, in processor cycles.
struct ThreadWork { std::string name; uint64_t cycles = 0; };
static std::map<DWORD, ThreadWork> threadWork() {
    static auto query = (NTSTATUS(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG))GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread");
    std::map<DWORD, ThreadWork> list;
    Handle snapshot(CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0));
    THREADENTRY32 entry{sizeof entry};
    for (BOOL more = Thread32First(snapshot.get(), &entry); more; more = Thread32Next(snapshot.get(), &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId()) continue;
        Handle thread(OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID));
        ThreadWork work;
        if (!thread || !QueryThreadCycleTime(thread.get(), &work.cycles)) continue;
        PWSTR name = nullptr;
        if (SUCCEEDED(GetThreadDescription(thread.get(), &name)) && *name) work.name = utf8(name);
        LocalFree(name);
        // Threads without a name belong to Windows or the driver: say whose they are.
        void* start = nullptr;
        HMODULE module = nullptr;
        wchar_t file[MAX_PATH] = L"";
        if (work.name.empty() && query && !query(thread.get(), 9, &start, sizeof start, nullptr) &&
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCWSTR)start, &module) && GetModuleFileNameW(module, file, MAX_PATH))
            work.name = "(" + utf8(wcsrchr(file, L'\\') + 1) + ")";
        list[entry.th32ThreadID] = std::move(work);
    }
    return list;
}

// ---------------------------------------------------------------- clips in the menu

// Every picture of these clips carries its own number, written as bright and dark fields: twelve digits
// and four fields that are always the same. The sound rises, so that no two moments of it are alike.
static double tone(int track, double at) {
    const double game = 0.3 * std::sin(6.283185 * (200 + 150 * at) * at), voice = 0.2 * std::sin(6.283185 * 3000 * at);
    return track == 0 ? game + voice : track == 1 ? game : voice;
}

static void numberedClip(const std::wstring& path, int c, int frames, const std::function<void(int)>& during = {}) {
    Bench bench;
    const int fps = 120;
    const Ticks origin = 5000 * kSecond + 4321, begin = origin + 100 * kMs;
    std::mutex lock;
    std::vector<VideoPacket> made;
    VideoEncoder encoder(bench.device.Get(), {(Codec)c, 1280, 720, fps * 1000, 1'000, 20'000'000, 4}, [&](EncodedFrame&& f) {
        std::lock_guard guard(lock);
        made.push_back({std::move(f.data), f.index, f.key, begin + f.index * kSecond / fps});
    });
    AacEncoder all(192'000), game(192'000), voice(192'000);
    AacEncoder* encoders[] = {&all, &game, &voice};
    Recording recording(path, encoder.format(), {{"All sound", 192'000, all.config()}, {"Game", 192'000, game.config()}, {"Microphone", 192'000, voice.config()}}, begin, nullptr);
    Converter converter(bench.device.Get(), 1280, 720);
    converter.setSource({16, 9});
    int64_t block = 0, out[3] = {};
    for (int i = 0; i < frames; i++) {
        auto view = bench.image(16, 9, [&](int x, int) { return (x < 12 ? i >> x & 1 : ~x & 1) ? 0xFFFFFFFF : 0xFF000000; });
        feed(encoder, converter, view.Get(), i);
        for (; packetTime(origin, block + 1) <= begin + i * kSecond / fps; block++)
            for (int e = 0; e < 3; e++) {
                std::vector<int16_t> pcm(kAudioFrame * 2);
                for (uint32_t k = 0; k < kAudioFrame; k++) pcm[k * 2] = pcm[k * 2 + 1] = int16_t(32767 * tone(e, double(block * kAudioFrame + k) / kAudioRate));
                encoders[e]->encode(pcm.data(), [&](Shared data) {
                    SoundPacket packet{std::move(data), out[e]++, true};
                    recording.sound(e, packet, packetTime(origin, packet.number));
                });
            }
        std::vector<VideoPacket> batch;
        {
            std::lock_guard guard(lock);
            batch.swap(made);
        }
        for (auto& p : batch) recording.video(p);
        if (during) during(i);
    }
    encoder.drain();
    for (auto& p : made) recording.video(p);
}

// The same from other programs: pictures that refer to later ones, another kind of sound, other tables in the file.
static void foreignClip(const std::wstring& path, int frames, const wchar_t* how, const wchar_t* size = L"1280:720", int fps = 60) {
    DeleteFileW(path.c_str());
    tool(L"ffmpeg.exe", textf(L"-v error -y -f lavfi -i \"color=black:s=32x18:r=%d,format=yuv420p,geq=lum='if(lt(X,24),if(mod(floor(N/pow(2,floor(X/2))),2),235,16),if(mod(floor(X/2),2),16,235))':cb=128:cr=128,scale=%s:flags=neighbor\" "
                                L"-f lavfi -i \"aevalsrc='0.3*sin(2*PI*(200+150*t)*t)':s=44100\" -frames:v %d -t %f ", fps, size, frames, double(frames) / fps) + how + L" \"" + path + L"\"");
}

// ---------------------------------------------------------------- films that are saved by the player

// A sum over every picture of a film, one line each.
static std::vector<std::string> sums(const std::wstring& path) {
    std::vector<std::string> list;
    const std::string text = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -map 0:v -fps_mode passthrough -f framemd5 -");
    for (size_t at = 0; at < text.size();) {
        const size_t end = std::min(text.find('\n', at), text.size());
        if (text[at] != '#') list.push_back(text.substr(text.rfind(' ', end) + 1, end - text.rfind(' ', end) - 1));
        at = end + 1;
    }
    return list;
}

// Parts of a recording without encoding it again: every picture in its place, and those that were copied the same to the last bit.
static void cutting(int c) {
    printf("parts of a film, %s\n", kCodecs[c]);
    const std::wstring from = scratch + textf(L"\\cut%d.mp4", c), stream = scratch + textf(L"\\cut%d.ivf", c), to = scratch + textf(L"\\cut%d-parts.mp4", c);
    DeleteFileW(from.c_str());
    numberedClip(from, c, 500);
    // Without a key frame inside, across one, a single picture, and one that begins with a key frame and goes on to the end.
    const std::vector<FilmPart> parts{{37, 100}, {130, 250}, {251, 252}, {360, 500}};
    const Ticks begin = now();
    bool done = false;
    {
        Handle file(CreateFileW(stream.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
        FilmPipe pipe(file.get());
        try {
            done = cutFilm(from, parts, pipe);
        } catch (const Failure& f) { expect(false, "%s %08lx", f.what.c_str(), f.code); }
    }
    expect(done, "324 pictures in %.0f ms, 174 of them made anew by an encoder that describes them like the recording", (now() - begin) / 1e4);
    const std::string complaints = tool(L"ffmpeg.exe", (c == 1 ? L"-v warning -y -c:v hevc -i \"" : L"-v warning -y -i \"") + stream + L"\" -c copy " + (c == 1 ? L"-tag:v hvc1 " : L"") + L"\"" + to + L"\"", true);
    expect(complaints.empty(), "ffmpeg takes the stream without a word %s", complaints.c_str());
    const auto was = sums(from), is = sums(to);
    std::vector<size_t> numbers_;
    for (auto& part : parts) for (size_t n = part.first; n < part.end; n++) numbers_.push_back(n);
    size_t same = 0, wrong = 0;
    for (size_t i = 0; i < std::min(is.size(), numbers_.size()); i++) {
        const size_t n = numbers_[i];
        const bool copied = (n >= 240 && n < 250) || n >= 360;
        if (is[i] == was[n]) same++;
        else if (copied) wrong++;
    }
    expect(is.size() == numbers_.size() && was.size() == 500 && !wrong && same >= 150, "%zu pictures of %zu, %zu the same to the last bit, %zu copied ones are not", is.size(), numbers_.size(), same, wrong);
    std::wstring chosen;
    for (auto& part : parts) chosen += (chosen.empty() ? L"" : L"+") + textf(L"between(n,%zu,%zu)", part.first, part.end - 1);
    const std::string likeness = tool(L"ffmpeg.exe", L"-v error -i \"" + from + L"\" -i \"" + to + L"\" -lavfi \"[0:v]select='" + chosen + L"',settb=1/120,setpts=N[a];[1:v]settb=1/120,setpts=N[b];[a][b]psnr=stats_file=-\" -f null -");
    double worst = 99;
    int compared = 0;
    for (size_t at = 0; (at = likeness.find("psnr_y:", at)) != std::string::npos; at += 7, compared++) worst = std::min(worst, likeness.compare(at + 7, 3, "inf") ? atof(likeness.c_str() + at + 7) : 99.0);
    expect(compared == (int)numbers_.size() && worst > 40, "the others look like those of the recording, the worst with %.1f dB", worst);
    const std::string about = tool(L"ffprobe.exe", L"-v error -show_entries stream=codec_name,avg_frame_rate,r_frame_rate,nb_frames,duration,color_space,color_range -of compact=p=0 \"" + to + L"\"");
    expect(about.find("avg_frame_rate=120/1") != std::string::npos && about.find("duration=2.700000") != std::string::npos, "%s", about.substr(0, about.find('\r')).c_str());
}

// For a person: how a film would be cut, and whether its encoder is known here.
static void cutTry(const std::wstring& path, size_t first, size_t end) {
    Handle file(CreateFileW((scratch + L"\\cut-try.ivf").c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, 0, nullptr));
    FilmPipe pipe(file.get());
    const Ticks begin = now();
    const bool done = cutFilm(path, {{first, end}}, pipe);
    printf("  %s in %.0f ms, %lld pictures\n", done ? "cut" : "not possible", (now() - begin) / 1e4, pipe.pictures());
}

// Raw pictures, 4:2:0 in three planes, go in, and the large ones in P010 come out: the encoder's NV12 would hide the small things.
struct ForYouTube {
    Bench bench;
    Enlarger enlarger;
    UINT W, H;
    ComPtr<ID3D11Texture2D> picture, copy;
    ComPtr<ID3D11RenderTargetView> luma, chroma;
    explicit ForYouTube(const Enlarger::Plan& plan) : enlarger(bench.device.Get(), plan), W(plan.toWidth), H(plan.toHeight) {
        D3D11_TEXTURE2D_DESC desc{W, H, 1, 1, DXGI_FORMAT_P010, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        check(bench.device->CreateTexture2D(&desc, nullptr, &picture), "P010 texture");
        D3D11_RENDER_TARGET_VIEW_DESC target{DXGI_FORMAT_R16_UNORM, D3D11_RTV_DIMENSION_TEXTURE2D};
        check(bench.device->CreateRenderTargetView(picture.Get(), &target, &luma), "luma view");
        target.Format = DXGI_FORMAT_R16G16_UNORM;
        check(bench.device->CreateRenderTargetView(picture.Get(), &target, &chroma), "chroma view");
        desc.Usage = D3D11_USAGE_STAGING;
        desc.BindFlags = 0;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        check(bench.device->CreateTexture2D(&desc, nullptr, &copy), "copy");
    }
    void draw(const Bytes& from) { enlarger.draw(from.data(), luma.Get(), chroma.Get()); }
    Bytes made(const Bytes& from) {
        draw(from);
        bench.context->CopyResource(copy.Get(), picture.Get());
        D3D11_MAPPED_SUBRESOURCE map;
        check(bench.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "copy");
        Bytes to;
        for (UINT y = 0; y < H * 3 / 2; y++) to.insert(to.end(), (const uint8_t*)map.pData + size_t(y) * map.RowPitch, (const uint8_t*)map.pData + size_t(y) * map.RowPitch + 2 * W);
        bench.context->Unmap(copy.Get(), 0);
        return to;
    }
};

// The site makes a third of the size out of it with Keys' cubic curve, drawn out over twelve points.
static void forYouTube() {
    puts("films made ready for YouTube");
    const int w = 320, h = 180;
    uint32_t dice = 7;
    auto random = [&](int span) { return int((dice = dice * 1664525 + 1013904223) >> 16) % span; };
    // How it looks when it has been there. The colours are looked at in one row, because the filter moves them down a little.
    auto after = [&](const Bytes& large, bool colour) {
        const int step = colour ? 2 : 1, cw = w / step, ch = h / step;
        const uint16_t* from = (const uint16_t*)large.data() + (colour ? size_t(9) * w * h : 0);
        double weights[11], all = 0;
        for (int d = -5; d <= 5; d++) {
            const double x = std::abs(d) / 3.0;
            all += weights[d + 5] = x < 1 ? 1.5 * x * x * x - 2.5 * x * x + 1 : -0.5 * x * x * x + 2.5 * x * x - 4 * x + 2;
        }
        std::vector<double> seen(size_t(cw) * ch);
        for (int y = 2; y < ch - 2; y++) for (int x = 2; x < cw - 2; x++) for (int j = -5; j <= 5; j++) for (int i = -5; i <= 5; i++)
            seen[size_t(y) * cw + x] += weights[j + 5] * weights[i + 5] / (all * all) * from[size_t(3 * y + 1 + j) * 3 * w + size_t(3 * x + 1 + i) * step] / 257;
        return seen;
    };
    Bytes noise(size_t(w) * h * 3 / 2);
    for (int i = 0; i < w * h; i++) noise[i] = uint8_t(88 + random(80));  // nothing is harder than that
    for (int x = 0; x < w / 2; x++) for (int y = 0, u = 88 + random(80), v = 88 + random(80); y < h / 2; y++) noise[size_t(w) * h + size_t(y) * w / 2 + x] = uint8_t(u), noise[size_t(w) * h * 5 / 4 + size_t(y) * w / 2 + x] = uint8_t(v);
    ForYouTube same({w, h, 3 * w, 3 * h}), crisper({w, h, 3 * w, 3 * h, false, true});
    const Bytes large = same.made(noise);
    const auto light = after(large, false), tint = after(large, true);
    double worst = 0, sum = 0, colour = 0;
    int n = 0;
    for (int y = 4; y < h - 4; y++) for (int x = 4; x < w - 4; x++, n++) {
        const double off = std::fabs(light[size_t(y) * w + x] - noise[size_t(y) * w + x]);
        worst = std::max(worst, off), sum += off;
    }
    for (int x = 4; x < w / 2 - 4; x++) colour = std::max(colour, std::fabs(tint[size_t(h / 4) * w / 2 + x] - noise[size_t(w) * h + size_t(h / 4) * w / 2 + x]));
    expect(worst < 2.5 && sum / n < 0.5 && colour < 2.5, "what the site makes of the large picture is the small one again: off by %.2f of 255 on average and %.1f at most, the colour by %.1f", sum / n, worst, colour);
    // Faint texture on the left, strong texture on the right, nothing between. Its grains are two points wide.
    Bytes texture(noise.size(), 128);
    for (int y = 0; y < h; y += 2) for (int x = 0; x < w / 3; x += 2) for (int i = 0, faint = 127 + random(3), strong = 88 + random(80); i < 4; i++) {
        texture[size_t(y + i / 2) * w + x + i % 2] = uint8_t(faint);
        texture[size_t(y + i / 2) * w + w - 1 - x - i % 2] = uint8_t(strong);
    }
    const auto arrives = after(crisper.made(texture), false);
    auto strength = [&](auto& of, int from) {
        double s = 0, q = 0;
        for (int y = 20; y < h - 20; y++) for (int x = from; x < from + 60; x++) {
            const double v = of[size_t(y) * w + x];
            s += v, q += v * v;
        }
        const double c = (h - 40) * 60.0;
        return std::sqrt(std::max(q / c - s / c * s / c, 0.0));
    };
    const double faint = strength(arrives, 20) / strength(texture, 20), strong = strength(arrives, w - 80) / strength(texture, w - 80), none = strength(arrives, w / 2 - 30);
    expect(faint > 1.06 && faint < 1.12 && strong > 1.04 && strong < 1.08 && none < 0.05, "or a crisper one: faint texture gets %.2f times as strong, strong texture %.2f times, and where there is none, nothing appears", faint, strong);
}

// Raw pictures through the filter for YouTube, for a comparison with something else. Tells how long the card needs, too.
static void enlargeFilm(const std::wstring& from, const std::wstring& to, Enlarger::Plan plan) {
    ForYouTube filter(plan);
    FILE *in = _wfsopen(from.c_str(), L"rb", _SH_DENYNO), *out = _wfsopen(to.c_str(), L"wb", _SH_DENYNO);
    if (!in || !out) throw Failure{E_INVALIDARG, "files"};
    Bytes data(size_t(plan.width) * plan.height * 3 / 2);
    int n = 0;
    for (; fread(data.data(), 1, data.size(), in) == data.size(); n++) {
        const Bytes large = filter.made(data);
        fwrite(large.data(), 1, large.size(), out);
    }
    fclose(in);
    fclose(out);
    // The time that the card takes for one, measured over many.
    const D3D11_QUERY_DESC question{D3D11_QUERY_EVENT, 0};
    ComPtr<ID3D11Query> query;
    filter.bench.device->CreateQuery(&question, &query);
    const Ticks begin = now();
    for (int i = 0; i < 100; i++) filter.draw(data);
    filter.bench.context->End(query.Get());
    BOOL over = FALSE;
    while (filter.bench.context->GetData(query.Get(), &over, sizeof over, 0) == S_FALSE) std::this_thread::yield();
    printf("  %d pictures, %.2f ms each\n", n, (now() - begin) / 1e4 / 100);
}

// What the menu does with a clip, without the menu.
struct Viewer {
    Graphics graphics{false};
    std::atomic<int> news = 0;
    ClipPlayer clip{[this] { news++; }};
    std::vector<uint32_t> pixels;
    int w = 0, h = 0;
    std::vector<int> seen;               // the numbers of the pictures, each once
    bool fetch(Ticks at = now()) {
        auto bitmap = clip.picture(graphics, at);
        if (bitmap) {
            auto size = bitmap->GetPixelSize();
            w = size.width, h = size.height;
            ComPtr<ID2D1Bitmap1> copy;
            check(graphics.context()->CreateBitmap(size, nullptr, 0, D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)), &copy), "copy");
            check(copy->CopyFromBitmap(nullptr, bitmap, nullptr), "copy");
            D2D1_MAPPED_RECT data{};
            check(copy->Map(D2D1_MAP_OPTIONS_READ, &data), "copy");
            pixels.resize(size_t(w) * h);
            for (int y = 0; y < h; y++) memcpy(&pixels[size_t(y) * w], data.bits + size_t(y) * data.pitch, size_t(w) * 4);
            copy->Unmap();
        }
        clip.drawn();
        return bitmap;
    }
    // The number of the picture that is to be seen, -1 while there is none, -2 if it cannot be read.
    int look(Ticks at = now()) {
        if (!fetch(at)) return -1;
        int number = 0;
        for (int i = 0; i < 16; i++) {
            const int light = pixels[size_t(h / 2) * w + (2 * i + 1) * w / 32] >> 8 & 255;
            const bool on = light > 127;
            if (light > 60 && light < 195) return -2;
            if (i >= 12 && on != !(i & 1)) return -2;
            if (i < 12 && on) number |= 1 << i;
        }
        if (seen.empty() || seen.back() != number) seen.push_back(number);
        return number;
    }
    bool opens(const std::wstring& path) {
        seen.clear();
        clip.open(path, false, graphics);
        return until(5, [&] { return clip.status().state != ClipPlayer::Status::Opening; }) && clip.status().state == ClipPlayer::Status::Open;
    }
};

// What the reader finds in a file against what ffprobe finds.
static void compareReader(const char* name, const std::wstring& path) {
    Movie movie;
    try {
        Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
        movie = readMovie(file.get());
    } catch (const Failure& f) {
        expect(false, "%s: %s", name, f.what.c_str());
        return;
    }
    for (size_t t = 0; t < movie.tracks.size(); t++) {
        auto& track = movie.tracks[t];
        std::string text = tool(L"ffprobe.exe", textf(L"-v error -select_streams %zu -show_entries packet=pts_time,size,pos,flags -of csv=p=0 \"", t) + path + L"\"");
        size_t n = 0, wrong = 0;
        for (size_t at = 0; at < text.size(); n++) {
            const size_t end = std::min(text.find('\n', at), text.size());
            double time = 0;
            unsigned size = 0;
            unsigned long long where = 0;
            char flags[16] = "";
            const std::string line = text.substr(at, end - at);
            at = end + 1;
            if (sscanf_s(line.c_str(), "%lf,%u,%llu,%15s", &time, &size, &where, flags, 16u) < 4) { n--; continue; }
            if (n >= track.pieces.size()) { wrong++; continue; }
            auto& p = track.pieces[n];
            if (p.size != size || p.at != where || std::fabs(double(p.time) / kSecond - time) > 2e-5 || (track.video && p.key != (flags[0] == 'K'))) {
                if (!wrong++) printf("        piece %zu: %f %u %llu %d here, %s there\n", n, double(p.time) / kSecond, p.size, p.at, p.key, line.c_str());
            }
        }
        expect(n && n == track.pieces.size() && !wrong, "%s, track %zu (%s, \"%s\"): %zu pieces, ffprobe finds %zu, %zu differ", name, t, track.type.c_str(), track.name.c_str(), track.pieces.size(), n, wrong);
    }
    auto times = numbers(tool(L"ffprobe.exe", L"-v error -select_streams v:0 -show_entries stream=start_time,duration -of default=nw=1:nk=1 \"" + path + L"\""));
    const double length = times.size() == 2 ? times[0] + times[1] : 0;
    if (length) expect(std::fabs(double(movie.length) / kSecond - length) < 0.02, "%s: %.3f s long, ffprobe says %.3f s", name, double(movie.length) / kSecond, length);
}

static void clipReader() {
    puts("clips: the index of the file");
    std::wstring own = scratch + L"\\clip-reader.mp4", part = scratch + L"\\clip-part.mp4", other = scratch + L"\\clip-other.mp4";
    for (auto& p : {own, part}) DeleteFileW(p.c_str());
    numberedClip(own, 0, 420, [&](int i) {
        if (i != 330) return;
        Sleep(300);
        CopyFileW(own.c_str(), part.c_str(), FALSE);
    });
    compareReader("own recording", own);
    compareReader("unfinished", part);
    foreignClip(other, 200, L"-c:v libx264 -preset veryfast -bf 3 -g 48 -c:a aac -movflags +faststart");
    compareReader("x264 with B-frames", other);
    foreignClip(other, 200, L"-c:v libx264 -preset veryfast -bf 2 -g 30 -c:a aac -movflags frag_keyframe+empty_moov+default_base_moof");
    compareReader("fragments of ffmpeg", other);
    foreignClip(other, 200, L"-c:v hevc_nvenc -bf 2 -g 30 -c:a aac -ac 2 -tag:v hvc1");
    compareReader("HEVC of ffmpeg", other);
}

static std::vector<float> decoded(const std::wstring& path, int track, int channels) {
    std::string raw = tool(L"ffmpeg.exe", L"-v error -i \"" + path + textf(L"\" -map 0:a:%d -ac %d -f f32le -", track, channels));
    std::vector<float> list(raw.size() / 4);
    memcpy(list.data(), raw.data(), list.size() * 4);
    return list;
}

// Goes to moments of a clip and looks whether exactly the right picture is there, and nothing else on the way.
static void clipPictures(int c) {
    const char* names[] = {"H.264", "HEVC", "AV1", "x264 with B-frames", "x265, where pictures behind a key frame are shown before it"};
    printf("clips: exact pictures, %s\n", names[c]);
    const std::wstring path = scratch + textf(L"\\clip-pictures%d.mp4", c);
    DeleteFileW(path.c_str());
    const int fps = c > 2 ? 60 : 120, frames = c == 4 ? 385 : c == 3 ? 400 : 700;
    if (c == 3) foreignClip(path, frames, L"-c:v libx264 -preset veryfast -bf 3 -g 90 -c:a aac");
    else if (c == 4) foreignClip(path, frames, L"-c:v libx265 -preset ultrafast -x265-params log-level=error:open-gop=1 -bf 3 -g 24 -tag:v hvc1 -c:a aac");  // the last one is a key frame
    else numberedClip(path, c, frames);
    ClipPlayer::heard = [](int64_t, const float*, int, int) {};
    Viewer v;
    bool good = v.opens(path);
    expect(good, "opens, the first picture after %.0f ms", v.clip.numbers().toFirst);
    v.clip.play(false);
    int wrong = 0, detours = 0;
    double slowest = 0, sum = 0;
    uint32_t noise = 5;
    const int rounds = 60;
    for (int i = 0; i < rounds && wrong < 4; i++) {
        noise = noise * 1103515245 + 12345;
        // Far away, a little further, a little back, the edges.
        int at = i % 20 == 7 ? 0 : i % 20 == 8 ? frames - 1 : i % 4 == 1 ? std::min(frames - 1, (v.seen.empty() ? 0 : v.seen.back()) + int(noise >> 16) % 12) : i % 4 == 2 ? std::max(0, (v.seen.empty() ? 0 : v.seen.back()) - int(noise >> 16) % 12) : int(noise >> 8) % frames;
        if (c == 4 && i % 4 == 3) at -= at % 24;  // the key frames themselves
        v.look();
        v.seen.clear();
        const int before = v.look();
        const Ticks begin = now();
        v.clip.seek(Ticks((at + 0.4) * kSecond / fps));
        int is = -1;
        while (now() - begin < 2 * kSecond && (is = v.look()) != at) Sleep(1);
        const double took = double(now() - begin) / kMs;
        slowest = std::max(slowest, took);
        sum += took;
        Sleep(15);
        if (v.look() != at) {
            wrong++;
            printf("        wanted %d, got %d\n", at, is);
        }
        for (int n : v.seen) if (n != at && n != before) detours++;
    }
    expect(!wrong && !detours, "%d jumps: %d wrong pictures, %d others on the way, %.0f ms on average, %.0f ms at most", rounds, wrong, detours, sum / rounds, slowest);
    // Dragging along the timeline: there has to be something to see all the time, and in the end the right one.
    v.clip.seek(0);
    until(2, [&] { return v.look() == 0; });
    v.seen.clear();
    const Ticks begin = now();
    for (int i = 0; now() - begin < 1500 * kMs; i++) {
        v.clip.seek(Ticks(double(now() - begin) / (1500 * kMs) * frames / fps * kSecond), true);
        v.look();
        Sleep(6);
    }
    const size_t moved = v.seen.size();
    v.clip.seek(Ticks((frames / 3 + 0.4) * kSecond / fps), false);
    const bool forwards = std::is_sorted(v.seen.begin(), v.seen.begin() + moved), right = until(2, [&] { return v.look() == frames / 3; });
    if (!forwards) for (size_t i = 0; i < moved; i++) printf("%d%s", v.seen[i], i + 1 < moved ? " " : "\n");
    expect(right && forwards && moved > 20, "dragging for 1.5 s shows %zu pictures%s, then %s one", moved, forwards ? "" : " IN THE WRONG ORDER", right ? "the right" : "A WRONG");
    // Picture by picture, as slowly as a hand can do it.
    v.seen.clear();
    for (int i = 0; i < 40; i++) {
        v.clip.seek(Ticks((frames / 3 + i * 0.5 + 0.4) * kSecond / fps), true);
        Sleep(4);
        v.look();
    }
    expect(v.seen.size() >= 18 && v.seen.front() == frames / 3 && std::is_sorted(v.seen.begin(), v.seen.end()), "dragging slowly over 20 pictures shows %zu of them", v.seen.size());
    // The colours, against a file whose colours are known.
    if (c > 2) return;
    const uint32_t palette[] = {0xFF000000, 0xFFFFFFFF, 0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFF808080, 0xFFE0A070, 0xFF205090};
    const std::wstring colours = scratch + textf(L"\\colors%d.mp4", c);
    if (GetFileAttributesW(colours.c_str()) == INVALID_FILE_ATTRIBUTES) return;
    v.clip.open(colours, false, v.graphics);
    v.clip.play(false);
    int worst = 999;
    if (until(5, [&] { return v.clip.status().state == ClipPlayer::Status::Open && v.fetch(); })) {
        worst = 0;
        for (int i = 0; i < 8; i++) {
            const uint32_t p = v.pixels[size_t(180 + 360 * (i / 4)) * v.w + 160 + 320 * (i % 4)];
            for (int k = 0; k < 24; k += 8) worst = std::max(worst, std::abs(int(p >> k & 255) - int(palette[i] >> k & 255)));
        }
    }
    expect(worst <= 4, "largest colour error %d of 255", worst);
}

// Every number of every picture against ffmpeg, which decodes with the processor. The files use what encoders have to offer.
static void clipExact() {
    puts("clips: the decoder against ffmpeg, bit by bit");
    struct Kind { const char* name; const wchar_t* size; const wchar_t* how; };
    const Kind kinds[] = {
        {"own H.264", L"1280x720", nullptr}, {"own HEVC", L"1280x720", nullptr}, {"own AV1", L"1280x720", nullptr},
        {"H.264, B-frames, 1366 wide", L"1366x768", L"-pix_fmt yuv420p -c:v libx264 -preset medium -x264-params b-pyramid=normal:weightp=2:ref=5:open-gop=1:keyint=20"},
        {"H.264, matrices and slices, 718 high", L"1280x718", L"-pix_fmt yuv420p -c:v libx264 -preset medium -x264-params cqm=jvt:slices=5"},
        {"H.264, interlaced", L"1920x1080", L"-pix_fmt yuv420p -c:v libx264 -preset fast -flags +ildct+ilme -x264-params tff=1"},
        {"HEVC, matrices and slices", L"1366x718", L"-pix_fmt yuv420p -c:v libx265 -preset medium -tag:v hvc1 -x265-params log-level=error:scaling-list=default:slices=4:tskip=1:weightb=1:bframes=8"},
        {"HEVC, 10 bit", L"1280x720", L"-pix_fmt yuv420p10le -c:v libx265 -preset fast -tag:v hvc1 -x265-params log-level=error"},
        {"AV1, tiles", L"1366x768", L"-pix_fmt yuv420p -c:v libaom-av1 -cpu-used 8 -tile-columns 1 -tile-rows 1 -b:v 4M"},
        {"AV1, matrices and palettes", L"854x480", L"-pix_fmt yuv420p -c:v libaom-av1 -cpu-used 6 -b:v 2M -aom-params enable-qm=1:deltaq-mode=1:enable-palette=1:tune-content=screen"},
        {"AV1, 10 bit", L"854x480", L"-pix_fmt yuv420p10le -c:v libaom-av1 -cpu-used 8 -b:v 2M"}};
    Bench bench;
    for (int k = 0; k < (int)std::size(kinds); k++) {
        const std::wstring path = scratch + textf(L"\\clip-exact%d.mp4", k);
        DeleteFileW(path.c_str());
        if (!kinds[k].how) numberedClip(path, k, 60);
        else tool(L"ffmpeg.exe", textf(L"-v error -y -f lavfi -i \"testsrc2=s=%s:r=30:d=1,noise=alls=12:allf=t+u,rotate=0.02*sin(2*PI*t):c=gray\" ", kinds[k].size) + kinds[k].how + L" -an \"" + path + L"\"");
        std::vector<uint32_t> ours, right;
        std::string trouble;
        bool deep = false;
        try {
            Handle file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr));
            const Movie movie = readMovie(file.get());
            auto track = movie.track(true);
            if (!track) throw Failure{E_FAIL, "no video"};
            VideoDecoder decoder(bench.device.Get(), *track);
            ComPtr<ID3D11Texture2D> copy;
            D3D11_TEXTURE2D_DESC desc{};
            decoder.wanted = [](size_t) { return true; };
            decoder.made = [&](size_t) {
                ComPtr<ID3D11Resource> resource;
                ComPtr<ID3D11Texture2D> texture;
                D3D11_SHADER_RESOURCE_VIEW_DESC view;
                decoder.luma()->GetResource(&resource);
                decoder.luma()->GetDesc(&view);
                if (!copy) {
                    check(resource.As(&texture), "copy");
                    texture->GetDesc(&desc);
                    deep = desc.Format == DXGI_FORMAT_P010;
                    desc.ArraySize = 1, desc.Usage = D3D11_USAGE_STAGING, desc.BindFlags = 0, desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
                    check(bench.device->CreateTexture2D(&desc, nullptr, &copy), "copy");
                }
                bench.context->CopySubresourceRegion(copy.Get(), 0, 0, 0, 0, resource.Get(), view.Texture2DArray.FirstArraySlice, nullptr);
                D3D11_MAPPED_SUBRESOURCE data;
                check(bench.context->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &data), "copy");
                // The sum that ffmpeg writes with -f framecrc.
                uint32_t a = 0, b = 0;
                const int x = (int)decoder.look().first[0], y = (int)decoder.look().first[1], h = decoder.height();
                for (int row = 0; row < h * 3 / 2; row++) {
                    const uint8_t* p = (const uint8_t*)data.pData + size_t(row < h ? y + row : (int)desc.Height + y / 2 + row - h) * data.RowPitch + size_t(x) * (deep ? 2 : 1);
                    for (int i = 0; i < decoder.width() * (deep ? 2 : 1); i++) {
                        a += p[i], b += a;
                        if (i % 4096 == 4095) a %= 65521, b %= 65521;
                    }
                    a %= 65521, b %= 65521;
                }
                bench.context->Unmap(copy.Get(), 0);
                ours.push_back(b << 16 | a);
            };
            decoder.restart();
            for (size_t i = 0; i < track->pieces.size(); i++) decoder.feed(file.get(), i);
            decoder.finish();
        } catch (const Failure& f) { trouble = f.what; }
        const std::string text = tool(L"ffmpeg.exe", L"-v error -i \"" + path + L"\" -map 0:v:0 -fps_mode passthrough -pix_fmt " + (deep ? L"p010le" : L"nv12") + L" -f framecrc -");
        for (size_t at = text.rfind('#') == std::string::npos ? 0 : text.find('\n', text.rfind('#')); (at = text.find("0x", at)) != std::string::npos; at += 2) right.push_back((uint32_t)strtoul(text.c_str() + at, nullptr, 16));
        size_t same = 0;
        for (size_t i = 0; i < std::min(ours.size(), right.size()); i++) same += ours[i] == right[i];
        expect(trouble.empty() && !right.empty() && ours.size() == right.size() && same == right.size(), "%s: %zu of %zu pictures are the same%s%s", kinds[k].name, same, right.size(), trouble.empty() ? "" : ", ", trouble.c_str());
        DeleteFileW(path.c_str());
    }
}

// Plays a clip from the beginning to the end: the pictures have to follow the clock and the sound must be complete.
static void clipPlaying(int c) {
    const char* names[] = {"own recording", "x264, 60 fps, one channel at 44.1 kHz"};
    printf("clips: playing, %s\n", names[c]);
    const std::wstring path = scratch + textf(L"\\clip-playing%d.mp4", c);
    DeleteFileW(path.c_str());
    const int fps = c ? 60 : 120, frames = c ? 270 : 540, rate = c ? 44100 : 48000;
    if (c) foreignClip(path, frames, L"-c:v libx264 -preset veryfast -bf 3 -g 90 -c:a aac -b:a 192k");
    else numberedClip(path, 1, frames);
    struct Part { int64_t at; std::vector<float> data; int channels; Ticks time; };
    std::mutex lock;
    std::vector<Part> parts;
    ClipPlayer::heard = [&](int64_t at, const float* data, int n, int channels) {
        std::lock_guard guard(lock);
        parts.push_back({at, std::vector<float>(data, data + size_t(n) * channels), channels, now()});
    };
    auto listen = [&](const char* what, int track, bool complete) {
        std::lock_guard guard(lock);
        if (parts.empty()) {
            expect(false, "%s: no sound", what);
            return;
        }
        const int channels = parts[0].channels;
        auto right = decoded(path, track, channels);
        const int64_t all = int64_t(right.size()) / channels;
        int64_t next = parts[0].at, compared = 0, gaps = 0;
        double worst = 0, sum = 0;
        for (auto& p : parts) {
            if (p.at != next) gaps++;
            next = p.at + int64_t(p.data.size()) / channels;
            for (int64_t i = 0; i < int64_t(p.data.size()) / channels && p.at + i < all - 2048; i++)
                for (int k = 0; k < channels; k++, compared++) {
                    const double off = std::fabs(p.data[size_t(i * channels + k)] - right[size_t((p.at + i) * channels + k)]);
                    worst = std::max(worst, off);
                    sum += off * off;
                }
        }
        if (worst >= 0.01) {
            // How far is it moved?
            std::vector<float> ours;
            for (auto& p : parts) for (size_t i = 0; i < p.data.size(); i += channels) ours.push_back(p.data[i]);
            double least = 1e9;
            int64_t moved = 0;
            for (int64_t by = -6000; by <= 6000; by++) {
                double d = 0;
                for (int64_t i = rate / 4; i < rate / 4 + 2000; i++) {
                    const int64_t at = parts[0].at + i + by;
                    if (at < 0 || (at + 1) * channels > int64_t(right.size()) || i >= int64_t(ours.size())) { d = 1e9; break; }
                    d += std::pow(ours[size_t(i)] - right[size_t(at * channels)], 2);
                }
                if (d < least) least = d, moved = by;
            }
            printf("        fits best when moved by %lld, then it differs by %.6f on average\n", moved, std::sqrt(least / 2000));
        }
        expect(!gaps && compared > rate / 2 && worst < 0.01 && (!complete || (parts[0].at == 0 && next >= all - rate / 5)), "%s: %.2f s of sound from %.3f s on, %lld gaps, differs from ffmpeg by %.5f at most (%.6f on average)",
               what, double(compared) / channels / rate, double(parts[0].at) / rate, gaps, worst, std::sqrt(sum / std::max<int64_t>(1, compared)));
        parts.clear();
    };
    Viewer v;
    const Ticks began = now();
    const bool opened = v.opens(path);
    expect(opened, "opens, the first picture after %.0f ms", v.clip.numbers().toFirst);
    auto s = v.clip.status();
    expect(s.sound && s.voice == !c && s.width == 1280 && s.height == 720 && std::fabs(double(s.length) / kSecond - double(frames) / fps) < 0.02, "%d x %d, %.2f s, sound %d, separate voice %d", s.width, s.height, double(s.length) / kSecond, s.sound, s.voice);
    // The picture that is seen against the one that belongs to the moment.
    int looks = 0, off = 0, unreadable = 0, farthest = 0, backwards = 0;
    Ticks started = 0, last = 0;
    double jumps = 0;
    while (now() - began < 15 * kSecond) {
        const Ticks at = now();
        s = v.clip.status(at);
        if (!s.playing) break;
        const int is = v.look(at);
        if (s.position > 0 && !started) started = at - s.position;
        if (started) {
            // How much the clock differs from an even one.
            jumps = std::max(jumps, std::fabs(double(at - started - s.position)) / kMs);
            if (s.position < last) backwards++;
            last = s.position;
            const int due = std::min(frames - 1, int(double(s.position) * fps / kSecond + 1e-6));
            looks++;
            if (is < 0) unreadable++;
            else if (is != due) off++, farthest = std::max(farthest, std::abs(is - due));
        }
        Sleep(5);
    }
    auto n = v.clip.numbers();
    expect(looks > 200 && !unreadable && off <= looks / 50 && farthest <= 3, "%d looks: %d times another picture than the clock says, %d pictures away at most; %lld shown, %lld skipped", looks, off, farthest, n.shown, n.late);
    expect(jumps < 25 && !backwards, "the clock runs evenly: %.1f ms off at most, %d times backwards", jumps, backwards);
    s = v.clip.status();
    const double took = double(now() - started) / kSecond;
    expect(!s.playing && s.position == s.length && v.look() == frames - 1 && std::fabs(took - double(s.length) / kSecond) < 0.06, "stops at the end after %.2f s, the last picture stays: %d", took, v.look());
    listen("from the beginning to the end", 0, true);
    // Again from the beginning, then a pause, then on, then a jump.
    v.seen.clear();
    v.clip.play(true);
    expect(until(2, [&] { v.look(); return v.clip.status().position > kSecond / 2; }) && v.seen.size() > 2 && v.seen[1] < 3, "plays again from the beginning");
    v.clip.play(false);
    Sleep(40);
    const Ticks held = v.clip.status().position;
    const int still = v.look();
    Sleep(150);
    expect(v.clip.status().position == held && v.look() == still && still == int(double(held) * fps / kSecond), "a pause holds the picture: %d at %.3f s", still, double(held) / kSecond);
    v.clip.play(true);
    expect(until(1, [&] { return v.clip.status().position > held + kSecond / 4; }), "and goes on");
    listen("across the pause", 0, false);
    v.clip.seek(3 * kSecond);
    {
        // What was on its way when the jump came does not count.
        until(1, [&] { return v.clip.status().position > 3 * kSecond + 10 * kMs; });
        std::lock_guard guard(lock);
        std::erase_if(parts, [&](auto& p) { return p.at < 3 * rate; });
    }
    expect(until(1, [&] { return v.clip.status().position > Ticks(3.5 * kSecond); }), "goes on after a jump");
    v.clip.play(false);
    Sleep(40);
    listen("after the jump", 0, false);
    if (c) return;
    v.clip.setVoice(false);
    v.clip.seek(kSecond / 2);
    v.clip.play(true);
    until(2, [&] { return v.clip.status().position > 1500 * kMs; });
    v.clip.play(false);
    Sleep(40);
    {
        std::lock_guard guard(lock);
        const int64_t from = parts.empty() ? 0 : parts[0].at + rate / 20;
        std::erase_if(parts, [&](auto& p) { return p.at < from; });  // the voice fades out
    }
    listen("without the voice", 1, false);
}

// Plays only parts of a clip. One has to follow the other without a pause, and nothing of the rest may be seen or heard.
static void clipParts(int c, const std::wstring& real) {
    const char* names[] = {"H.264", "HEVC", "AV1", "x264 with B-frames", "a real clip"};
    printf("clips: parts, %s\n", names[c]);
    const bool other = c == 3;
    const std::wstring path = c == 4 ? real : scratch + textf(L"\\clip-parts%d.mp4", c);
    const int fps = other ? 60 : 120, frames = other ? 560 : 1100, rate = other ? 44100 : 48000;
    if (c < 4) DeleteFileW(path.c_str());
    if (other) foreignClip(path, frames, L"-c:v libx264 -preset veryfast -bf 3 -g 90 -c:a aac -b:a 192k");
    else if (c < 4) numberedClip(path, c, frames);
    struct Heard { int64_t at; std::vector<float> data; };
    std::mutex lock;
    std::vector<Heard> sound;
    int channels = 2;
    ClipPlayer::heard = [&](int64_t at, const float* data, int n, int many) {
        std::lock_guard guard(lock);
        channels = many;
        sound.push_back({at, std::vector<float>(data, data + size_t(n) * many)});
    };
    using Parts = std::vector<std::pair<int, int>>;
    auto timeOf = [&](double picture) { return Ticks(std::llround(picture * 1e6 / fps)) * 10; };  // the player counts in microseconds
    auto spans = [&](const Parts& parts) {
        std::vector<ClipPlayer::Span> made;
        for (auto& p : parts) made.push_back({timeOf(p.first), timeOf(p.second)});
        return made;
    };
    auto inside = [](const Parts& parts, int picture) { return std::ranges::any_of(parts, [&](auto& p) { return picture >= p.first && picture < p.second; }); };
    auto played = [&](const Parts& parts, Ticks place) {
        double sum = 0;
        for (auto& p : parts) sum += std::clamp(double(place) * fps / kSecond, double(p.first), double(p.second)) - p.first;
        return Ticks(sum * kSecond / fps);
    };
    Viewer v;
    // Plays from here to the end and looks at every picture.
    auto watch = [&](const char* what, const Parts& parts, int from, double joints = 3.5) {
        Alarm alarm;
        int all = 0, looks = 0, off = 0, foreign = 0, unreadable = 0, seen = 0, before = -1;
        for (auto& p : parts) all += std::max(0, p.second - std::max(from, p.first));
        Ticks started = 0, last = 0, change = 0;
        double jumps = 0, longest = 0, worst = 0;
        const Ticks begin = played(parts, timeOf(from));
        v.clip.play(true);
        const Ticks asked = now();
        while (now() - asked < 30 * kSecond) {
            const Ticks at = now();
            const auto s = v.clip.status(at);
            int is;
            if (c == 4) {
                v.clip.picture(v.graphics, at);
                v.clip.drawn();
                is = int(double(v.clip.shown()) * fps / kSecond + .5);
            } else is = v.look(at);
            const Ticks place = played(parts, s.position);
            if (place > begin && !started) started = at - place;
            if (started) {
                if (s.playing) jumps = std::max(jumps, std::fabs(double(at - started - place)) / kMs);
                looks++;
                if (is < 0) unreadable++;
                else {
                    if (!inside(parts, is) && foreign++ < 5) printf("        picture %d is seen\n", is);
                    const int due = std::min(int(double(s.position) * fps / kSecond + 1e-4), parts.back().second - 1);
                    if (is != due) off++, worst = std::max(worst, std::fabs(double(played(parts, timeOf(is)) - played(parts, timeOf(due)))) * fps / kSecond);
                    if (is != before) {
                        seen++;
                        // How long the last picture of a part stays.
                        if (before >= 0 && is != before + 1 && change) longest = std::max(longest, double(at - change) / kMs);
                        before = is, change = at;
                    }
                }
                last = at;
            }
            if (!s.playing) break;
            alarm.sleepUntil(now() + kMs);
        }
        const double took = double(last - started - begin) / kSecond, right = double(all) / fps;
        expect(!foreign && !unreadable && off <= looks / 25 && worst <= joints && before == parts.back().second - 1, "%s: %d of %d pictures seen, %d of others, %d of %d looks at another one than the clock says, %.0f pictures away at most, the last one is %d",
               what, seen, all, foreign, off, looks, worst, before);
        expect(std::fabs(took - right) < 0.06 && jumps < 45 && longest < 1000. * (joints + 1) / fps + 8, "    %.3f s of %.3f s, the clock is %.1f ms off at most, at a joint a picture stays for %.0f ms at most", took, right, jumps, longest);
    };
    // The sound of the parts, one after the other.
    auto listen = [&](const Parts& parts, int track) {
        std::lock_guard guard(lock);
        auto right = decoded(path, track, channels);
        int64_t compared = 0, gaps = 0, next = sound.empty() ? 0 : sound[0].at, first = next, all = 0;
        double worst = 0;
        std::vector<std::array<int64_t, 3>> list;
        for (auto& p : parts) {
            const int64_t n = std::llround(double(p.second) * rate / fps) - std::llround(double(p.first) * rate / fps);
            list.push_back({all, all + n, std::llround(double(p.first) * rate / fps)});
            all += n;
        }
        for (auto& h : sound) {
            gaps += h.at != next;
            next = h.at + int64_t(h.data.size()) / channels;
            for (int64_t i = h.at; i < next; i++)
                for (auto& l : list) {
                    // Near the joints it fades, and where a part begins the number of the sample can be rounded either way.
                    if (i < l[0] + rate / 250 + 2 || i >= l[1] - rate / 250 - 2) continue;
                    double least = 1;
                    for (int64_t by = -1; by <= 1; by++) {
                        const int64_t at = (i - l[0] + l[2] + by) * channels;
                        if (at < 0 || at >= int64_t(right.size()) - 2048 * channels) { least = 0; break; }
                        least = std::min(least, std::fabs(double(h.data[size_t((i - h.at) * channels)]) - right[size_t(at)]));
                    }
                    worst = std::max(worst, least);
                    compared++;
                }
        }
        expect(!gaps && compared > all * 8 / 10 && worst < 0.01 && first < rate / fps, "    its sound: %.2f s of %.2f s compared, %lld gaps, differs by %.5f at most", double(compared) / rate, double(all) / rate, gaps, worst);
        sound.clear();
    };

    if (c == 4) {
        // Nobody knows its pictures, but when they come.
        v.clip.open(path, false, v.graphics, 0, false);
        until(5, [&] { return v.clip.status().state != ClipPlayer::Status::Opening; });
        const auto s = v.clip.status();
        const int count = int(double(s.length) * fps / kSecond);
        printf("  %d x %d, %.1f s\n", s.width, s.height, double(s.length) / kSecond);
        const Parts parts = {{count / 10 + 113, count / 10 + 250}, {count / 3 + 119, count / 3 + 260}, {count / 3 + 379, count / 3 + 500}, {count - 300, count - 101}};
        v.clip.follow(spans(parts));
        v.clip.seek(timeOf(parts[0].first + .5));
        Sleep(600);
        return watch("four parts", parts, parts[0].first);
    }
    const Parts parts = other ? Parts{{37, 100}, {190, 251}, {252, 253}, {300, 380}, {479, frames}} : Parts{{37, 100}, {230, 351}, {352, 353}, {700, 820}, {959, frames}};
    v.clip.open(path, false, v.graphics, timeOf(37.5), false);
    v.clip.follow(spans(parts));             // before anybody knows what is in the file
    const bool there = until(5, [&] { return v.look() == 37; });
    expect(there, "opens at a picture: %d", v.look());
    Sleep(300);
    {
        std::lock_guard guard(lock);
        sound.clear();
    }
    watch("five parts", parts, 37);
    listen(parts, 0);
    const auto s = v.clip.status();
    expect(s.position == s.length || std::llabs(s.position - timeOf(frames)) < 20 * kMs, "it stands at the end: %.3f s", double(s.position) / kSecond);
    // Standing still, every picture can be looked at, also what was taken out and across the ends.
    v.clip.play(false);
    int wrong = 0, tried = 0;
    double slowest = 0;
    for (int n : {100, 99, 98, 99, 100, 101, 102, 229, 230, 231, 351, 352, 353, 0, 36, 37, 38, frames - 1, frames - 2, 450, 449, 251, 252, 253}) {
        const Ticks begin = now();
        v.clip.seek(timeOf(n + .5));
        if (!until(2, [&] { return v.look() == n; })) wrong++, printf("        asked for %d, got %d\n", n, v.look());
        slowest = std::max(slowest, double(now() - begin) / kMs);
        tried++;
    }
    expect(!wrong, "%d pictures asked for, %d wrong, %.0f ms at most", tried, wrong, slowest);
    // From a place that was taken out it goes on with the next part, from the end with the first one.
    v.clip.seek(timeOf(150.5));
    until(1, [&] { return v.look() == 150; });
    v.clip.play(true);
    int come = -1;
    until(1, [&] { return (come = v.look()) != 150; });
    expect(come >= parts[1].first && come < parts[1].first + 12, "from between two parts it plays on with the next: %d", come);
    v.clip.seek(timeOf(frames));
    until(1, [&] { return !v.clip.status().playing; });
    v.look();
    v.clip.play(true);
    until(1, [&] { return (come = v.look()) != frames - 1; });
    expect(come >= 37 && come < 60, "and from the end with the first: %d", come);
    // The parts change while it plays.
    const Parts fewer = {{40, 90}, {parts[3].first, parts[3].second}};
    until(1, [&] { return v.look() >= 60; });
    v.clip.follow(spans(fewer));
    Sleep(60);
    watch("others while it plays", fewer, std::max(60, v.look()), 4);
    v.clip.follow({});
    v.clip.seek(timeOf(frames - 60.5));
    v.clip.play(true);
    watch("and all of it again", {{0, frames}}, frames - 60, 4);
    // Everything at once.
    uint32_t noise = 78;
    int steps = 0;
    for (const Ticks begin = now(); now() - begin < 5 * kSecond; steps++) {
        noise = noise * 1103515245 + 12345;
        const uint32_t dice = noise >> 16;
        if (dice % 5 == 0) v.clip.seek(timeOf(dice % frames), dice % 2);
        else if (dice % 5 == 1) v.clip.play(dice % 2);
        else if (dice % 5 == 2) {
            Parts made;
            for (int at = dice % 90, k = 0; k < int(dice % 7) && at < frames; k++) made.push_back({at, at + 1 + (dice >> k) % 80}), at = made.back().second + (dice >> (k + 3)) % 200;
            v.clip.follow(spans(made));
        }
        if (dice % 7) v.look();
        Sleep(dice % 30);
    }
    v.clip.play(false);
    v.clip.follow(spans(parts));
    v.clip.seek(timeOf(321.5));
    const bool found = until(3, [&] { return v.look() == 321; });
    expect(found, "%d orders in 5 s, then still the right picture: %d", steps, v.look());
    v.clip.seek(timeOf(37.5));
    until(3, [&] { return v.look() == 37; });
    Sleep(300);
    {
        std::lock_guard guard(lock);
        sound.clear();
    }
    watch("and the right parts", parts, 37);
    listen(parts, 0);
}

// Broken files, files that go away, impatient users.
static void clipTrouble() {
    puts("clips: trouble");
    const std::wstring path = scratch + L"\\clip-trouble.mp4", odd = scratch + L"\\clip-odd.mp4", big = scratch + L"\\clip-big.mp4";
    for (auto& p : {path, odd, big}) DeleteFileW(p.c_str());
    ClipPlayer::heard = [](int64_t, const float*, int, int) {};
    Viewer v;
    bool played = false;
    double length = 0;
    numberedClip(path, 0, 700, [&](int i) {
        if (i != 400) return;
        Sleep(300);
        played = v.opens(path) && until(3, [&] { return v.look() > 60; });
        length = double(v.clip.status().length) / kSecond;
        v.clip.close();
    });
    expect(played && length > 1.5 && length < 3.5, "a recording that is still running can be seen: %.2f s", length);
    auto fails = [&](const char* what) {
        const bool opened = v.opens(odd);
        expect(!opened && v.clip.status().state == ClipPlayer::Status::Failed && !v.clip.status().playing, "%s: refused", what);
    };
    DeleteFileW(odd.c_str());
    fails("no file");
    auto write = [&](const std::string& data) {
        FILE* f = _wfsopen(odd.c_str(), L"wb", _SH_DENYNO);
        fwrite(data.data(), 1, data.size(), f);
        fclose(f);
    };
    write("");
    fails("an empty file");
    write("this is a text and not a clip, however long it may be");
    fails("a text");
    std::string good;
    {
        FILE* f = _wfsopen(path.c_str(), L"rb", _SH_DENYNO);
        good.resize(64 << 20);
        good.resize(fread(good.data(), 1, good.size(), f));
        fclose(f);
    }
    write(good.substr(0, 3000));
    fails("the first 3000 bytes");
    // Damaged data in the middle: something else may be seen there, but it goes on.
    std::string bad = good;
    uint32_t noise = 1;
    for (size_t i = good.size() / 3; i < good.size() / 3 + 60'000 && i < bad.size(); i++) noise = noise * 1103515245 + 12345, bad[i] = char(noise >> 16);
    write(bad);
    const bool opened = v.opens(odd);
    v.clip.seek(Ticks(5.4 * kSecond));
    const bool after = until(3, [&] { return v.look() >= 648; });
    expect(opened && (after || v.clip.status().state == ClipPlayer::Status::Failed), "damaged in the middle: %s", after ? "goes on behind it" : "says that it cannot be shown");
    write(good.substr(0, good.size() * 2 / 3));
    v.opens(odd);
    const bool ends = until(8, [&] { return !v.clip.status().playing; });
    expect(ends, "the last third is missing: %s", v.clip.status().state == ClipPlayer::Status::Failed ? "says that it cannot be shown" : "shows what there is");
    v.clip.close();
    foreignClip(odd, 60, L"-an -c:v mpeg4");
    fails("a kind of video that the card does not know");
    foreignClip(odd, 60, L"-vn -c:a aac");
    fails("a file without pictures");
    foreignClip(odd, 60, L"-an -c:v libx264 -preset veryfast");
    v.opens(odd);
    expect(until(3, [&] { return v.clip.status().position > kSecond / 2; }) && !v.clip.status().sound, "a clip without sound plays, too");
    const bool deleted = DeleteFileW(odd.c_str()), ended = until(3, [&] { return v.look() == 59 && !v.clip.status().playing; });
    expect(deleted && ended, "even when somebody deletes it meanwhile");
    // Everything at once, in no order.
    noise = 77;
    const Ticks begin = now();
    int steps = 0;
    for (; now() - begin < 6 * kSecond; steps++) {
        noise = noise * 1103515245 + 12345;
        const uint32_t dice = noise >> 16;
        if (v.clip.status().state == ClipPlayer::Status::Closed || dice % 23 == 0) v.clip.open(path, false, v.graphics);
        else if (dice % 23 == 1) v.clip.close();
        else if (dice % 3 == 0) v.clip.seek(Ticks(dice % 6000) * kMs, dice % 2);
        else if (dice % 3 == 1) v.clip.play(dice % 2);
        else v.clip.setVoice(dice % 2);
        if (dice % 5) v.look();
        if (dice % 29 == 0) v.clip.forget();
        Sleep(dice % 40);
    }
    v.opens(path);
    v.clip.play(false);
    v.clip.seek(Ticks((321 + 0.5) * kSecond / 120));
    const bool right = until(3, [&] { return v.look() == 321; });
    expect(right, "%d orders in 6 s, then still the right picture: %d", steps, v.look());
    // Nothing may stay behind.
    Bench bench;
    auto onCard = [&] {
        ComPtr<IDXGIDevice> device;
        ComPtr<IDXGIAdapter> adapter;
        ComPtr<IDXGIAdapter3> modern;
        DXGI_QUERY_VIDEO_MEMORY_INFO info{};
        if (SUCCEEDED(bench.device.As(&device)) && SUCCEEDED(device->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&modern))) modern->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &info);
        return info.CurrentUsage;
    };
    auto closed = [&] {
        v.clip.close();
        v.clip.forget();
        Sleep(400);
    };
    closed();
    const uint64_t memory = ownMemory(), card = onCard();
    double most = 0;
    for (int i = 0; i < 12; i++) {
        v.opens(path);
        until(1, [&] { return v.look() > 10; });
        most = std::max(most, double(onCard()) / 1e6);
        v.clip.close();
    }
    closed();
    const double grown = (double(ownMemory()) - double(memory)) / 1e6, left = (double(onCard()) - double(card)) / 1e6;
    // The driver keeps up to about 60 MB more or less for itself, but that does not go on growing: it is the same after 144.
    expect(grown < 80 && left < 15, "12 openings: %.1f MB more in memory, %.1f MB more on the card (%.0f MB while it plays, %.0f MB afterwards)", grown, left, most, double(onCard()) / 1e6);
}

// The time to the first picture and what playing costs, for files as large as they really are.
static void clipCost(int seconds) {
    puts("clips: cost of playing 2560 x 1440 at 120 pictures a second");
    ClipPlayer::heard = [](int64_t, const float*, int, int) {};
    const wchar_t* encoders[] = {L"h264_nvenc", L"hevc_nvenc", L"av1_nvenc"};
    for (int c = 0; c < 3; c++) {
        const std::wstring path = scratch + textf(L"\\clip-cost%d.mp4", c);
        if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES)
            tool(L"ffmpeg.exe", textf(L"-v error -y -f lavfi -i testsrc2=s=2560x1440:r=120 -f lavfi -i anoisesrc=a=0.1:r=48000 -t %d -c:v %s -b:v 40M -g 120 -bf 0 -c:a aac -pix_fmt yuv420p ", seconds + 1, encoders[c]) + L"\"" + path + L"\"");
        Viewer v;
        const Ticks begin = now();
        const bool good = v.opens(path);
        const double first = v.clip.numbers().toFirst;
        std::map<DWORD, ThreadWork> before = threadWork();
        const uint64_t cycles = __rdtsc();
        const Ticks from = now();
        while (now() - from < seconds * kSecond && v.clip.status().playing) {
            v.clip.picture(v.graphics);
            v.clip.drawn();
            Sleep(6);
        }
        const double whole = double(__rdtsc() - cycles) / 100;
        auto after = threadWork();
        std::map<std::string, double> spent;
        double sum = 0;
        for (auto& [id, work] : after) {
            const double part = double(work.cycles - (before.count(id) ? before[id].cycles : 0)) / whole;
            spent[work.name.empty() ? "others" : work.name] += part;
            sum += part;
        }
        auto n = v.clip.numbers();
        expect(good && n.late < seconds * 3 && n.shown > seconds * 90, "%s: first picture after %.0f ms, %lld shown, %lld skipped in %.1f s, %.1f %% of one core", kCodecs[c], first, n.shown, n.late, double(now() - begin) / kSecond, sum);
        for (auto& [name, part] : spent) if (part > 0.05) printf("        %5.2f %%  %s\n", part, name.c_str());
    }
}

// A recording that starts while the replay is running has to begin at the key press.
static void start(int fps) {
    printf("recordings that start while the replay runs, %d fps\n", fps);
    Settings s;
    s.folder = scratch + textf(L"\\start-clips-%d", fps);
    s.fps = fps;
    s.replaySeconds = 30;
    s.replay = true;
    std::mutex lock;
    std::vector<EngineEvent> saved;
    Engine engine([&](const EngineEvent& e) {
        std::lock_guard guard(lock);
        if (e.kind == EngineEvent::RecordingSaved) saved.push_back(e);
    });
    engine.configure(s);
    expect(until(4, [&] { return engine.status().replaySeconds > 0.2; }), "the replay runs");
    double worst = 0, off = 0;
    for (int i = 0; i < 8; i++) {
        Ticks pressed = now();
        engine.toggleRecording();
        if (!until(2, [&] { return engine.status().recordingSince != 0; })) break;
        double delay = double(engine.status().recordingSince - pressed) / kMs;
        worst = std::max(worst, delay);
        Sleep(130 + i * 37);  // another phase every time
        Ticks released = now();
        engine.toggleRecording();
        if (!until(4, [&] { std::lock_guard guard(lock); return (int)saved.size() == i + 1; })) break;
        std::lock_guard guard(lock);
        off = std::max(off, std::fabs(saved.back().milliseconds - double(released - pressed) / kMs));
        DeleteFileW(saved.back().path.c_str());
    }
    expect(saved.size() == 8, "%zu recordings of 8", saved.size());
    expect(worst < 30, "the first picture is at most %.1f ms after the key", worst);
    expect(off < 2000.0 / fps + 3, "the length is off by at most %.1f ms", off);
    engine.shutdown();
    removeFolders(s.folder);
}

// The replay runs whenever it is on. What it saves is named after the game that was played meanwhile.
static void follow() {
    puts("the replay, on the desktop and with a game");
    std::mutex lock;
    std::vector<EngineEvent> events;
    auto count = [&](EngineEvent::Kind kind) {
        std::lock_guard guard(lock);
        return std::ranges::count_if(events, [&](auto& e) { return e.kind == kind; });
    };
    auto last = [&] {
        std::lock_guard guard(lock);
        return events.empty() ? EngineEvent{EngineEvent::Problem} : events.back();
    };
    Settings s;
    s.folder = scratch + L"\\follow-clips";
    s.fps = 0;  // as many as the monitor can show, so that some of them repeat the one before
    s.height = 720;
    const double each = listMonitors().empty() ? 60 : listMonitors()[0].refresh;
    s.replaySeconds = 30;
    s.pointer = false;  // somebody may move the mouse meanwhile, and each move makes a picture
    std::atomic<int> images = 0, words = 0;
    Engine engine([&](const EngineEvent& e) {
        std::lock_guard guard(lock);
        events.push_back(e);
    }, [&](const ScreenNews& news) { (news.image ? images : words)++; });
    engine.configure(s);
    Sleep(400);
    expect(engine.status().replay == EngineStatus::Off && events.empty(), "switched off nothing runs");
    engine.saveReplay();
    expect(until(2, [&] { return last().kind == EngineEvent::ReplayEmpty && last().reason == "off"; }), "and there is nothing to save");

    s.replay = true;
    engine.configure(s);
    expect(until(4, [&] { return count(EngineEvent::ReplayStarted) == 1 && engine.status().replay == EngineStatus::Running; }), "switched on it runs on the desktop");
    Sleep(1500);
    expect(!images && !words, "and tells nobody of the pictures on the monitor");
    const double kept = engine.status().replaySeconds;
    engine.saveReplay();
    engine.saveReplay();
    expect(until(5, [&] { return count(EngineEvent::ReplaySaved) == 1; }), "it saves");
    // Programs that edit films count the pictures of a whole clip. One with gaps in it came up as 90 instead of 120 fps in Adobe's.
    auto timesOf = [](const std::wstring& path) { return numbers(tool(L"ffprobe.exe", L"-v error -select_streams v:0 -show_entries packet=pts_time -of csv=p=0 \"" + path + L"\"")); };
    auto widest = [](const std::vector<double>& times) {
        double gap = 0;
        for (size_t i = 1; i < times.size(); i++) gap = std::max(gap, 1000 * (times[i] - times[i - 1]));
        return gap;
    };
    const auto calm = timesOf(last().path);
    expect(calm.size() > each && widest(calm) < 1100 / each, "pictures of the desktop follow each other evenly: %zu, %.1f ms apart at most", calm.size(), widest(calm));
    auto clip = last();
    expect(clip.path.find(L"\\follow-clips\\Desktop\\Desktop ") != std::wstring::npos, "into the folder of the desktop");
    expect(clip.milliseconds > 1300 && std::fabs(clip.milliseconds / 1000.0 - kept) < 0.8, "%.2f s, %.2f s were in memory", clip.milliseconds / 1000.0, kept);
    DeleteFileW(clip.path.c_str());

    GameInfo game{true, true, L"Some: Game?", MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)};
    engine.setGame(game);
    Sleep(1200);  // a second press within a second would be taken for a slip
    expect(count(EngineEvent::ReplaySaved) == 1, "a key hit twice makes one clip");
    game.inFront = false;
    engine.setGame(game);
    Sleep(1200);
    game.running = false;
    engine.setGame(game);
    Sleep(200);
    const double before = engine.status().replaySeconds;
    engine.saveReplay();
    expect(until(4, [&] { return count(EngineEvent::ReplaySaved) == 2; }) && last().path.find(L"\\follow-clips\\Some Game\\Some Game ") != std::wstring::npos, "right after a game the clip still belongs to it");
    const auto times = timesOf(last().path);
    const double end = last().milliseconds / 1000.0;
    auto within = [&](double from, double to) { return (int)std::ranges::count_if(times, [&](double t) { return t >= end - from && t < end - to; }); };
    const int played = within(2.5, 1.5), behind = within(1.3, 0.3);
    expect(std::abs(played - each) < 3 && std::abs(behind - each) < 3, "a second of the game has %d pictures in front and %d behind another window", played, behind);
    expect(widest(times) < 1100 / each, "and nowhere in between is a gap: %.1f ms at most", widest(times));
    DeleteFileW(last().path.c_str());
    images = words = 0;
    expect(before > kept + 1, "the replay went on meanwhile: %.2f s", before);
    engine.watchScreen(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    Sleep(1500);
    expect(images > 0 && count(EngineEvent::ReplayStarted) == 1, "until somebody asks: %d pictures on the monitor, %d times nothing new", images.load(), words.load());
    engine.watchScreen(nullptr);
    Sleep(400);
    images = words = 0;
    Sleep(400);
    expect(!images && !words, "and silent again");

    s.replay = false;
    engine.configure(s);
    expect(until(2, [&] { return engine.status().replay == EngineStatus::Off && engine.status().replayBytes == 0; }), "switched off it frees the memory");
    images = words = 0;
    Sleep(500);
    expect(!images && !words, "nobody looks at the monitor any more");
    engine.watchScreen(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    const bool told = until(3, [&] { return images + words > 5; });
    expect(told, "unless the statistics want to know: %d pictures, %d times nothing new", images.load(), words.load());
    engine.screenshot();
    expect(until(5, [&] { return count(EngineEvent::ScreenshotSaved) == 1; }), "a screenshot gets the monitor meanwhile");
    DeleteFileW(last().path.c_str());
    images = words = 0;
    expect(until(3, [&] { return images + words > 5; }), "and the statistics get it back");
    expect(count(EngineEvent::Problem) == 0, "no problems");
    engine.shutdown();
    removeFolders(s.folder);
}

// Single pictures of the screen, with and without a running session. What is on them stays unknown, but it must not be black.
static void shots() {
    puts("single pictures of the screen");
    const HMONITOR monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    auto dark = [](const Picture& p) { return p.pixels.empty() ? 1 : double(std::ranges::count_if(p.pixels, [](uint32_t v) { return !(v & 0xFFFFFF); })) / p.pixels.size(); };
    double worst = 0, slowest = 0;
    auto take = [&](const std::function<Picture()>& picture) {
        const Ticks begin = now();
        const Picture p = picture();
        slowest = std::max(slowest, double(now() - begin) / kMs);
        worst = std::max(worst, dark(p));
        Sleep(170);  // nothing may move meanwhile, that is the hard case
    };
    for (int i = 0; i < 4; i++) take([&] { return captureOnce(monitor, i % 2); });
    expect(worst < 0.97, "without a session: %.1f %% black at most, %.0f ms at most", 100 * worst, slowest);
    // With a card that cannot be asked directly. Something may move on the screen between the two. If all of it does, as in a
    // game, then so it does between two pictures of the same way, and only large parts can be compared.
    double other = 1, itself = 1, large = 255, old = 0;
    for (int i = 0; i < 6 && other > 0.001; i++) {
        const Picture one = captureOnce(monitor, false);
        const Ticks begin = now();
        const Picture two = copyScreen(monitor, false);
        old = double(now() - begin) / kMs;
        const Picture three = captureOnce(monitor, false);
        if (one.width != two.width || one.height != two.height || one.pixels.size() != two.pixels.size() || three.pixels.size() != one.pixels.size()) break;
        auto differ = [&](const Picture& a, const Picture& b) {
            size_t n = 0;
            for (size_t p = 0; p < a.pixels.size(); p++) n += ((a.pixels[p] ^ b.pixels[p]) & 0xFFFFFF) != 0;
            return double(n) / a.pixels.size();
        };
        other = std::min(other, differ(one, two));
        itself = std::min(itself, differ(one, three));
        // The means of 16 x 9 fields.
        std::vector<double> sums[2] = {std::vector<double>(144), std::vector<double>(144)};
        for (int y = 0; y < one.height; y++)
            for (int x = 0; x < one.width; x++)
                for (int k = 0; k < 2; k++) {
                    const uint32_t v = (k ? two : one).pixels[size_t(y) * one.width + x];
                    sums[k][size_t(y * 9 / one.height) * 16 + x * 16 / one.width] += ((v >> 16 & 255) + (v >> 8 & 255) + (v & 255)) / 3.0;
                }
        double off = 0;
        for (int f = 0; f < 144; f++) off += std::abs(sums[0][f] - sums[1][f]) / (one.pixels.size() / 144.0) / 144;
        large = std::min(large, off);
    }
    if (itself < 0.02) expect(other < 0.02, "the old way shows the same but for %.2f %%, after %.0f ms", 100 * other, old);
    else expect(large < 12, "the screen moves, and the old way shows the same in large: %.1f of 255 apart, after %.0f ms", large, old);
    take([&] { return copyScreen(monitor, true); });
    worst = slowest = 0;
    Settings s;
    s.folder = scratch + L"\\shots-clips";
    s.microphone = false;
    s.replay = true;
    s.replaySeconds = 15;
    std::mutex lock;
    std::vector<std::wstring> files;
    std::wstring recorded;
    Engine engine([&](const EngineEvent& e) {
        std::lock_guard guard(lock);
        if (e.kind == EngineEvent::ScreenshotSaved) files.push_back(e.path);
        if (e.kind == EngineEvent::RecordingSaved) recorded = e.path;
    });
    for (bool replay : {false, true}) {
        s.replay = replay;
        engine.configure(s);
        Sleep(700);
        for (int i = 0; i < 6; i++) take([&] { return engine.still(monitor).value_or(Picture{}); });
        expect(worst < 0.97, "%s: %.1f %% black at most, %.0f ms at most", replay ? "during the replay" : "through the engine", 100 * worst, slowest);
        for (int i = 0; i < 2; i++) engine.screenshot(), Sleep(600);
    }
    // A recording that has to wake the capture up begins with a real picture, too.
    s.replay = false;
    engine.configure(s);
    until(2, [&] { return engine.status().replay == EngineStatus::Off; });
    Sleep(300);
    engine.toggleRecording();
    Sleep(1200);
    engine.toggleRecording();
    until(4, [&] { std::lock_guard guard(lock); return !recorded.empty(); });
    const std::string first = recorded.empty() ? std::string() : tool(L"ffmpeg.exe", L"-v error -i \"" + recorded + L"\" -frames:v 1 -vf scale=640:360 -f rawvideo -pix_fmt gray -");
    DeleteFileW(recorded.c_str());
    const double night = first.empty() ? 1 : double(std::ranges::count_if(first, [](char c) { return (uint8_t)c < 3; })) / first.size();
    expect(night < 0.97, "the first picture of a recording: %.1f %% black", 100 * night);
    const bool there = until(4, [&] { std::lock_guard guard(lock); return files.size() == 4; });
    worst = 0;
    for (auto& f : files) {
        auto p = readPicture(f, 9999);
        worst = std::max(worst, p ? dark(*p) : 1);
        DeleteFileW(f.c_str());
    }
    expect(there && worst < 0.97, "%zu screenshots, %.1f %% black at most", files.size(), 100 * worst);
    engine.shutdown();
    removeFolders(s.folder);
}

// FPS where no game runs: this computer as it is right now. Needs no permission.
static void desktop(int seconds) {
    puts("the desktop");
    Sensors sensors;
    Engine engine([](const EngineEvent&) {}, [&](const ScreenNews& news) { sensors.screen(news); });
    sensors.follow(GetCurrentProcessId(), false);
    sensors.run({.on = true, .view = false});
    engine.watchScreen(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
    Readings r;
    for (int i = 0; i < seconds; i++) {
        Sleep(1000);
        r = sensors.read();
        printf("  %.1f fps, %.2f ms, lows %.1f and %.1f, %zu points\n", r.fps, r.frameTime, r.low1, r.low01, sensors.timeline(kSecond).shots.size());
    }
    const double hz = listMonitors().empty() ? 60 : listMonitors()[0].refresh;
    expect(r.source == Readings::Screen && r.fps > 20 && r.fps < hz * 1.03, "the monitor shows %.1f pictures a second of %.0f", r.fps, hz);
    engine.shutdown();
}

// The whole program, driven by the messages Windows would send. Nothing of it appears on the screen.
// The windows of this process: the main one, the menu and what lies over the game.
struct OwnWindows {
    HWND main = nullptr, panel = nullptr;
    std::vector<HWND> over;
    bool visible = false;
    static OwnWindows look() {
        OwnWindows w;
        EnumWindows([](HWND h, LPARAM l) -> BOOL {
            auto& w = *(OwnWindows*)l;
            DWORD process = 0;
            wchar_t type[64] = L"";
            GetWindowThreadProcessId(h, &process);
            if (process != GetCurrentProcessId()) return TRUE;
            GetClassNameW(h, type, 64);
            if (IsWindowVisible(h)) w.visible = true;
            if (!wcscmp(type, kAppClass)) w.main = h;
            if (!wcscmp(type, L"Frame.Overlay.Layer")) {
                if (GetWindowLongW(h, GWL_EXSTYLE) & WS_EX_TRANSPARENT) w.over.push_back(h);
                else w.panel = h;
            }
            return TRUE;
        }, (LPARAM)&w);
        return w;
    }
};

// Stands in for Explorer: holds a key, and the Restart Manager ends it and starts it again. Nobody sees it.
static const Hotkey kOddKey{MOD_WIN | MOD_CONTROL | MOD_ALT | MOD_SHIFT, VK_F23};
static Handle signalOf(const std::wstring& name, const wchar_t* what) { return Handle(CreateEventW(nullptr, TRUE, FALSE, (L"Local\\" + name + what).c_str())); }

static int standIn(const std::wstring& name) {
    WNDCLASSW type{};
    type.lpszClassName = L"Frame.StandIn";
    type.lpfnWndProc = [](HWND h, UINT m, WPARAM w, LPARAM l) -> LRESULT {
        if (m == WM_ENDSESSION && w) PostQuitMessage(0);
        return m == WM_QUERYENDSESSION ? TRUE : DefWindowProcW(h, m, w, l);
    };
    RegisterClassW(&type);
    HWND window = CreateWindowExW(0, type.lpszClassName, L"", WS_POPUP, 0, 0, 0, 0, nullptr, nullptr, nullptr, nullptr);
    RegisterApplicationRestart((L"stand-in " + name).c_str(), RESTART_NO_CRASH | RESTART_NO_HANG | RESTART_NO_REBOOT);
    Handle end = signalOf(name, L".end"), told = signalOf(name, RegisterHotKey(window, 1, kOddKey.modifiers, kOddKey.key) ? L".held" : L".missed");
    SetEvent(told.get());
    HANDLE wait = end.get();
    for (const Ticks until = now() + 40 * kSecond; now() < until && MsgWaitForMultipleObjects(1, &wait, FALSE, 1000, QS_ALLINPUT) != WAIT_OBJECT_0;)
        for (MSG m; PeekMessageW(&m, nullptr, 0, 0, PM_REMOVE); DispatchMessageW(&m)) if (m.message == WM_QUIT) return 0;
    return 0;
}

static bool takeOddKey() { return RegisterHotKey(nullptr, 1, kOddKey.modifiers, kOddKey.key) != 0; }
static bool told(const Handle& signal, DWORD patience) { return WaitForSingleObject(signal.get(), patience) == WAIT_OBJECT_0; }

// Restarts the stand-in from a program that has fewer rights. Windows does not start anything again for such a one.
static int restarter(DWORD process, const std::wstring& name) {
    Handle missed = signalOf(name, L".missed");
    bool given = false;
    const Ticks asked = now();
    const bool good = restartProgram(process, [&] { given = takeOddKey(); });
    return good && given && told(missed, 5000) && now() - asked < 5 * kSecond ? 0 : 1 + good + 2 * given;
}

// Works in the menu of the program although nobody sees it. A second menu tells where the controls are.
struct Hand {
    const HWND window;
    const RECT r;
    const float scale;
    Desk desk;                               // is always where the real one is
    Hand(HWND window, const Settings& s, bool nvidia = false) : window(window), r(areaOf(window)), scale(Panel::scale(float(r.right - r.left), float(r.bottom - r.top), s.panelScale)),
                                                                desk((r.right - r.left) / scale, (r.bottom - r.top) / scale, scale) {
        desk.host.now = s;
        desk.host.shown.nvidia.there = nvidia;
        again();
    }
    static RECT areaOf(HWND h) {
        RECT r{};
        GetWindowRect(h, &r);
        return r;
    }
    void again() {
        desk.panel.closed();
        desk.panel.opened();
        desk.draw(2);
    }
    void mouse(UINT message, float x, float y) const {
        PostMessageW(window, message, message == WM_LBUTTONDOWN ? MK_LBUTTON : 0, MAKELPARAM(int(x * scale), int(y * scale)));
        Sleep(100);
    }
    template <class More = uint32_t> void click(const char* name, More more = {}) {
        auto [x, y] = desk.click(name, more);
        mouse(WM_MOUSEMOVE, x, y);
        Sleep(100);
        mouse(WM_LBUTTONDOWN, x, y);
        mouse(WM_LBUTTONUP, x, y);
    }
    void key(int code, int modifiers = 0) const {
        // Windows knows for every thread which keys are down. The two share that for a moment, and nobody else hears of it.
        // Somebody who plays meanwhile may hold Shift, and that is not meant here.
        const DWORD here = GetCurrentThreadId(), there = GetWindowThreadProcessId(window, nullptr);
        BYTE before[256], held[256];
        const bool shared = AttachThreadInput(here, there, TRUE) && GetKeyboardState(before);
        if (shared) {
            memcpy(held, before, sizeof held);
            for (auto [modifier, which] : {std::pair{MOD_ALT, VK_MENU}, {MOD_CONTROL, VK_CONTROL}, {MOD_SHIFT, VK_SHIFT}, {MOD_WIN, VK_LWIN}}) held[which] = modifiers & modifier ? 0x80 : 0;
            SetKeyboardState(held);
        }
        PostMessageW(window, WM_KEYDOWN, code, 0);
        Sleep(100);
        if (shared) SetKeyboardState(before), AttachThreadInput(here, there, FALSE);
    }
};
static void keys() {
    puts("hotkeys");
    // Windows itself is asked to let them rest.
    auto resting = [] {
        RAWINPUTDEVICE list[8]{};
        UINT room = 8;
        const UINT n = GetRegisteredRawInputDevices(list, &room, sizeof *list);
        return n == 1 && list[0].usUsagePage == 1 && list[0].usUsage == 6 && list[0].dwFlags == RIDEV_NOHOTKEYS && !list[0].hwndTarget;
    };
    const bool on = restHotkeys(true), rest = resting(), off = restHotkeys(false);
    expect(on && rest && off && !resting(), "they rest and come back");

    // What Explorer reads, in another place of the registry.
    const wchar_t* place = L"Software\\Frame.Check";
    HKEY key = nullptr;
    RegDeleteKeyW(HKEY_CURRENT_USER, place);
    RegCreateKeyExW(HKEY_CURRENT_USER, place, 0, nullptr, 0, KEY_ALL_ACCESS, nullptr, &key, nullptr);
    auto letters = [&](DWORD* type = nullptr) {
        wchar_t text[200] = L"";
        DWORD size = sizeof text;
        return RegQueryValueExW(key, L"DisabledHotkeys", nullptr, type, (BYTE*)text, &size) ? L"none" : std::wstring(text);
    };
    auto put = [&](const std::wstring& text, DWORD type) { RegSetValueExW(key, L"DisabledHotkeys", 0, type, (const BYTE*)text.c_str(), DWORD(text.size() + 1) * 2); };
    auto leave = [&](wchar_t letter, bool on, const std::wstring& then, bool news, bool allowed = true) {
        bool changed = false;
        const bool good = leaveToOthers(letter, on, &changed, place);
        return good == allowed && (!allowed || changed == news) && letters() == then;
    };
    expect(leave(L'S', false, L"none", false) && leave(L'S', true, L"S", true) && leave(L'S', true, L"S", false) && leave(L'1', true, L"S1", true) && leave(L'S', false, L"1", true) && leave(L'1', false, L"none", true),
           "letters come and go, and nothing stays behind");
    DWORD type = 0;
    put(L"xs", REG_EXPAND_SZ);
    const bool known = leave(L'S', true, L"xs", false), kept = leave(L'C', true, L"xsC", true);
    letters(&type);
    expect(known && kept && type == REG_EXPAND_SZ && leave(L'C', false, L"xs", true), "what the user has put there stays as it is");
    put(std::wstring(120, L'x'), REG_SZ);
    const bool full = leave(L'S', true, std::wstring(120, L'x'), false, false);
    DWORD number = 7;
    RegSetValueExW(key, L"DisabledHotkeys", 0, REG_DWORD, (const BYTE*)&number, sizeof number);
    letters(&type);
    const bool strange = !leaveToOthers(L'S', true, nullptr, place);
    letters(&type);
    expect(full && strange && type == REG_DWORD, "what is not understood is left alone");
    RegCloseKey(key);
    RegDeleteKeyW(HKEY_CURRENT_USER, place);

    // Taking a key from a program that restarts. It gets a console of its own if it is one for the console, so this copy is not.
    const std::wstring name = textf(L"FrameCheck.%lu", GetCurrentProcessId()), file = scratch + L"\\stand-in.exe";
    std::string program = readAll(appFolder() + L"\\tests.exe");
    ((IMAGE_NT_HEADERS64*)(program.data() + ((IMAGE_DOS_HEADER*)program.data())->e_lfanew))->OptionalHeader.Subsystem = IMAGE_SUBSYSTEM_WINDOWS_GUI;
    if (FILE* f = _wfsopen(file.c_str(), L"wb", _SH_DENYRW)) fwrite(program.data(), 1, program.size(), f), fclose(f);
    Handle held = signalOf(name, L".held"), missed = signalOf(name, L".missed"), end = signalOf(name, L".end");
    auto start = [&](const std::wstring& words, HANDLE token = nullptr) {
        STARTUPINFOW info{sizeof info};
        PROCESS_INFORMATION process{};
        std::wstring line = L"\"" + file + L"\" " + words;
        if (!CreateProcessAsUserW(token, file.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &info, &process)) expect(false, "the stand-in does not start: %lu", GetLastError());
        if (process.hThread) CloseHandle(process.hThread);
        return Handle(process.hProcess);
    };
    {
        Handle first = start(L"stand-in " + name);
        const bool there = told(held, 5000), refused = !takeOddKey();
        bool gone = false, given = false;
        const Ticks asked = now();
        const bool good = restartProgram(GetProcessId(first.get()), [&] {
            gone = told(first, 0);
            given = takeOddKey();
        });
        const double took = double(now() - asked) / kSecond;
        expect(there && refused && gone && given, "a program that holds a key ends, and the key is free (%d %d %d %d)", there, refused, gone, given);
        expect(good && told(missed, 5000), "it is back after %.1f s and does not get the key again", took);
        SetEvent(end.get());
        UnregisterHotKey(nullptr, 1);
        Sleep(300);
    }
    {
        // Whoever was started by an installer has a token of another kind, and Windows does not start Explorer again for it.
        for (auto* signal : {&held, &missed, &end}) ResetEvent(signal->get());
        const std::wstring log = dataFolder() + L"\\overlay.log";
        const size_t before = readAll(log).size();
        HANDLE own = nullptr, less = nullptr;
        OpenProcessToken(GetCurrentProcess(), TOKEN_ALL_ACCESS, &own);
        CreateRestrictedToken(own, DISABLE_MAX_PRIVILEGE, 0, nullptr, 0, nullptr, 0, nullptr, &less);
        Handle first = start(L"stand-in " + name);
        const bool there = told(held, 5000);
        Handle second = start(textf(L"restarter %lu ", GetProcessId(first.get())) + name, less);
        DWORD code = 99;
        if (told(second, 20'000)) GetExitCodeProcess(second.get(), &code);
        CloseHandle(own);
        CloseHandle(less);
        const std::string lines = readAll(log).substr(before);
        expect(there && !code && lines.find("352") != std::string::npos, "it comes back at once even if Windows refuses to start it again (%lu)", code);
        SetEvent(end.get());
    }
    expect(!restartProgram(0xFFFFFFF0, [] {}), "nothing happens to a program that is not there");
    until(3, [&] { return DeleteFileW(file.c_str()); });

    // The whole program with a Windows of its own, whose Explorer holds Win+Shift+S until it is told otherwise and starts again.
    static const Hotkey kCut{MOD_WIN | MOD_SHIFT, 'S'};
    struct Fake final : KeySystem {
        std::mutex lock;
        std::map<int, Hotkey> given;
        std::wstring left = L"W";
        bool explorer = true, other = false, dead = false, down = false, resting = false;
        int restarts = 0;
        bool take(HWND, int id, const Hotkey& key) override {
            std::lock_guard guard(lock);
            if (key == kCut && (explorer || other)) return false;
            given[id] = key;
            return true;
        }
        void drop(HWND, int id) override {
            std::lock_guard guard(lock);
            given.erase(id);
        }
        bool rest(bool on) override { return resting = on, true; }
        bool released() override { return !down; }
        bool leave(wchar_t letter, bool on, bool* changed) override {
            std::lock_guard guard(lock);
            const bool had = left.find(letter) != std::wstring::npos;
            if (changed) *changed = had != on;
            if (on && !had) left += letter;
            if (!on) std::erase(left, letter);
            return true;
        }
        bool restart(const std::function<void()>& between) override {
            restarts++;
            if (dead) return false;
            explorer = false;
            between();
            std::lock_guard guard(lock);
            explorer = left.find(L'S') == std::wstring::npos && !(given.contains(kSnipKey) && given[kSnipKey] == kCut);
            return true;
        }
        bool ours() {
            std::lock_guard guard(lock);
            return given.contains(kSnipKey) && given[kSnipKey] == kCut;
        }
        std::wstring told() {
            std::lock_guard guard(lock);
            return left;
        }
    } windows;
    Settings s;
    s.autostart = false;
    s.panelPage = (int)Panel::Page::Settings;
    s.panelTab = (int)Panel::Tab::Keys;
    s.hotkeys[kMicKey] = {MOD_WIN | MOD_CONTROL, 'M'};
    s.explorerKeys = L"MW";  // one of them was given back when the program was removed, the other one is not needed any more
    s.save();
    auto saved = [] {
        Settings now;
        now.load();
        return now;
    };
    std::atomic<int> code = -1;
    std::thread running([&] {
        OleInitialize(nullptr);
        code = runApp(GetModuleHandleW(nullptr), {.quiet = true, .keys = &windows});
        OleUninitialize();
    });
    OwnWindows w;
    expect(until(5, [&] { return w = OwnWindows::look(), w.main && w.panel; }), "the program starts");
    if (!w.panel) return;
    expect(windows.told() == L"M" && saved().explorerKeys == L"M", "it tells Explorer again what it needs, and gives back the rest");
    Hand hand(w.panel, s);
    hand.desk.panel.opened(Panel::Page::Settings, Panel::Tab::Keys);
    hand.desk.draw(2);
    // The hand has a menu of its own, which has to know which keys are taken.
    auto knows = [&](bool taken) {
        hand.desk.host.shown.taken[kSnipKey] = hand.desk.host.shown.explorers[kSnipKey] = taken;
        hand.desk.draw(2);
    };
    auto choose = [&] {
        hand.click("key", kSnipKey);
        until(2, [&] { return windows.resting; });
        windows.down = true;
        hand.key('S', MOD_WIN | MOD_SHIFT);
        hand.desk.panel.key('S', MOD_WIN | MOD_SHIFT);
        hand.desk.draw(2);
    };
    choose();
    Sleep(200);
    const bool still = windows.resting;
    windows.down = false;
    expect(still && until(2, [&] { return !windows.resting; }), "the hotkeys rest until the new ones have been let go");
    expect(until(2, [&] { return saved().hotkeys[kSnipKey] == kCut; }) && !windows.ours() && windows.told() == L"M" && !windows.restarts, "Win+Shift+S can be chosen, though Explorer holds it");
    knows(true);
    hand.click("take", kSnipKey);
    expect(until(2, [&] { return windows.ours() && saved().explorerKeys == L"MS"; }) && windows.told() == L"MS" && windows.restarts == 1, "a click takes it: Explorer starts again without it");
    knows(false);
    hand.click("clear", kSnipKey);
    expect(until(2, [&] { return !windows.ours() && windows.told() == L"M" && !saved().hotkeys[kSnipKey].key; }), "without the key Explorer gets its letter back");
    choose();
    windows.down = false;
    expect(until(2, [&] { return windows.ours() && windows.told() == L"MS"; }) && windows.restarts == 1, "as long as Explorer has not started again the key is there at once, and stays");

    hand.click("clear", kSnipKey);
    until(2, [&] { return !windows.ours(); });
    windows.other = true;
    choose();
    windows.down = false;
    until(2, [&] { return saved().hotkeys[kSnipKey] == kCut; });
    knows(true);
    hand.click("take", kSnipKey);
    expect(until(2, [&] { return windows.restarts == 2 && windows.told() == L"M" && saved().explorerKeys == L"M"; }) && !windows.ours(), "if it was another program that held it, Explorer keeps its letter");
    windows.other = false;
    windows.explorer = windows.dead = true;
    Sleep(300);
    hand.click("take", kSnipKey);
    expect(until(2, [&] { return windows.restarts == 3 && windows.told() == L"MS" && saved().explorerKeys == L"MS"; }) && !windows.ours(), "if Explorer does not start again, it will know at its next start");
    PostMessageW(w.main, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    Sleep(200);
    const bool early = windows.ours();
    windows.explorer = false;
    PostMessageW(w.main, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    expect(!early && until(2, [&] { return windows.ours(); }), "and then the program has the key");
    PostMessageW(w.main, RegisterWindowMessageW(kQuitRequest), 0, 0);
    if (!until(15, [&] { return code >= 0; })) {
        expect(false, "it does not end");
        TerminateProcess(GetCurrentProcess(), 1);
    }
    running.join();
}

// On a computer without an NVIDIA card, or before its driver has come: everything works that does not need one.
static void foreign() {
    puts("the whole program with the card of somebody else");
    Desktop::foreign = true;
    const std::wstring clips = scratch + L"\\foreign-clips", log = dataFolder() + L"\\overlay.log";
    DeleteFileW(log.c_str());
    Settings s;
    s.folder = clips;
    s.autostart = false;
    s.stats = true;
    s.save();
    std::mutex lock;
    std::vector<Picture> pieces;
    std::atomic<int> code = -1;
    std::thread running([&] {
        OleInitialize(nullptr);
        code = runApp(GetModuleHandleW(nullptr), {.background = true, .quiet = true, .clipboard = [&](const Picture& picture, const Bytes&) {
            std::lock_guard guard(lock);
            pieces.push_back(picture);
        }});
        OleUninitialize();
    });
    OwnWindows w;
    expect(until(5, [&] { return w = OwnWindows::look(), w.main != nullptr; }), "it starts");
    auto hotkey = [&](int key) { PostMessageW(w.main, WM_HOTKEY, key, 0); };
    auto told = [&](const char* text) { return until(4, [&] { return readAll(log).find(text) != std::string::npos; }); };
    // How much of a piece of this size is black. The best place is the one with the most to see, because a desktop may be black, too.
    auto dark = [](const Picture& p, int left, int top) {
        int n = 0;
        for (int y = top; y < top + 200; y++) for (int x = left; x < left + 320; x++) n += !(p.pixels[size_t(y) * p.width + x] & 0xFFFFFF);
        return n / 64000.0;
    };
    const Picture all = copyScreen(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), false);
    double least = 2;
    int left = 0, top = 0;
    for (int y = 100; y + 200 <= all.height; y += 100) for (int x = 100; x + 320 <= all.width; x += 160)
        if (const double one = dark(all, x, y); one < least) least = one, left = x, top = y;
    hotkey(kSnipKey);
    const bool still = told("scissors: a picture of the screen");
    Sleep(400);
    w = OwnWindows::look();
    if (w.panel) {
        for (auto [message, x, y] : {std::tuple{WM_MOUSEMOVE, 0, 0}, {WM_LBUTTONDOWN, 0, 0}, {WM_MOUSEMOVE, 200, 100}, {WM_LBUTTONUP, 319, 199}}) PostMessageW(w.panel, message, 0, MAKELPARAM(left + x, top + y)), Sleep(100);
    }
    const bool cut = until(3, [&] { std::lock_guard guard(lock); return pieces.size() == 1 && pieces[0].width == 320 && pieces[0].height == 200; });
    const double got = cut ? dark(pieces[0], 0, 0) : 2;
    expect(still && w.panel && cut && std::abs(got - least) < 0.1, "the scissors work: %.0f %% black, on the screen it is %.0f %%", 100 * got, 100 * least);
    hotkey(kSnipKey);
    Sleep(400);
    hotkey(kShotKey);
    expect(until(5, [&] { return !filesIn(clips, L".png").empty(); }), "a screenshot works, too");
    hotkey(kRecordKey);
    hotkey(kReplayKey);
    expect(told("recording did not start: the monitor is not connected to an NVIDIA card") && told("replay did not start: the monitor is not connected to an NVIDIA card"), "recording tells why it does not");
    hotkey(kReplayKey);
    hotkey(kPanelKey);
    Sleep(900);
    expect(readAll(log).find("overlay:") == std::string::npos && !OwnWindows::look().visible, "the menu opens, and nothing breaks");
    PostMessageW(w.main, RegisterWindowMessageW(kQuitRequest), 0, 0);
    if (!until(15, [&] { return code >= 0; })) {
        expect(false, "it does not end");
        TerminateProcess(GetCurrentProcess(), 1);
    }
    running.join();
    if (failures) printf("%s", readAll(log).c_str());
    Sleep(200);
    for (auto& f : filesIn(clips, L".png")) DeleteFileW(f.c_str());  // they show the real screen
    removeFolders(clips);
}

static void program() {
    puts("the whole program, unseen");
    const std::wstring clips = scratch + L"\\app-clips", log = dataFolder() + L"\\overlay.log";
    auto found = [&](const wchar_t* end) { return filesIn(clips, end); };
    auto clean = [&] { for (auto end : {L".mp4", L".png"}) for (auto& f : found(end)) DeleteFileW(f.c_str()); };
    clean();
    DeleteFileW(log.c_str());
    Settings s;
    s.folder = clips;
    s.autostart = false;
    s.replaySeconds = 30;
    s.save();
    auto saved = [] {
        Settings now;
        now.load();
        return now;
    };

    std::atomic<int> code = -1;
    std::mutex lock;
    std::vector<Picture> pieces;             // what would have gone to the clipboard
    FakeDriver driver;
    std::thread running([&] {
        OleInitialize(nullptr);
        code = runApp(GetModuleHandleW(nullptr), {.quiet = true, .clipboard = [&](const Picture& picture, const Bytes& png) {
            std::lock_guard guard(lock);
            if (!png.empty()) pieces.push_back(picture);
        }, .nvidia = &driver});
        OleUninitialize();
    });
    OwnWindows w;
    expect(until(5, [&] { return w = OwnWindows::look(), w.main && w.panel; }), "it starts and prepares the menu");
    Hand hand(w.panel, s, true);
    const RECT r = hand.r;
    const float scale = hand.scale;
    auto mouse = [&](UINT message, float x, float y) { hand.mouse(message, x, y); };
    auto click = [&](const char* name, uint32_t more = 0) { hand.click(name, more); };
    auto hotkey = [&](int key) { PostMessageW(w.main, WM_HOTKEY, key, 0); };
    auto captured = [](HWND h) {
        DWORD how = 99;
        GetWindowDisplayAffinity(h, &how);
        return how == WDA_NONE;
    };
    expect(captured(w.panel), "screenshots can see the menu");

    auto open = [&] {
        hotkey(kPanelKey);
        Sleep(300);
    };
    click("record");  // closes the menu first, so that it does not get into the recording
    Sleep(2000);
    open();
    click("record");
    expect(until(8, [&] { return found(L".mp4").size() == 1 && mp4Duration(found(L".mp4")[0]) > 0; }), "the button records");
    if (!found(L".mp4").empty()) {
        double ms = (double)mp4Duration(found(L".mp4")[0]);
        expect(ms > 1900 && ms < 3500, "the recording has %.2f s", ms / 1000);
    }
    // The recording can be watched in the menu. Only the counter hears it.
    std::atomic<int64_t> sound = 0;
    ClipPlayer::heard = [&](int64_t, const float*, int n, int) { sound += n; };
    auto plays = [&] {
        const int64_t before = sound;
        Sleep(300);
        return sound - before > 48 * 150;
    };
    click("tab", (uint32_t)Panel::Page::Gallery);
    hand.click("clip", kFirstClip);
    const bool first = until(3, [&] { return sound > 0; }) && plays();
    hand.key(VK_SPACE);
    const bool second = plays();
    hand.key(VK_SPACE);
    const bool third = plays();
    hotkey(kPanelKey);
    Sleep(200);
    expect(first && !second && third && !plays(), "a click in the gallery plays it (%d), Space stops it (%d) and lets it go on (%d), and it ends with the menu", first, second, third);
    hand.again();
    open();
    // The menu is back at the clip, which waits.
    expect(!plays() && saved().panelPage == (int)Panel::Page::Gallery, "the menu opens where it was closed");
    hand.key(VK_SPACE);
    const bool again = plays();
    hand.key(VK_SPACE);
    expect(again, "and the clip goes on when it is asked to");
    click("tab", (uint32_t)Panel::Page::Capture);
    hotkey(kShotKey);
    expect(until(5, [&] { return found(L".png").size() == 1; }), "a key takes a screenshot of the menu, which stays");

    // The scissors. A second pair tells where the symbols are.
    auto cut = [&](int left, int top, int right, int bottom) {
        mouse(WM_MOUSEMOVE, left / scale, top / scale);
        mouse(WM_LBUTTONDOWN, left / scale, top / scale);
        mouse(WM_MOUSEMOVE, (left + right) / 2 / scale, bottom / scale);
        mouse(WM_LBUTTONUP, right / scale, bottom / scale);
    };
    auto arrived = [&](size_t count, int width, int height) {
        return until(4, [&] {
            std::lock_guard guard(lock);
            return pieces.size() == count && pieces.back().width == width && pieces.back().height == height;
        });
    };
    hotkey(kSnipKey);
    hand.again();
    Sleep(700);
    cut(200, 150, 599, 449);
    expect(arrived(1, 400, 300), "the scissors cut a piece out of the screen, %zu so far", pieces.size());
    cut(300, 200, 400, 300);  // a line on it
    hand.key(VK_ESCAPE);
    expect(arrived(2, 400, 300), "with a line on it when they close");
    Sleep(400);
    hotkey(kSnipKey);
    Sleep(700);
    cut(599, 449, 200, 150);
    expect(arrived(3, 400, 300), "from the lower corner to the upper one, too");
    {
        struct Host : SnipHost {
            Settings now;
            const Settings& settings() override { return now; }
            void change(const Settings& s) override { now = s; }
            void taken() override {}
            void keep(bool) override {}
            void again(int) override {}
            void close() override {}
        } host;
        Graphics own(false);
        const int width = r.right - r.left, height = r.bottom - r.top;
        Snip twin(host, own, {width, height, std::vector<uint32_t>(size_t(width) * height)}, {}, scale);
        auto look = [&] { paint(own, width, height, scale, [&](Canvas& c) { for (int i = 1; i < 9; i++) twin.frame(c, width / scale, height / scale, now() + i * kSecond / 60); }); };
        look();
        twin.move(200 / scale, 150 / scale), twin.button(true), twin.move(599 / scale, 449 / scale), twin.button(false);
        look();
        auto press = [&](Rect at) {
            mouse(WM_MOUSEMOVE, at.cx(), at.cy());
            mouse(WM_LBUTTONDOWN, at.cx(), at.cy());
            mouse(WM_LBUTTONUP, at.cx(), at.cy());
        };
        press(twin.place("snip.save"));
        // The delay: they go away and come back by themselves.
        Sleep(500);
        hotkey(kSnipKey);
        Sleep(700);
        twin.back();
        look();
        press(twin.place("snip.delay"));
        const Rect symbol_ = twin.place("snip.delay");
        twin.move(symbol_.cx(), symbol_.cy()), twin.button(true), twin.button(false);
        look();
        auto pictures = [&] {
            const std::string text = readAll(log);
            int n = 0;
            for (size_t at = 0; (at = text.find("scissors: a picture", at)) != std::string::npos; at++) n++;
            return n;
        };
        const int had = pictures();
        const Ticks asked = now();
        press(twin.place("list", 0u));
        const bool come = until(4, [&] { return pictures() == had + 1; });
        const double after = double(now() - asked) / kSecond;
        expect(come && after > 0.9 && after < 1.9, "after the delay of a second they are back: %.1f s", after);
        Sleep(500);
        hotkey(kSnipKey);  // and away
    }
    std::shared_ptr<Picture> file;
    expect(until(5, [&] { return found(L".png").size() == 2 && ((file = readPicture(found(L".png")[0], 9999)) && file->width == 400 || (file = readPicture(found(L".png")[1], 9999)) && file->width == 400); }) && file->height == 300, "the disk keeps the piece");
    for (auto& f : found(L".png")) if (auto one = readPicture(f, 9999); one && one->width == 400) DeleteFileW(f.c_str());
    Sleep(400);
    open();

    click("tab", (uint32_t)Panel::Page::Settings);
    click("fps");
    for (int one : {int('7'), int('2'), VK_RETURN}) hand.key(one), hand.desk.panel.key(one, 0), hand.desk.draw(2);
    expect(until(2, [&] { return saved().fps == 72; }), "a number that is typed in gets into the settings file");
    click("page", (uint32_t)Panel::Tab::Menu);
    click("panel.captured");
    expect(until(2, [&] { return !saved().panelCaptured && !captured(w.panel); }), "the menu can be hidden from screenshots");
    // Another resolution. Windows tells the program while it is changing, the menu closes, comes back and asks.
    driver.changed = [window = w.main] { SendMessageTimeoutW(window, WM_DISPLAYCHANGE, 32, MAKELPARAM(1920, 1080), SMTO_NORMAL, 3000, nullptr); };
    auto resize = [&](uint32_t line, const char* answer) {
        click("nv.size");
        click("list", line);
        Sleep(1200);
        hand.desk.host.shown.nvidia.trial = 15;
        hand.again();
        click(answer);
        hand.desk.host.shown.nvidia.trial = 0;
        Sleep(1000);  // the way back closes the menu, too
        hand.again();
        return driver.look().mode;
    };
    click("tab", (uint32_t)Panel::Page::Nvidia);
    Sleep(300);
    expect(resize(1, "nv.keep") == ScreenMode{1920, 1080, 144} && driver.kept, "the menu comes back after a change of the resolution, which can be kept");
    hand.desk.host.shown.nvidia.now.mode = driver.look().mode;
    driver.kept = false;
    expect(resize(0, "nv.undo") == ScreenMode{1920, 1080, 144} && !driver.kept, "or not");
    driver.changed = {};
    // While the menu is being drawn a click may change the statistics, and both use the same drawing tools.
    hotkey(kStatsKey);
    Sleep(300);
    click("tab", (uint32_t)Panel::Page::Interface);
    click("stats.more");
    std::vector<HWND> seen;
    w = OwnWindows::look();
    std::ranges::copy_if(w.over, std::back_inserter(seen), captured);
    click("stats.captured");
    HWND board = nullptr;  // the one that has hidden now
    expect(until(2, [&] {
        auto one = std::ranges::find_if(seen, [&](HWND h) { return !captured(h); });
        return one != seen.end() && (board = *one) && !saved().statsCaptured;
    }), "the statistics change while they are shown");
    click("stats.captured");
    if (board) {
        RECT now{};
        GetWindowRect(board, &now);
        const float x = (now.left + now.right) / 2 / scale, y = (now.top + now.bottom) / 2 / scale;
        mouse(WM_MOUSEMOVE, x, y);
        mouse(WM_LBUTTONDOWN, x, y);
        for (int i = 1; i <= 10; i++) mouse(WM_MOUSEMOVE, x + i * 20, y + i * 10);
        mouse(WM_LBUTTONUP, x + 200, y + 100);
        RECT then{};
        GetWindowRect(board, &then);
        expect(std::abs(then.left - now.left - 200 * scale) < 4 && std::abs(then.top - now.top - 100 * scale) < 4 && until(2, [&] { return saved().statsX > 0 && saved().statsY > 0; }), "the mouse moves the statistics by %ld and %ld pixels",
               then.left - now.left, then.top - now.top);
    } else expect(false, "there are statistics to be moved");
    hotkey(kStatsKey);
    PostMessageW(w.panel, WM_KEYDOWN, VK_ESCAPE, 0);  // the box of the gear, if it is still open
    PostMessageW(w.panel, WM_KEYDOWN, VK_ESCAPE, 0);
    Sleep(300);

    hotkey(kStatsKey);
    // The statistics, a message and the recording icon were or are shown. Only the icon is not meant for recordings.
    auto caught = [&] { return w = OwnWindows::look(), std::ranges::count_if(w.over, captured); };
    expect(until(2, [&] { return caught() == 2 && saved().stats; }) && w.over.size() == 3, "recordings can see the statistics and the messages: %zd of %zu windows", caught(), w.over.size());
    hotkey(kReplayKey);
    Sleep(2500);
    hotkey(kSaveKey);
    expect(until(6, [&] { return found(L".mp4").size() == 2; }), "a key saves the replay");
    Sleep(100);  // the message comes
    const auto before = caught();
    hotkey(kShotKey);
    const bool gone = until(0.3, [&] { return caught() == 1; }), taken = until(3, [&] { return found(L".png").size() == 2; }), back = until(2, [&] { return caught() == 2; });
    expect(before == 2 && gone && taken && back, "a screenshot is taken without the message (%d), later it can be seen again (%d)", gone, back);
    hotkey(kMicKey);
    expect(until(1, [&] { return !saved().microphone; }), "a key switches the microphone off");
    Sleep(2500);  // the log gets its line about the frames five seconds after the start
    PostMessageW(w.main, WM_DISPLAYCHANGE, 32, MAKELPARAM(r.right - r.left, r.bottom - r.top));
    PostMessageW(w.main, RegisterWindowMessageW(kOpenRequest), 0, 0);
    Sleep(400);
    hotkey(kRecordKey);  // the end of the program has to finish this one
    Sleep(1500);
    expect(!OwnWindows::look().visible, "nothing was shown on the screen");
    Ticks asked = now();
    PostMessageW(w.main, RegisterWindowMessageW(kQuitRequest), 0, 0);
    const bool ended = until(15, [&] { return code >= 0; });
    expect(ended, "it ends in %.1f s", double(now() - asked) / kSecond);
    if (code < 0) {
        printf("%s", readAll(log).c_str());
        TerminateProcess(GetCurrentProcess(), 1);
    }
    running.join();
    expect(found(L".mp4").size() == 3 && std::ranges::all_of(found(L".mp4"), [](auto& f) { return mp4Duration(f) > 1000; }), "the last recording is complete");
    std::string text = readAll(log);
    bool good = !text.empty();
    for (auto bad : {"overlay:", "no menu", "no drawing", "clip sound", "clip without", "on the screen:", "CRASH", "drawing starts over", "not saved"}) good = good && text.find(bad) == std::string::npos;
    size_t line = text.find("frames: events");
    double fps = line == std::string::npos ? 0 : atof(text.c_str() + text.find("; ", text.find("screen:", line)) + 2);
    const int moving = line == std::string::npos ? 100 : atoi(text.c_str() + text.find("screen:", line) + 7);  // new pictures on the monitor meanwhile
    double wait = 0;
    long long shown = 0, skipped = -1;
    if (size_t clip = text.find("clip: "); clip != std::string::npos) sscanf_s(text.c_str() + text.find(", ", clip), ", first picture after %lf ms, %lld shown, %lld skipped", &wait, &shown, &skipped);
    expect(shown > 40 && skipped >= 0 && skipped * 5 < shown, "the clip came after %.0f ms, %lld pictures were shown and %lld skipped", wait, shown, skipped);
    expect(fps > 5 || moving < 20, "FPS on the desktop: %.1f, the monitor had %d new pictures", fps, moving);
    expect(good, "the log has no complaints");
    if (!good || failures) printf("%s", text.c_str());
    clean();  // they show the real screen
    removeFolders(clips);
}

// Symbols of Windows by their hexadecimal numbers, to choose from.
static void pictureSymbols(int count, wchar_t** numbers) {
    savePainted(L"symbols", 100 * std::max(count, 1), 200, 2, [&](Canvas& c) {
        c.fill({0, 0, 50.f * count, 100}, gray(0x17));
        for (int i = 0; i < count; i++) {
            wchar_t symbol = (wchar_t)wcstoul(numbers[i], nullptr, 16);
            c.icon(symbol, 25.f + i * 50, 25, 26, gray(0xE6));
            c.icon(symbol, 25.f + i * 50, 58, 15, gray(0xE6));
            c.text(numbers[i], {i * 50.f, 75, 50, 20}, {10}, gray(0xB2), Align::Center);
        }
    });
}

// The scissors at work, as they look on the user's monitor.
static void pictureSnip() {
    constexpr int kWidth = 2560, kHeight = 1440;
    Graphics painter(false);
    const std::vector<RECT> windows = {{300, 200, 1500, 1000}, {1200, 500, 2300, 1300}, {0, 0, kWidth, kHeight}};
    const Picture scenery = paint(painter, kWidth, kHeight, 1.3333f, [&](Canvas& c) {
        scene(c, 1920, 1080);
        for (int i : {1, 0}) {
            const Rect r{windows[i].left / 1.3333f, windows[i].top / 1.3333f, (windows[i].right - windows[i].left) / 1.3333f, (windows[i].bottom - windows[i].top) / 1.3333f};
            c.fill(r, i ? gray(0x1E) : gray(0xFA));
            c.fill({r.x, r.y, r.w, 30}, i ? gray(0x2D) : gray(0xE4));
            for (int line = 0; line < 18; line++) c.text(L"The quick brown fox jumps over the lazy dog, and nobody knows why it does so", {r.x + 20, r.y + 50 + line * 26, r.w - 40, 22}, {15}, i ? gray(0xCC) : gray(0x22));
        }
    });
    struct Shown : Cutter {
        using Cutter::Cutter;
        Picture look(int times) {
            Picture p = paint(graphics, 2560, 1440, kScale, [&](Canvas& c) { for (int i = 0; i < times; i++) snip->frame(c, 2560 / kScale, 1440 / kScale, time += kSecond / 60); });
            snip->settle();
            return p;
        }
    };
    int number = 0;
    auto shoot = [&](const wchar_t* name, Shown& s, int times = 12, RECT part = {0, 0, 2560, 1440}) {
        s.look(times);
        const Picture all = s.look(1);
        Picture cut{part.right - part.left, part.bottom - part.top, {}};
        for (int y = part.top; y < part.bottom; y++) cut.pixels.insert(cut.pixels.end(), all.pixels.begin() + size_t(y) * kWidth + part.left, all.pixels.begin() + size_t(y) * kWidth + part.right);
        const std::wstring path = scratch + textf(L"\\snip-%02d-%s.png", ++number, name);
        savePicture(cut, path, false);
        printf("  %s\n", utf8(path).c_str());
    };
    auto fresh = [&] { return Shown(windows, scenery); };  // its size is not known before the first look
    auto pull = [](Shown& s, std::initializer_list<POINT> way, bool up = true) {
        s.to(way.begin()->x, way.begin()->y);
        s.look(1);
        s.snip->button(true);
        POINT last = *way.begin();
        for (POINT p : way) {
            for (int i = 1; i <= 24; i++) s.to(last.x + (p.x - last.x) * i / 24, last.y + (p.y - last.y) * i / 24);
            last = p;
        }
        if (up) s.snip->button(false);
        s.look(8);
    };
    auto press = [&](Shown& s, const char* name, uint32_t more = 0) {
        const Rect r = s.snip->place(name, more);
        pull(s, {{int(r.cx() * 1.1667f), int(r.cy() * 1.1667f)}});
    };
    {
        Shown s = fresh();
        s.to(1280, 700);
        shoot(L"begin", s);
        const Rect r = s.snip->place("snip.delay");
        s.to(int(r.cx() * 1.1667f), int(r.cy() * 1.1667f));
        shoot(L"hint", s, 60, {900, 0, 1660, 200});
        press(s, "snip.delay");
        shoot(L"delay", s, 12, {900, 0, 1660, 200});
    }
    {
        Shown s = fresh();
        pull(s, {{500, 300}, {1400, 900}}, false);
        shoot(L"pulling", s);
        s.snip->button(false);
        s.look(8);
        pull(s, {{560, 420}, {700, 380}, {760, 470}, {620, 500}, {560, 420}});
        press(s, "snip.tool", 1);
        pull(s, {{520, 630}, {1300, 630}});
        pull(s, {{520, 700}, {1000, 700}});
        press(s, "snip.tool", 0);
        press(s, "snip.ink", 4);
        pull(s, {{900, 400}, {1200, 500}, {1150, 420}});
        s.to(1000, 500);
        shoot(L"drawing", s);
        shoot(L"drawing-near", s, 1, {480, 260, 1480, 980});
        const Rect r = s.snip->place("snip.copy");
        s.to(int(r.cx() * 1.1667f), int(r.cy() * 1.1667f));
        shoot(L"tools", s, 60, {760, 880, 1500, 1020});
        press(s, "snip.tool", 2);
        s.to(1000, 500);
        shoot(L"eraser", s, 12, {760, 880, 1500, 1020});
        savePicture(s.snip->piece(), scratch + L"\\snip-piece.png", false);
    }
    {
        Shown s = fresh();
        s.look(2);
        press(s, "snip.mode", 2);
        s.to(1700, 900);
        shoot(L"window", s);
        press(s, "snip.mode", 1);
        pull(s, {{900, 250}, {1500, 300}, {1700, 700}, {1300, 1000}, {800, 800}, {700, 400}}, false);
        shoot(L"lasso", s);
        s.snip->button(false);
        s.look(8);
        pull(s, {{900, 500}, {1400, 650}});
        press(s, "snip.tool", 1);
        pull(s, {{1520, 618}, {1650, 618}});
        shoot(L"free", s);
        savePicture(s.snip->piece(), scratch + L"\\snip-free.png", false);
    }
    {
        Shown s = fresh();
        s.look(2);
        press(s, "snip.full");
        s.look(12);
        s.to(1000, 500);
        shoot(L"full", s);
    }
    {
        Shown s = fresh();
        pull(s, {{2400, 1360}, {2480, 1420}});
        s.to(100, 100);
        shoot(L"small", s, 12, {1760, 1160, 2560, 1440});
    }
}

// Every page of the menu over a daylight scene, as it looks on a monitor of this height.
static void picturePanel(int height) {
    const float h = (float)height, w = h * 16 / 9, scale = Panel::scale(w, h, 100);
    Desk d(w / scale, h / scale, scale);
    auto& host = d.host;
    auto behind = [&](Canvas& c) { scene(c, d.w, d.h); };
    int number = 0;
    auto shoot = [&](const wchar_t* name, int times = 40, bool wide = false, bool all = false) {
        Picture whole = d.draw(times, behind);
        Rect r = d.panel.area();
        if (all) {
            std::wstring path = scratch + textf(L"\\panel-%02d-%s.png", ++number, name);
            savePicture(whole, path, false);
            printf("  %s\n", utf8(path).c_str());
            return;
        }
        r = {r.x - 6, r.y - 6, r.w + (wide ? 250 : 12), r.h + 12};
        const int left = std::max(0, int(r.x * scale)), top = std::max(0, int(r.y * scale)), across = std::min(whole.width - left, int(r.w * scale)), down = std::min(whole.height - top, int(r.h * scale));
        Picture part{across, down, {}};
        for (int row = 0; row < down; row++) part.pixels.insert(part.pixels.end(), whole.pixels.begin() + size_t(top + row) * whole.width + left, whole.pixels.begin() + size_t(top + row) * whole.width + left + across);
        std::wstring path = scratch + textf(L"\\panel-%02d-%s.png", ++number, name);
        savePicture(part, path, false);
        printf("  %s\n", utf8(path).c_str());
    };
    auto rest = [&](Rect r) { d.panel.move(r.cx(), r.cy()); };
    auto away = [&] { d.panel.move(-1, -1); };
    auto fresh = [&] {
        host.now = {};
        host.now.replay = true;
        away();
    };
    fresh();
    d.panel.opened(Panel::Page::Capture);
    shoot(L"capture");
    d.click("replay.more");
    shoot(L"capture-replay", 40, true);
    d.click("mic.more");
    rest(d.panel.place("mic.volume"));
    shoot(L"capture-mic", 40, true);
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);
    rest(d.panel.place("clip", std::wstring(L"C:\\Clips\\1.mp4"), 1));
    shoot(L"gallery");
    away();
    {
        Graphics own(false);
        Picture still = paint(own, 2560, 1440, 1.3333f, [&](Canvas& c) { scene(c, 1920, 1080); c.text(L"2560 x 1440", {900, 500, 400, 60}, {40, Face::Bold}, gray(255), Align::Left, Shadow::Around); });
        host.still = d.graphics.bitmap(still.width, still.height, still.pixels.data());
    }
    d.click("clip", std::wstring(L"C:\\Clips\\1.mp4"));
    host.shown.clip.position = host.shown.clip.length * 37 / 100;
    away();
    shoot(L"clip");
    rest(d.panel.place("clip.way", 1));
    shoot(L"clip-arrows");
    host.shown.clip.playing = false;
    Rect lane = d.panel.place("clip.time");
    d.panel.move(lane.x + lane.w * 0.7f, lane.cy());
    shoot(L"clip-paused");
    host.shown.clip.playing = true;
    d.click("clip.full");
    d.panel.move(d.w / 2 + 100, d.h - 45);
    shoot(L"clip-full", 40, false, true);
    d.panel.key(VK_ESCAPE, 0);
    d.draw(30);
    d.panel.key('F', 0);
    shoot(L"clip-growing", 5, false, true);
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);
    d.click("clip", std::wstring(L"C:\\Clips\\3.mp4"));
    rest(d.panel.place("clip.bin"));
    shoot(L"clip-photo");
    host.shown.clip = {ClipPlayer::Status::Failed};
    away();
    shoot(L"clip-failed");
    d.panel.opened(Panel::Page::Gallery);
    d.draw(2);
    d.click("clip", std::wstring(L"C:\\Clips\\2.mp4"));
    d.panel.key(VK_ESCAPE, 0);
    shoot(L"clip-leaving", 5);
    d.panel.opened(Panel::Page::Interface);
    shoot(L"interface");
    for (auto [gear, name] : {std::pair{"stats.more", L"interface-stats"}, {"graph.more", L"interface-graph"}, {"stats.layout", L"interface-layouts"}, {"messages.more", L"interface-messages"}, {"frames.parts", L"interface-fps"}, {"card.parts", L"interface-gpu"}}) {
        d.panel.opened(Panel::Page::Interface);
        d.draw(2);
        d.click(gear);
        away();
        shoot(name, 40, true);
    }
    rest(d.panel.place("list", 4));
    shoot(L"interface-hint", 60, true);
    host.now.statsLayout = Settings::Line;
    d.panel.opened(Panel::Page::Interface);
    d.draw(2);
    d.click("stats.more");
    away();
    shoot(L"interface-line", 40, true);
    host.now.statsLayout = Settings::Vertical;
    const wchar_t* cards[] = {L"nvidia-display", L"nvidia-color", L"nvidia-games"};
    for (int i = 0; i < (int)Panel::Card::Count; i++) {
        d.open(Panel::Page::Nvidia, i);
        away();
        shoot(cards[i]);
    }
    for (auto& gear : kGears) {
        if (gear.page != Panel::Page::Nvidia) continue;
        d.open(gear.page, gear.chapter);
        d.click(gear.name);
        away();
        shoot(wide(gear.name).c_str(), 40, true);
    }
    d.open(Panel::Page::Nvidia);
    d.click("nv.size");
    shoot(L"nvidia-sizes");
    d.panel.key(VK_ESCAPE, 0);
    host.shown.nvidia.trial = 12;
    d.draw(2);
    rest(d.panel.place("nv.gsync"));
    shoot(L"nvidia-trial", 60);
    host.shown.nvidia.trial = 0;
    const wchar_t* tabs[] = {L"video", L"keys", L"files", L"menu"};
    host.shown.taken[kShotKey] = true;
    for (int i = 0; i < (int)Panel::Tab::Count; i++) {
        away();
        d.panel.opened(Panel::Page::Settings, (Panel::Tab)i);
        shoot(tabs[i]);
    }
    d.click("color");
    shoot(L"color", 40, true);
    host.now.hotkeys[kSnipKey] = {MOD_WIN | MOD_SHIFT, 'S'};
    host.shown.taken[kSnipKey] = host.shown.explorers[kSnipKey] = true;
    d.panel.opened(Panel::Page::Settings, Panel::Tab::Keys);
    away();
    shoot(L"keys-windows");
    rest(d.panel.place("take", kSnipKey));
    shoot(L"keys-take", 60, true);
    host.shown.taken[kSnipKey] = host.shown.explorers[kSnipKey] = false;
    d.panel.opened(Panel::Page::Settings, Panel::Tab::Video);
    d.draw(2);
    d.click("rate.mode");
    rest(d.panel.place("list", 1));
    shoot(L"video-rate");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(20);
    d.click("height");
    away();
    shoot(L"video-sizes");
    d.panel.key(VK_ESCAPE, 0);
    d.draw(20);
    d.click("fps");
    away();
    shoot(L"video-fps");
    d.panel.key('6', 0);
    shoot(L"video-fps-typed");
    d.panel.key(VK_ESCAPE, 0);
    // On the way: what is pressed, and a list that opens and closes.
    auto press = [&](const char* name, uint32_t more, const wchar_t* called, int times) {
        const Rect at = d.panel.place(name, more);
        d.drag(at.cx(), at.cy(), at.cx(), at.cy());
        shoot(called, times);
    };
    press("sharp", 0, L"pressed-tick", 4);
    d.panel.button(false);
    shoot(L"pressed-tick-goes", 5);
    d.draw(30);
    press("height", 0, L"pressed-combo", 4);
    d.panel.button(false);
    shoot(L"list-opens", 4);
    d.draw(30);
    press("list", 3, L"pressed-line", 4);
    d.panel.button(false);
    shoot(L"list-closes", 4);
    d.panel.opened(Panel::Page::Capture);
    d.draw(30);
    press("save", 0, L"pressed-button", 6);
    d.release();
    press("mic.more", 0, L"pressed-gear", 6);
    d.panel.button(false);
    shoot(L"box-opens", 4, true);
    d.draw(30);
    press("mic.more", 0, L"pressed-gear-open", 6);
    d.panel.button(false);
    shoot(L"box-closes", 4, true);
    d.draw(30);
    press("latest", 1, L"pressed-clip", 6);
    d.panel.move(-1, -1);
    d.release();
    press("tab", 1, L"pressed-tab", 6);
    d.panel.button(false);
    d.draw(30);
    // On the way from one page to another.
    for (auto [tab, name] : {std::pair{"page", L"moving-page"}, {"tab", L"moving-tab"}}) {
        d.panel.opened(Panel::Page::Settings, Panel::Tab::Video);
        d.draw(2);
        Rect at = d.panel.place(tab, 1);
        d.drag(at.cx(), at.cy(), at.cx(), at.cy());
        d.panel.button(false);
        shoot(name, 6);
    }
    fresh();
    host.now.panelWidth = (int)Panel::kMinWidth, host.now.panelHeight = (int)Panel::kMinHeight;
    for (auto [page, name] : {std::pair{Panel::Page::Capture, L"small-capture"}, {Panel::Page::Gallery, L"small-gallery"}, {Panel::Page::Interface, L"small-interface"}, {Panel::Page::Nvidia, L"small-nvidia"}, {Panel::Page::Settings, L"small-settings"}}) {
        d.panel.opened(page, Panel::Tab::Keys);
        shoot(name);
    }
    auto clip = [&](const wchar_t* name) {
        d.panel.opened(Panel::Page::Gallery);
        d.draw(2);
        d.click("clip", kFirstClip);
        host.shown.clip.position = host.shown.clip.length / 4;
        away();
        shoot(name);
    };
    clip(L"small-clip");
    host.now.panelWidth = 1100, host.now.panelHeight = 720;
    for (auto [page, name] : {std::pair{Panel::Page::Capture, L"large-capture"}, {Panel::Page::Gallery, L"large-gallery"}, {Panel::Page::Interface, L"large-interface"}, {Panel::Page::Nvidia, L"large-nvidia"}, {Panel::Page::Settings, L"large-settings"}}) {
        d.panel.opened(page);
        shoot(name);
    }
    clip(L"large-clip");
    fresh();
    host.shown.clips = std::make_shared<std::vector<ClipFile>>();
    host.shown.engine = {};
    host.shown.engine.recording = true;
    host.shown.engine.recordingSince = now() - 83 * kSecond;
    host.shown.engine.recordingBytes = 620'000'000;
    host.now.replay = false;
    host.now.color = 0x37A7F0;
    d.panel.opened(Panel::Page::Capture);
    shoot(L"empty");
    d.panel.opened(Panel::Page::Gallery);
    shoot(L"empty-gallery");
}

// Where the whole program spends its time during some seconds of ordinary work. For a person to read.
// menu: 0 closed, 1 open, 2 a clip plays in it, 3 the clip fills the screen.
// Writes down what all threads of this process but the calling one do for some seconds.
static void printWork(int seconds) {
    auto before = threadWork();
    const uint64_t cycles = __rdtsc();
    const int64_t pictures = Layer::pictures;
    Sleep(seconds * 1000);
    auto after = threadWork();
    const double drawn = double(Layer::pictures - pictures) / seconds;
    const double whole = double(__rdtsc() - cycles) / 100;
    std::vector<ThreadWork> list;
    uint64_t sum = 0;
    for (auto& [id, work] : after) {
        if (id == GetCurrentThreadId()) continue;  // the measuring itself
        uint64_t spent = work.cycles - (before.count(id) ? before[id].cycles : 0);
        sum += spent;
        auto same = std::ranges::find_if(list, [&](auto& w) { return w.name == work.name; });
        if (same == list.end()) list.push_back({work.name, spent});
        else same->cycles += spent;
    }
    std::ranges::sort(list, [](auto& a, auto& b) { return a.cycles > b.cycles; });
    SYSTEM_INFO system;
    GetSystemInfo(&system);
    printf("  processor: %.2f %% of one core, %.2f %% of all, %.1f pictures drawn a second\n", sum / whole, sum / whole / system.dwNumberOfProcessors, drawn);
    for (auto& w : list) if (w.cycles / whole >= 0.005) printf("    %6.2f %%  %s\n", w.cycles / whole, w.name.c_str());
    Bench bench;
    ComPtr<IDXGIDevice> device;
    ComPtr<IDXGIAdapter> adapter;
    ComPtr<IDXGIAdapter3> modern;
    DXGI_QUERY_VIDEO_MEMORY_INFO video{};
    if (SUCCEEDED(bench.device.As(&device)) && SUCCEEDED(device->GetAdapter(&adapter)) && SUCCEEDED(adapter.As(&modern))) modern->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &video);
    printf("  memory: %.0f MB, on the card %.0f MB; %zu threads\n", ownMemory() / 1e6, video.CurrentUsage / 1e6, after.size());
}

// The replay alone, during a game and on the desktop, where pictures that repeat the one before are left out.
static void resting(int seconds, int fps, int codec, int height) {
    Settings s;
    s.replay = true;
    s.microphone = false;
    s.fps = fps;
    s.codec = codec;
    s.height = height;
    Engine engine([](const EngineEvent&) {}, [](const ScreenNews&) {});
    for (int state = 0; state < 3; state++) {
        engine.setGame({state < 2, state < 1, L"Game", MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY)});
        engine.configure(s);
        Sleep(2000);
        puts(state == 0 ? "during a game:" : state == 1 ? "the game is behind another window:" : "on the desktop:");
        printWork(seconds);
    }
    engine.shutdown();
}

static void profile(int seconds, bool capturing, bool statistics, int fps, int codec, int menu, bool microphone) {
    const char* menus[] = {"", ", the menu is open", ", a clip plays in the menu", ", a clip fills the screen"};
    printf("the whole program for %d s: %s%s%s%s\n", seconds, capturing ? "the replay runs" : "it waits", capturing && !microphone ? " without the microphone" : "", statistics ? ", statistics are drawn" : "", menus[menu]);
    Settings s;
    s.folder = scratch + L"\\profile-clips";
    s.autostart = false;
    s.replay = capturing;
    s.microphone = microphone;
    s.stats = statistics;
    s.fps = fps;
    s.codec = codec;
    s.save();
    const std::wstring clip = s.folder + L"\\clip.mp4";
    DeleteFileW(clip.c_str());
    if (menu > 1) {
        makeFolder(s.folder);
        ClipPlayer::heard = [](int64_t, const float*, int, int) {};
        tool(L"ffmpeg.exe", textf(L"-v error -y -stream_loop %d -i ", (seconds + 8) / 5 + 1) + L"\"" + scratch + textf(L"\\clip-cost%d.mp4", codec) + L"\" -c copy \"" + clip + L"\"");
    }
    std::atomic<int> code = -1;
    std::thread running([&] {
        OleInitialize(nullptr);
        code = runApp(GetModuleHandleW(nullptr), {.background = !menu, .quiet = true});
        OleUninitialize();
    });
    Sleep(4000);
    if (menu > 1) {
        Hand hand(OwnWindows::look().panel, s);
        hand.click("tab", (uint32_t)Panel::Page::Gallery);
        hand.click("clip", kFirstClip);
        if (menu == 3) hand.click("clip.full");
        Sleep(3000);  // until the bar has gone and the hand of the check is quiet again
    }
    printWork(seconds);
    // The user's own copy may be running, too.
    EnumWindows([](HWND h, LPARAM) -> BOOL {
        DWORD process = 0;
        wchar_t type[64] = L"";
        GetWindowThreadProcessId(h, &process);
        if (process == GetCurrentProcessId() && GetClassNameW(h, type, 64) && !wcscmp(type, kAppClass)) PostMessageW(h, RegisterWindowMessageW(kQuitRequest), 0, 0);
        return TRUE;
    }, 0);
    until(15, [&] { return code >= 0; });
    running.join();
    DeleteFileW(clip.c_str());
    const std::string text = readAll(dataFolder() + L"\\overlay.log");
    if (size_t line = text.rfind("clip: "); menu > 1 && line != std::string::npos) printf("  %s", text.substr(line, text.find('\n', line) + 1 - line).c_str());
}

int wmain(int argc, wchar_t** argv) {
    if (argc > 2 && !wcscmp(argv[1], L"stand-in")) return standIn(argv[2]);
    if (argc > 3 && !wcscmp(argv[1], L"restarter")) return restarter(_wtoi(argv[2]), argv[3]);
    setvbuf(stdout, nullptr, _IONBF, 0);
    std::wstring self = appFolder();
    root = self.substr(0, self.find(L"\\deps\\"));
    wchar_t temp[MAX_PATH];
    if (GetEnvironmentVariableW(L"FRAME_TEST", temp, MAX_PATH)) scratch = temp;
    else scratch = root + L"\\deps\\overlay\\checks";
    makeFolder(scratch);
    CreateHardLinkW((self + L"\\ffmpeg.exe").c_str(), (root + L"\\bin\\ffmpeg.exe").c_str(), nullptr);  // the program looks for it beside itself
    // The user's settings stay untouched.
    SetEnvironmentVariableW(L"FRAME_DATA", (scratch + (argc > 1 && (!wcscmp(argv[1], L"app") || !wcscmp(argv[1], L"keys") || !wcscmp(argv[1], L"foreign") || !wcscmp(argv[1], L"profile")) ? L"\\" + std::wstring(argv[1]) : L"\\data")).c_str());
    ClipPlayer::heard = [](int64_t, const float*, int, int) {};  // nothing that is checked here may come out of the speakers
    Graphics::gentle = GetEnvironmentVariableW(L"FRAME_GENTLE", nullptr, 0) > 0;  // while somebody plays, the card is theirs
    ComThread com;
    try {
        std::wstring what = argc > 1 ? argv[1] : L"";
        auto number = [&](int i, int otherwise) { return argc > i ? _wtoi(argv[i]) : otherwise; };
        if (what == L"colors") colors();
        else if (what == L"sharp") sharpColors();
        else if (what == L"enlarge") enlarging();
        else if (what == L"youtube") forYouTube();
        else if (what == L"convert") conversionCost(number(2, 1440));
        else if (what == L"film" && argc > 2) filmBoth(argv[2], number(3, 1280), number(4, 720), number(5, 120), number(6, 1), number(7, 25));
        else if (what == L"sync") sync(number(2, 0));
        else if (what == L"tracks") tracks();
        else if (what == L"middle") middle();
        else if (what == L"crash") crash();
        else if (what == L"replay") replay(number(2, 0));
        else if (what == L"length") length();
        else if (what == L"memory") memory();
        else if (what == L"speed") speed(number(2, 1440), number(3, 4), number(4, 6));
        else if (what == L"burden") burden(number(2, 8000), number(3, 1000), number(4, 1));
        else if (what == L"apart") apart(number(2, 1));
        else if (what == L"rate") rate(number(2, 0), number(3, 80), number(4, 120));
        else if (what == L"modes") modes(number(2, 0), number(3, 60));
        else if (what == L"quality") quality(number(2, 0), number(3, 60), number(4, 120), number(5, 4), number(6, 0));
        else if (what == L"picture-scene") pictureScene();
        else if (what == L"cost") cost(number(2, 120), number(3, 0), number(4, 1000), number(5, 0), number(6, 40));
        else if (what == L"sensors") sensors();
        else if (what == L"games") games();
        else if (what == L"watch") watch(number(2, 20));
        else if (what == L"smooth") smooth(number(2, 5), number(3, 2));
        else if (what == L"picture-hud") pictureHud();
        else if (what == L"picture-line") pictureLine();
        else if (what == L"picture-motion") pictureMotion();
        else if (what == L"statistics") statistics();
        else if (what == L"panel") panel();
        else if (what == L"nvidia") nvidia();
        else if (what == L"snip") snipping();
        else if (what == L"shots") shots();
        else if (what == L"clipboard") clipboard();
        else if (what == L"app") program();
        else if (what == L"keys") keys();
        else if (what == L"foreign") foreign();
        else if (what == L"profile") profile(number(2, 5), number(3, 1), number(4, 0), number(5, 120), number(6, 0), number(7, 0), number(8, 1) != 0);
        else if (what == L"follow") follow();
        else if (what == L"resting") resting(number(2, 5), number(3, 120), number(4, 1), number(5, 0));
        else if (what == L"start") start(number(2, 120));
        else if (what == L"picture-symbols") pictureSymbols(argc - 2, argv + 2);
        else if (what == L"picture-snip") pictureSnip();
        else if (what == L"picture-panel") picturePanel(number(2, 1440));
        else if (what == L"desktop") desktop(number(2, 4));
        else if (what == L"cut") cutting(number(2, 0));
        else if (what == L"cut-try" && argc > 4) cutTry(argv[2], _wtoi(argv[3]), _wtoi(argv[4]));
        else if (what == L"film-make" && argc > 4) numberedClip(argv[2], _wtoi(argv[3]), _wtoi(argv[4]));  // for the checks of the player
        else if (what == L"film-enlarge" && argc > 5) enlargeFilm(argv[2], argv[3], {number(4, 2560), number(5, 1440), number(6, 7680), number(7, 4320), number(8, 0) > 0, number(9, 0) > 0});
        else if (what == L"clip-reader") clipReader();
        else if (what == L"clip-pictures") clipPictures(number(2, 0));
        else if (what == L"clip-exact") clipExact();
        else if (what == L"clip-playing") clipPlaying(number(2, 0));
        else if (what == L"clip-parts") clipParts(number(2, 0), argc > 3 ? argv[3] : L"");
        else if (what == L"clip-trouble") clipTrouble();
        else if (what == L"clip-cost") clipCost(number(2, 5));
        else if (what == L"counter") counter();
        else if (what == L"view") view();
        else if (what == L"explorer") explorer();
        else if (what == L"frames") frames(number(2, 200));
        else if (what == L"screen") screen(number(2, 4), number(3, 120), number(4, 0), number(5, 0));
        else expect(false, "unknown check");
    } catch (const Failure& f) { expect(false, "%s %08lx", f.what.c_str(), f.code); }
    printf(failures ? "%d check(s) failed\n" : "all checks passed\n", failures);
    return failures ? 1 : 0;
}
