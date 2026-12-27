#pragma once
#include "statistics.h"
#include "words.h"
#include <optional>

// The little window that tells of something, and its parts. A strip in the colour of the theme comes first
// from beyond the edge of the screen, the box with the text follows and covers all but a rim of it.
Size messageSize(Canvas& c, const Message& message);
void drawMessage(Canvas& c, const Message& message, Color accent, Size size);  // the box, without a symbol that turns
void drawSymbol(Canvas& c, const Message& message, Color accent, Rect r);
int symbolSide(float scale);                 // pixels of a picture that can turn around the middle of the symbol
Color messageColor(const Message& message, Color accent);
struct MessageWay {
    Motion strip, box, turn;                 // sideways, in pixels, and the angle of the symbol
    double end() const { return std::max(strip.end(), box.end()); }
};
struct MessagePlace {
    float strip, box, stripOut, boxOut;      // where they rest, and where nobody sees them
};
MessageWay messageComes(const MessagePlace& place, bool turns);
MessageWay messageGoes(const MessagePlace& place);

Size drawIndicator(Canvas& c, int64_t seconds, float x, float y, bool draw);  // tells how much room it takes, without `draw` nothing else

// How the statistics come and go: they unroll from their upper edge. From 0 to 1.
Motion statisticsCome(float from = 0);
Motion statisticsGo(float from = 1);

// Everything that lies over the game or the desktop besides the menu. The pointer goes through it.
class Hud {
public:
    explicit Hud(Graphics& graphics) : g_(graphics) {}
    struct State {
        HMONITOR monitor = nullptr;
        bool recording = false;
        int64_t seconds = 0;                 // of the recording
        bool statistics = false;
        Readings readings;
        Timeline frames;                     // for the graph
        HWND menu = nullptr;                 // while it is open it lies above
    };
    void configure(const Settings& settings);
    void say(const Message& message);
    void update(const State& state);
    int wait() const { return wait_; }       // ms until the next update is wanted, 0: not before something happens
    RECT statisticsArea() const;             // the whole window
    RECT statisticsHeld() const;             // where the mouse can take it, nothing while it comes or goes
    bool hush(bool on);                      // hides the message from pictures for a moment; false: none is there

private:
    // The windows and the pictures in them, which Windows moves.
    struct Notice {
        explicit Notice(Graphics& g) : layer(g, false), strip(g, layer.root()), box(g, layer.root()), symbol(g, box.visual()) {}
        Layer layer;
        Sprite strip, box, symbol;
        MessagePlace place{};
        MessageWay way;
        Ticks since = 0;
    };
    struct Board {
        explicit Board(Graphics& g) : layer(g, false), box(g, layer.root()), words(g, box.visual()), frame(g, box.visual()), strip(g, frame.visual()) {}
        Layer layer;
        Sprite box, words, frame, strip;     // the background; the figures on it; where the graph is, and the curve that moves in it
        Statistics drawn;
        Motion way;
        Ticks since = 0;
        bool leaving = false;
    };
    // The curve is a long strip. Windows pulls it past the frame, and the program draws more of it at its end.
    struct Run {
        bool on = false;
        Ticks since = 0, shown = 0;          // at that time this moment was at the right edge of the graph
        double pace = 1;                     // how fast the moments pass, near 1
        Ticks begin = 0;                     // the moment at the left end of the strip
        uint64_t source = 0;
        Ticks newest = 0, drawn = 0;
        float top = 0, wanted = 0;           // ms at the upper edge, and where that goes
    };
    RECT corner(Size size, int corner) const;
    void yield(RECT& place, const RECT& other) const;
    RECT bar() const;
    void updateIndicator(const State& state, Canvas& measure);
    void updateStatistics(const State& state, Canvas& measure);
    void updateCurve(const Timeline& frames, Rect inside, bool anew);
    void updateMessage(Canvas& measure);
    void unfold(const Motion& way, bool leaving);
    void soon(int ms) { wait_ = wait_ ? std::min(wait_, std::max(ms, 1)) : std::max(ms, 1); }
    Graphics& g_;
    Settings settings_;
    std::optional<Layer> indicator_;
    std::optional<Notice> notice_;
    std::optional<Board> board_;
    Run run_;
    std::optional<Message> pending_;
    Message message_;
    Ticks until_ = 0, goneAt_ = 0;
    RECT screen_{};
    float scale_ = 1;
    int64_t drawnSeconds_ = -1;
    Readings shown_;
    Rooms rooms_;
    Ticks shownAt_ = 0, raiseAt_ = 0;
    int wait_ = 0;
    bool stale_ = true;                      // the settings have changed since the last drawing
    bool moved_ = false;                     // Windows has not been told of all changes yet
    bool hushed_ = false;                    // a screenshot is being taken
};
