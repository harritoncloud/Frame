#include "hud.h"

constexpr float kMargin = 12, kRimWidth = 3, kSymbol = 17;  // from the edge of the monitor, what can be seen of the strip behind a message, and its symbol

// ---------------------------------------------------------------- message

static const Font kTitle{12.5f, Face::Bold}, kDetail{11};

Size messageSize(Canvas& c, const Message& m) {
    return {std::ceil(std::clamp(std::max(c.measure(m.title, kTitle), c.measure(m.detail, kDetail)) + 64, 180.f, 460.f)), m.detail.empty() ? 40.f : 50.f};
}

Color messageColor(const Message& m, Color accent) { return m.kind == Message::Recording || m.kind == Message::Warning ? kRed : accent; }

int symbolSide(float scale) { return (int)std::lround(kSymbol * scale) + 2 * (int)std::ceil(5 * scale); }

void drawSymbol(Canvas& c, const Message& m, Color accent, Rect r) {
    const wchar_t symbols[] = {0xE73E, 0, 0xE81C, 0xE722, 0xE720, 0xE7BA};
    c.icon(symbols[m.kind], r, kSymbol, messageColor(m, accent));
}

void drawMessage(Canvas& c, const Message& m, Color accent, Size size) {
    Rect r = drawBox(c, {0, 0, size.w, size.h}, 1);
    if (m.kind == Message::Recording) drawTick(c, {r.x + 18, r.cy() - 6, 12, 12}, kRed);
    else if (!m.turns) drawSymbol(c, m, accent, {r.x + 24 - kSymbol, r.cy() - kSymbol, 2 * kSymbol, 2 * kSymbol});
    const float left = r.x + 47, room = r.right() - left - 8;
    c.text(m.title, {left, m.detail.empty() ? r.y : r.y + 5, room, m.detail.empty() ? r.h : 18}, kTitle, gray(0xE2), Align::Left, Shadow::Below);
    c.text(m.detail, {left, r.y + 23, room, 16}, kDetail, kDim);
}

MessageWay messageComes(const MessagePlace& p, bool turns) {
    MessageWay way{Motion(p.stripOut).to(p.strip, 0, 0.24), Motion(p.boxOut).to(p.box, 0.1, 0.32), 0};
    if (turns) way.turn.to(-360, 0.2, 0.95);
    return way;
}

MessageWay messageGoes(const MessagePlace& p) {
    return {Motion(p.strip).to(p.stripOut, 0.1, 0.24, Motion::Gathering), Motion(p.box).to(p.boxOut, 0, 0.24, Motion::Gathering), 0};
}

// ---------------------------------------------------------------- recording icon

Size drawIndicator(Canvas& c, int64_t seconds, float x, float y, bool draw) {
    const Font font{12, Face::Bold};
    std::wstring clock = lengthText(seconds * 1000);
    std::wstring widest = clock;
    for (auto& ch : widest) if (iswdigit(ch)) ch = L'0';  // the size must not jump with every digit
    float w = std::ceil(c.measure(widest, font) + 38), h = 26;
    if (!draw) return {w, h};
    Rect r = drawBox(c, {x, y, w, h}, 0.94f);
    drawTick(c, {r.x + 9, r.cy() - 4, 8, 8}, kRed.with(seconds % 2 ? 0.45f : 1));
    c.text(clock, {r.x + 25, r.y - 1, r.w - 25, r.h}, font, gray(0xE2), Align::Left, Shadow::Below);
    return {w, h};
}

// ---------------------------------------------------------------- statistics

Motion statisticsCome(float from) { return Motion(from).to(1, 0, 0.28 * (1 - from)); }
Motion statisticsGo(float from) { return Motion(from).to(0, 0, 0.19 * from, Motion::Gathering); }

// ---------------------------------------------------------------- windows

void Hud::configure(const Settings& settings) {
    settings_ = settings;
    stale_ = true;
}

void Hud::say(const Message& message) { pending_ = message; }

// A place in a corner of the monitor.
RECT Hud::corner(Size size, int corner) const {
    int w = (int)std::ceil(size.w * scale_), h = (int)std::ceil(size.h * scale_), margin = (int)std::lround(kMargin * scale_);
    int x = corner % 2 ? screen_.right - margin - w : screen_.left + margin, y = corner / 2 ? screen_.bottom - margin - h : screen_.top + margin;
    return {x, y, x + w, y + h};
}

