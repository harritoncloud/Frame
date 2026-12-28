#pragma once
#include "session.h"
#include <d2d1_1.h>
#include <dcomp.h>
#include <dwrite_2.h>
#include <dxgi1_3.h>
#include <array>
#include <map>
#include <unordered_map>

struct Rect {
    float x = 0, y = 0, w = 0, h = 0;
    float right() const { return x + w; }
    float bottom() const { return y + h; }
    float cx() const { return x + w / 2; }
    float cy() const { return y + h / 2; }
    bool has(float px, float py) const { return px >= x && py >= y && px < x + w && py < y + h; }
    Rect inset(float dx, float dy) const { return {x + dx, y + dy, w - 2 * dx, h - 2 * dy}; }
    bool operator==(const Rect&) const = default;
};

struct Size {
    float w = 0, h = 0;
    bool operator==(const Size&) const = default;
};

struct Color {
    float r = 0, g = 0, b = 0, a = 1;
    Color with(float alpha) const { return {r, g, b, a * alpha}; }
    bool operator==(const Color&) const = default;
};
constexpr Color rgb(uint32_t value, float a = 1) { return {(value >> 16 & 255) / 255.f, (value >> 8 & 255) / 255.f, (value & 255) / 255.f, a}; }
constexpr Color gray(int value, float a = 1) { return {value / 255.f, value / 255.f, value / 255.f, a}; }
constexpr Color black(float a) { return {0, 0, 0, a}; }
inline Color mix(Color a, Color b, float t) { return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t}; }
inline Color shade(Color c, int by) { return {std::clamp(c.r + by / 255.f, 0.f, 1.f), std::clamp(c.g + by / 255.f, 0.f, 1.f), std::clamp(c.b + by / 255.f, 0.f, 1.f), c.a}; }

enum class Face { Regular, Bold, Symbols, Soft, Tiny };  // Verdana, its bold face, Segoe MDL2 Assets; Verdana with smooth letters, and small capitals
struct Font {
    float size = 12;
    Face face = Face::Regular;
    bool operator==(const Font&) const = default;
};
enum class Align { Left, Center, Right };
enum class Shadow { None, Below, Around };

// A line of text as it was laid out. The same words come again with every picture.
struct Words {
    ComPtr<IDWriteTextLayout> layout;
    ComPtr<ID2D1Bitmap1> dots;                // instead of it: letters of five pixels' height
    float width = 0, whole = 0, height = 0, baseline = 0;  // whole: with the spaces at the end
};

// What the interface draws with. Belongs to the window thread.
class Graphics {
public:
    explicit Graphics(bool windows = true);  // without windows it only paints pictures
    static inline bool gentle = false;       // checks draw without the graphics card while somebody plays on it
    ID3D11Device* device() const { return device_.Get(); }
    ID2D1DeviceContext* context() const { return context_.Get(); }
    IDWriteFactory* write() const { return write_.Get(); }
    IDCompositionDevice* composition() const { return composition_.Get(); }
    IDXGIFactory2* factory() const { return factory_.Get(); }
    IDWriteTextFormat* format(Font font);
    const Words& words(const std::wstring& text, Font font, float scale);  // stays valid until the next call
    ID2D1SolidColorBrush* brush(Color color);
    ID2D1GradientStopCollection* stops(Color from, Color to);
    ID2D1GradientStopCollection* rainbow();
    ID2D1BitmapBrush1* dots();
    // Letters sit on whole pixels, symbols are smooth.
    void lettersFor(Face face) { context_->SetTextRenderingParams(face == Face::Symbols ? usual_.Get() : face >= Face::Soft ? soft_.Get() : sharp_.Get()); }
    ComPtr<ID2D1Bitmap1> bitmap(int width, int height, const uint32_t* pixels);
    ComPtr<ID2D1Bitmap1> shared(IDXGISurface* surface);  // a picture that somebody else fills, null if that does not work
    ComPtr<ID2D1Bitmap1> target(IDXGISurface* surface);
    void commit() { check(composition_->Commit(), "window composition"); }  // what has been done to the windows becomes visible all at once
    // The graphics driver restarted or the card is gone: everything has to be made anew.
    bool lost = false;

private:
    ComPtr<ID3D11Device> device_;
    ComPtr<ID2D1Factory1> d2d_;
    ComPtr<ID2D1DeviceContext> context_;
    ComPtr<IDWriteFactory> write_;
    ComPtr<IDCompositionDevice> composition_;
    ComPtr<IDXGIFactory2> factory_;
    ComPtr<IDWriteRenderingParams> sharp_, soft_, usual_;
    ComPtr<ID2D1SolidColorBrush> brush_;
    ComPtr<ID2D1GradientStopCollection> rainbow_;
    ComPtr<ID2D1BitmapBrush1> dots_;
    std::map<std::pair<int, int>, ComPtr<IDWriteTextFormat>> formats_;
    bool dots(const std::wstring& text, float scale, Words& made);
    struct Key {
        std::wstring text;
        int face = 0, size = 0, scale = 0;
        bool operator==(const Key&) const = default;
    };
    struct Hash { size_t operator()(const Key& k) const { return std::hash<std::wstring>()(k.text) ^ size_t(k.face + 8 * k.size) * 0x9E3779B97F4A7C15ull ^ size_t(k.scale) * 0xC2B2AE3D27D4EB4Full; } };
    std::unordered_map<Key, Words, Hash> words_;
    Key sought_;
    std::map<std::array<float, 8>, ComPtr<ID2D1GradientStopCollection>> stops_;
};

