#include "panel.h"

namespace {

// The parts of the window, in units.
constexpr float kTabs = 75, kTab = 64, kMarginX = 19, kMarginY = 20, kGap = 20;
constexpr float kBox = 17, kLabel = 37;  // where squares and names begin inside a group

constexpr int kLeastFps = 5;

std::wstring percent(int v) { return textf(L"%d%%", v); }

// As many as the monitor shows stay as many when it gets another rate.
int fpsOf(int wanted, double refresh) { return wanted >= std::lround(refresh) ? 0 : std::max(kLeastFps, wanted); }

// The hue goes from 0 to 6, the other two from 0 to 1.
Color fromHue(float h, float s, float v) {
    auto part = [&](float n) {
        const float k = std::fmod(n + h, 6.f);
        return v - v * s * std::max(0.f, std::min({k, 4 - k, 1.f}));
    };
    return {part(5), part(3), part(1)};
}

int packed(Color c) {
    auto byte = [](float v) { return std::clamp((int)std::lround(v * 255), 0, 255); };
    return byte(c.r) << 16 | byte(c.g) << 8 | byte(c.b);
}

// The beginning and the end of a path say the most about it.
std::wstring fitting(Canvas& c, const std::wstring& path, float width, Font font) {
    if (c.measure(path, font) <= width) return path;
    const size_t drive = path.find(L'\\');
    for (size_t from = path.find(L'\\', drive + 1); drive != std::wstring::npos && from != std::wstring::npos; from = path.find(L'\\', from + 1)) {
        std::wstring shorter = path.substr(0, drive) + L"\\…" + path.substr(from);
        if (c.measure(shorter, font) <= width) return shorter;
    }
    return path;
}

}  // namespace

// ---------------------------------------------------------------- input

void Panel::opened(Page page, Tab tab) {
    page_ = page;
    tab_ = tab;
    filter_.clear();
    scrolls_.clear();
    viewing_ = full_ = false;
    box_ = {};
    opened();
}

void Panel::opened() {
    reset();
    gone_ = {};
    sure_.clear();
    asleep_ = viewing_;
    moving_ = false;
}

void Panel::closed() {
    if (grabbing_ >= 0) grab(-1);
    listening_ = watching_ = false;
    host_.listen(false);
    host_.watchNvidia(false);
    if (!asleep_) left_ = data_.clip.position;
    Settings s = host_.settings();
    const Settings before = s;
    s.panelPage = (int)page_;
    s.panelTab = (int)tab_;
    s.panelCard = (int)card_;
    if (typed_.id == id("fps") && !typed_.text.empty()) s.fps = fpsOf(_wtoi(typed_.text.c_str()), data_.refresh);
    if (!(s == before)) host_.change(s);
}

bool Panel::settle() {
    const bool any = Controls::settle();
    host_.listen(listening_);
    host_.watchNvidia(watching_);
    return any;
}

void Panel::grab(int key) {
    if ((grabbing_ >= 0) != (key >= 0)) host_.grabKeys(key >= 0);
    grabbing_ = key;
    grabHint_.clear();
}

bool Panel::key(int code, int modifiers) {
    if (type(code, modifiers)) return true;
    if (grabbing_ < 0) {
        const bool clip = viewing_ && page_ == Page::Gallery;
        if (code != VK_ESCAPE) return clip && !open_.id && !modifiers && clipKey(code);
        if (open_.id) open_.id = 0;
        else if (box_.id) box_ = {};
        else if (!sure_.empty()) sure_.clear();
        else if (clip && full_) full_ = false;
        else if (clip) leave();
        else host_.close();
        return true;
    }
    if (code == VK_ESCAPE) {
        grab(-1);
        return true;
    }
    for (int modifier : {VK_CONTROL, VK_MENU, VK_SHIFT, VK_LWIN, VK_RWIN, VK_LCONTROL, VK_RCONTROL, VK_LMENU, VK_RMENU, VK_LSHIFT, VK_RSHIFT})
        if (code == modifier) return true;
    const bool alone = (code >= VK_F1 && code <= VK_F24) || code == VK_SNAPSHOT || code == VK_PAUSE || code == VK_SCROLL || code == VK_INSERT;
    if (!(modifiers & (MOD_ALT | MOD_CONTROL | MOD_WIN)) && !alone) {
        grabHint_ = L"Add Alt or Ctrl";
        return true;
    }
    Settings changed = host_.settings();
    Hotkey chosen{modifiers, code};
    for (auto& other : changed.hotkeys) if (other == chosen) other = {};  // one combination does one thing
    changed.hotkeys[grabbing_] = chosen;
    grab(-1);
    host_.change(changed);
    return true;
}

// A frame with its name in the upper line. Returns the inside.
Rect Panel::box(Rect r, const std::wstring& title) {
    r = c_->snap(r);
    if (!passive_) groupsDrawn_.push_back(r);
    const float d = c_->line(), from = c_->snap(r.x + 10), to = c_->snap(title.empty() ? from : from + c_->measure(title, kBold) + 9);
    c_->fill({r.x + 2 * d, r.y + 2 * d, r.w - 4 * d, r.h - 4 * d}, kGroup);
    for (auto [b, color] : {std::pair{r, kDark}, {r.inset(d, d), gray(0x28)}}) {
        c_->fill({b.x, b.y, from - b.x, d}, color);
        c_->fill({to, b.y, b.right() - to, d}, color);
        c_->fill({b.x, b.y, d, b.h}, color);
        c_->fill({b.right() - d, b.y, d, b.h}, color);
        c_->fill({b.x, b.bottom() - d, b.w, d}, color);
    }
    c_->text(title, {from + 4, r.y - 9, r.w - 14, 19}, kBold, gray(0xCB), Align::Left, Shadow::Below);
    return r.inset(2 * d, 2 * d);
}

// One line of the list of pages. What lies behind the chosen one is drawn by the list, because it moves.
bool Panel::line(uint32_t key, Rect r, const std::wstring& label, bool selected, wchar_t sign) {
    Touch t = touch(key, r);
    const float on = ease(key + 1, selected ? 1.f : 0.f, 22);
    if (t.glow > 0 && on < 1) c_->fill(r, gray(0x1D, 0.6f * t.glow * (1 - on)));
    if (t.press) c_->turn(r.x + 21, r.cy(), 1 - 0.2f * t.press);
    c_->icon(sign, r.x + 21, r.cy(), 15, mix(mix(gray(0x8C), gray(0xC0), t.glow), accent_, on));
    if (t.press) c_->straight();
    c_->text(label, {r.x + 40 + c_->line() * std::round(std::max(0.f, t.press)), r.y, r.w - 44, r.h - 1}, selected ? kBold : kPlain, mix(shade(kText, int(20 * t.glow)), accent_, on));
    return t.clicked;
}

// ---------------------------------------------------------------- the whole picture

int Panel::megabits() const {
    if (s_.megabits) return s_.megabits;
    const VideoShape s = shape();
    return suggestedMegabits((Codec)s_.codec, s.width, s.height, s.fps);
}

void Panel::frame(Canvas& canvas, float width, float height, Ticks time) {
    begin(canvas, width, height, time);
    const Rect screen{0, 0, width, height};
    listening_ = watching_ = false;
    data_ = host_.look();
    s_ = host_.settings();
    n_ = data_.nvidia.now;
    accent_ = rgb(s_.color);
    const Settings before = s_;
    const NvidiaSettings had = n_;
    if (page_ == Page::Nvidia && !data_.nvidia.there) page_ = Page::Capture;
    groupsDrawn_.clear();
    const bool covered = open_.id || box_.id;
    if (time_ > sureUntil_) sure_.clear();
    if (std::exchange(stirred_, false)) stirredAt_ = time_;
    if (data_.clip.playing) wait_ = std::min(wait_, 1 / 30.0);  // for the time. The pictures come when they are due.
    if (asleep_ && page_ == Page::Gallery) {
        asleep_ = false;
        later([this] {
            if (!host_.watch(viewed_, left_, false)) viewing_ = full_ = false;
            else if (!voice_) host_.voice(false);
        });
    }

    c_->fill(screen, black(s_.panelDim / 100.f));
    arrange();
    // A clip over the whole screen hides the menu, which is only looked at on the way there.
    const float grown = viewing_ ? ease(id("cinema"), full_ ? 1.f : 0.f, 22) : 0;
    if (!viewing_) values_[id("cinema")] = 0;
    passive_ = full_;
    if (grown < 1) window();
    passive_ = false;
    clip_ = screen;
    if (grown > 0) cinema(grown);
    if (!full_) statistics();
    more();
    above();

    if (pressed_ && !active_ && !covered) {
        if (grabbing_ >= 0) grab(-1);
        if (!window_.has(x_, y_)) later([this] { host_.close(); });
        else if (std::ranges::none_of(groupsDrawn_, [&](Rect& g) { return g.has(x_, y_); })) {
            moving_ = true;
            grabX_ = x_ - window_.x;
            grabY_ = y_ - window_.y;
        }
    }
    if (released_) moving_ = false;
    end();
    if (!(s_ == before)) {
        host_.change(s_);
        again_ = true;
    }
    if (!(n_ == had)) {
        host_.setNvidia(n_);
        again_ = true;
    }
}

