#include "controls.h"

namespace {

// The little triangle of a box. `way` goes from 1, down, to -1, up.
void arrow(Canvas& c, float x, float y, float way, Color color) {
    const float p = c.pixel();
    const int rows = (int)std::lround(3 / p);
    x = c.snap(x);
    y = c.snap(y);
    for (int i = 0; i < rows; i++) {
        const float at = y + (rows - 1) * p / 2 + (i - (rows - 1) / 2.f) * p * way;
        c.block({x + i * p, std::fabs(way) == 1 ? c.snap(at) : at, (2 * (rows - i) - 1) * p, p}, color);
    }
}

}  // namespace

uint32_t idOf(const std::wstring& text) {
    uint32_t hash = 2166136261u;
    for (wchar_t c : text) hash = (hash ^ c) * 16777619u;
    return hash;
}

// ---------------------------------------------------------------- input

void Controls::move(float x, float y) {
    if (x != x_ || y != y_) stirred_ = true;
    x_ = x;
    y_ = y;
}

void Controls::wheel(float steps) {
    wheel_ += steps;
    stirred_ = true;
}

void Controls::button(bool down) {
    stirred_ = true;
    if (down) pressed_ = true;
    else released_ = true;
    down_ = down;
}

bool Controls::settle() {
    auto tasks = std::move(after_);
    after_.clear();
    for (auto& task : tasks) task();
    return !tasks.empty();
}

void Controls::reset() {
    values_.clear();
    slides_.clear();
    springs_.clear();
    open_.id = last_.id = answered_ = hintId_ = 0;
    typed_ = {};
    x_ = y_ = -1;
    wheel_ = 0;
    down_ = pressed_ = released_ = false;
    active_ = 0;
    time_ = 0;
}

Rect Controls::place(const char* name, uint32_t more, uint32_t part) const {
    auto found = places_.find(id(name, more) + part);
    return found == places_.end() ? Rect{} : found->second;
}

Rect Controls::place(const char* name, const std::wstring& more, uint32_t part) const { return place(name, idOf(more), part); }

// ---------------------------------------------------------------- one picture

void Controls::begin(Canvas& canvas, float width, float height, Ticks time) {
    c_ = &canvas;
    w_ = width;
    h_ = height;
    // What starts after a rest starts now, and not when the last picture was drawn.
    dt_ = time_ ? std::clamp(float(time - time_) / kSecond, 0.f, wait_ > 0.05 ? 1 / 60.f : 0.1f) : 0;
    time_ = time;
    wait_ = 0.25;
    again_ = false;
    pointer_ = Pointer::Arrow;
    level_ = 0;
    clip_ = {0, 0, width, height};
    places_.clear();
    hint_.clear();
    hintSeen_ = 0;
}

void Controls::above() {
    clip_ = {0, 0, w_, h_};
    list();
    clip_ = {0, 0, w_, h_};
    if (!hintSeen_) hintId_ = 0;
    drawHint();
}

void Controls::end() {
    if (typed_.id && !places_.contains(typed_.id)) typed_ = {};  // its page is gone
    if (released_) active_ = 0;
    pressed_ = released_ = false;
    wheel_ = 0;
}

// ---------------------------------------------------------------- controls

// Moves a value towards its goal, a little with every picture.
float Controls::ease(uint32_t id, float target, float speed) {
    auto [it, fresh] = values_.try_emplace(id, target);
    float& v = it->second;
    if (fresh) return v;
    v += (target - v) * (1 - std::exp(-speed * dt_));
    if (std::fabs(v - target) < 0.004f) v = target;
    else wait_ = 0;
    return v;
}

// Lights up and goes out evenly, in 90 ms.
float Controls::fade(uint32_t id, bool on) {
    float& v = values_[id];
    v = std::clamp(v + (on ? dt_ : -dt_) / 0.09f, 0.f, 1.f);
    if (v != (on ? 1.f : 0.f)) wait_ = 0;
    return v;
}

float Controls::glide(uint32_t id, float target, bool byHand) {
    auto [it, fresh] = values_.try_emplace(id, target);
    float& behind = values_[id + 1];
    if (!fresh && !byHand) behind += it->second - target;
    it->second = target;
    behind *= std::exp(-24 * dt_);
    if (std::fabs(behind) < 0.002f) behind = 0;
    else wait_ = 0;
    return target + behind;
}

