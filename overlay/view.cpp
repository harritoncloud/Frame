#include "clip.h"

// FrameView.dll: shows a film in a window of the player and plays its sound. All of it is done by a thread of its own.
// The calls only leave an order there and never wait, so that the player always answers to the mouse.
namespace {

// What the player asks for with every picture. The times are microseconds.
struct ViewState {
    int32_t state = 0;                       // 0 nothing is open, 1 it is being opened, 2 it is there, 3 it cannot be shown here
    int32_t playing = 0;
    int32_t sound = 0, voice = 0;            // whether there is any, and whether the voice can be left out
    int32_t odd = 0;                         // something in it is not understood here, another player should show it
    int32_t width = 0, height = 0;
    int32_t waiting = 0;                     // orders that are still to be carried out: until then nothing of this is up to date
    int64_t position = 0, length = 0;
    int64_t shown = -1;                      // when the picture in the window begins, -1 while there is none
    int32_t number = -1;                     // which one that is
};

class View {
public:
    explicit View(HWND window) : window_(window), wake_(CreateEventW(nullptr, FALSE, FALSE, nullptr)), thread_([this] { run(); }) {}

    ~View() {
        {
            std::lock_guard guard(lock_);
            stop_ = true;
        }
        SetEvent(wake_.get());
        // Whoever draws into a window may have to ask the thread that it belongs to, and that is the one that waits here.
        HANDLE thread = thread_.native_handle();
        while (MsgWaitForMultipleObjects(1, &thread, FALSE, INFINITE, QS_SENDMESSAGE) == WAIT_OBJECT_0 + 1) {
            MSG unused;
            PeekMessageW(&unused, nullptr, 0, 0, PM_NOREMOVE | PM_QS_SENDMESSAGE);
        }
        thread_.join();
    }

    void order(std::function<void(Graphics&, ClipPlayer&)> what, bool opens = false) {
        {
            std::lock_guard guard(lock_);
            if (failed_ && !opens) return;
            failed_ = false;
            orders_.push_back(std::move(what));
        }
        SetEvent(wake_.get());
    }

    void redraw() {
        changed_ = true;
        SetEvent(wake_.get());
    }

    void tell(ViewState& s) {
        s = {};
        std::lock_guard guard(lock_);
        s.waiting = (int32_t)orders_.size() + busy_;
        if (failed_) s.state = 3;
        if (failed_ || !clip_) return;
        const auto n = clip_->status();
        s.state = n.state == ClipPlayer::Status::Closed ? 0 : n.state == ClipPlayer::Status::Opening ? 1 : n.state == ClipPlayer::Status::Open ? 2 : 3;
        s.playing = n.playing;
        s.sound = n.sound;
        s.voice = n.voice;
        s.odd = n.odd;
        s.width = n.width;
        s.height = n.height;
        s.position = n.position / 10;
        s.length = n.length / 10;
        s.shown = shown_ < 0 ? -1 : shown_ / 10;
        s.number = shown_ < 0 ? -1 : clip_->number(shown_);
    }

private:
    void run() {
        SetThreadDescription(GetCurrentThread(), L"Frame view");
        ComThread com;
        ThreadBoost boost(L"Playback", L"Frame view");
        while (!stop_) {
            try {
                work();
            } catch (const Failure& f) {
                // The card is gone, or it cannot do this at all. The next film gets a new beginning.
                logLine("view: %s %08lx", f.what.c_str(), f.code);
                std::lock_guard guard(lock_);
                failed_ = true;
                orders_.clear();
                busy_ = 0;
            }
            while (!stop_ && failed_) WaitForSingleObject(wake_.get(), INFINITE);
        }
    }

    void work() {
        Graphics graphics(false);
        ClipPlayer clip([this] { SetEvent(wake_.get()); });
        ComPtr<IDXGISwapChain1> chain;
        Handle pace;                         // says when the monitor takes another picture
        UINT width = 0, height = 0;
        Alarm alarm;
        bool permit = true;
        struct Known {                       // while this is there, others may ask the clip player
            View& view;
            Known(View& v, ClipPlayer& clip) : view(v) { std::lock_guard guard(view.lock_); view.clip_ = &clip; }
            ~Known() { std::lock_guard guard(view.lock_); view.clip_ = nullptr; view.shown_ = -1; }
        } known(*this, clip);

        while (true) {
            std::vector<std::function<void(Graphics&, ClipPlayer&)>> orders;
            {
                std::lock_guard guard(lock_);
                if (stop_) return;
                orders.swap(orders_);
                busy_ = (int32_t)orders.size();
            }
            for (auto& order : orders) order(graphics, clip);
            if (!orders.empty()) {
                shown_ = clip.shown();       // none, if there is another film now
                std::lock_guard guard(lock_);
                busy_ = 0;
            }

            const Ticks due = changed_ && chain ? 0 : clip.next();
            HANDLE list[] = {wake_.get(), nullptr};
            DWORD count = 1, most = INFINITE;
            bool asks = false;
            if (due <= now()) {
                if (permit) {
                    changed_ = permit = false;
                    draw(graphics, clip, chain, pace, width, height);
                    shown_ = clip.shown();
                    continue;
                }
                list[count++] = pace.get();
                most = 100;                  // nobody takes the pictures of a window that cannot be seen
                asks = true;
            } else if (due != INT64_MAX) list[count++] = alarm.ring(due);
            const DWORD what = WaitForMultipleObjects(count, list, FALSE, most);
            if (asks && what != WAIT_OBJECT_0) permit = true;
        }
    }