void Panel::window() {
    const float d = c_->line();
    c_->fill(window_, kDark);
    c_->edge(window_.inset(d, d), kLight);
    c_->edge(window_.inset(2 * d, 2 * d), gray(0x28), 3);
    c_->edge(window_.inset(5 * d, 5 * d), kLight);
    const Rect in = window_.inset(6 * d, 6 * d);
    c_->dots(in);
    c_->fill({in.x, in.y, in.w, 4 * d}, gray(0x06));
    c_->rainbow({in.x + d, in.y + d, in.w - 2 * d, 2 * d});
    const Rect column{in.x, in.y + 4 * d, c_->snap(kTabs), in.h - 4 * d}, view{column.right(), column.y, in.right() - column.right(), column.h};
    tabs(column);
    corner();
    slide(id("pages"), (int)page_, view, false, 0.18f, [&](int page) {
        const Rect r = view.inset(kMarginX, kMarginY);
        if (page == (int)Page::Capture) capture(r);
        else if (page == (int)Page::Gallery) gallery(r);
        else if (page == (int)Page::Interface) overlay(r);
        else if (page == (int)Page::Nvidia) nvidia(r);
        else settings(r);
    });
}

// Where the window is. It can be taken anywhere between the groups, and its lower right corner changes the size.
void Panel::arrange() {
    const bool sizing = active_ == id("corner");
    float w = std::clamp((float)s_.panelWidth, kMinWidth, std::max(kMinWidth, w_)), h = std::clamp((float)s_.panelHeight, kMinHeight, std::max(kMinHeight, h_));
    float x = (w_ - w) / 2 + s_.panelX * h_ / 10000, y = (h_ - h) / 2 + s_.panelY * h_ / 10000;
    if (moving_) x = x_ - grabX_, y = y_ - grabY_;
    if (sizing) {
        x = window_.x;
        y = window_.y;
        w = std::clamp(x_ + grabX_ - x, kMinWidth, std::max(kMinWidth, w_ - x));
        h = std::clamp(y_ + grabY_ - y, kMinHeight, std::max(kMinHeight, h_ - y));
    }
    window_ = c_->snap(Rect{std::clamp(x, 0.f, std::max(0.f, w_ - w)), std::clamp(y, 0.f, std::max(0.f, h_ - h)), w, h});
    if (!moving_ && !sizing) return;
    wait_ = 0;
    if (!released_) return;
    s_.panelX = (int)std::lround((window_.cx() - w_ / 2) * 10000 / h_);
    s_.panelY = (int)std::lround((window_.cy() - h_ / 2) * 10000 / h_);
    if (sizing) s_.panelWidth = (int)std::lround(window_.w), s_.panelHeight = (int)std::lround(window_.h);
}

void Panel::corner() {
    const uint32_t key = id("corner");
    Touch t = touch(key, {window_.right() - 17, window_.bottom() - 17, 17, 17});
    if (t.hover || t.held) pointer_ = Pointer::Size;
    if (pressed_ && active_ == key) grabX_ = window_.right() - x_, grabY_ = window_.bottom() - y_;
    const float d = c_->line(), right = window_.right() - 9 * d, bottom = window_.bottom() - 9 * d;
    for (int i = 0; i < 3; i++) for (int k = 0; k + i < 3; k++) c_->fill({right - 3 * d * i - d, bottom - 3 * d * k - d, d, d}, gray(0x5A + int(0x70 * std::max(t.glow, t.held ? 1.f : 0.f))));
}

void Panel::tabs(Rect r) {
    // Without NVIDIA's driver there is no page for it.
    auto place = [&](int page) { return float(page - (page > (int)Page::Nvidia && !data_.nvidia.there)); };
    auto at = [&](float place) { return r.y + 10 + kTab * place; };
    const float d = c_->line(), from = c_->snap(at(ease(id("tabs"), place((int)page_), 20))), to = c_->snap(from + kTab);
    // The chosen one opens to the right. What is above and below it is a dark block with a lit edge.
    auto block = [&](float top, float bottom, bool lower) {
        Rect b{r.x, top, r.w, bottom - top};
        c_->fill(b, gray(0x28));
        b = {b.x, b.y + (lower ? d : 0), b.w - d, b.h - d};
        c_->fill(b, gray(0));
        c_->fill({b.x, b.y + (lower ? d : 0), b.w - d, b.h - d}, kDark);
    };
    block(r.y, from, false);
    block(to, r.bottom() + d, true);
    static const struct { wchar_t sign; const wchar_t* name; } pages[] = {{symbol::Video, L"Capture"}, {symbol::Pictures, L"Gallery"}, {symbol::Screen, L"In-game interface"}, {symbol::Card, L"NVIDIA"}, {symbol::Settings, L"Settings"}};
    for (int i = 0; i < (int)Page::Count; i++) {
        if (i == (int)Page::Nvidia && !data_.nvidia.there) continue;
        const Rect one{r.x, at(place(i)), r.w - 2 * d, kTab};
        const uint32_t key = id("tab", i);
        Touch t = touch(key, one);
        const bool on = (int)page_ == i;
        const float lit = ease(key + 1, on ? 1.f : 0.f, 20);
        if (t.press) c_->turn(one.cx(), one.cy(), 1 - 0.16f * t.press);
        if (lit > 0) c_->icon(pages[i].sign, one.cx() + d, one.cy() + d, 30, black(0.8f * lit));
        c_->icon(pages[i].sign, one.cx(), one.cy(), 30, mix(mix(gray(0x68), gray(0xBD), t.glow), gray(0xFF), lit));
        if (t.press) c_->straight();
        hint(one, pages[i].name);
        if (!t.clicked || on) continue;
        page_ = (Page)i;
        if (grabbing_ >= 0) grab(-1);
        if (data_.clip.playing) host_.run(false);  // it waits there
    }
}

// The statistics lie beside the menu and can be put somewhere else while it is open.
void Panel::statistics() {
    const uint32_t key = id("statistics");
    const Rect r = data_.statistics;
    if (r.w <= 0 || (active_ != key && window_.has(x_, y_))) return;
    Touch t = touch(key, r);
    if (pressed_ && active_ == key) grabX_ = x_ - r.x, grabY_ = y_ - r.y;
    if (active_ == key) {
        // It likes the edges and the middle of the screen.
        auto share = [](float at, float length) {
            for (float stop : {0.f, length / 2, length}) if (std::fabs(at - stop) < 7) at = stop;
            return length > 0 ? (int)std::lround(std::clamp(at / length, 0.f, 1.f) * 10000) : 0;
        };
        s_.statsX = share(x_ - grabX_ - data_.room.x, data_.room.w);
        s_.statsY = share(y_ - grabY_ - data_.room.y, data_.room.h);
        wait_ = 0;
    }
    if (t.hover || t.held) pointer_ = Pointer::Move;
    if (const float on = t.held ? 1 : t.glow; on > 0) c_->edge(c_->snap(r).inset(-c_->line(), -c_->line()), accent_.with(on));
    hint(r, L"Drag to move");
}

// The small box that a gear has opened. It comes out of the gear, and goes back into it.
void Panel::more() {
    if (box_.id && !std::exchange(box_.seen, false)) box_ = {};  // its gear is on another page now
    clip_ = {0, 0, w_, h_};
    auto place = [&](const Box& b) {
        const float h = heights_[b.id + 1];
        Rect r{b.at.right() + 7, b.at.cy() - 19, b.width, h};
        if (r.right() > w_ - 8) r.x = b.at.x - 7 - r.w;
        r.y = std::clamp(r.y, 8.f, std::max(8.f, h_ - 8 - h));
        return c_->snap(r);
    };
    float& out = values_[id("box.gone")];
    if (box_.id) {
        boxRect_ = place(box_);
        // A click elsewhere closes it and still does what it is meant to do.
        if (pressed_ && !open_.id && active_ != box_.id && !boxRect_.has(x_, y_)) box_ = {};
    }
    if (gone_.id && gone_.id != box_.id) {
        out = std::max(0.f, out - dt_ / 0.11f);
        if (out > 0) {
            const bool passive = std::exchange(passive_, true);
            const Rect r = place(gone_);
            boxRows(r, gone_.rows, out, r.x > gone_.at.x);
            passive_ = passive;
            wait_ = 0;
        }
        if (out <= 0) gone_ = {};
    }
    if (!box_.id) return;
    // Its rows are told anew with every picture. The latest are kept for its way out.
    gone_ = std::move(box_);
    box_ = {gone_.id, gone_.at, gone_.width};
    const float in = out = fade(id("box"), true);
    boxRows(boxRect_, gone_.rows, in, boxRect_.x > gone_.at.x);
    float& height = heights_[gone_.id + 1];
    const float needed = top_ + 6 - boxRect_.y;
    if (std::fabs(height - needed) > 0.5f) again_ = true;
    height = needed;
}

void Panel::boxRows(Rect r, const Rows& rows, float part, bool left) {
    const float d = c_->line(), away = (left ? -10.f : 10.f) * (1 - part) * (1 - part);
    level_ = 1;
    c_->shift(away, 0);
    c_->veil(part);
    c_->fill(r, gray(0x09));
    c_->fill(r.inset(d, d), kRim);
    c_->fill(r.inset(2 * d, 2 * d), gray(0x1C));
    content_ = r;
    top_ = r.y + 6;
    rows();
    c_->unveil();
    c_->shift(-away, 0);
    level_ = 0;
}

// ---------------------------------------------------------------- groups and rows

// Groups one below the other. If they do not fit, all of them move together.
void Panel::column(uint32_t key, Rect r, const Rows& rows) {
    const Rect view{r.x, r.y - 10, r.w, r.h + 12}, clip = clip_;
    content_ = r;
    top_ = r.y - scroll(key, view, heights_[key], r.right() + 7);
    columnId_ = key;
    groups_ = 0;
    const float begin = top_;
    c_->push(view);
    clip_ = view;
    rows();
    clip_ = clip;
    c_->pop();
    if (heights_[key + 1] != groups_) again_ = true;
    heights_[key + 1] = float(groups_);
    heights_[key] = top_ - begin - kGap + 12;
}

