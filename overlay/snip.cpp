#include "snip.h"
#include "words.h"

namespace {

constexpr float kSign = 29, kBar = 33, kSpace = 9, kSwatch = 17;  // the rows of symbols, in units
constexpr int kInks[] = {0xE53935, 0xFF9800, 0xFFEB3B, 0x43D15B, 0x2F9BFF, 0xB45CFF, 0xFFFFFF, 0x101010};
constexpr float kMarker = 0.45f;  // how much of a dark picture the marker covers
constexpr int kLeast = 4;         // pixels; whatever is smaller was a slip of the hand

D2D1_POINT_2F middle(POINT p) { return {p.x + 0.5f, p.y + 0.5f}; }

float distance(D2D1_POINT_2F a, D2D1_POINT_2F b) { return std::hypot(a.x - b.x, a.y - b.y); }

// From a point to the line between two others.
float distance(D2D1_POINT_2F p, D2D1_POINT_2F a, D2D1_POINT_2F b) {
    const float x = b.x - a.x, y = b.y - a.y, length = x * x + y * y, t = length > 0 ? std::clamp(((p.x - a.x) * x + (p.y - a.y) * y) / length, 0.f, 1.f) : 0;
    return distance(p, {a.x + x * t, a.y + y * t});
}

}  // namespace

Snip::Snip(SnipHost& host, Graphics& graphics, Picture&& still, std::vector<RECT> windows, float scale)
    : host_(host), g_(graphics), still_(std::move(still)), bitmap_(graphics.bitmap(still_.width, still_.height, still_.pixels.data())), windows_(std::move(windows)), k_(scale) {
    if (!bitmap_) throw Failure{E_FAIL, "the picture for the scissors"};
    g_.context()->GetFactory(&factory_);
    D2D1_STROKE_STYLE_PROPERTIES ends = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND);
    check(factory_->CreateStrokeStyle(ends, nullptr, 0, &round_), "drawing");
}

// ---------------------------------------------------------------- places

POINT Snip::at() const { return {std::clamp((int)std::floor(x_ * k_ + 0.01f), 0, still_.width - 1), std::clamp((int)std::floor(y_ * k_ + 0.01f), 0, still_.height - 1)}; }

RECT Snip::between(POINT a, POINT b) const { return {std::min(a.x, b.x), std::min(a.y, b.y), std::max(a.x, b.x) + 1, std::max(a.y, b.y) + 1}; }

const RECT* Snip::under(POINT p) const {
    auto found = std::ranges::find_if(windows_, [&](auto& w) { return PtInRect(&w, p); });
    return found == windows_.end() ? nullptr : &*found;
}

// The window that a click would take.
const RECT* Snip::pointed() const { return chosen_ || s_.snipMode != Window || (act_ != Act::None && act_ != Act::Pick) || x_ < 0 || bar_.has(x_, y_) || open_.id ? nullptr : under(at()); }

// The edges that would follow the mouse from here.
int Snip::gripAt(POINT p) const {
    if (shape_) return 0;
    const int outside = (int)std::lround(8 * k_), inside = (int)std::lround(3 * k_), corner = (int)std::lround(12 * k_);
    if (p.x < area_.left - outside || p.x >= area_.right + outside || p.y < area_.top - outside || p.y >= area_.bottom + outside) return 0;
    int sides = (p.x < area_.left + inside ? kLeft : p.x >= area_.right - inside ? kRight : 0) | (p.y < area_.top + inside ? kTop : p.y >= area_.bottom - inside ? kBottom : 0);
    if (sides == kLeft || sides == kRight) sides |= p.y < area_.top + corner ? kTop : p.y >= area_.bottom - corner ? kBottom : 0;
    else if (sides == kTop || sides == kBottom) sides |= p.x < area_.left + corner ? kLeft : p.x >= area_.right - corner ? kRight : 0;
    return sides;
}

// ---------------------------------------------------------------- the mouse and the keys