// Moves a window out of the way of another one, towards the middle of the monitor.
void Hud::yield(RECT& r, const RECT& other) const {
    RECT common;
    if (!IntersectRect(&common, &r, &other)) return;
    const int gap = (int)std::lround(6 * scale_);
    OffsetRect(&r, 0, other.top + other.bottom < screen_.top + screen_.bottom ? other.bottom + gap - r.top : other.top - gap - r.bottom);
}

// The bar lies at the very edge, and everything else makes room for it.
RECT Hud::bar() const { return settings_.statsLayout == Settings::Bar && !(board_ && board_->leaving) ? statisticsArea() : RECT{}; }

void Hud::update(const State& state) {
    MONITORINFO info{sizeof info};
    HMONITOR monitor = state.monitor ? state.monitor : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (!GetMonitorInfoW(monitor, &info)) return;
    if (!EqualRect(&screen_, &info.rcMonitor)) stale_ = true;
    screen_ = info.rcMonitor;
    scale_ = (screen_.bottom - screen_.top) / 1080.f;
    Canvas measure(g_, scale_);
    const bool again = stale_;
    wait_ = 0;
    updateIndicator(state, measure);
    updateStatistics(state, measure);
    stale_ = false;
    updateMessage(measure);
    if (std::exchange(moved_, false)) g_.commit();
    // Windows that came later must not cover these.
    if (const Ticks t = now(); again || t >= raiseAt_) {
        raiseAt_ = t + kSecond / 4;
        if (board_ && board_->layer.shown()) board_->layer.raise(state.menu);
        if (indicator_ && indicator_->shown()) indicator_->raise(state.menu);
        if (notice_ && notice_->layer.shown()) notice_->layer.raise();
    }
}

void Hud::updateIndicator(const State& state, Canvas& measure) {
    const bool on = state.recording && settings_.indicator;
    if (on != (indicator_ && indicator_->shown())) stale_ = true;  // the others make room for it
    if (!on) {
        if (indicator_) indicator_->hide();
        return;
    }
    RECT place = corner(drawIndicator(measure, state.seconds, 0, 0, false), settings_.indicatorCorner);
    yield(place, bar());
    if (!stale_ && drawnSeconds_ == state.seconds && EqualRect(&place, &indicator_->area())) return;
    drawnSeconds_ = state.seconds;
    if (!indicator_) indicator_.emplace(g_, false);
    indicator_->place(place);
    indicator_->draw(scale_, [&](Canvas& c) { drawIndicator(c, state.seconds, 0, 0, true); });
    indicator_->show();
}

RECT Hud::statisticsArea() const { return board_ && board_->layer.shown() ? board_->layer.area() : RECT{}; }

RECT Hud::statisticsHeld() const {
    if (!board_ || !board_->layer.shown() || board_->leaving || now() < board_->since + Ticks(board_->way.end() * kSecond)) return {};
    const RECT& r = board_->layer.area();
    const Rect& held = board_->drawn.held;
    return {r.left + (int)std::lround(held.x * scale_), r.top, r.left + (int)std::lround(held.right() * scale_), r.bottom};
}

// Tells Windows how the parts of the statistics open or close.
void Hud::unfold(const Motion& way, bool leaving) {
    Board& b = *board_;
    b.way = way;
    b.since = now();
    b.leaving = leaving;
    b.box.cut(0, 0, float(b.box.width()), way.times(float(b.box.height())));
    moved_ = true;
}