// Draws in units that are the same on every monitor: a screen is always 1080 of them high.
// Every edge falls on a whole pixel, so that thin lines stay thin and sharp at any size.
class Canvas {
public:
    Canvas(Graphics& graphics, float scale, POINT origin = {});  // the origin is in pixels
    Graphics& graphics() const { return g_; }
    float line() const { return line_; }     // the width of a thin line: one pixel, more on very fine screens
    float pixel() const { return 1 / scale_; }
    float snap(float v) const { return std::round(v * scale_) / scale_; }
    Rect snap(Rect r) const { return {snap(r.x), snap(r.y), snap(r.w), snap(r.h)}; }
    void fill(Rect r, Color color);
    void fill(Rect r, Color top, Color bottom);
    void across(Rect r, Color left, Color right);
    void edge(Rect r, Color color, int lines = 1);     // a frame, on the inner side
    void rainbow(Rect r, float opacity = 1);           // the coloured line along the top of a window
    void glass(Rect r, float opacity, float fade = 0);  // a dark strip that lets the picture behind it through, with a thin line above and below. Its ends may fade away over a length
    void dots(Rect r);                                 // the background of the menu
    void block(Rect r, Color color);                   // without whole pixels, for what moves anyway
    void curve(const std::vector<D2D1_POINT_2F>& points, Color color, float width);
    void slope(const std::vector<D2D1_POINT_2F>& points, Rect r, Color top, Color bottom);  // what lies between a curve and the lower edge
    // One line, vertically centred, shortened with an ellipsis if it does not fit. Returns its width.
    float text(const std::wstring& s, Rect r, Font font, Color color, Align align = Align::Left, Shadow shadow = Shadow::None);
    // Several lines from the top. Returns the height.
    float paragraph(const std::wstring& s, Rect r, Font font, Color color, bool draw = true);
    float measure(const std::wstring& s, Font font);
    float baseline(Font font, float height);           // where the letters of a line stand in an area of this height
    void icon(wchar_t symbol, float x, float y, float size, Color color) { icon(symbol, {x - size, y - size, size * 2, size * 2}, size, color); }  // around this point
    void icon(wchar_t symbol, Rect r, float size, Color color);  // in the middle of it
    void image(ID2D1Bitmap* bitmap, Rect r, float opacity = 1);  // fills the area, cutting what is over
    void push(Rect clip);
    void pop();
    void shift(float x, float y);                      // moves everything that is drawn from now on, by whole pixels
    void turn(float x, float y, float size, float degrees = 0);  // the same in another size and direction, around this point
    void straight() { shift(0, 0); }                   // as it was before
    void veil(float opacity);                          // what follows shines through as a whole
    void unveil() { c_->PopLayer(); }
    static inline std::vector<std::wstring>* shortened = nullptr;  // checks collect here what did not fit

private:
    Font fitting(Font font) const;
    float middle(float room, float size) const;        // whole pixels, as Windows does it
    ComPtr<ID2D1LinearGradientBrush> across(Rect r, const std::vector<D2D1_GRADIENT_STOP>& stops);
    ComPtr<IDWriteTextLayout> layout(const std::wstring& s, float w, float h, Font font, bool wrap);
    Graphics& g_;
    ID2D1DeviceContext* c_;
    float scale_, line_;
    float shiftX_ = 0, shiftY_ = 0;                    // in pixels
};