// The points count as they come and not as they are drawn, so that a fast hand loses nothing.
void Snip::move(float x, float y) {
    Controls::move(x, y);
    const POINT p = at();
    switch (act_) {
        case Act::Lasso:
        case Act::Draw:
            if (act_ == Act::Draw && straight_) points_.resize(1);
            if (distance(points_.back(), middle(p)) >= 1) points_.push_back(middle(p));
            break;
        case Act::Rub: rub(middle(p)); break;
        case Act::Grip: {
            const int dx = p.x - from_.x, dy = p.y - from_.y;
            area_ = grabbed_;
            if (grip_ & kLeft) area_.left = std::clamp(area_.left + dx, 0l, area_.right - kLeast);
            if (grip_ & kTop) area_.top = std::clamp(area_.top + dy, 0l, area_.bottom - kLeast);
            if (grip_ & kRight) area_.right = std::clamp(area_.right + dx, area_.left + kLeast, (long)still_.width);
            if (grip_ & kBottom) area_.bottom = std::clamp(area_.bottom + dy, area_.top + kLeast, (long)still_.height);
            break;
        }
        default: break;
    }
}

void Snip::button(bool down) {
    if (down && !open_.id && !bar_.has(x_, y_)) press();
    else if (!down && act_ != Act::None) release();
    else Controls::button(down);
}

void Snip::press() {
    const POINT p = at();
    if (chosen_) {
        if (const int grip = gripAt(p)) {
            act_ = Act::Grip;
            grip_ = grip;
            grabbed_ = area_;
            from_ = p;
            return;
        }
        if (PtInRect(&area_, p)) {
            points_ = {middle(p)};
            act_ = tool_ == Tool::Eraser ? Act::Rub : Act::Draw;
            left_ = steps_[step_];
            if (act_ == Act::Rub) rub(middle(p));
            return;
        }
        if (steps_.size() > 1) return;  // a slip shall not cost what has been drawn
        anew();
    }
    from_ = p;
    points_ = {middle(p)};
    act_ = s_.snipMode == Free ? Act::Lasso : s_.snipMode == Window ? Act::Pick : Act::Area;
}

void Snip::release() {
    const POINT p = at();
    auto large = [](const RECT& r) { return r.right - r.left >= kLeast && r.bottom - r.top >= kLeast; };
    switch (std::exchange(act_, Act::None)) {
        case Act::Area:
            if (const RECT area = between(from_, p); large(area)) choose(area);
            break;
        case Act::Lasso: {
            D2D1_RECT_F bounds{};
            auto shape = path(points_, true);
            if (!shape || FAILED(shape->GetBounds(nullptr, &bounds))) break;
            const RECT area{std::max(0l, (long)std::floor(bounds.left)), std::max(0l, (long)std::floor(bounds.top)), std::min((long)still_.width, (long)std::ceil(bounds.right)), std::min((long)still_.height, (long)std::ceil(bounds.bottom))};
            if (points_.size() > 2 && large(area)) choose(area, shape);
            break;
        }
        case Act::Pick:
            if (const RECT* window = under(p); window && window == under(from_)) choose(*window);
            break;
        case Act::Draw: {
            Ink ink = steps_[step_];
            ink.push_back(stroke());
            commit(std::move(ink));
            break;
        }
        case Act::Rub:
            if (left_ != steps_[step_]) commit(std::move(left_));
            break;
        default: break;
    }
}

void Snip::cancel() {
    if (act_ == Act::Grip) area_ = grabbed_;
    act_ = Act::None;
}

void Snip::back() {
    if (act_ != Act::None) cancel();
    else if (open_.id) open_.id = 0;
    else if (chosen_) anew();
    else host_.close();
}

bool Snip::key(int code, int modifiers) {
    if (code == VK_ESCAPE) {
        if (act_ != Act::None) cancel();
        else if (open_.id) open_.id = 0;
        else host_.close();
        return true;
    }
    if (act_ != Act::None) return false;
    const bool control = modifiers & MOD_CONTROL, shift = modifiers & MOD_SHIFT;
    if (control && code == 'N') return host_.again(0), true;
    if (!chosen_) return false;
    if (code == VK_RETURN || (control && code == 'C')) return host_.close(), true;
    if (!control) return false;
    if (code == 'S') return host_.keep(shift), true;
    if (code == 'Z' && !shift && step_ > 0) return step_--, true;
    if ((code == 'Y' || (code == 'Z' && shift)) && step_ + 1 < steps_.size()) return step_++, true;
    return false;
}

// ---------------------------------------------------------------- the piece

void Snip::choose(const RECT& area, ComPtr<ID2D1PathGeometry> shape) {
    area_ = area;
    shape_ = std::move(shape);
    chosen_ = true;
    steps_.assign(1, {});
    step_ = 0;
    later([this, edit = s_.snipEdit] {
        host_.taken();
        if (!edit) host_.close();
    });
}

