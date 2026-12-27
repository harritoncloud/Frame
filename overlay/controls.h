#pragma once
#include "look.h"

inline const Font kPlain{12}, kBold{12, Face::Bold}, kSmall{10}, kTiny{9.5f};

namespace symbol {
constexpr wchar_t Video = 0xE714, Pictures = 0xE8B9, Screen = 0xE7F4, Settings = 0xE713, Keyboard = 0xE765, Folder = 0xF12B, Palette = 0xE790, Close = 0xE8BB, Photo = 0xE91B, Open = 0xED25,
                  Bin = 0xE74D, Back = 0xE72B, Cut = 0xE8C6, Play = 0xF5B0, Pause = 0xF8AE, Mute = 0xE74F, Loud = 0xE993, Voice = 0xE720, NoVoice = 0xF781, Full = 0xE740, Small = 0xE73F,
                  Left = 0xE76B, Right = 0xE76C, Area = 0xF407, Lasso = 0xF408, Windows = 0xF7ED, Whole = 0xE9A6, Write = 0xEE56, Timer = 0xE916, Pen = 0xE70F, Marker = 0xE7E6,
                  Eraser = 0xE75C, Undo = 0xE7A7, Redo = 0xE7A6, Save = 0xE74E, SaveAs = 0xE792, Copy = 0xE8C8, Unlock = 0xE785;
}

// Tells the controls apart, also from picture to picture.
constexpr uint32_t id(const char* name, uint32_t more = 0) {
    uint32_t hash = 2166136261u ^ more * 0x9E3779B1u;
    for (; *name; name++) hash = (hash ^ (uint8_t)*name) * 16777619u;
    return hash;
}
uint32_t idOf(const std::wstring& text);

// What the menu and the scissors are made of. Every picture is drawn from scratch, and each control reacts while it is
// being drawn, so there is no second copy of the state that could disagree with the settings. Knows nothing about windows.
class Controls {
public:
    enum class Pointer { Arrow, Hand, Move, Size, SizeOther, SizeWide, SizeTall, Cross, Own, None };  // Own: what is shown there is told by the class itself
    virtual ~Controls() = default;
    virtual void frame(Canvas& canvas, float width, float height, Ticks time) = 0;
    bool again() const { return again_; }        // a click has changed something, draw once more at once
    double wait() const { return wait_; }        // seconds until the next picture is wanted
    Pointer pointer() const { return pointer_; }
    virtual bool settle();                       // does what was clicked, called after drawing. Returns whether there was anything

    virtual void move(float x, float y);
    virtual void button(bool down);
    void wheel(float steps);
    virtual bool key(int code, int modifiers) = 0;  // true if there was a use for it
    // For checks: where a control was in the latest picture, and what is explained beside the pointer.
    Rect place(const char* name, uint32_t more = 0, uint32_t part = 0) const;
    Rect place(const char* name, const std::wstring& more, uint32_t part = 0) const;
    const std::wstring& explained() const { return hint_; }

protected:
    struct Touch { bool hover = false, held = false, clicked = false; float glow = 0; };
    using Format = std::function<std::wstring(int)>;
    using Names = std::vector<std::wstring>;
    struct Part { std::wstring name; bool* value; bool enabled = true; std::wstring hint; };  // one of several that a list switches
    using Parts = std::vector<Part>;
    using Rows = std::function<void()>;

    void reset();                                // as if nothing had been touched yet
    void begin(Canvas& canvas, float width, float height, Ticks time);
    void above();                                // the open list and the words that explain something lie over everything else
    void end();                                  // the clicks of this picture are used up

    Touch touch(uint32_t id, Rect r, bool enabled = true);
    bool reachable() const;                      // nothing lies above what is being drawn
    virtual bool covered() const { return false; }  // something else lies above the page where the pointer is
    float ease(uint32_t id, float target, float speed = 18);
    float fade(uint32_t id, bool on);
    void later(Rows task) { after_.push_back(std::move(task)); }
    void hint(Rect area, const std::wstring& text, bool atOnce = false);
    bool button(uint32_t id, Rect r, const std::wstring& label, const std::wstring& note = {}, bool enabled = true, Color color = kText);
    bool sign(uint32_t id, Rect r, wchar_t symbol, float size, bool lit = false, bool enabled = true);
    int signDrop(uint32_t id, Rect r, wchar_t symbol, float size, const Names& labels);  // opens a list. Returns the line that was chosen just now, otherwise -1
    bool tick(uint32_t id, float x, float y, const std::wstring& label, bool& value, bool enabled = true);
    void slider(uint32_t id, Rect r, int& value, int low, int high, int step, const Format& text, bool enabled = true);
    void meter(Rect r, float part, const std::wstring& text, Color color);
    bool combo(uint32_t id, Rect r, const std::wstring& text, bool enabled);
    void drop(uint32_t id, Rect r, const Names& labels, int& selected, bool enabled = true);
    void drop(uint32_t id, Rect r, const Parts& parts, bool enabled = true);
    float scroll(uint32_t id, Rect view, float content, float laneX);
    void slide(uint32_t id, int current, Rect view, bool sideways, float seconds, const std::function<void(int)>& draw);

    Canvas* c_ = nullptr;
    Color accent_;
    float w_ = 0, h_ = 0;

    // The pointer and what it has done since the last picture.
    float x_ = -1, y_ = -1, wheel_ = 0;
    bool down_ = false, pressed_ = false, released_ = false;
    bool stirred_ = false;                       // the user has moved or pressed something
    uint32_t active_ = 0;
    Rect clip_;

    bool again_ = false;
    Pointer pointer_ = Pointer::Arrow;
    double wait_ = 0.25;
    Ticks time_ = 0;
    float dt_ = 0;
    std::map<uint32_t, float> values_, scrolls_;
    std::map<uint32_t, Rect> places_;

    // The page that is on its way out is only looked at.
    struct Slide { int from = 0, to = 0; Ticks since = 0; };
    std::map<uint32_t, Slide> slides_;
    bool passive_ = false;

    int level_ = 0;                              // 0 the page, 1 a box above it, 2 the open list
    struct Choice { std::wstring name; bool on = false, enabled = true; std::wstring hint; };
    struct { uint32_t id = 0; Rect at; bool fresh = false; std::vector<Choice> lines; bool several = false; } open_;  // fresh: the click that has opened it is still going on
    uint32_t answered_ = 0;                      // the control whose list was clicked
    int answer_ = 0;

private:
    void list();
    void drawHint();
    std::vector<Rows> after_;
    // The words that explain what the pointer rests on.
    uint32_t hintId_ = 0, hintSeen_ = 0;
    Ticks hintSince_ = 0;
    std::wstring hint_;
    float hintX_ = 0, hintY_ = 0;
};
