#pragma once
#include "canvas.h"

// The look of everything Frame draws: dark, square, with thin lines.
constexpr Color kDark = gray(0x0C), kLight = gray(0x3C), kRim = gray(0x32), kGroup = gray(0x17), kText = gray(0xCD), kDim = gray(0x98), kFaint = gray(0x70), kRed = rgb(0xD8403A);

// A small window. Returns the inside, below the coloured line.
inline Rect drawBox(Canvas& c, Rect r, float opacity, bool line = true) {
    r = c.snap(r);
    const float d = c.line();
    const Rect inside = r.inset(2 * d, 2 * d);
    c.fill(inside, kGroup.with(opacity));
    c.edge(r, kDark.with(opacity));
    c.edge(r.inset(d, d), kLight.with(opacity));
    if (line && opacity > 0) c.rainbow({inside.x, inside.y, inside.w, 2 * d}, std::min(1.f, opacity * 1.5f));
    return {inside.x, inside.y + 2 * d, inside.w, inside.h - 2 * d};
}

// A little square, lit from above.
inline void drawTick(Canvas& c, Rect r, Color color) {
    r = c.snap(r);
    c.fill(r, kDark.with(color.a));
    c.fill(r.inset(c.line(), c.line()), shade(color, -3), shade(color, -37));
}