float Controls::effect(uint32_t id, bool start, float seconds) {
    auto found = values_.find(id);
    if (start) found = values_.insert_or_assign(id, 0.f).first;
    else if (found == values_.end() || found->second >= 1) return 1;
    else found->second = std::min(1.f, found->second + dt_ / seconds);
    if (found->second < 1) wait_ = 0;
    return found->second;
}

// A spring that is pushed down quickly and swings back. Also the shortest click can be seen.
float Controls::push(uint32_t id, bool down, bool clicked) {
    auto found = springs_.find(id);
    if (found == springs_.end()) {
        if (!down && !clicked) return 0;
        found = springs_.try_emplace(id).first;
    }
    Spring& s = found->second;
    if (clicked && s.at < 0.8f) s = {0.8f, 0};
    const float goal = down ? 1.f : 0.f, pace = down ? 60.f : 34.f, damping = down ? 0.9f : 0.5f;
    const float a = damping * pace, b = pace * std::sqrt(1 - damping * damping), y = s.at - goal, k = (s.speed + a * y) / b;
    const float fall = std::exp(-a * dt_), cosine = std::cos(b * dt_), sine = std::sin(b * dt_);
    s = {goal + fall * (y * cosine + k * sine), fall * ((b * k - a * y) * cosine - (a * k + b * y) * sine)};
    if (std::fabs(s.at - goal) < 0.012f && std::fabs(s.speed) < 0.6f) {
        if (!down) return springs_.erase(found), 0.f;
        s = {1, 0};
    } else wait_ = 0;
    return s.at;
}

bool Controls::reachable() const {
    if (passive_) return false;
    if (open_.id) return level_ == 2;
    return level_ || !covered();
}

Controls::Touch Controls::touch(uint32_t id, Rect r, bool enabled) {
    Touch t;
    if (passive_) return t;
    places_[id] = r;
    enabled = enabled && reachable();
    const bool in = enabled && r.has(x_, y_) && clip_.has(x_, y_);
    t.hover = in && (!active_ || active_ == id);
    if (t.hover) pointer_ = Pointer::Hand;
    if (t.hover && pressed_) active_ = id;
    t.held = enabled && active_ == id && down_;
    t.clicked = in && released_ && active_ == id;
    if (t.clicked) again_ = true;
    t.glow = fade(id, t.hover);
    t.press = push(id, t.held && in, t.clicked);
    return t;
}

// Words that appear when the pointer rests on something for a moment.
void Controls::hint(Rect area, const std::wstring& text, bool atOnce) {
    if (text.empty() || active_ || (!level_ && quiet()) || !reachable() || !area.has(x_, y_) || !clip_.has(x_, y_)) return;
    constexpr Ticks kRest = 400 * kMs;
    const uint32_t key = idOf(text) ^ uint32_t(std::lround(area.x * 7919 + area.y * 104729));
    hintSeen_ = key;
    if (key != hintId_) {
        hintId_ = key;
        hintSince_ = atOnce ? time_ - kRest : time_;
        values_[id("hint")] = 0;
        hintX_ = x_;
        hintY_ = y_;
    }
    const Ticks left = hintSince_ + kRest - time_;
    if (left <= 0) hint_ = text;
    else {
        wait_ = std::min(wait_, double(left) / kSecond);
        hintX_ = x_;
        hintY_ = y_;
    }
}

bool Controls::button(uint32_t id, Rect r, const std::wstring& label, const std::wstring& note, bool enabled, Color color) {
    Touch t = touch(id, r, enabled);
    const float d = c_->line(), in = std::clamp(t.press, 0.f, 1.f);
    const int light = int(8 * t.glow - 18 * in);
    c_->fill(r, kDark);
    c_->fill(r.inset(d, d), mix(kRim, accent_, 0.8f * in));
    c_->fill(r.inset(2 * d, 2 * d), gray(0x23 + light), gray(0x1E + light + int(12 * in)));
    color = enabled ? shade(color, int(20 * t.glow)) : gray(0x5A);
    r.y += d * std::round(in);
    if (note.empty()) c_->text(label, r, kBold, color, Align::Center, Shadow::Below);
    else {
        c_->text(note, {r.x, r.y, r.w - 9, r.h}, kSmall, gray(enabled ? 0x80 : 0x4A), Align::Right);
        c_->text(label, {r.x + 11, r.y, r.w - 11, r.h}, kBold, color, Align::Left, Shadow::Below);
    }
    return t.clicked;
}

