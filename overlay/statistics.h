#pragma once
#include "look.h"
#include "sensors.h"
#include "settings.h"

// What the statistics say and where it stands. Compared with what is on the screen, so that nothing is drawn twice.
struct Statistics {
    struct Word {
        std::wstring text;
        Rect place;
        Font font;
        Color color;
        bool operator==(const Word&) const = default;
    };
    Size size;                  // nothing: there is nothing to show
    Rect held;                  // the figures and the graph, in a bar only a part of it
    Rect graph;                 // its frame
    std::vector<float> rules;   // thin lines between the groups, by their x
    float k = 1;                // how large everything is
    std::vector<Word> words;
    bool operator==(const Statistics&) const = default;
};
// In one line the figures stand close together. Each keeps the room that it needed in the last seconds,
// so that the others do not tremble when a digit comes and goes.
class Rooms {
public:
    size_t letters(size_t figure, size_t needed, Ticks at);
    void clear() { list_.clear(); }
private:
    struct Room { size_t letters = 0, needed = 0; Ticks since = 0; };
    std::vector<Room> list_;
};
// The room is what they may take on the monitor. If they need more, everything gets smaller.
Statistics arrangeStatistics(Canvas& c, const Readings& readings, const Settings& settings, Size room, Rooms* rooms = nullptr, Ticks at = 0);
// The background and what is written on it. The curve moves on its own.
void drawStatistics(Canvas& c, const Statistics& what, const Settings& settings);
void writeStatistics(Canvas& c, const Statistics& what, const Settings& settings);
Rect graphInside(Canvas& c, const Statistics& what);  // where the curve lies

// The curve. A moment lies at (moment - begin) * speed, `top` is the time in ms at the upper edge.
void drawCurve(Canvas& c, Rect r, const std::vector<Shot>& shots, Ticks begin, float speed, float top, const Settings& settings, float k);
// The usual time lies at a third of the height, so that stutters stand out.
float curveTop(const std::vector<Shot>& shots, Ticks from, Ticks to);

// Brings the figures on the screen closer to the measured ones instead of jumping there.
void approach(Readings& shown, const Readings& measured, double seconds);