    void draw(Graphics& graphics, ClipPlayer& clip, ComPtr<IDXGISwapChain1>& chain, Handle& pace, UINT& width, UINT& height) {
        RECT area{};
        GetClientRect(window_, &area);
        const UINT w = std::max(1L, area.right), h = std::max(1L, area.bottom), flags = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        if (!chain) {
            ComPtr<IDXGIDevice> device;
            ComPtr<IDXGIAdapter> adapter;
            ComPtr<IDXGIFactory2> factory;
            check(graphics.device()->QueryInterface(IID_PPV_ARGS(&device)), "the graphics card");
            check(device->GetAdapter(&adapter), "the graphics card");
            check(adapter->GetParent(IID_PPV_ARGS(&factory)), "the graphics card");
            const DXGI_SWAP_CHAIN_DESC1 desc{w, h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2, DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_IGNORE, flags};
            check(factory->CreateSwapChainForHwnd(graphics.device(), window_, &desc, nullptr, nullptr, &chain), "the window of the film");
            factory->MakeWindowAssociation(window_, DXGI_MWA_NO_WINDOW_CHANGES | DXGI_MWA_NO_ALT_ENTER);
            ComPtr<IDXGISwapChain2> paced;
            check(chain.As(&paced), "the window of the film");
            paced->SetMaximumFrameLatency(1);
            pace = Handle(paced->GetFrameLatencyWaitableObject());
            WaitForSingleObject(pace.get(), 100);  // the permission for this very picture
        } else if (w != width || h != height) check(chain->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, flags), "the window of the film");
        width = w;
        height = h;
        ComPtr<IDXGISurface> surface;
        check(chain->GetBuffer(0, IID_PPV_ARGS(&surface)), "the window of the film");
        auto target = graphics.target(surface.Get());
        auto context = graphics.context();
        context->SetTarget(target.Get());
        context->BeginDraw();
        context->Clear(D2D1::ColorF(0, 1));
        if (ID2D1Bitmap* picture = clip.picture(graphics)) {
            // As large as possible, on whole pixels. In its own size nothing is calculated.
            const auto size = picture->GetPixelSize();
            const double scale = std::min(double(w) / size.width, double(h) / size.height);
            const float across = std::max(1.f, std::round(float(size.width * scale))), down = std::max(1.f, std::round(float(size.height * scale)));
            const float x = std::floor((w - across) / 2), y = std::floor((h - down) / 2);
            const D2D1_BITMAP_BRUSH_PROPERTIES1 how{D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP,
                                                    across == size.width && down == size.height ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC};
            ComPtr<ID2D1BitmapBrush1> brush;
            if (SUCCEEDED(context->CreateBitmapBrush(picture, &how, nullptr, &brush))) {
                brush->SetTransform(D2D1::Matrix3x2F::Scale(across / size.width, down / size.height) * D2D1::Matrix3x2F::Translation(x, y));
                context->FillRectangle({x, y, x + across, y + down}, brush.Get());
            }
        }
        const HRESULT drawn = context->EndDraw();
        context->SetTarget(nullptr);
        check(drawn, "drawing the film");
        check(chain->Present(0, 0), "showing the film");
        clip.drawn();
    }

    const HWND window_;
    Handle wake_;
    std::mutex lock_;
    std::vector<std::function<void(Graphics&, ClipPlayer&)>> orders_;
    int32_t busy_ = 0;                       // orders that are being carried out
    ClipPlayer* clip_ = nullptr;
    std::atomic<bool> stop_ = false, failed_ = false, changed_ = false;
    std::atomic<Ticks> shown_ = -1;
    std::thread thread_;
};

}  // namespace

#define FRAME_CALL extern "C" __declspec(dllexport)

FRAME_CALL View* ViewNew(HWND window) {
    if (GetEnvironmentVariableW(L"FRAME_SILENT", nullptr, 0)) ClipPlayer::heard = [](int64_t, const float*, int, int) {};  // for checks: nothing may come out of the speakers
    return new View(window);
}
FRAME_CALL void ViewFree(View* view) { delete view; }
FRAME_CALL void ViewOpen(View* view, const wchar_t* path, int64_t from, int32_t play) {
    view->order([path = std::wstring(path), from, play](Graphics& graphics, ClipPlayer& clip) { clip.open(path, false, graphics, from * 10, play); }, true);
}
FRAME_CALL void ViewClose(View* view) {
    view->order([](Graphics&, ClipPlayer& clip) { clip.close(); });
}
FRAME_CALL void ViewPlay(View* view, int32_t on) {
    view->order([on](Graphics&, ClipPlayer& clip) { clip.play(on); });
}
FRAME_CALL void ViewSeek(View* view, int64_t to, int32_t dragging) {
    view->order([to, dragging](Graphics&, ClipPlayer& clip) { clip.seek(to * 10, dragging); });
}
// Where each part begins and ends, one after the other. None: the whole film.
FRAME_CALL void ViewFollow(View* view, const int64_t* ends, int32_t parts) {
    std::vector<ClipPlayer::Span> list(parts);
    for (int32_t i = 0; i < parts; i++) list[i] = {ends[2 * i] * 10, ends[2 * i + 1] * 10};
    view->order([list](Graphics&, ClipPlayer& clip) { clip.follow(list); });
}
FRAME_CALL void ViewSound(View* view, float volume, int32_t voice) {
    view->order([volume, voice](Graphics&, ClipPlayer& clip) { clip.setVolume(volume), clip.setVoice(voice); });
}
FRAME_CALL void ViewDraw(View* view) { view->redraw(); }  // the window has another size
FRAME_CALL void ViewTell(View* view, ViewState* state) { view->tell(*state); }