void Snip::anew() {
    chosen_ = false;
    shape_.Reset();
    steps_.assign(1, {});
    step_ = 0;
}

void Snip::commit(Ink ink) {
    steps_.resize(step_ + 1);
    steps_.push_back(std::move(ink));
    step_++;
}

// Takes away whole strokes, those that the eraser touches on its way.
void Snip::rub(D2D1_POINT_2F to) {
    const D2D1_POINT_2F from = points_.back();
    const float reach = nib().size / 2.f, way = distance(from, to);
    points_.push_back(to);
    std::erase_if(left_, [&](auto& s) {
        for (float d = 0;; d = std::min(way, d + 3)) {
            const float t = way > 0 ? d / way : 0;
            const D2D1_POINT_2F p{from.x + (to.x - from.x) * t, from.y + (to.y - from.y) * t};
            for (size_t i = 0; i < s->points.size(); i++) if (distance(p, s->points[i ? i - 1 : 0], s->points[i]) <= reach + s->width / 2) return true;
            if (d >= way) return false;
        }
    });
}

// A line through all points without any corners: each of them pulls it to itself, and it passes halfway between them.
ComPtr<ID2D1PathGeometry> Snip::path(const Points& p, bool closed) const {
    ComPtr<ID2D1PathGeometry> made;
    ComPtr<ID2D1GeometrySink> sink;
    if (p.empty() || FAILED(factory_->CreatePathGeometry(&made)) || FAILED(made->Open(&sink))) return nullptr;
    sink->SetFillMode(D2D1_FILL_MODE_WINDING);
    sink->BeginFigure(p[0], closed ? D2D1_FIGURE_BEGIN_FILLED : D2D1_FIGURE_BEGIN_HOLLOW);
    if (p.size() == 1) sink->AddLine({p[0].x + 0.01f, p[0].y});  // a dot
    for (size_t i = 1; i + 1 < p.size(); i++) sink->AddQuadraticBezier({p[i], {(p[i].x + p[i + 1].x) / 2, (p[i].y + p[i + 1].y) / 2}});
    if (p.size() > 1) sink->AddLine(p.back());
    sink->EndFigure(closed ? D2D1_FIGURE_END_CLOSED : D2D1_FIGURE_END_OPEN);
    return SUCCEEDED(sink->Close()) ? made : nullptr;
}

bool Snip::brightAt(D2D1_POINT_2F p) const {
    constexpr int kAround = 12;
    int sum = 0, n = 0;
    for (int y = std::max(0, (int)p.y - kAround); y <= std::min(still_.height - 1, (int)p.y + kAround); y += 3)
        for (int x = std::max(0, (int)p.x - kAround); x <= std::min(still_.width - 1, (int)p.x + kAround); x += 3, n++) sum += still_.pixels[size_t(y) * still_.width + x] >> 8 & 255;
    return sum > 140 * n;
}

std::shared_ptr<const Snip::Stroke> Snip::stroke() const {
    if (tool_ == Tool::Pen) return std::make_shared<Stroke>(Stroke{points_, path(points_, false), (float)s_.penWidth, rgb(s_.penColor)});
    const bool bright = brightAt(points_.front());
    return std::make_shared<Stroke>(Stroke{points_, path(points_, false), (float)s_.markerWidth, rgb(s_.markerColor, bright ? 1 : kMarker), bright});
}

void Snip::draw(ID2D1DeviceContext* c, const Ink& ink) const {
    for (auto& s : ink) {
        if (!s->path) continue;
        c->SetPrimitiveBlend(s->darkens ? D2D1_PRIMITIVE_BLEND_MIN : D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
        c->DrawGeometry(s->path.Get(), g_.brush(s->color), s->width, round_.Get());
    }
    c->SetPrimitiveBlend(D2D1_PRIMITIVE_BLEND_SOURCE_OVER);
}

void Snip::copied() {
    copiedArea_ = area_;
    copiedInk_ = steps_[step_];
}

bool Snip::changed() const { return chosen_ && !(EqualRect(&copiedArea_, &area_) && copiedInk_ == steps_[step_]); }

Picture Snip::piece() const {
    const int w = width(), h = height();
    if (steps_[step_].empty() && !shape_) {
        Picture cut{w, h, std::vector<uint32_t>(size_t(w) * h)};
        for (int y = 0; y < h; y++) memcpy(&cut.pixels[size_t(y) * w], &still_.pixels[size_t(area_.top + y) * still_.width + area_.left], size_t(w) * 4);
        return cut;
    }
    Picture made = paint(g_, w, h, 1, [&](Canvas& canvas) {
        auto c = canvas.graphics().context();
        c->SetTransform(D2D1::Matrix3x2F::Translation(-(float)area_.left, -(float)area_.top));
        if (shape_) c->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape_.Get()), nullptr);
        c->DrawBitmap(bitmap_.Get(), D2D1::RectF(0, 0, (float)still_.width, (float)still_.height), 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
        draw(c, steps_[step_]);
        if (shape_) c->PopLayer();
        c->SetTransform(D2D1::IdentityMatrix());
    });
    made.clear = shape_ != nullptr;
    return made;
}

