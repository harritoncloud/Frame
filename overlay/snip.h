#pragma once
#include "controls.h"
#include "settings.h"

// The program around the scissors.
class SnipHost {
public:
    virtual const Settings& settings() = 0;
    virtual void change(const Settings& settings) = 0;
    virtual void taken() = 0;                    // a piece has been chosen
    virtual void keep(bool ask) = 0;             // as a file, in the folder or wherever the user wants it
    virtual void again(int seconds) = 0;         // a new picture of the screen after a while
    virtual void close() = 0;
protected:
    ~SnipHost() = default;
};

// Cuts a piece out of a still picture of the monitor, in the manner of the Snipping Tool of Windows: first the area is
// chosen, then the piece can be drawn on. Places are counted in pixels of the picture.
// Knows nothing about windows or the clipboard.
class Snip final : public Controls {
public:
    enum Mode { Rectangle, Free, Window };
    // The windows on the picture come from the top. The scale is that of the canvas on which it will be drawn.
    Snip(SnipHost& host, Graphics& graphics, Picture&& still, std::vector<RECT> windows, float scale);
    void frame(Canvas& canvas, float width, float height, Ticks time) override;
    void move(float x, float y) override;
    void button(bool down) override;
    bool key(int code, int modifiers) override;
    void back();                                 // the right button of the mouse: one step back
    void straight(bool on) { straight_ = on; }   // the line that is being drawn

    bool chosen() const { return chosen_; }
    Picture piece() const;                       // with everything that has been drawn on it. Not while a picture is being drawn
    void copied();                               // the clipboard has it as it is now
    bool changed() const;                        // it looks different since then
    int width() const { return area_.right - area_.left; }
    int height() const { return area_.bottom - area_.top; }
    // How the pointer looks while it draws or rubs out.
    struct Nib {
        int size = 0;                            // in pixels
        Color color;
        bool operator==(const Nib&) const = default;
    };
    Nib nib() const;

private:
    enum class Tool { Pen, Marker, Eraser };
    enum class Act { None, Area, Lasso, Pick, Grip, Draw, Rub };  // what the pressed button of the mouse does
    enum Side { kLeft = 1, kTop = 2, kRight = 4, kBottom = 8 };
    using Points = std::vector<D2D1_POINT_2F>;
    struct Stroke {
        Points points;
        ComPtr<ID2D1PathGeometry> path;
        float width = 1;
        Color color;
        bool darkens = false;                    // a marker on something bright leaves what is dark as it is, like one on paper
    };
    using Ink = std::vector<std::shared_ptr<const Stroke>>;

    POINT at() const;                            // the pixel under the pointer
    Rect units(const RECT& pixels) const { return {pixels.left / k_, pixels.top / k_, (pixels.right - pixels.left) / k_, (pixels.bottom - pixels.top) / k_}; }
    RECT whole() const { return {0, 0, still_.width, still_.height}; }
    RECT between(POINT a, POINT b) const;        // the area with both pixels in it
    const RECT* under(POINT p) const;            // the window that can be seen there
    const RECT* pointed() const;
    int gripAt(POINT p) const;
    bool brightAt(D2D1_POINT_2F p) const;
    void press();
    void release();
    void cancel();                               // what the button was pressed for
    void choose(const RECT& area, ComPtr<ID2D1PathGeometry> shape = {});
    void anew();                                 // another area of the same picture
    void rub(D2D1_POINT_2F to);
    void commit(Ink ink);
    std::shared_ptr<const Stroke> stroke() const;
    ComPtr<ID2D1PathGeometry> path(const Points& points, bool closed) const;
    void draw(ID2D1DeviceContext* context, const Ink& ink) const;

    void picture();
    void outline();
    void modes();
    void tools();
    void strip(float x, float y, float width);   // the box of a row of symbols
    Rect room(float width = 0);                  // the next one in it
    void gap();
    Pointer aim() const;

    SnipHost& host_;
    Graphics& g_;
    Picture still_;
    ComPtr<ID2D1Bitmap1> bitmap_;
    std::vector<RECT> windows_;
    ComPtr<ID2D1Factory> factory_;
    ComPtr<ID2D1StrokeStyle> round_;
    float k_;                                    // pixels in a unit
    Settings s_;

    bool chosen_ = false;
    RECT area_{};
    ComPtr<ID2D1PathGeometry> shape_;            // if it is not a rectangle
    Tool tool_ = Tool::Pen;
    std::vector<Ink> steps_{1};                  // everything there was to be seen, for undo and redo
    size_t step_ = 0;

    Act act_ = Act::None;
    POINT from_{};                               // where the button was pressed
    Points points_;                              // the way since then
    RECT grabbed_{};
    int grip_ = 0;
    Ink left_;                                   // what the eraser has left so far

    bool straight_ = false;
    RECT copiedArea_{};
    Ink copiedInk_;
    Rect bar_;
    float spot_ = 0;                             // where the next symbol goes
};