// A symbol that can be clicked.
bool Controls::sign(uint32_t id, Rect r, wchar_t symbol, float size, bool lit, bool enabled, float degrees) {
    Touch t = touch(id, r, enabled);
    const Color color = !enabled ? gray(0x42) : mix(mix(gray(0x77), gray(0xDC), t.glow), accent_, ease(id + 1, lit ? 1.f : 0.f, 24));
    const bool moved = t.press || degrees;
    if (moved) c_->turn(r.cx(), r.cy(), 1 - 0.22f * t.press, degrees);
    if (symbol == symbol::Pause) {
        // Two equal strokes. Those of the font lie between the pixels.
        const float w = c_->snap(size * 0.15f), gap = c_->snap(size * 0.22f), h = c_->snap(size * 0.74f), left = c_->snap(r.cx() - w - gap / 2), top = c_->snap(r.cy() - h / 2);
        for (float x : {left, left + w + gap}) c_->fill({x, top, w, h}, color);
    } else c_->icon(symbol, r.cx(), r.cy(), size, color);
    if (moved) c_->straight();
    return t.clicked;
}

// A little square and what it stands for. `y` is the middle.
bool Controls::tick(uint32_t key, float x, float y, const std::wstring& label, bool& value, bool enabled) {
    const float width = c_->measure(label, kPlain);
    Touch t = touch(key, {x - 5, y - 10, 25 + width + 5, 20}, enabled);
    if (t.clicked) value = !value;
    const Rect box = c_->snap(Rect{x, y - 4, 8, 8});
    const float d = c_->line(), on = ease(key + 1, value ? 1.f : 0.f, 20), live = enabled ? 1.f : 0.4f;
    // A ring runs away from it, and the colour grows out of the middle.
    if (const float ring = effect(key + 2, t.clicked, 0.3f); ring < 1) {
        const float out = d + 5 * (1 - (1 - ring) * (1 - ring)), thin = d;
        const Rect o = box.inset(-out, -out);
        const Color color = (value ? accent_ : gray(0x8C)).with(0.7f * (1 - ring));
        for (Rect side : {Rect{o.x, o.y, o.w, thin}, {o.x, o.bottom() - thin, o.w, thin}, {o.x, o.y + thin, thin, o.h - 2 * thin}, {o.right() - thin, o.y + thin, thin, o.h - 2 * thin}}) c_->block(side, color);
    }
    if (t.press) c_->turn(box.cx(), box.cy(), 1 - 0.22f * t.press);
    c_->fill(box, kDark);
    const int light = int(14 * t.glow);
    const Rect inner = box.inset(d, d);
    c_->fill(inner, gray(0x4E + light).with(live), gray(0x34 + light).with(live));
    if (on >= 1) c_->fill(inner, shade(accent_, -3 + light).with(live), shade(accent_, -37 + light).with(live));
    else if (on > 0) c_->block(inner.inset(inner.w / 2 * (1 - on), inner.h / 2 * (1 - on)), shade(accent_, -20 + light).with(live));
    if (t.press) c_->straight();
    c_->text(label, {x + 20, y - 10, width + 4, 19}, kPlain, shade(kText, int(22 * t.glow)).with(live));
    return t.clicked;
}

void Controls::meter(Rect r, float part, const std::wstring& text, Color color) {
    r = c_->snap(r);
    const float d = c_->line();
    c_->fill(r, kDark);
    const Rect in = r.inset(d, d);
    c_->fill(in, gray(0x34), gray(0x44));
    const float full = c_->snap(in.w * std::clamp(part, 0.f, 1.f));
    if (full > 0) c_->fill({in.x, in.y, full, in.h}, shade(color, -6), shade(color, -54));
    if (text.empty()) return;
    const Font font{11, Face::Bold};
    const float half = c_->measure(text, font) / 2 + 1, at = std::clamp(in.x + full, r.x + half, std::max(r.x + half, r.right() - half));
    c_->text(text, {at - half, r.cy() - 6, 2 * half + 4, 17}, font, gray(0xE6), Align::Left, Shadow::Around);
}