// The background of a group is as high as the group was in the previous picture. The last one reaches down to the end of the column.
void Panel::group(const std::wstring& title) {
    groupId_ = columnId_ + 2 + groups_++;
    groupTop_ = top_;
    float h = heights_[groupId_];
    if (h > 0 && groups_ == heights_[columnId_ + 1]) h = std::max(h, content_.bottom() - top_);
    if (h > 0) box({content_.x, top_, content_.w, h}, title);
    top_ += 14;
}

void Panel::groupEnd() {
    top_ += 9;
    const float h = top_ - groupTop_;
    if (heights_[groupId_] != h) again_ = true;
    heights_[groupId_] = h;
    top_ += kGap;
}

Rect Panel::control(float middle, float height) const {
    const float right = content_.right() - (level_ ? 15 : 37), width = level_ ? 120 : std::clamp(std::min(content_.w * 0.46f, content_.w - 145), 100.f, 190.f);
    return {right - width, middle - height / 2, width, height};
}

float Panel::row(const std::wstring& label, bool enabled, float height) {
    row_ = {content_.x + 4, top_, content_.w - 8, height};
    const float middle = top_ + height / 2, x = content_.x + (level_ ? 13 : kLabel + 2);
    c_->text(label, {x, middle - 10, control(middle).x - 13 - x, 19}, kPlain, kText.with(enabled ? 1.f : 0.4f));
    top_ += height;
    return middle;
}

// More of what the latest row is about, out of the way behind a gear.
void Panel::gear(const char* name, float width, Rows rows) {
    const uint32_t key = id(name);
    const Rect r{content_.right() - 30, row_.cy() - 10, 20, 20};
    if (sign(key, r, symbol::Settings, 12, box_.id == key, true, 90 * ease(key + 5, box_.id == key ? 1.f : 0.f, 14))) {
        const bool open = box_.id == key;
        box_ = {};
        if (!open) box_.id = key, values_[id("box")] = 0;
    }
    if (box_.id != key || passive_) return;
    box_.at = r;
    box_.width = width;
    box_.rows = std::move(rows);
    box_.seen = true;
}

void Panel::rowTick(const char* name, const std::wstring& label, bool& value, bool enabled) {
    row_ = {content_.x + 4, top_, content_.w - 8, 26};
    tick(id(name), content_.x + (level_ ? 13 : kBox + 2), top_ + 13, label, value, enabled);
    top_ += 26;
}

// Something that can be switched as a whole, and what belongs to it.
void Panel::rowTick(const char* name, const std::wstring& label, bool& value, const char* list, const Parts& parts) {
    rowTick(name, label, value);
    drop(id(list), control(row_.cy()), parts, value);
}

void Panel::rowDrop(const char* name, const std::wstring& label, const Names& labels, const std::vector<int>& values, int& value, bool enabled) {
    const float y = row(label, enabled);
    Names all = labels;
    auto found = std::find(values.begin(), values.end(), value);
    int selected = int(found - values.begin());
    if (found == values.end()) all.push_back(std::to_wstring(value));  // written into the settings file by hand
    const int before = selected;
    drop(id(name), control(y), all, selected, enabled);
    if (selected != before && selected < (int)values.size()) value = values[selected];
}

// The same for what other programs set, too.
void Panel::rowPick(const char* name, const std::wstring& label, Names labels, std::vector<int> values, int& value, bool enabled) {
    if (std::ranges::find(values, value) == values.end()) labels.push_back(L"Custom"), values.push_back(value);
    rowDrop(name, label, labels, values, value, enabled);
}

void Panel::rowCorner(const char* name, int& value, bool enabled) { rowDrop(name, L"Position", {L"Top left", L"Top right", L"Bottom left", L"Bottom right"}, {0, 1, 2, 3}, value, enabled); }

void Panel::rowSlider(const char* name, const std::wstring& label, int& value, int low, int high, int step, const Format& text, bool enabled) {
    slider(id(name), control(row(label, enabled), 7), value, low, high, step, text, enabled);
}

void Panel::rowButton(uint32_t key, const std::wstring& label, int hotkey, bool enabled, Rows action) {
    row_ = {content_.x + kLabel, top_ + 3, control(0).right() - content_.x - kLabel, 25};
    const bool stop = data_.engine.recording && hotkey == kRecordKey;
    std::wstring note = s_.hotkeys[hotkey].key ? keyName(s_.hotkeys[hotkey]) : L"";
    if (stop) note = lengthText(data_.engine.recordingSince ? (now() - data_.engine.recordingSince) / kMs : 0);
    if (button(key, row_, label, note, enabled, stop ? shade(kRed, 24) : kText)) later(std::move(action));
    top_ += 32;
}

bool Panel::rowAction(const char* name, const std::wstring& label, bool enabled) {
    row_ = {control(0).x, top_ + 1, control(0).w, 22};
    top_ += 28;
    return button(id(name), row_, label, {}, enabled);
}

// Click it, press the new keys.
void Panel::rowKey(int i, const std::wstring& label) {
    const bool grabbed = grabbing_ == i, taken = data_.taken[i] && !grabbed, clear = i != kPanelKey && s_.hotkeys[i].key && !grabbed;
    const Rect r = c_->snap(control(row(label)));
    const Rect cross{r.right() - 20, r.y, 20, r.h};
    // The cross lies on the box, so it gets the pointer first.
    Touch out;
    if (clear) out = touch(id("clear", i), cross);
    Touch t = touch(id("key", i), r, !out.hover);
    const float d = c_->line(), in = std::clamp(t.press, 0.f, 1.f);
    c_->fill(r, kDark);
    if (grabbed) wait_ = std::min(wait_, 1 / 40.0);  // it breathes while it waits
    const float breath = grabbed ? 0.55f + 0.4f * std::sin(float(time_ % (1200 * kMs)) / (1200 * kMs) * 6.2832f) : 0;
    c_->fill(r.inset(d, d), grabbed ? accent_.with(breath) : mix(taken ? kRed.with(0.7f) : kRim, accent_, 0.8f * in));
    c_->fill(r.inset(2 * d, 2 * d), gray(0x19 + int(8 * t.glow - 8 * in)));
    const std::wstring text = !grabbed ? keyName(s_.hotkeys[i]) : grabHint_.empty() ? L"Press keys…" : grabHint_;
    c_->text(text, {r.x + 8, r.y, r.w - (clear ? 26 : 12), r.h - 1}, kPlain, grabbed ? accent_ : taken ? shade(kRed, 24) : gray(s_.hotkeys[i].key ? 0xB5 : 0x66));
    if (clear) {
        if (out.press) c_->turn(cross.cx(), cross.cy(), 1 - 0.25f * out.press);
        c_->icon(symbol::Close, cross.cx(), cross.cy(), 7.5f, mix(gray(0x5A), gray(0xDC), out.glow));
        if (out.press) c_->straight();
    }
    if (out.clicked) s_.hotkeys[i] = {};
    else if (t.clicked) later([this, next = grabbed ? -1 : i] { grab(next); });
    if (!taken) return;
    hint(r, data_.explorers[i] ? L"Windows holds these keys" : L"Another program holds these keys");
    if (!data_.explorers[i]) return;
    const Rect lock{content_.right() - 30, r.cy() - 10, 20, 20};
    if (sign(id("take", i), lock, symbol::Unlock, 13, true)) later([this, i] { host_.takeKeys(i); });
    const Hotkey plain{MOD_WIN, s_.hotkeys[i].key};
    hint(lock, L"Take them from Windows.\nExplorer restarts once" + (s_.hotkeys[i] == plain ? L"" : L", and " + keyName(plain) + L" goes, too"));
}

void Panel::rowColor(const char* name, const std::wstring& label, int& value) {
    const float y = row(label), d = c_->line();
    const Rect all = control(y), r = c_->snap(Rect{all.right() - 28, y - 5, 28, 10});
    const uint32_t key = id(name);
    Touch t = touch(key, r.inset(-4, -5));
    if (t.clicked) {
        const bool open = box_.id == key;
        box_ = {};
        if (!open) box_.id = key, values_[id("box")] = 0;
    }
    if (t.press) c_->turn(r.cx(), r.cy(), 1 - 0.12f * t.press);
    if (t.glow > 0 || box_.id == key) c_->edge(r.inset(-2 * d, -2 * d), gray(0xCD, box_.id == key ? 1 : 0.6f * t.glow));
    c_->fill(r, kDark);
    c_->fill(r.inset(d, d), shade(rgb(value), 17), shade(rgb(value), -17));
    if (t.press) c_->straight();
    if (box_.id != key || passive_) return;
    box_.at = r;
    box_.width = 196;
    box_.rows = [this, &value] { picker(value); };
    box_.seen = true;
}