Snip::Nib Snip::nib() const {
    if (tool_ == Tool::Eraser) return {std::max(12, (int)std::lround(14 * k_)), gray(0xFF, 0.35f)};
    const bool marker = tool_ == Tool::Marker;
    return {marker ? s_.markerWidth : std::max(3, s_.penWidth), rgb(marker ? s_.markerColor : s_.penColor, marker ? kMarker : 1)};
}

// ---------------------------------------------------------------- the picture on the screen

void Snip::frame(Canvas& canvas, float width, float height, Ticks time) {
    begin(canvas, width, height, time);
    s_ = host_.settings();
    accent_ = rgb(s_.color);
    const Settings before = s_;
    picture();
    // While the mouse is at work nothing lies in its way.
    const float opacity = fade(id(chosen_ ? "tools" : "modes"), act_ == Act::None);
    values_[id(chosen_ ? "modes" : "tools")] = 0;
    passive_ = act_ != Act::None;
    if (opacity > 0) c_->veil(opacity);
    chosen_ ? tools() : modes();
    if (opacity > 0) c_->unveil();
    passive_ = false;
    outline();
    if (act_ != Act::None || (!open_.id && !bar_.has(x_, y_))) pointer_ = aim();
    above();
    end();
    if (s_ == before) return;
    host_.change(s_);
    again_ = true;
}

void Snip::picture() {
    auto c = c_->graphics().context();
    D2D1_MATRIX_3X2_F units;
    c->GetTransform(&units);
    c->SetTransform(D2D1::IdentityMatrix());
    const float w = (float)still_.width, h = (float)still_.height;
    const Color night = black(0.5f * fade(id("dim"), true));
    auto still = [&] { c->DrawBitmap(bitmap_.Get(), D2D1::RectF(0, 0, w, h), 1, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR); };
    auto dark = [&](float l, float t, float r, float b) { if (r > l && b > t) c->FillRectangle({l, t, r, b}, g_.brush(night)); };
    still();

    const POINT p = at();
    RECT lit{};
    ComPtr<ID2D1PathGeometry> shape = shape_;
    if (chosen_) lit = area_;
    else if (act_ == Act::Area) lit = between(from_, p);
    else if (act_ == Act::Lasso) shape = path(points_, true);
    else if (const RECT* window = pointed()) lit = *window;
    if (shape) {
        dark(0, 0, w, h);
        c->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), shape.Get()), nullptr);
        still();
    } else {
        const float l = (float)lit.left, t = (float)lit.top, r = (float)lit.right, b = (float)lit.bottom;
        dark(0, 0, w, t);
        dark(0, t, l, b);
        dark(r, t, w, b);
        dark(0, b, w, h);
        c->PushAxisAlignedClip({l, t, r, b}, D2D1_ANTIALIAS_MODE_ALIASED);
    }
    if (chosen_) {
        draw(c, act_ == Act::Rub ? left_ : steps_[step_]);
        if (act_ == Act::Draw) draw(c, {stroke()});
    }
    if (shape) c->PopLayer();
    else c->PopAxisAlignedClip();
    if (shape) c->DrawGeometry(shape.Get(), g_.brush(accent_), std::max(1.f, std::round(k_)), round_.Get());
    c->SetTransform(units);
}