// Whatever costs nothing follows at once. The rest hears of the value when it is let go: `step` is negative then.
void Controls::slider(uint32_t key, Rect r, int& value, int low, int high, int step, const Format& text, bool enabled) {
    const bool live = step > 0;
    step = std::abs(step);
    Touch t = touch(key, r.inset(-3, -6), enabled);
    int shown = value;
    if (active_ == key && !passive_) {
        shown = std::clamp(low + int(std::lround(std::clamp((x_ - r.x) / r.w, 0.f, 1.f) * (high - low) / step)) * step, low, high);
        if (live || released_) {
            if (value != shown) again_ = true;
            value = shown;
        }
    }
    // A step to either side.
    for (int side : {-1, 1}) {
        const float d = c_->line(), arm = c_->snap(1.5f), y = c_->snap(r.cy() - d / 2), x = c_->snap(side < 0 ? r.x - 4 - 2 * arm : r.right() + 3);
        Touch s = touch(key + 7 + side, {side < 0 ? r.x - 13 : r.right() + 3.5f, r.cy() - 9, 9.5f, 18}, enabled);
        if (s.clicked) value = shown = std::clamp((side < 0 ? (value + step - 1) / step - 1 : value / step + 1) * step, low, high);
        const Color color = gray(0x63 + int(90 * s.glow), enabled ? 1.f : 0.4f);
        c_->fill({x, y, 2 * arm + d, d}, color);
        if (side > 0) c_->fill({x + arm, y - arm, d, arm}, color), c_->fill({x + arm, y + d, d, arm}, color);
    }
    const float part = float(shown - low) / float(high - low);
    meter(r, passive_ ? part : glide(key + 11, part, active_ == key && !pressed_), text(shown), enabled ? shade(accent_, int(10 * t.glow + 16 * t.press)) : gray(0x70));
}

int Controls::field(Rect r, const Touch& t, float lit) {
    const float d = c_->line(), in = std::clamp(t.press, 0.f, 1.f);
    const int light = int(8 * std::max(t.glow, lit) - 10 * in);
    c_->fill(r, mix(kDark, accent_, 0.6f * std::max(in, lit)));
    c_->fill(r.inset(d, d), gray(0x1F + light), gray(0x24 + light));
    return int(16 * std::max(t.glow, lit));
}

// A box that tells what is chosen. A click opens a list.
bool Controls::combo(uint32_t key, Rect r, const std::wstring& text, bool enabled) {
    Touch t = touch(key, r, enabled);
    if (t.clicked) {
        open_ = {key, r, true};
        scrolls_[id("list.scroll")] = values_[id("list.scroll")] = 0;
    }
    r = c_->snap(r);
    const bool open = open_.id == key;
    const float turned = ease(key + 1, open ? 1.f : 0.f, 22);
    const int light = field(r, t, enabled ? turned : 0);
    const Color color = gray(enabled ? 0x98 + light : 0x50);
    c_->text(text, {r.x + 8, r.y, r.w - 25, r.h - 1}, kPlain, color);
    arrow(*c_, r.right() - 13, r.cy() - 1, 1 - 2 * turned, color);
    return open && !passive_;
}

// ---------------------------------------------------------------- a number

bool Controls::type(int code, int modifiers) {
    if (!typed_.id) return false;
    auto& text = typed_.text;
    if (code >= VK_NUMPAD0 && code <= VK_NUMPAD9) code += '0' - VK_NUMPAD0;
    if (code >= '0' && code <= '9' && !modifiers) {
        if (std::exchange(typed_.whole, false)) text.clear();
        if (text.size() < 4) text += (wchar_t)code;
        typed_.due = 0;
    } else if (code == VK_BACK || code == VK_DELETE) {
        if (std::exchange(typed_.whole, false)) text.clear();
        else if (!text.empty()) text.pop_back();
        typed_.due = 0;
    } else if (code == VK_UP || code == VK_DOWN) typed_.steps += code == VK_UP ? 1 : -1;
    else if (code == 'A' && modifiers == MOD_CONTROL) typed_.whole = true;
    else if (code == VK_RETURN || code == VK_TAB) typed_.done = true;
    else if (code == VK_ESCAPE) typed_ = {};
    else return false;
    return true;
}