// Every shade of one colour in a square, and beside it all the colours there are.
void Panel::picker(int& value) {
    const float d = c_->line(), pad = 9, thin = 14;
    const Rect square = c_->snap(Rect{content_.x + pad, top_ + 3, content_.w - 3 * pad - thin, 146}), bar = c_->snap(Rect{square.right() + pad, square.y, thin, square.h});
    if (packed(fromHue(hue_, saturation_, brightness_)) != value) {
        const Color c = rgb(value);
        const float high = std::max({c.r, c.g, c.b}), range = high - std::min({c.r, c.g, c.b});
        if (range > 0) hue_ = high == c.r ? std::fmod((c.g - c.b) / range + 6, 6.f) : high == c.g ? (c.b - c.r) / range + 2 : (c.r - c.g) / range + 4;
        saturation_ = high > 0 ? range / high : 0;
        brightness_ = high;
    }
    touch(id("color.square"), square);
    touch(id("color.bar"), bar.inset(-3, 0));
    const bool inSquare = active_ == id("color.square"), onBar = active_ == id("color.bar");
    if (inSquare) saturation_ = std::clamp((x_ - square.x) / square.w, 0.f, 1.f), brightness_ = 1 - std::clamp((y_ - square.y) / square.h, 0.f, 1.f);
    if (onBar) hue_ = std::clamp((y_ - bar.y) / bar.h, 0.f, 1.f) * 5.999f;
    if (inSquare || onBar) value = packed(fromHue(hue_, saturation_, brightness_)), wait_ = 0;
    c_->fill(square, gray(0x09));
    const Rect in = square.inset(d, d);
    c_->across(in, gray(0xFF), fromHue(hue_, 1, 1));
    c_->fill(in, black(0), black(1));
    c_->push(in);
    const Rect spot = c_->snap(Rect{in.x + in.w * saturation_ - 3, in.y + in.h * (1 - brightness_) - 3, 7, 7});
    c_->edge(spot, black(1));
    c_->edge(spot.inset(d, d), gray(0xFF));
    c_->pop();
    c_->fill(bar, gray(0x09));
    const Rect hues = bar.inset(d, d);
    for (int i = 0; i < 6; i++) c_->fill({hues.x, hues.y + hues.h * i / 6, hues.w, hues.h / 6 + d}, fromHue((float)i, 1, 1), fromHue(i + 0.999f, 1, 1));
    const float at = c_->snap(std::clamp(hues.y + hues.h * hue_ / 6, hues.y + d, hues.bottom() - 2 * d));
    c_->fill({hues.x, at - d, hues.w, 3 * d}, black(1));
    c_->fill({hues.x, at, hues.w, d}, gray(0xFF));
    top_ = square.bottom() + 3;
}

// ---------------------------------------------------------------- the first page

void Panel::capture(Rect r) {
    const float left = std::clamp(r.w * 0.4f, 232.f, 290.f);
    auto keyed = [&](std::wstring text, int key) { return s_.hotkeys[key].key ? text + (text.empty() ? L"" : L"\n") + keyName(s_.hotkeys[key]) : text; };
    column(id("capture"), {r.x, r.y, left, r.h}, [&] {
        const auto& e = data_.engine;
        group(L"Capture");
        rowTick("replay", L"Instant replay", s_.replay);
        hint(keyed(L"Keeps the last " + spanText(s_.replaySeconds) + L" in memory", kReplayKey));
        gear("replay.more", 236, [this] {
            rowSlider("length", L"Length", s_.replaySeconds, 15, 1200, -15, spanText);
            hint((s_.rateMode ? L"Up to " : L"Takes ") + sizeText(uint64_t(megabits() * 1e6 / 8 * (s_.replaySeconds + 1))) + L" of memory");
        });
        if (s_.replay) {
            const bool failed = e.replay == EngineStatus::Failed;
            meter({content_.x + kLabel, top_ + 1, control(0).right() - content_.x - kLabel, 7}, float(e.replaySeconds / std::max(1, s_.replaySeconds)),
                  failed ? L"failed" : lengthText(int64_t(e.replaySeconds * 1000)), failed ? kRed : accent_);
            top_ += 17;
        }
        rowTick("mic", L"Microphone", s_.microphone);
        hint(keyed({}, kMicKey));
        gear("mic.more", 260, [this] { microphone(); });
        rowTick("sound", L"System sound", s_.systemSound);
        hint(L"Everything you hear: games, voice chat, music");
        gear("sound.more", 236, [this] { rowSlider("sound.volume", L"Volume", s_.systemVolume, 0, 200, -5, percent, s_.systemSound); });
        top_ += 6;
        rowButton(id("record"), e.recording ? L"Stop" : L"Record", kRecordKey, true, [this] { host_.record(); });
        if (e.recording) hint(sizeText(e.recordingBytes));
        rowButton(id("save"), L"Save replay", kSaveKey, e.replaySeconds >= 0.3, [this] { host_.saveReplay(); });
        groupEnd();
    });
    latest({r.x + left + kGap, r.y, r.w - left - kGap, r.h});
}

void Panel::microphone() {
    Names names{L"Default"};
    int chosen = 0;
    for (auto& device : data_.microphones) {
        names.push_back(device.name);
        if (device.id == s_.microphoneId) chosen = (int)names.size() - 1;
    }
    if (!s_.microphoneId.empty() && !chosen) names.push_back(L"Not connected"), chosen = (int)names.size() - 1;
    const int before = chosen;
    drop(id("mic.device"), control(row(L"Source", s_.microphone)), names, chosen, s_.microphone);
    if (chosen != before && chosen <= (int)data_.microphones.size()) s_.microphoneId = chosen ? data_.microphones[chosen - 1].id : L"";
    rowSlider("mic.volume", L"Volume", s_.microphoneVolume, 0, 400, -10, percent, s_.microphone);
    // The scale is in decibels, the way loudness is heard.
    const float loud = data_.microphoneLevel > 0 ? std::clamp(1 + std::log10(data_.microphoneLevel) / 2.7f, 0.f, 1.f) : 0, level = ease(id("mic.level"), s_.microphone ? loud : 0, 14);
    meter(control(row(L"Level", s_.microphone), 7), level, {}, level > 0.97f ? kRed : accent_);
    if (!passive_) listening_ = s_.microphone;
    if (listening_) wait_ = std::min(wait_, 1 / 40.0);
    rowTick("mic.mono", L"Both ears", s_.microphoneMono, s_.microphone);
    hint(L"For a microphone that is heard on one side only");
    rowTick("tracks", L"Separate track", s_.separateTracks, s_.microphone);
    hint(L"The voice can be muted later");
}

void Panel::latest(Rect r) {
    const Rect in = box(r, L"Latest");
    const auto& clips = *data_.clips;
    if (clips.empty()) {
        c_->text(L"No clips yet", {in.x, in.cy() - 10, in.w, 20}, kPlain, gray(0x70), Align::Center);
        return;
    }
    // As many as fit without scrolling.
    const float pad = 17, space = 13, room = in.w - 2 * pad;
    const int columns = std::max(1, int((room + space) / (130 + space)));
    const float width = (room - space * (columns - 1)) / columns, height = width * 9 / 16 + 20;
    const int rows = std::max(1, int((in.h - 18 - 6 + space) / (height + space)));
    for (int i = 0; i < std::min(rows * columns, (int)clips.size()); i++)
        if (thumbnail(id("latest", i), clips[i], {in.x + pad + i % columns * (width + space), in.y + 18 + i / columns * (height + space), width, height}, false))
            later([this, f = clips[i]] { watch(f); });
}

// The picture of a clip and its name. Returns whether it was clicked.
bool Panel::thumbnail(uint32_t key, const ClipFile& f, Rect r, bool tools) {
    const float d = c_->line();
    const Rect image = c_->snap(Rect{r.x, r.y, r.w, r.w * 9 / 16}), folder{image.right() - 46, image.y + 5, 20, 20}, bin{image.right() - 25, image.y + 5, 20, 20};
    // The two symbols lie on the picture, so they get the pointer first.
    Touch a, b;
    if (tools) a = touch(key + 1, folder), b = touch(key + 2, bin);
    Touch t = touch(key, r, !a.hover && !b.hover);
    const float on = fade(key + 3, t.hover || a.hover || b.hover);
    if (t.press) c_->turn(image.cx(), image.cy(), 1 - 0.04f * t.press);
    c_->fill(image, kDark);
    if (auto bitmap = host_.preview(f)) c_->image(bitmap, image.inset(d, d));
    else {
        c_->fill(image.inset(d, d), gray(0x1F), gray(0x24));
        c_->icon(f.picture ? symbol::Photo : symbol::Video, image.cx(), image.cy(), 24, gray(0x48));
    }
    if (on > 0) c_->edge(image, accent_.with(on));
    if (f.milliseconds && !f.picture) {
        const std::wstring badge = lengthText(f.milliseconds);
        const float w = c_->measure(badge, kTiny) + 9;
        const Rect tag{image.right() - w - 4, image.bottom() - 18, w, 14};
        c_->fill(tag, gray(0x0C, 0.85f));
        c_->text(badge, {tag.x, tag.y, tag.w, tag.h - 1}, kTiny, gray(0xDC), Align::Center);
    }
    if (t.press) c_->straight();
    const std::wstring date = shortDate(f.time);
    const float need = c_->measure(date, kSmall) + 6;
    c_->text(date, {r.x, image.bottom() + 3, r.w - 1, 16}, kSmall, gray(0x78), Align::Right);
    c_->text(f.game.empty() ? f.name : f.game, {r.x + 1, image.bottom() + 3, r.w - need, 16}, {11}, shade(kText, int(20 * on)));
    if (tools) {
        const bool sure = sure_ == f.path;
        if (sure && !b.hover) sure_.clear();
        if (on > 0)
            for (auto [where, one, sign, color] : {std::tuple{folder, &a, symbol::Open, mix(gray(0x98), gray(0xFF), a.glow)}, {bin, &b, symbol::Bin, sure ? shade(kRed, 24) : mix(gray(0x98), gray(0xFF), b.glow)}}) {
                if (one->press) c_->turn(where.cx(), where.cy(), 1 - 0.18f * one->press);
                c_->fill(where, gray(0x0C, 0.85f * on));
                c_->icon(sign, where.cx(), where.cy(), 12, color.with(on));
                if (one->press) c_->straight();
            }
        hint(folder, L"Show in folder");
        hint(bin, sure ? L"Click again to delete" : L"Delete", sure);
        if (a.clicked) later([this, f] { host_.reveal(f); });
        if (b.clicked) {
            if (sure) later([this, f] { host_.remove(f); }), sure_.clear();
            else sure_ = f.path, sureUntil_ = time_ + 4 * kSecond;
        }
        if (a.hover || b.hover) return false;
    }
    hint(r, dateText(f.time) + L"  ·  " + sizeText(f.size));
    return t.clicked;
}