void Hud::updateStatistics(const State& state, Canvas& measure) {
    const Ticks t = now();
    const bool up = board_ && board_->layer.shown();
    const double passed = up ? double(t - board_->since) / kSecond : 0;
    if (!state.statistics) {
        if (!up) return;
        if (!board_->leaving) {
            unfold(statisticsGo(board_->way.at(passed)), true);
            return soon(int(board_->way.end() * 1000) + 5);
        }
        if (passed < board_->way.end()) return soon(int((board_->way.end() - passed) * 1000) + 5);
        board_->layer.hide();
        run_ = {};
        shown_ = {};
        rooms_.clear();
        return;
    }
    if (!state.readings.known) return soon(15);  // the first figures take a moment
    approach(shown_, state.readings, double(t - shownAt_) / kSecond);
    shownAt_ = t;
    SYSTEMTIME clock;
    GetLocalTime(&clock);
    shown_.time = (clock.wHour * 60 + clock.wMinute) * 60 + clock.wSecond;
    if (stale_) rooms_.clear();  // there may be other figures now

    const bool bar = settings_.statsLayout == Settings::Bar;
    const float width = (screen_.right - screen_.left) / scale_;
    Statistics next = arrangeStatistics(measure, shown_, settings_, {bar ? width : width - 2 * kMargin, 1080 - 2 * kMargin}, &rooms_, t);
    if (next.size.w <= 0) {
        if (up) board_->layer.hide();
        return soon(250);
    }
    if (!board_) board_.emplace(g_);
    Board& b = *board_;
    // The two positions are shares of the room that is left on the monitor.
    const int w = bar ? screen_.right - screen_.left : (int)std::ceil(next.size.w * scale_), h = (int)std::ceil(next.size.h * scale_), margin = bar ? 0 : (int)std::lround(kMargin * scale_);
    const int down = std::max(0, int(screen_.bottom - screen_.top) - 2 * margin - h);
    const int x = screen_.left + margin + MulDiv(std::max(0, int(screen_.right - screen_.left) - 2 * margin - w), settings_.statsX, 10000);
    const int y = screen_.top + margin + (bar ? settings_.statsY < 5000 ? 0 : down : MulDiv(down, settings_.statsY, 10000));
    RECT place{x, y, x + w, y + h};
    if (!bar && indicator_ && indicator_->shown()) yield(place, indicator_->area());
    b.layer.place(place);

    const bool anew = stale_ || !up || w != b.box.width() || h != b.box.height() || !(next.graph == b.drawn.graph);
    if (anew) b.box.draw(w, h, scale_, [&](Canvas& c) { drawStatistics(c, next, settings_); });
    if (anew || !(next == b.drawn)) {
        b.words.draw(w, h, scale_, [&](Canvas& c) { writeStatistics(c, next, settings_); });
        moved_ = true;
    }
    const Rect inside = next.graph.w > 0 ? graphInside(measure, next) : Rect{};
    b.drawn = std::move(next);
    if (anew) {
        b.frame.move(std::round(inside.x * scale_), std::round(inside.y * scale_));
        b.frame.cut(0, 0, std::round(inside.w * scale_), std::round(inside.h * scale_));
    }
    if (inside.w > 0) updateCurve(state.frames, inside, anew);
    if (!up || b.leaving) unfold(statisticsCome(up ? b.way.at(passed) : 0), false);
    else if (anew) unfold(b.way.rest(passed), false);
    b.layer.setCaptured(settings_.statsCaptured);
    b.layer.show();
    soon(50);
}

// Draws the end of the strip and sees to it that Windows always has some way to go.
void Hud::updateCurve(const Timeline& frames, Rect inside, bool anew) {
    constexpr Ticks kRun = 2 * kSecond, kLead = kSecond / 10;
    constexpr double kFastest = 1.25;
    Board& b = *board_;
    const Ticks t = now(), span = settings_.graphSpan * kSecond;
    const float wide = std::round(inside.w * scale_), speed = wide / settings_.graphSpan;  // pixels a second
    const int height = (int)std::round(inside.h * scale_), length = (int)std::ceil(wide + speed * (double(kLead) + kRun * kFastest) / kSecond) + 2;
    Ticks at = run_.shown + Ticks(run_.pace * double(t - run_.since));
    const bool jump = !run_.on || run_.source != frames.source || std::llabs(at - frames.shown) > kSecond * 3 / 2;
    const bool further = anew || jump || t - run_.since > kRun - 4 * kSecond / 10 || length != b.strip.width() || height != b.strip.height();
    if (further) {
        if (jump) at = frames.shown;
        run_.on = true;
        run_.source = frames.source;
        run_.since = t;
        run_.shown = at;
        run_.begin = at - span - kLead;
        // The service of NVIDIA may be a little later or earlier than before. That is made up for on the way.
        run_.pace = std::clamp(1 + double(frames.shown - at) / kRun, 0.8, kFastest);
        const float lead = -speed * float(kLead) / kSecond;
        b.strip.move(Motion(lead).to(lead - float(speed * run_.pace * kRun / kSecond), 0, double(kRun) / kSecond, Motion::Even), 0, t);
    }
    // The scale follows only if it has to.
    const float wanted = curveTop(frames.shots, at - span, at);
    if (wanted > 0 && std::fabs(wanted - run_.wanted) > run_.wanted * 0.15f) run_.wanted = wanted;
    const float before = run_.top;
    if (jump || run_.top <= 0) run_.top = run_.wanted;
    else if (std::fabs(run_.wanted - run_.top) > run_.wanted * 0.01f) run_.top += (run_.wanted - run_.top) * 0.3f;
    else run_.top = run_.wanted;
    const Ticks newest = frames.shots.empty() ? 0 : frames.shots.back().at;
    if (!further && run_.top == before && (newest == run_.newest || t - run_.drawn < 80 * kMs)) return;
    run_.newest = newest;
    run_.drawn = t;
    b.strip.draw(length, height, scale_, [&](Canvas& c) { drawCurve(c, {0, 0, length / scale_, height / scale_}, frames.shots, run_.begin, speed / scale_, run_.top, settings_, b.drawn.k); });
    moved_ = true;
}