// Click it and type. Enter or a click elsewhere takes the number, Esc leaves it as it was.
void Controls::number(uint32_t key, Rect r, int& value, int low, int high, bool enabled) {
    const Rect up{r.right() - 18, r.y, 18, r.h / 2}, down{up.x, r.cy(), up.w, r.h / 2};
    Touch more = touch(key + 1, up, enabled), less = touch(key + 2, down, enabled), t = touch(key, r, enabled && !more.hover && !less.hover);
    const bool onArrow = active_ == key + 1 || active_ == key + 2;
    auto begin = [&] { if (typed_.id != key) typed_ = {key, std::to_wstring(value), true}; };
    if (!passive_) {
        if (t.clicked) typed_.id == key ? void(typed_.whole = !typed_.whole) : begin();
        // An arrow that is held down goes on by itself.
        if (onArrow && (pressed_ || (down_ && time_ >= repeat_))) {
            begin();
            typed_.steps += active_ == key + 1 ? 1 : -1;
            repeat_ = time_ + (pressed_ ? 400 : 40) * kMs;
        }
        if (onArrow && down_) wait_ = std::min(wait_, std::max(0.0, double(repeat_ - time_) / kSecond));
    }
    const bool own = typed_.id == key && !passive_;
    if (own) {
        if (wheel_ && reachable() && r.has(x_, y_) && clip_.has(x_, y_)) typed_.steps += wheel_ > 0 ? 1 : -1;
        if (const int steps = std::exchange(typed_.steps, 0)) {
            typed_.text = std::to_wstring(std::clamp((typed_.text.empty() ? value : _wtoi(typed_.text.c_str())) + steps, low, high));
            typed_.whole = true;
            typed_.due = time_ + 800 * kMs;
        }
        if (typed_.due && onArrow && down_) typed_.due = time_ + 800 * kMs;
        if (typed_.due) wait_ = std::min(wait_, std::max(0.0, double(typed_.due - time_) / kSecond));
        if (typed_.done || (typed_.due && time_ >= typed_.due) || (pressed_ && active_ != key && !onArrow)) {
            if (!typed_.text.empty()) value = std::clamp(_wtoi(typed_.text.c_str()), low, high);
            typed_ = {};
            again_ = true;
        }
    }
    r = c_->snap(r);
    const bool typing = typed_.id == key && !passive_;
    const float lit = ease(key + 3, typing ? 1.f : 0.f, 22), d = c_->line();
    const int light = field(r, t, enabled ? lit : 0);
    const Color color = gray(enabled ? 0x98 + light : 0x50);
    const std::wstring text = typing ? typed_.text : std::to_wstring(value);
    const float width = c_->measure(text, kPlain), x = r.x + 8;
    if (typing && typed_.whole && width > 0) c_->fill({x - 2, r.y + 4, width + 4, r.h - 8}, accent_.with(0.38f));
    c_->text(text, {x, r.y, r.w - 30, r.h - 1}, kPlain, typing ? gray(0xE6) : color);
    if (typing && !typed_.whole) {
        const Ticks beat = 530 * kMs, into = time_ % (2 * beat);
        if (into < beat) c_->fill({x + width + d, r.y + 4, d, r.h - 8}, gray(0xE6));
        wait_ = std::min(wait_, double(beat - into % beat) / kSecond);
    }
    for (auto [side, one, way] : {std::tuple{up, &more, -1.f}, {down, &less, 1.f}})
        arrow(*c_, r.right() - 13, side.cy() - 1.5f + way * -0.5f + std::clamp(one->press, 0.f, 1.f) * way, way, enabled ? mix(gray(0x78), gray(0xE6), one->glow) : gray(0x50));
}

// ---------------------------------------------------------------- lists

// One of several.
void Controls::drop(uint32_t key, Rect r, const Names& labels, int& selected, bool enabled) {
    if (answered_ == key && !passive_) {
        selected = answer_;
        answered_ = 0;
    }
    if (!combo(key, r, selected >= 0 && selected < (int)labels.size() ? labels[selected] : L"", enabled)) return;
    open_.lines.clear();
    for (auto& label : labels) open_.lines.push_back({label, (int)open_.lines.size() == selected});
}