// ---------------------------------------------------------------- the gallery

void Panel::gallery(Rect r) {
    const Rect in = box(r, L"Gallery");
    slide(id("gallery.view"), viewing_, in, true, 0.18f, [&](int one) { one ? clip(in) : clips(in); });
}

void Panel::clips(Rect in) {
    const float pad = 17, top = in.y + 17;
    Names games{L"All"};
    for (auto& f : *data_.clips) if (!f.game.empty() && std::ranges::find(games, f.game) == games.end()) games.push_back(f.game);
    int selected = filter_.empty() ? 0 : int(std::ranges::find(games, filter_) - games.begin());
    if (selected == (int)games.size()) selected = 0, filter_.clear();
    const int before = selected;
    drop(id("game"), {in.x + pad, top, 190, 20}, games, selected);
    if (selected != before) filter_ = selected ? games[selected] : L"", scrolls_[id("clips")] = 0;
    const Rect folder{in.right() - pad - 20, top, 20, 20};
    if (sign(id("folder"), folder, symbol::Open, 15)) later([this] { host_.openFolder(); });
    hint(folder, L"Open the folder");

    std::vector<const ClipFile*> shown;
    for (auto& f : *data_.clips) if (filter_.empty() || f.game == filter_) shown.push_back(&f);
    if (shown.empty()) {
        c_->text(L"No clips yet", {in.x, in.cy() - 10, in.w, 20}, kPlain, gray(0x70), Align::Center);
        return;
    }
    const Rect grid{in.x, top + 27, in.w - 12, in.bottom() - top - 31};
    const float space = 14, room = grid.w - pad - 5;
    const int columns = std::max(1, int((room + space) / (150 + space))), lines = int((shown.size() + columns - 1) / columns);
    const float width = (room - space * (columns - 1)) / columns, step = width * 9 / 16 + 34, at = scroll(id("clips"), grid, lines * step + 4, in.right() - 10);
    const Rect clip = clip_;
    c_->push(grid);
    clip_ = grid;
    for (int line = std::max(0, int((at - 8) / step)); line < lines; line++) {
        const float y = grid.y + 6 + line * step - at;
        if (y > grid.bottom()) break;
        for (int i = 0; i < columns && size_t(line * columns + i) < shown.size(); i++) {
            const ClipFile& f = *shown[line * columns + i];
            if (thumbnail(id("clip", idOf(f.path)), f, {grid.x + pad + i * (width + space), y, width, width * 9 / 16 + 20}, true)) later([this, f] { watch(f); });
        }
    }
    clip_ = clip;
    c_->pop();
}

// ---------------------------------------------------------------- one file of the gallery

void Panel::watch(ClipFile file, bool stay) {
    viewed_ = std::move(file);
    viewing_ = voice_ = true;
    asleep_ = false;
    full_ = full_ && stay;
    sought_ = -1;
    sure_.clear();
    if (viewed_.game != filter_) filter_.clear();  // its neighbours are those of the list that it is in
    // Coming from another page, the gallery moves in with the clip already open.
    if (page_ != Page::Gallery) slides_[id("gallery.view")] = {1, 1, 0};
    page_ = Page::Gallery;
    host_.watch(viewed_);
}

void Panel::leave() {
    viewing_ = full_ = false;
    sure_.clear();
    host_.leave();
}

const ClipFile* Panel::beside(int way) const {
    // Numbers first: comparing long paths with every picture adds up.
    auto here = [&](const ClipFile& f) { return f.time == viewed_.time && f.path == viewed_.path; };
    const ClipFile* last = nullptr;
    for (auto& f : *data_.clips) {
        if (!filter_.empty() && f.game != filter_) continue;
        if (way < 0 && here(f)) return last;
        if (way > 0 && last && here(*last)) return &f;
        last = &f;
    }
    return nullptr;
}

void Panel::go(int way) {
    if (auto next = beside(way)) watch(*next, true);
}

// Called before the picture is drawn, so that the arrows get the pointer first.
Panel::Ways Panel::ways(Rect r, float w, float h, float gap) {
    Ways two;
    for (int i = 0; i < 2; i++) {
        Way& one = two[i];
        one.to = beside(i ? 1 : -1);
        if (!one.to) continue;
        one.r = c_->snap(Rect{i ? r.right() - gap - w : r.x + gap, r.cy() - h / 2, w, h});
        one.touch = touch(id("clip.way", i), one.r);
        if (!passive_) host_.preview(*one.to);  // there when it is wanted
    }
    return two;
}

void Panel::draw(const Ways& two, float opacity) {
    if (opacity <= 0) return;
    const float d = c_->line();
    c_->veil(opacity);
    for (int i = 0; i < 2; i++) {
        const Way& one = two[i];
        if (!one.to) continue;
        const float in = std::clamp(one.touch.press, 0.f, 1.f);
        c_->fill(one.r, kDark);
        c_->fill(one.r.inset(d, d), mix(kRim, accent_, 0.8f * in));
        c_->fill(one.r.inset(2 * d, 2 * d), gray(0x17 + int(10 * one.touch.glow - 12 * in)));
        if (one.touch.press) c_->turn(one.r.cx(), one.r.cy(), 1 - 0.22f * one.touch.press);
        c_->icon(i ? symbol::Right : symbol::Left, one.r.cx(), one.r.cy(), std::min(17.f, one.r.w * 0.45f), mix(gray(0xA0), gray(0xFF), one.touch.glow));
        if (one.touch.press) c_->straight();
        hint(one.r, dateText(one.to->time) + (i ? L"\nPage Down" : L"\nPage Up"));
        if (one.touch.clicked) later([this, i] { go(i ? 1 : -1); });
    }
    c_->unveil();
}

bool Panel::clipKey(int code) {
    auto& c = data_.clip;
    stirred_ = true;
    if (code == VK_PRIOR || code == VK_NEXT) return go(code == VK_PRIOR ? -1 : 1), true;
    if (viewed_.picture && (code == VK_LEFT || code == VK_RIGHT)) return go(code == VK_LEFT ? -1 : 1), true;
    if (code == VK_BACK || code == VK_BROWSER_BACK) return leave(), true;
    if (code == 'F' || code == VK_F11) return full_ = !full_, true;
    if (viewed_.picture) return false;
    Settings s = host_.settings();
    switch (code) {
        case VK_SPACE: host_.run(!c.playing); return true;
        case VK_LEFT:
        case VK_RIGHT:
            c.position = std::clamp<Ticks>(c.position + (code == VK_LEFT ? -5 : 5) * kSecond, 0, c.length);  // several may come before the next picture
            host_.seek(c.position, false);
            return true;
        case VK_UP: s.clipVolume = std::min(100, s.clipVolume + 5), s.clipMuted = false; break;
        case VK_DOWN: s.clipVolume = std::max(0, s.clipVolume - 5), s.clipMuted = false; break;
        case 'M': s.clipMuted = !s.clipMuted; break;
        default: return false;
    }
    host_.change(s);
    return true;
}

// As large as there is room, in its own proportions.
Rect Panel::fitted(Rect room) {
    float w = (float)data_.clip.width, h = (float)data_.clip.height;
    if (w <= 0 || h <= 0) {
        auto preview = host_.preview(viewed_);
        const auto size = preview ? preview->GetSize() : D2D1::SizeF(16, 9);
        w = size.width;
        h = size.height;
    }
    const float k = std::min(room.w / w, room.h / h);
    return c_->snap(Rect{room.cx() - w * k / 2, room.cy() - h * k / 2, w * k, h * k});
}

void Panel::clip(Rect in) {
    const Rect head{in.x + 9, in.y + 11, in.w - 18, 20};
    if (sign(id("clip.back"), {head.x, head.y, 22, 20}, symbol::Back, 12)) later([this] { leave(); });
    float right = head.right();
    auto tool = [&](const char* name, wchar_t symbol, const wchar_t* words) {
        right -= 23;
        const Rect r{right, head.y, 22, 20};
        const bool clicked = sign(id(name), r, symbol, 13);
        hint(r, words);
        return clicked;
    };
    // The same bin as on the pictures: only the second click deletes.
    right -= 23;
    const Rect bin{right, head.y, 22, 20};
    Touch t = touch(id("clip.bin"), bin);
    const bool sure = sure_ == viewed_.path && !viewed_.path.empty();
    if (sure && !t.hover && !passive_) sure_.clear();
    if (t.press) c_->turn(bin.cx(), bin.cy(), 1 - 0.22f * t.press);
    c_->icon(symbol::Bin, bin.cx(), bin.cy(), 13, sure ? shade(kRed, 24) : mix(gray(0x77), gray(0xDC), t.glow));
    if (t.press) c_->straight();
    hint(bin, sure ? L"Click again to delete" : L"Delete", sure);
    if (t.clicked && sure) later([this, f = viewed_] { leave(); host_.remove(f); });
    else if (t.clicked) sure_ = viewed_.path, sureUntil_ = time_ + 4 * kSecond;
    if (tool("clip.folder", symbol::Open, L"Show in folder")) later([this, f = viewed_] { host_.reveal(f); });
    if (!viewed_.picture && tool("clip.cut", symbol::Cut, L"Cut and export")) later([this, f = viewed_] { host_.play(f, true); });

    const std::wstring name = viewed_.game.empty() ? viewed_.name : viewed_.game, date = dateText(viewed_.time);
    const float from = head.x + 27, need = c_->measure(date, kSmall) + 8, width = c_->text(name, {from, head.y, right - from - need - 8, 19}, kBold, gray(0xCB), Align::Left, Shadow::Below);
    c_->text(date, {from + width + 8, head.y + 1, need, 19}, kSmall, gray(0x78));

    const Rect bar{in.x + 11, in.bottom() - 29, in.w - 22, 20};
    const float top = head.bottom() + 8, bottom = viewed_.picture ? in.bottom() - 10 : bar.y - 8;
    stage_ = fitted({in.x + 11, top, in.w - 22, bottom - top});
    if (full_) return;  // it is on its way to the whole screen
    const Ways sides = ways(stage_, 28, 54, 8);
    screen(id("clip.screen"), stage_, stage_, !sides[0].touch.hover && !sides[1].touch.hover);
    draw(sides, fade(id("clip.ways"), !passive_ && reachable() && stage_.has(x_, y_)));
    if (!viewed_.picture) transport(bar);
}