bool Hud::hush(bool on) {
    hushed_ = on;
    if (!notice_ || !notice_->layer.shown()) return false;
    notice_->layer.setCaptured(settings_.messagesCaptured && !on);
    return settings_.messagesCaptured;
}

void Hud::updateMessage(Canvas& measure) {
    const Ticks t = now();
    if (pending_) {
        message_ = *std::exchange(pending_, std::nullopt);
        const Color accent = rgb(settings_.color);
        const Size size = messageSize(measure, message_);
        const bool right = settings_.messageCorner % 2;
        RECT place = corner(size, settings_.messageCorner);
        const int w = place.right - place.left, h = place.bottom - place.top, rim = (int)std::lround(kRimWidth * scale_), edge = (int)std::lround(kMargin * scale_);
        // The window reaches to the edge of the monitor, that is where everything comes from.
        if (right) place.left -= rim, place.right = screen_.right;
        else place.left = screen_.left, place.right += rim;
        yield(place, bar());
        if (indicator_ && indicator_->shown()) yield(place, indicator_->area());
        const bool up = notice_ && notice_->layer.shown();
        if (!notice_) notice_.emplace(g_);
        Notice& n = *notice_;
        n.layer.place(place);
        const Color color = messageColor(message_, accent);
        n.strip.draw(w + rim, h, scale_, [&](Canvas& c) { c.fill({0, 0, (w + rim) / scale_, h / scale_}, shade(color, 10), shade(color, -30)); });
        n.box.draw(w, h, scale_, [&](Canvas& c) { drawMessage(c, message_, accent, size); });
        // A symbol that turns has a picture of its own.
        const int own = message_.turns ? symbolSide(scale_) : 1;
        n.symbol.draw(own, own, scale_, [&](Canvas& c) { if (message_.turns) drawSymbol(c, message_, accent, {0, 0, own / scale_, own / scale_}); });
        const float d = 2 * measure.line();
        n.symbol.move(std::round((d + 24) * scale_) - own / 2, std::round((2 * d + (size.h - 3 * d) / 2) * scale_) - own / 2);
        const MessagePlace whole = right ? MessagePlace{0, (float)rim, float(place.right - place.left), float(place.right - place.left)} : MessagePlace{(float)edge, (float)edge, -float(w + rim), -float(w)};
        MessagePlace from = whole;
        // If there is a message already, only the box comes anew.
        if (up) from.stripOut = goneAt_ ? n.way.strip.at(double(t - n.since) / kSecond) : whole.strip;
        if (up && message_.same && !goneAt_) from.boxOut = whole.box;
        n.place = whole;
        n.way = messageComes(from, message_.turns);
        n.since = t;
        n.strip.move(n.way.strip, 0);
        n.box.move(n.way.box, 0);
        n.symbol.turn(n.way.turn, own / 2.f, own / 2.f);
        n.layer.setCaptured(settings_.messagesCaptured && !hushed_);
        n.layer.show();
        moved_ = true;
        goneAt_ = 0;
        until_ = t + (message_.seconds > 0 ? Ticks(message_.seconds * kSecond) : settings_.messageSeconds * kSecond);
    } else if (until_ && !goneAt_ && t >= until_) {
        Notice& n = *notice_;
        n.way = messageGoes(n.place);
        n.since = t;
        n.strip.move(n.way.strip, 0);
        n.box.move(n.way.box, 0);
        moved_ = true;
        goneAt_ = t + Ticks(n.way.end() * kSecond) + 20 * kMs;
    } else if (goneAt_ && t >= goneAt_) {
        notice_->layer.hide();
        until_ = goneAt_ = 0;
    }
    if (until_) soon(int(((goneAt_ ? goneAt_ : until_) - t) / kMs) + 1);
}