// Any of several. The list stays open until the user is done with it.
void Controls::drop(uint32_t key, Rect r, const Parts& parts, bool enabled) {
    if (answered_ == key && !passive_) {
        *parts[answer_].value = !*parts[answer_].value;
        answered_ = 0;
    }
    // As many names as there is room for.
    std::wstring text;
    int on = 0, possible = 0;
    bool full = false;
    for (auto& part : parts) {
        if (!part.enabled) continue;
        possible++;
        if (!*part.value) continue;
        on++;
        const std::wstring longer = text.empty() ? part.name : text + L", " + part.name;
        if (!full && c_->measure(longer + L"…", kPlain) <= r.w - 26) text = longer;
        else full = true;
    }
    text = !on ? L"None" : on == possible ? L"All" : full ? text + L"…" : text;
    if (!combo(key, r, text, enabled)) return;
    open_.several = true;
    open_.lines.clear();
    for (auto& part : parts) open_.lines.push_back({part.name, *part.value && part.enabled, part.enabled, part.hint});
}

int Controls::signDrop(uint32_t key, Rect r, wchar_t symbol, float size, const Names& labels) {
    if (sign(key, r, symbol, size, open_.id == key)) {
        open_ = {key, r, true};
        scrolls_[id("list.scroll")] = values_[id("list.scroll")] = 0;
    }
    if (passive_) return -1;
    if (open_.id == key) {
        open_.lines.clear();
        for (auto& label : labels) open_.lines.push_back({label});
    }
    if (answered_ != key) return -1;
    answered_ = 0;
    return answer_;
}

// The open list. It lies above everything else, rolls out of its box, and back when it has been closed.
void Controls::list() {
    const bool open = open_.id;
    if (!open && !last_.id) return;
    if (open && last_.id != open_.id) rolled_ = 0;
    rolled_ = std::clamp(rolled_ + (open ? dt_ / 0.15f : -dt_ / 0.11f), 0.f, 1.f);
    if (!open && rolled_ <= 0) return void(last_ = {});
    if (rolled_ != (open ? 1.f : 0.f)) wait_ = 0;
    if (open) last_ = open_;
    const bool passive = std::exchange(passive_, passive_ || !open);  // nothing in it can be clicked any more
    level_ = 2;
    clip_ = {0, 0, w_, h_};
    const float d = c_->line(), height = 20, part = 1 - (1 - rolled_) * (1 - rolled_) * (1 - rolled_);
    const int count = (int)last_.lines.size(), most = std::min(count, 16);
    float width = last_.at.w;
    for (auto& line : last_.lines) width = std::max(width, c_->measure(line.name, kBold) + 18);
    width = std::min(width, 320.f);
    Rect r{last_.at.right() - width, last_.at.bottom() - d, width, height * most + 2 * d};
    const bool above = r.bottom() > h_ - 6;
    if (above) r.y = last_.at.y - r.h + d;
    r = c_->snap(r);
    const float seen = c_->snap(r.h * part), away = (r.h - seen) * 0.35f;
    const Rect box{r.x, above ? r.bottom() - seen : r.y, r.w, seen};
    c_->veil(std::min(1.f, rolled_ * 2.5f));
    c_->fill(box, mix(kDark, accent_, 0.6f * part));
    c_->fill(box.inset(d, d), gray(0x23));
    const Rect view = r.inset(d, d);
    const float at = scroll(id("list.scroll"), view, height * count, view.right() - 6);
    if (box.h > 2 * d) {
        c_->push(box.inset(d, d));
        c_->shift(0, above ? away : -away);
        clip_ = view;
        for (int i = 0; i < count; i++) {
            const float top = c_->snap(view.y + i * height - at);
            const Rect one{view.x, top, view.w - (count > most ? 6 : 0), c_->snap(view.y + (i + 1) * height - at) - top};
            if (one.bottom() <= view.y || one.y >= view.bottom()) continue;
            const Choice& line = last_.lines[i];
            const uint32_t key = id("list", i);
            Touch t = touch(key, one, line.enabled);
            if (line.on) c_->fill(one, gray(0x1A));
            else if (t.glow > 0) c_->fill(one, gray(0x1A, t.glow));
            if (const float flash = effect(key + 1, t.clicked, 0.25f); flash < 1) c_->fill(one, accent_.with(0.35f * (1 - flash)));
            else if (t.press > 0) c_->fill(one, accent_.with(0.25f * std::min(1.f, t.press)));
            c_->text(line.name, {one.x + 7, one.y, one.w - 10, one.h - 1}, line.on || t.hover ? kBold : kPlain, line.on ? accent_ : gray(!line.enabled ? 0x5A : t.hover ? 0xE2 : 0xCD));
            hint(one, line.hint);
            if (!t.clicked) continue;
            answered_ = open_.id;
            answer_ = i;
            if (open_.several) continue;
            // The chosen line is lit while the list rolls up.
            for (auto& other : last_.lines) other.on = &other == &line;
            open_.id = 0;
        }
        c_->shift(0, above ? -away : away);
        c_->pop();
    }
    c_->unveil();
    if (open && pressed_ && !open_.fresh && !r.has(x_, y_)) open_.id = 0;
    open_.fresh = false;
    level_ = 0;
    passive_ = passive;
}