// The picture itself. A click stops it and lets it go on, two of them fill the whole screen with it.
void Panel::screen(uint32_t key, Rect r, Rect active, bool free) {
    const auto& c = data_.clip;
    const float d = c_->line();
    if (active.w == r.w) c_->fill(r.inset(-d, -d), kDark);
    if (auto picture = host_.picture()) c_->image(picture, r);
    else if (auto preview = host_.preview(viewed_)) c_->image(preview, r);
    else c_->fill(r, gray(0x1F), gray(0x24));
    if (c.state == ClipPlayer::Status::Failed && !passive_) {
        c_->fill(r, black(0.6f));
        c_->text(L"Cannot be shown here", {r.x, r.cy() - 24, r.w, 20}, kPlain, gray(0xC8), Align::Center);
        if (button(id("clip.other"), {r.cx() - 70, r.cy() + 4, 140, 25}, L"Open in the player")) later([this, f = viewed_] { host_.play(f, false); });
        return;
    }
    Touch t = touch(key, active, free);
    if (t.hover) pointer_ = Pointer::Arrow;
    if (t.clicked) {
        const bool twice = time_ - pictureClicked_ < 350 * kMs;
        pictureClicked_ = twice ? 0 : time_;
        if (!viewed_.picture) host_.run(!c.playing);
        if (twice) full_ = !full_;
    }
    if (viewed_.picture) return;
    if (wheel_ && reachable() && active.has(x_, y_)) s_.clipVolume = std::clamp(s_.clipVolume + int(wheel_ * 5), 0, 100), s_.clipMuted = false;
    const float still = ease(id("clip.still"), c.state == ClipPlayer::Status::Open && !c.playing && active_ != id("clip.time") ? 1.f : 0.f, 20);
    if (still <= 0) return;
    // It grows out of the middle, and flies apart when the clip goes on.
    const Rect badge = c_->snap(Rect{r.cx() - 23, r.cy() - 23, 46, 46});
    if (still < 1) c_->turn(badge.cx(), badge.cy(), c.playing ? 1.35f - 0.35f * still : 0.7f + 0.3f * still);
    c_->fill(badge, gray(0x0C, 0.72f * still));
    c_->icon(symbol::Play, badge.cx() + 1, badge.cy(), 20, gray(0xF0).with(still));
    if (still < 1) c_->straight();
}

// Everything that a clip needs, in one line.
void Panel::transport(Rect r) {
    const auto& c = data_.clip;
    float left = r.x, right = r.right();
    auto first = [&](float w) { left += w; return Rect{left - w, r.y, w, r.h}; };
    auto last = [&](float w) { right -= w; return Rect{right, r.y, w, r.h}; };
    if (sign(id("clip.play"), first(24), c.playing ? symbol::Pause : symbol::Play, 13)) host_.run(!c.playing);

    const Rect full = last(24);
    if (sign(id("clip.full"), full, full_ ? symbol::Small : symbol::Full, 13)) full_ = !full_;
    hint(full, full_ ? L"Leave full screen" : L"Full screen");
    if (c.voice) {
        const Rect voice = last(24);
        if (sign(id("clip.voice"), voice, voice_ ? symbol::Voice : symbol::NoVoice, 13)) host_.voice(voice_ = !voice_);
        hint(voice, voice_ ? L"Your voice is on" : L"Your voice is off");
    }
    if (c.sound) {
        const Rect lane = last(58).inset(4, 0);
        const uint32_t key = id("clip.volume");
        Touch t = touch(key, lane.inset(-4, 0));
        const int volume = s_.clipMuted ? 0 : s_.clipVolume;
        if (active_ == key && !passive_) s_.clipVolume = (int)std::lround(std::clamp((x_ - lane.x) / lane.w, 0.f, 1.f) * 100), s_.clipMuted = false;
        meter({lane.x, lane.cy() - 3, lane.w, 7}, passive_ ? volume / 100.f : glide(key + 11, volume / 100.f, active_ == key && !pressed_), {}, shade(accent_, int(10 * t.glow)));
        if (sign(id("clip.mute"), last(22), !volume ? symbol::Mute : wchar_t(symbol::Loud + (volume >= 34) + (volume >= 67)), 13)) s_.clipMuted = !s_.clipMuted;
    }
    const std::wstring length = lengthText(c.length / kMs);
    const float room = c_->measure(length, kSmall) + 10;
    const Rect passed = first(room), whole = last(room);

    // The timeline. While it is being dragged the picture follows, and the sound waits.
    const float d = c_->line();
    const Rect lane = c_->snap(Rect{left + 3, r.cy() - 4, right - left - 6, 8});
    const uint32_t key = id("clip.time");
    Touch t = touch(key, lane.inset(-3, -6), c.length > 0);
    const bool dragging = active_ == key && !passive_ && c.length > 0;
    const Ticks under = Ticks(double(std::clamp((x_ - lane.x) / lane.w, 0.f, 1.f)) * c.length);
    if (dragging && released_) host_.seek(under, false), sought_ = -1;
    else if (dragging && under != sought_) host_.seek(sought_ = under, true);
    const Ticks at = dragging ? under : c.position;
    const float now = c.length ? float(double(at) / c.length) : 0, part = passive_ ? now : glide(key + 11, now, dragging && !pressed_);
    meter(lane, part, {}, shade(accent_, int(10 * std::max(t.glow, dragging ? 1.f : 0.f))));
    const float head = c_->snap(std::clamp(lane.x + lane.w * part, lane.x + d, lane.right() - 2 * d));
    c_->fill({head - d, lane.y - 2 * d, 3 * d, lane.h + 4 * d}, kDark);
    c_->fill({head, lane.y - 2 * d, d, lane.h + 4 * d}, gray(0xF0));
    c_->text(lengthText(at / kMs), passed, kSmall, gray(0xC0), Align::Center);
    c_->text(length, whole, kSmall, gray(0x80), Align::Center);
    if (const float on = fade(id("clip.when"), t.hover || dragging); on > 0) {
        const std::wstring when = lengthText(under / kMs);
        const float width = c_->measure(when, kSmall) + 10;
        const Rect tag = c_->snap(Rect{std::clamp(x_ - width / 2, lane.x - 3, lane.right() + 3 - width), lane.y - 21, width, 16});
        c_->fill(tag, gray(0x45, on));
        c_->fill(tag.inset(d, d), gray(0x16, on));
        c_->text(when, {tag.x, tag.y, tag.w, tag.h - 1}, kSmall, gray(0xDC).with(on), Align::Center);
    }
}

void Panel::cinema(float part) {
    const auto& c = data_.clip;
    const Rect whole{0, 0, w_, h_}, to = fitted(whole);
    auto way = [&](float a, float b) { return a + (b - a) * part; };
    const Rect r = part < 1 ? Rect{way(stage_.x, to.x), way(stage_.y, to.y), way(stage_.w, to.w), way(stage_.h, to.h)} : to;
    c_->fill(whole, black(part));
    const Rect bar = c_->snap(Rect{w_ / 2 - std::min(360.f, w_ / 2 - 20), h_ - 66, std::min(720.f, w_ - 40), 36});
    passive_ = !full_;
    const Ways sides = ways(whole, 38, 74, 20);
    const bool movie = !viewed_.picture, onBar = movie && bar.has(x_, y_), aside = sides[0].touch.hover || sides[1].touch.hover;
    const bool used = active_ == id("clip.time") || active_ == id("clip.volume") || onBar || aside;
    // After a while of rest there is only the clip.
    const bool shown = full_ && ((movie && !c.playing) || used || time_ - stirredAt_ < 2400 * kMs);
    const float on = ease(id("cinema.bar"), shown ? 1.f : 0.f, 16);
    screen(id("clip.screen"), r, whole, !aside && !(on > 0 && onBar));
    draw(sides, on);
    if (full_ && !shown) pointer_ = Pointer::None;
    if (on > 0 && movie) {
        const float d = c_->line();
        c_->veil(on);
        c_->fill(bar, kDark);
        c_->fill(bar.inset(d, d), kRim);
        c_->fill(bar.inset(2 * d, 2 * d), gray(0x17));
        transport(bar.inset(10, 8));
        c_->unveil();
    }
    passive_ = false;
}

// ---------------------------------------------------------------- in-game interface