// Paints without any window, for checks and previews.
Picture paint(Graphics& graphics, int width, int height, float scale, const std::function<void(Canvas&)>& draw);

// A value on its way through time. Between its pieces it stays as it is.
// Windows follows it at the speed of the monitor, and checks can look at any moment of it.
class Motion {
public:
    enum Pace { Settling, Gathering, Even };           // fast at first, fast at last, always the same
    Motion(float value = 0) : first_(value) {}
    Motion& to(float value, double begin, double seconds, Pace pace = Settling);  // the pieces come in their order
    float at(double second) const;
    double end() const { return pieces_.empty() ? 0 : pieces_.back().begin + pieces_.back().seconds; }
    Motion rest(double second) const;                  // what is left of it after this time
    Motion times(float factor, float more = 0) const;  // the same way with other numbers
    // Starts with the first picture that shows it, or as if it had started at a given moment. Null: it does not move.
    ComPtr<IDCompositionAnimation> play(IDCompositionDevice* device, Ticks since = 0) const;
private:
    struct Piece { float from, to; double begin, seconds; Pace pace; };
    float first_;
    std::vector<Piece> pieces_;
};

// A window above all others that shows a canvas. Screenshots and recordings do not see it unless they are allowed to.
class Layer {
public:
    // Without input the pointer goes straight through to the game.
    Layer(Graphics& graphics, bool input);
    ~Layer();
    Layer(const Layer&) = delete;
    HWND window() const { return window_; }
    void place(const RECT& area);
    const RECT& area() const { return area_; }
    void draw(float scale, const std::function<void(Canvas&)>& paint);
    void show();
    void hide();
    void raise(HWND under = nullptr);   // above windows that came later, or right below this one
    bool shown() const { return shown_; }
    HANDLE pace() const { return pace_; }  // signalled when the next picture may be drawn, only with input
    IDCompositionVisual* root() const { return visual_.Get(); }  // where sprites go
    void fade(float from, float to, float seconds);
    void setCaptured(bool captured);    // whether screenshots and recordings see it
    void release();                     // gives back the memory of a hidden window
    std::function<bool(UINT, WPARAM, LPARAM, LRESULT&)> message;
    static inline bool quiet = false;   // checks draw everything but never put a window on the screen
    static inline std::atomic<int64_t> pictures = 0;  // drawn so far in all windows; checks look here

private:
    static LRESULT CALLBACK entry(HWND window, UINT message, WPARAM w, LPARAM l);
    Graphics& g_;
    const bool input_;
    HWND window_ = nullptr;
    RECT area_{};
    bool shown_ = false, captured_ = true;
    int width_ = 0, height_ = 0;        // of the buffers
    HANDLE pace_ = nullptr;
    ComPtr<IDXGISwapChain1> chain_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<IDCompositionEffectGroup> effect_;
};

// A picture inside a layer that Windows moves, turns, cuts and fades without any help from this program.
// It lies above its older sisters. Everything is in pixels, and nothing can be seen before Graphics::commit.
class Sprite {
public:
    Sprite(Graphics& graphics, IDCompositionVisual* parent);
    Sprite(const Sprite&) = delete;
    IDCompositionVisual* visual() const { return visual_.Get(); }
    int width() const { return width_; }
    int height() const { return height_; }
    void draw(int width, int height, float scale, const std::function<void(Canvas&)>& paint);
    void move(const Motion& x, const Motion& y, Ticks since = 0);
    void cut(const Motion& left, const Motion& top, const Motion& right, const Motion& bottom);  // nothing outside of it can be seen, also of its children
    void turn(const Motion& degrees, float x, float y);  // around this point
    void fade(const Motion& opacity);
private:
    Graphics& g_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<IDCompositionSurface> surface_;
    ComPtr<IDCompositionRectangleClip> clip_;
    ComPtr<IDCompositionRotateTransform> turn_;
    ComPtr<IDCompositionEffectGroup> effect_;
    int width_ = 0, height_ = 0;
};