// The frame of the area, its size, and what it can be taken by.
void Snip::outline() {
    RECT lit{};
    if (chosen_) lit = area_;
    else if (act_ == Act::Area) lit = between(from_, at());
    else if (const RECT* window = pointed()) lit = *window;
    if (lit.right <= lit.left) return;
    const Rect r = units(lit);
    const float d = c_->line();
    if (!shape_) {
        c_->edge(r.inset(-d, -d), accent_);
        c_->edge(r.inset(-2 * d, -2 * d), black(0.6f));
    }
    if (chosen_ && !shape_ && (act_ == Act::None || act_ == Act::Grip))
        for (float x : {0.f, 0.5f, 1.f}) for (float y : {0.f, 0.5f, 1.f}) {
            if ((x == 0.5f && (y == 0.5f || r.w < 40)) || (y == 0.5f && r.h < 40)) continue;
            drawTick(*c_, {r.x + r.w * x - 3.5f, r.y + r.h * y - 3.5f, 7, 7}, accent_);
        }
    if (act_ == Act::Draw || act_ == Act::Rub) return;
    const std::wstring size = textf(L"%d × %d", lit.right - lit.left, lit.bottom - lit.top);
    const float width = c_->measure(size, kSmall) + 12, left = std::clamp(r.x - d, 4.f, std::max(4.f, w_ - width - 4));
    // Above the area, or below it, or in it: wherever there is room.
    Rect tag{left, r.y - 24, width, 17};
    auto hidden = [&] { return tag.y < 4 || tag.bottom() > h_ - 4 || (tag.x < bar_.right() + 4 && tag.right() > bar_.x - 4 && tag.y < bar_.bottom() + 4 && tag.bottom() > bar_.y - 4); };
    if (hidden()) tag.y = r.bottom() + 7;
    if (hidden()) tag.x = left + 8, tag.y = r.y + 8;
    tag = c_->snap(tag);
    c_->fill(tag, gray(0x45));
    c_->fill(tag.inset(d, d), gray(0x16));
    c_->text(size, {tag.x, tag.y, tag.w, tag.h - 1}, kSmall, gray(0xDC), Align::Center);
}

// ---------------------------------------------------------------- the rows of symbols

void Snip::strip(float x, float y, float width) {
    const float d = c_->line();
    bar_ = c_->snap(Rect{x, y, width, kBar});
    spot_ = bar_.x + 5;
    c_->fill(bar_, kDark);
    c_->fill(bar_.inset(d, d), kLight);
    c_->fill(bar_.inset(2 * d, 2 * d), kGroup);
}

Rect Snip::room(float width) {
    const Rect r{spot_, bar_.y + 2, width ? width : kSign, bar_.h - 4};
    spot_ += r.w;
    return r;
}

void Snip::gap() {
    c_->fill({c_->snap(spot_ + kSpace / 2), bar_.y + 8, c_->line(), bar_.h - 16}, kRim);
    spot_ += kSpace;
}

void Snip::modes() {
    const float width = 10 + 7 * kSign + 2 * kSpace;
    strip((w_ - width) / 2, 16, width);
    static const struct { wchar_t sign; const wchar_t* words; } kinds[] = {{symbol::Area, L"Rectangle"}, {symbol::Lasso, L"Free form"}, {symbol::Windows, L"Window"}};
    for (int i = 0; i < 3; i++) {
        const Rect r = room();
        if (sign(id("snip.mode", i), r, kinds[i].sign, 16, s_.snipMode == i)) s_.snipMode = i;
        hint(r, kinds[i].words);
    }
    Rect r = room();
    if (sign(id("snip.full"), r, symbol::Whole, 16)) later([this] { choose(whole()); });
    hint(r, L"Full screen");
    gap();
    r = room();
    if (sign(id("snip.edit"), r, symbol::Write, 16, s_.snipEdit)) s_.snipEdit = !s_.snipEdit;
    hint(r, L"Draw on it afterwards");
    r = room();
    static const int waits[] = {1, 2, 3, 5, 10};
    Names names;
    for (int seconds : waits) names.push_back(spanText(seconds));
    if (const int chosen = signDrop(id("snip.delay"), r, symbol::Timer, 16, names); chosen >= 0) later([this, chosen] { host_.again(waits[chosen]); });
    hint(r, L"Delay");
    gap();
    r = room();
    if (sign(id("snip.close"), r, symbol::Close, 11)) later([this] { host_.close(); });
    hint(r, L"Close\nEsc");
}