void Panel::overlay(Rect r) {
    const float half = (r.w - kGap) / 2;
    column(id("overlay"), {r.x, r.y, half, r.h}, [&] {
        group(L"Statistics");
        int spot = -1;
        for (int i = 0; i < 6; i++) if (s_.statsX == i % 3 * 5000 && s_.statsY == i / 3 * 10000) spot = i;
        const int before = spot;
        rowPick("stats.corner", L"Position", {L"Top left", L"Top", L"Top right", L"Bottom left", L"Bottom", L"Bottom right"}, {0, 1, 2, 3, 4, 5}, spot);
        if (spot != before && spot >= 0) s_.statsX = spot % 3 * 5000, s_.statsY = spot / 3 * 10000;
        hint(L"While the statistics are shown, they can be dragged with the mouse");
        rowDrop("stats.layout", L"Layout", {L"Vertical", L"Horizontal", L"Line", L"Bar"}, {Settings::Vertical, Settings::Horizontal, Settings::Line, Settings::Bar}, s_.statsLayout);
        hint(L"Bar: along the whole edge of the screen");
        gear("stats.more", 250, [this] {
            rowSlider("stats.scale", L"Size", s_.statsScale, 60, 200, 5, percent);
            const bool single = s_.statsLayout > Settings::Horizontal;
            rowSlider("stats.back", L"Background", single ? s_.statsGlass : s_.statsBack, 0, 100, 5, percent);
            if (!single) rowDrop("stats.line", L"Per row", {L"1", L"2", L"3", L"4", L"All"}, {1, 2, 3, 4, 0}, s_.statsPerLine);
            rowTick("stats.first", L"FPS first", s_.statsFramesFirst);
            if (single) {
                rowTick("stats.name", L"Name", s_.statsName);
                hint(L"The word frame in front");
                rowTick("stats.time", L"Time", s_.statsTime);
            }
            rowTick("stats.captured", L"Show in captures", s_.statsCaptured);
        });
        int graph = s_.graph ? s_.graphStyle : -1;
        rowDrop("graph", L"Graph", {L"Off", L"Line", L"Area", L"Bars"}, {-1, Settings::Curve, Settings::Area, Settings::Bars}, graph, s_.frames);
        hint(L"Frame time");
        if (s_.graph = graph >= 0; s_.graph) s_.graphStyle = graph;
        gear("graph.more", 236, [this] {
            const bool on = s_.frames && s_.graph;
            rowSlider("graph.size", L"Size", s_.graphSize, 50, 200, 10, percent, on);
            rowDrop("graph.span", L"Time span", {L"3 s", L"5 s", L"10 s"}, {3, 5, 10}, s_.graphSpan, on);
            rowTick("graph.first", L"Before the values", s_.graphFirst, on);
        });
        groupEnd();

        group(L"Indicators");
        rowTick("messages", L"Notifications", s_.messages);
        gear("messages.more", 236, [this] {
            rowCorner("messages.corner", s_.messageCorner, s_.messages);
            rowDrop("messages.time", L"Duration", {L"2 s", L"4 s", L"6 s", L"10 s"}, {2, 4, 6, 10}, s_.messageSeconds, s_.messages);
            drop(id("messages.of"), control(row(L"Events", s_.messages)),
                 {{L"Recording", &s_.messageRecording}, {L"Instant replay", &s_.messageReplay}, {L"Screenshot", &s_.messageShot}, {L"Microphone", &s_.messageMicrophone}}, s_.messages);
            rowTick("messages.captured", L"Show in recordings", s_.messagesCaptured, s_.messages);
        });
        rowTick("indicator", L"Recording icon", s_.indicator);
        gear("indicator.more", 236, [this] { rowCorner("indicator.corner", s_.indicatorCorner, s_.indicator); });
        groupEnd();
    });
    column(id("metrics"), {r.x + half + kGap, r.y, half, r.h}, [&] {
        // What only NVIDIA's service knows.
        const std::wstring view = data_.view ? L"Read by NVIDIA FrameView" : L"Needs the NVIDIA App";
        group(L"Metrics");
        rowTick("frames", L"FPS", s_.frames, "frames.parts", {{L"1% low", &s_.lows}, {L"0.1% low", &s_.lows01}, {L"Frame time", &s_.frameTime}});
        if (!data_.counting) {
            // Without the permission NVIDIA's service does the counting, if it is there, and it has something new only once a second.
            if (rowAction("counting", data_.view ? L"Faster FPS" : L"Allow in games")) later([this] { host_.allowCounting(); });
            hint(data_.view ? L"FPS at once instead of 2 s later.\nAsks for administrator rights once" : L"Asks for administrator rights once");
        }
        rowTick("card", L"GPU", s_.card, "card.parts",
                {{L"Load", &s_.gpu}, {L"Temperature", &s_.gpuTemperature}, {L"Clock", &s_.gpuClock}, {L"Power", &s_.gpuPower}, {L"Voltage", &s_.gpuVoltage, data_.view, view}, {L"Fan", &s_.gpuFan}, {L"Memory", &s_.vram}});
        rowTick("processor", L"CPU", s_.processor, "processor.parts",
                {{L"Load", &s_.cpu}, {L"Temperature", &s_.cpuTemperature, data_.view, view}, {L"Clock", &s_.cpuClock}, {L"Power", &s_.cpuPower, data_.view, view}});
        rowTick("ram", L"RAM", s_.ram);
        groupEnd();
    });
}

// ---------------------------------------------------------------- pages with chapters

// Returns the chapter that is open now.
int Panel::book(const char* name, const char* list, Rect r, const std::vector<Chapter>& chapters, int open, const std::function<void(int)>& rows) {
    const float left = 148, height = 34;
    const Rect in = box({r.x, r.y, left, r.h}, {});
    c_->fill({in.x, in.y + 9 + height * ease(id(list, 1000), (float)open, 22), in.w, height}, gray(0x1D));
    for (int i = 0; i < (int)chapters.size(); i++) {
        if (!line(id(list, i), {in.x, in.y + 9 + i * height, in.w, height}, chapters[i].name, open == i, chapters[i].sign)) continue;
        open = i;
        if (grabbing_ >= 0) grab(-1);
    }
    const Rect page{r.x + left + kGap, r.y, r.w - left - kGap, r.h}, view{page.x - 4, page.y - 12, page.w + 22, page.h + 16};
    slide(id(name), open, view, true, 0.19f, [&](int chapter) {
        column(id(name, chapter), page, [&] {
            group(chapters[chapter].name);
            rows(chapter);
            groupEnd();
        });
    });
    return open;
}

// ---------------------------------------------------------------- NVIDIA

// What its own control panel offers and people do change. The rest of that is for single programs or for rare cases.
void Panel::nvidia(Rect r) {
    static const std::vector<Chapter> chapters{{L"Display", symbol::Screen}, {L"Color", symbol::Palette}, {L"3D", symbol::Cube}};
    watching_ = !passive_;
    card_ = (Card)book("nvidia", "nv.page", r, chapters, (int)card_, [this](int card) {
        if (!data_.nvidia.known) return;  // it takes a moment to ask the driver
        if (card == (int)Card::Display) display();
        else if (card == (int)Card::Color) colors();
        else games();
    });
}

void Panel::display() {
    const NvidiaState& nv = data_.nvidia;
    ScreenMode& mode = n_.mode;
    const bool calm = !nv.busy && !nv.trial;
    // A resolution that the monitor cannot show would leave the user in the dark, so it goes by itself.
    if (nv.trial) {
        const Rect both = control(row(textf(L"Back in %d s", nv.trial)), 22);
        const float half = (both.w - 6) / 2;
        if (button(id("nv.keep"), {both.x, both.y, half, both.h}, L"Keep")) later([this] { host_.keepMode(true); });
        if (button(id("nv.undo"), {both.right() - half, both.y, half, both.h}, L"Undo")) later([this] { host_.keepMode(false); });
        top_ += 4;
    }

    std::vector<ScreenMode> sizes;  // each with its highest rate
    Names names, rates;
    int size = -1;
    for (auto& one : *nv.modes) {
        if (!sizes.empty() && one.width == sizes.back().width && one.height == sizes.back().height) continue;
        if (one.width == mode.width && one.height == mode.height) size = (int)sizes.size();
        sizes.push_back(one);
        names.push_back(textf(L"%d × %d", one.width, one.height));
    }
    const int before = size;
    drop(id("nv.size"), control(row(L"Resolution", !nv.busy)), names, size, !nv.busy);
    if (size != before) {
        // The rate stays if the new size has it, too.
        const auto same = std::ranges::find(*nv.modes, ScreenMode{sizes[size].width, sizes[size].height, mode.hertz});
        mode = same == nv.modes->end() ? sizes[size] : *same;
    }
    std::vector<int> hertz;
    for (auto& one : *nv.modes) if (one.width == mode.width && one.height == mode.height) rates.push_back(textf(L"%d Hz", one.hertz)), hertz.push_back(one.hertz);
    rowDrop("nv.rate", L"Refresh rate", rates, hertz, mode.hertz, !nv.busy);

    rowPick("nv.scaling", L"Scaling", {L"Aspect ratio", L"Full screen", L"None", L"Integer"}, {0, 1, 2, 3}, n_.scaling, calm && nv.canScale);
    hint(L"How a lower resolution fills the screen");
    gear("nv.scaling.more", 236, [this, able = calm && nv.canScale] {
        rowDrop("nv.scaler", L"Done by", {L"Monitor", L"GPU"}, {0, 1}, n_.scaler, able && n_.scaling >= 0 && n_.scaling < 3);
    });
    rowDrop("nv.gsync", L"G-SYNC", {L"Off", L"Full screen", L"Windowed too"}, {0, 1, 2}, n_.gsync, calm && nv.canSync);
    hint(nv.canSync ? L"The screen goes dark for some seconds" : L"The monitor does not offer it.\nMany have a switch for it in their own menu");
}

void Panel::colors() {
    const NvidiaState& nv = data_.nvidia;
    NvidiaColors& c = n_.colors;
    const Format level = [](int v) { return percent((int)std::lround((v - 80) * 2.5)); };
    rowSlider("nv.brightness", L"Brightness", c.brightness, 80, 120, 1, level, nv.canColor);
    rowSlider("nv.contrast", L"Contrast", c.contrast, 80, 120, 1, level, nv.canColor);
    rowSlider("nv.gamma", L"Gamma", c.gamma, 30, 280, 5, [](int v) { return textf(L"%.2f", v / 100.0); }, nv.canColor);
    rowSlider("nv.vibrance", L"Vibrance", c.vibrance, 0, 100, 1, percent, nv.canVibrance);
    rowSlider("nv.hue", L"Hue", c.hue, 0, 359, 1, [](int v) { return textf(L"%d°", v); }, nv.canVibrance);
    top_ += 6;
    if (rowAction("nv.color.reset", L"Reset", !(c == NvidiaColors{}))) c = {};
    hint(L"As NVIDIA delivers it");
}