float Controls::scroll(uint32_t key, Rect view, float content, float laneX) {
    const float most = content > view.h + 1 ? content - view.h : 0;
    float& goal = scrolls_[key];
    if (wheel_ && reachable() && view.has(x_, y_)) goal -= wheel_ * 80;
    goal = std::clamp(goal, 0.f, most);
    const float at = std::min(ease(key, goal, 24), most);
    if (most <= 0) return 0;
    const float size = std::max(36.f, view.h * view.h / content), space = view.h - size;
    const Rect lane{laneX, view.y, 6, view.h};
    Touch t = touch(key + 1, lane.inset(-3, 0));
    if (t.held) goal = std::clamp((y_ - view.y - size / 2) / space, 0.f, 1.f) * most;
    c_->fill(lane, gray(0x24));
    c_->fill(Rect{lane.x, view.y + space * at / most, lane.w, size}.inset(c_->line(), c_->line()), gray(0x41 + int(30 * t.glow)));
    return at;
}

// Draws one of several pages. When another one is chosen, the old one moves out and fades while the new one comes in.
void Controls::slide(uint32_t key, int current, Rect view, bool sideways, float seconds, const std::function<void(int)>& draw) {
    Slide& s = slides_.try_emplace(key, Slide{current, current, 0}).first->second;
    if (s.to != current) s = {s.to, current, time_};
    const float t = s.from == s.to ? 1 : float(time_ - s.since) / kSecond / seconds;
    if (t >= 1) {
        s.from = s.to;
        return draw(current);
    }
    wait_ = 0;
    const float e = t < 0.5f ? 4 * t * t * t : 1 - std::pow(2 - 2 * t, 3.f) / 2, way = (s.to > s.from ? 1 : -1) * (sideways ? view.w : view.h);
    // Clicks already go where everything will come to rest.
    auto part = [&](int which, float offset, float opacity) {
        c_->shift(sideways ? offset : 0, sideways ? 0 : offset);
        c_->veil(opacity);
        draw(which);
        c_->unveil();
        c_->shift(sideways ? -offset : 0, sideways ? 0 : -offset);
    };
    c_->push(view);
    const bool passive = std::exchange(passive_, true);
    part(s.from, -way * e, 1 - e);
    passive_ = passive;
    part(s.to, way * (1 - e), e);
    c_->pop();
}

void Controls::drawHint() {
    if (hint_.empty()) return;
    const Font font{11};
    const float d = c_->line();
    float width = 0;
    for (size_t at = 0; at <= hint_.size();) {
        const size_t end = std::min(hint_.find(L'\n', at), hint_.size());
        width = std::max(width, c_->measure(hint_.substr(at, end - at), font));
        at = end + 1;
    }
    width = std::min(width + 2, 260.f);
    const float height = c_->paragraph(hint_, {0, 0, width, 0}, font, kText, false);
    Rect r{hintX_ + 10, hintY_ + 18, width + 14, height + 9};
    if (r.right() > w_ - 4) r.x = w_ - 4 - r.w;
    if (r.bottom() > h_ - 4) r.y = hintY_ - 8 - r.h;
    r = c_->snap(r);
    c_->veil(fade(id("hint"), true));
    c_->fill(r, gray(0x45));
    c_->fill(r.inset(d, d), gray(0x20));
    c_->paragraph(hint_, {r.x + 7, r.y + 4, width, 0}, font, gray(0xC7));
    c_->unveil();
}