void Snip::tools() {
    const float width = 10 + 10 * kSign + std::size(kInks) * kSwatch + 104 + 4 * kSpace;
    const Rect u = units(area_);
    // Below the piece. If there is no room, above it, and otherwise in it.
    float y = u.bottom() + 11;
    if (y + kBar > h_ - 6) y = u.y - 11 - kBar;
    if (y < 6) y = std::min(u.bottom(), h_) - 14 - kBar;
    strip(std::clamp(u.right() - width, 6.f, std::max(6.f, w_ - 6 - width)), y, width);

    static const struct { wchar_t sign; const wchar_t* words; } kinds[] = {{symbol::Pen, L"Pen"}, {symbol::Marker, L"Marker"}, {symbol::Eraser, L"Eraser"}};
    for (int i = 0; i < 3; i++) {
        const Rect r = room();
        if (sign(id("snip.tool", i), r, kinds[i].sign, 16, (int)tool_ == i)) tool_ = (Tool)i;
        hint(r, kinds[i].words);
    }
    gap();
    const bool marker = tool_ == Tool::Marker, inks = tool_ != Tool::Eraser;
    int &color = marker ? s_.markerColor : s_.penColor, &thick = marker ? s_.markerWidth : s_.penWidth;
    const float d = c_->line();
    for (int i = 0; i < (int)std::size(kInks); i++) {
        const Rect r = room(kSwatch), dot = c_->snap(Rect{r.cx() - 5, r.cy() - 5, 10, 10});
        Touch t = touch(id("snip.ink", i), r, inks);
        if (t.clicked) color = kInks[i];
        if (inks && (color == kInks[i] || t.glow > 0)) c_->edge(dot.inset(-2 * d, -2 * d), gray(0xE6, color == kInks[i] ? 1 : 0.5f * t.glow));
        c_->fill(dot, kDark.with(inks ? 1.f : 0.3f));
        c_->fill(dot.inset(d, d), shade(rgb(kInks[i]), 6).with(inks ? 1.f : 0.3f), shade(rgb(kInks[i]), -14).with(inks ? 1.f : 0.3f));
    }
    Rect r = room(104);
    slider(id("snip.width"), {r.x + 18, r.cy() - 3.5f, r.w - 34, 7}, thick, marker ? 8 : 1, marker ? 80 : 40, 1, [](int v) { return std::to_wstring(v); }, inks);
    hint(r, L"Width");
    gap();
    r = room();
    if (sign(id("snip.undo"), r, symbol::Undo, 15, false, step_ > 0)) step_--;
    hint(r, L"Undo\nCtrl+Z");
    r = room();
    if (sign(id("snip.redo"), r, symbol::Redo, 15, false, step_ + 1 < steps_.size())) step_++;
    hint(r, L"Redo\nCtrl+Y");
    gap();
    r = room();
    if (sign(id("snip.new"), r, symbol::Cut, 16)) later([this] { host_.again(0); });
    hint(r, L"New snip\nCtrl+N");
    r = room();
    if (sign(id("snip.save"), r, symbol::Save, 16)) later([this] { host_.keep(false); });
    hint(r, L"Save\nCtrl+S");
    r = room();
    if (sign(id("snip.saveas"), r, symbol::SaveAs, 16)) later([this] { host_.keep(true); });
    hint(r, L"Save as…\nCtrl+Shift+S");
    r = room();
    if (sign(id("snip.copy"), r, symbol::Copy, 16)) later([this] { host_.close(); });
    hint(r, L"Copy and close\nEnter");
    gap();
    r = room();
    if (sign(id("snip.close"), r, symbol::Close, 11)) later([this] { host_.close(); });
    hint(r, L"Close\nEsc");
}

Controls::Pointer Snip::aim() const {
    auto edge = [](int sides) {
        return sides == (kLeft | kTop) || sides == (kRight | kBottom) ? Pointer::Size : sides == (kRight | kTop) || sides == (kLeft | kBottom) ? Pointer::SizeOther : sides & (kLeft | kRight) ? Pointer::SizeWide : Pointer::SizeTall;
    };
    const POINT p = at();
    if (act_ == Act::Grip) return edge(grip_);
    if (act_ == Act::Draw || act_ == Act::Rub) return Pointer::Own;
    if (chosen_) {
        if (const int grip = gripAt(p)) return edge(grip);
        if (PtInRect(&area_, p)) return Pointer::Own;
        if (steps_.size() > 1) return Pointer::Arrow;
    }
    return s_.snipMode == Window && act_ == Act::None ? Pointer::Hand : Pointer::Cross;
}