void Panel::games() {
    NvidiaGames& g = n_.games;
    auto about = [&](const std::wstring& text) { hint((text.empty() ? text : text + L".\n") + L"Games notice it when they start"); };
    rowPick("nv.latency", L"Low latency", {L"Off", L"On", L"Ultra"}, {0, 1, 2}, g.latency);
    about(L"Games with Reflex do this by themselves");
    // NVIDIA's panel offers nothing below 20, and in the background nothing below 5. One less stands for no limit.
    auto fps = [this](const char* name, Rect r, int& value, int least, int most) {
        int shown = std::max(least - 1, value);
        const int before = shown;
        slider(id(name), r, shown, least - 1, std::max(most, value), -1, [least](int v) { return v < least ? std::wstring(L"Off") : std::to_wstring(v); });
        if (shown != before) value = shown < least ? 0 : shown;
    };
    Rect lane = control(row(L"Max FPS"), 7);
    lane.w -= 12;  // its plus sign would lie under the gear
    fps("nv.limit", lane, g.limit, 20, std::max(240, 2 * n_.mode.hertz));
    about({});
    gear("nv.limit.more", 250, [this, fps] {
        fps("nv.quiet", control(row(L"Background"), 7), n_.games.quietLimit, 5, 60);
        hint(L"FPS of a game that is not in front");
    });
    rowPick("nv.sync", L"V-Sync", {L"Game decides", L"Off", L"On", L"Adaptive", L"Fast"}, {0, 1, 2, 3, 4}, g.sync);
    about({});
    gear("nv.sync.more", 236, [this] {
        rowTick("nv.triple", L"Triple buffering", n_.games.triple);
        hint(L"For games with OpenGL");
    });
    rowPick("nv.power", L"Power", {L"Normal", L"Maximum"}, {5, 1}, g.power);
    about(L"Maximum keeps the clock high");
    gear("nv.power.more", 236, [this] {
        rowPick("nv.threads", L"Threads", {L"Auto", L"On", L"Off"}, {0, 1, 2}, n_.games.threads);
        hint(L"Whether the driver spreads its work over several");
    });
    rowPick("nv.textures", L"Textures", {L"High quality", L"Quality", L"Performance", L"High performance"}, {-10, 0, 10, 20}, g.textures);
    about({});
    gear("nv.textures.more", 250, [this] {
        rowPick("nv.filter", L"Anisotropic", {L"Game decides", L"2x", L"4x", L"8x", L"16x"}, {0, 2, 4, 8, 16}, n_.games.anisotropy);
        rowTick("nv.fxaa", L"FXAA", n_.games.fxaa);
    });
    rowPick("nv.cache", L"Shader cache", {L"Off", L"1 GB", L"5 GB", L"10 GB", L"Default", L"100 GB", L"Unlimited"}, {0, 0x400, 0x1400, 0x2800, 0x4000, 0x19000, -1}, g.cache);
    hint(L"On the system drive. A larger one makes games stutter less");
    top_ += 6;
    if (rowAction("nv.games.reset", L"Reset", !(g == NvidiaGames{}))) g = {};
    hint(L"As NVIDIA delivers it");
}

// ---------------------------------------------------------------- settings

void Panel::settings(Rect r) {
    static const std::vector<Chapter> chapters{{L"Video", symbol::Video}, {L"Keys", symbol::Keyboard}, {L"Files", symbol::Folder}, {L"Menu", symbol::Palette}};
    tab_ = (Tab)book("settings", "page", r, chapters, (int)tab_, [this](int tab) {
        if (tab == (int)Tab::Video) video();
        else if (tab == (int)Tab::Keys) keys();
        else if (tab == (int)Tab::Files) files();
        else menu();
    });
}

void Panel::video() {
    const VideoShape now = shape();
    const int rate = megabits();
    int wanted = rate;
    rowSlider("megabits", L"Bit rate", wanted, 5, std::max(now.height > 1440 ? 400 : 200, rate), -5, [](int v) { return textf(L"%d Mbit/s", v); });
    if (wanted != rate) s_.megabits = wanted;
    hint((s_.rateMode == (int)RateMode::Variable ? L"Up to " : s_.rateMode ? L"About " : L"") + sizeText(uint64_t(megabits()) * 1'000'000 / 8 * 60) + L" a minute");
    rowDrop("rate.mode", L"Rate control", {L"CBR", L"ABR", L"VBR"}, {(int)RateMode::Constant, (int)RateMode::Average, (int)RateMode::Variable}, s_.rateMode);
    hint(L"CBR: always the same.\nABR: the same on average, fast scenes get more of it.\nVBR: calm scenes take less space");
    // The monitor's own size stands where it belongs among the others.
    Names sizes;
    std::vector<int> heights;
    auto called = [](int h) { return h == 4320 ? std::wstring(L"8K") : h == 2160 ? std::wstring(L"4K") : textf(L"%dp", h); };
    bool native = false;
    for (int h : {4320, 2160, 1440, 1080, 720, 0}) {
        if (!native && data_.screenHeight >= h) native = true, sizes.push_back(L"Native (" + called(data_.screenHeight) + L")"), heights.push_back(0);
        if (h && (h != data_.screenHeight || s_.height == h)) sizes.push_back(called(h)), heights.push_back(h);
    }
    rowDrop("height", L"Resolution", sizes, heights, s_.height);
    if (now.height + 1 < s_.height) hint(textf(L"This codec ends at %d × %d", now.width, now.height));
    else if (now.height > data_.screenHeight) hint(L"Enlarged. YouTube gives such a video more quality");
    fps("fps", L"FPS");
    static const wchar_t* codecs[] = {L"H.264", L"HEVC", L"AV1"};
    Names formats;
    std::vector<int> known;
    for (int i = 0; i < 3; i++) if (data_.codecs[i] || i == s_.codec) formats.push_back(codecs[i]), known.push_back(i);
    rowDrop("codec", L"Codec", formats, known, s_.codec);
    hint(L"H.264 plays everywhere, but ends at 4K. HEVC and AV1 make smaller files, AV1 costs a little FPS.");
    if (data_.monitors > 1) {
        Names labels{L"In use"};
        std::vector<int> values{0};
        for (int i = 1; i <= data_.monitors; i++) labels.push_back(std::to_wstring(i)), values.push_back(i);
        rowDrop("monitor", L"Monitor", labels, values, s_.monitor);
    }
    rowTick("pointer", L"Mouse pointer", s_.pointer);
    rowTick("sharp", L"Sharp colors", s_.sharpColors);
    hint(L"Keeps thin red and blue lines crisp");
}

// Any number that the monitor and the encoder can keep up with.
void Panel::fps(const char* name, const std::wstring& label) {
    const VideoShape now = shape();
    const int screen = (int)std::lround(data_.refresh), card = (int)mostPictures((Codec)s_.codec, now.width, now.height);
    int value = (int)std::lround(now.fps);
    const int before = value;
    number(id(name), control(row(label)), value, kLeastFps, std::max(kLeastFps, std::min(screen, card)));
    if (value != before) s_.fps = fpsOf(value, data_.refresh);
    hint(card < screen ? textf(L"Up to %d in this size with this codec", card) : textf(L"Up to %d, more the monitor does not show", screen));
}

void Panel::keys() {
    rowKey(kPanelKey, L"Menu");
    rowKey(kRecordKey, L"Record");
    rowKey(kSaveKey, L"Save replay");
    rowKey(kReplayKey, L"Instant replay");
    rowKey(kShotKey, L"Screenshot");
    rowKey(kSnipKey, L"Snip");
    rowKey(kMicKey, L"Microphone");
    rowKey(kStatsKey, L"Statistics");
    hint(L"Shows and hides them");
}

void Panel::files() {
    const Rect r = c_->snap(control(row(L"Folder")));
    Touch t = touch(id("folder.change"), r);
    const int light = field(r, t, 0);
    const std::wstring path = s_.clipFolder(), shown = fitting(*c_, path, r.w - 14, kPlain);
    c_->text(shown, {r.x + 8, r.y, r.w - 12, r.h - 1}, kPlain, gray(0x98 + light));
    if (t.clicked) later([this] { host_.chooseFolder(); });
    if (shown != path) hint(r, path);
    const Rect open{content_.right() - 30, r.cy() - 10, 20, 20};
    if (sign(id("folder.open"), open, symbol::Open, 13)) later([this] { host_.openFolder(); });
    hint(open, L"Open the folder");
    rowDrop("shot.format", L"Screenshots", {L"PNG", L"JPEG"}, {0, 1}, s_.shotFormat);
    const double hours = data_.freeBytes / (megabits() * 1e6 / 8 * 3600);
    c_->text(sizeText(data_.freeBytes), control(row(L"Free space")), kPlain, gray(0x98), Align::Right);
    hint(hours >= 1.5 ? textf(L"About %.0f hours of recording", hours) : textf(L"About %.0f minutes of recording", hours * 60));
}

void Panel::menu() {
    rowColor("color", L"Color", s_.color);
    rowSlider("scale", L"Scale", s_.panelScale, 70, 150, -5, percent);
    rowSlider("dim", L"Dim the screen", s_.panelDim, 0, 90, 5, percent);
    rowTick("panel.captured", L"Show in captures", s_.panelCaptured);
    rowTick("autostart", L"Start with Windows", s_.autostart);
}
