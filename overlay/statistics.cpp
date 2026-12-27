// The statistics as a picture: what they say, how it is arranged, and the graph.
#include "statistics.h"

namespace {

// `widest` is as long as the value may get. It takes this room from the start, so that nothing moves when a digit is added.
struct Cell { std::wstring value; const wchar_t *unit, *widest; };
struct Group { const wchar_t* label; std::vector<Cell> cells; };

std::vector<Group> groups(const Readings& r, const Settings& s) {
    auto whole = [](double v) { return std::to_wstring(std::lround(v)); };
    auto one = [](double v) { return textf(L"%.1f", v); };
    auto known = [](double v, const std::wstring& text) { return v > 0.05 ? text : std::wstring(L"–"); };
    std::vector<Group> list;
    auto hardware = [&] {
        if (r.card && s.card) {
            Group gpu{L"GPU", {}};
            if (s.gpu) gpu.cells.push_back({whole(r.gpuLoad), L"%", L"000"});
            if (s.gpuTemperature) gpu.cells.push_back({whole(r.gpuTemperature), L"°C", L"00"});
            if (s.gpuClock) gpu.cells.push_back({whole(r.gpuClock), L"MHz", L"0000"});
            if (s.gpuPower) gpu.cells.push_back({whole(r.gpuPower), L"W", L"000"});
            if (s.gpuVoltage && r.view) gpu.cells.push_back({known(r.gpuVoltage, whole(r.gpuVoltage)), L"mV", L"0000"});
            if (s.gpuFan && r.fan) gpu.cells.push_back({whole(r.gpuFan), L"RPM", L"0000"});
            list.push_back(gpu);
            if (s.vram) list.push_back({L"VRAM", {{one(r.vram), L"GiB", L"00.0"}}});
        }
        if (s.processor) {
            Group cpu{L"CPU", {}};
            if (s.cpu) cpu.cells.push_back({whole(r.cpuLoad), L"%", L"000"});
            if (s.cpuTemperature && r.view) cpu.cells.push_back({known(r.cpuTemperature, whole(r.cpuTemperature)), L"°C", L"00"});
            if (s.cpuClock && r.clock) cpu.cells.push_back({known(r.cpuClock, whole(r.cpuClock)), L"MHz", L"0000"});
            if (s.cpuPower && r.view) cpu.cells.push_back({known(r.cpuPower, whole(r.cpuPower)), L"W", L"000"});
            list.push_back(cpu);
        }
        if (s.ram) list.push_back({L"RAM", {{one(r.ram), L"GiB", L"00.0"}}});
    };
    if (!s.statsFramesFirst) hardware();
    if (s.frames) {
        Group fps{L"FPS", {{known(r.fps, whole(r.fps)), L"", L"000"}}}, low{L"LOW", {}};
        if (s.frameTime) fps.cells.push_back({known(r.frameTime, one(r.frameTime)), L"ms", L"00.0"});
        if (s.lows) low.cells.push_back({known(r.low1, whole(r.low1)), L"1%", L"000"});
        if (s.lows01) low.cells.push_back({known(r.low01, whole(r.low01)), L"0.1%", L"000"});
        list.push_back(fps);
        list.push_back(low);
    }
    if (s.statsFramesFirst) hardware();
    std::erase_if(list, [](auto& g) { return g.cells.empty(); });
    return list;
}

bool single(const Settings& s) { return s.statsLayout == Settings::Line || s.statsLayout == Settings::Bar; }

// Everything in one line, in the manner of a watermark: the name, the figures in colour with their names in
// small letters behind them, the time. In a strip of its own or along the whole edge of the screen.
Statistics arrangeLine(Canvas& c, const Readings& r, const std::vector<Group>& list, const Settings& s, Size room, float k, Rooms* rooms, Ticks at) {
    const bool bar = s.statsLayout == Settings::Bar;
    const Font plain{8.5f * k, Face::Soft}, tiny{6.5f * k, Face::Tiny};
    const Color accent = rgb(s.color), white = gray(0xCD), quiet = gray(0xA8);
    const float d = c.line(), h = c.snap(18 * k), pad = 12.5f * k, apart = 12.5f * k, close = 8 * k;
    const float lower = c.baseline(plain, h) - c.baseline(tiny, h);  // both kinds of letters stand on the same line
    Statistics made;
    made.k = k;
    float x = 0;
    auto put = [&](const std::wstring& text, Font font, Color color, float y = 0) {
        const float w = c.measure(text, font);
        made.words.push_back({text, {x, y, w + 4, h}, font, color});
        return w;
    };
    auto graph = [&] {
        made.graph = {x, 2 * d, std::round(100 * k * s.graphSize / 100), h - 4 * d};
        x += made.graph.w + apart;
    };
    if (s.statsName) x += put(L"fra", plain, white), x += put(L"me", plain, accent) + apart;
    if (s.frames && s.graph && s.graphFirst) graph();
    size_t figure = 0;
    for (auto& g : list) {
        for (size_t i = 0; i < g.cells.size(); i++) {
            const Cell& cell = g.cells[i];
            const std::wstring unit = cell.unit, label = g.label;
            const bool share = unit == L"%";
            const std::wstring value = share ? cell.value + unit : cell.value;
            std::wstring name = share ? L"" : unit == L"GiB" ? L"GB" : unit;
            if (!i || label == L"LOW") name += (name.empty() ? L"" : L" ") + label;
            for (auto& letter : name) letter = (wchar_t)towupper(letter);
            x += put(value, plain, accent) + 3 * k;
            x += put(name, tiny, quiet, lower) + (i + 1 < g.cells.size() ? close : apart);
            const size_t letters = rooms ? rooms->letters(figure++, value.size(), at) : value.size();
            x += c.measure(std::wstring(letters - value.size(), L'0'), plain);
        }
    }
    if (s.frames && s.graph && !s.graphFirst) graph();
    if (s.statsTime && r.time >= 0) x += put(textf(L"%02d:%02d:%02d", r.time / 3600, r.time / 60 % 60, r.time % 60), plain, white) + apart;
    x -= apart;
    const float from = bar ? pad + std::max(0.f, room.w - 2 * pad - x) * s.statsX / 10000 : pad;
    for (auto& word : made.words) word.place.x += from;
    if (made.graph.w > 0) made.graph.x += from;
    made.held = {from - pad, 0, x + 2 * pad, h};
    made.size = {bar ? room.w : std::ceil(x + 2 * pad), h};
    return made;
}

Statistics arrange(Canvas& c, const Readings& r, const std::vector<Group>& list, const Settings& s, Size room, float k) {
    const float height = 19 * k, pad = 9 * k, d = c.line(), between = 8 * k;
    const Font big{14 * k, Face::Bold}, tiny{9 * k};
    const Color accent = rgb(s.color), quiet = gray(0xB4);
    const bool curve = s.frames && s.graph;
    const float top = 2 * d;  // below the frame
    Statistics made;
    made.k = k;
    auto put = [&](const std::wstring& text, Rect place, Font font, Color color) { if (!text.empty()) made.words.push_back({text, place, font, color}); };
    auto label = [&](const wchar_t* text, float x, float y) { put(text, {x, y, 200 * k, height}, big, accent); };
    auto wide = [&](const Cell& cell) { return c.measure(cell.unit, tiny) + 3 * k; };
    auto need = [&](const Cell& cell) { return std::max(c.measure(cell.widest, big), c.measure(cell.value, big)) + wide(cell); };
    auto beginAt = [&](const Cell& cell, float left, float y) {
        const float value = c.measure(cell.value, big);
        put(cell.value, {left, y, value + 4, height}, big, gray(0xF0));
        put(cell.unit, {left + value + 3 * k, y + 1.5f * k, wide(cell) + 4, height}, tiny, quiet);
    };
    auto endAt = [&](const Cell& cell, float right, float y) { beginAt(cell, right - wide(cell) - c.measure(cell.value, big), y); };

    if (s.statsLayout == Settings::Vertical) {
        size_t columns = 1;
        for (auto& g : list) columns = std::max(columns, g.cells.size());
        if (s.statsPerLine) columns = std::min(columns, size_t(s.statsPerLine));
        float name = 48 * k, column = 74 * k;
        for (auto& g : list) {
            name = std::max(name, c.measure(g.label, big) + 2 * k);
            for (auto& cell : g.cells) column = std::max(column, need(cell) + 6 * k);
        }
        const float w = std::ceil(name + columns * column + 2 * pad);
        float y = top + 4 * k;
        auto graph = [&] {
            const float caption = 15 * k, tall = std::round(46 * k * s.graphSize / 100);
            const std::wstring title = L"Frametime", range = r.longest > 0 ? textf(L"%.1f – %.1f ms", r.shortest, r.longest) : std::wstring();
            const float left = c.measure(title, tiny), right = c.measure(range, tiny);
            if (s.graphFirst) y -= 2 * k;
            if (left + right + 6 * k < w - 2 * pad) put(title, {pad, y, w, caption}, tiny, quiet);
            put(range, {w - pad - right, y, right + 4, caption}, tiny, quiet);
            made.graph = {pad, y + caption, w - 2 * pad, tall};
            y += caption + tall + (s.graphFirst ? 5 : 2) * k;
        };
        if (curve && s.graphFirst) graph();
        for (auto& g : list) {
            for (size_t i = 0; i < g.cells.size(); i += columns, y += height) {
                if (!i) label(g.label, pad, y);
                for (size_t j = i; j < std::min(i + columns, g.cells.size()); j++) endAt(g.cells[j], pad + name + column * (j - i + 1), y);
            }
        }
        if (curve && !s.graphFirst) graph();
        made.size = {w, std::ceil(y + 10 * k - top)};
        made.held = {0, 0, made.size.w, made.size.h};
        return made;
    }

    float x = pad + 2 * k, bottom = 0;
    const float y = top + 4 * k, graph = std::round(150 * k * s.graphSize / 100), gap = 10 * k;
    if (curve && s.graphFirst) made.graph = {x - 2 * k, y, graph, 0}, x += graph + gap;
    for (auto& g : list) {
        if (&g != &list[0]) made.rules.push_back(x), x += gap;
        const size_t columns = std::max<size_t>(1, s.statsPerLine ? std::min(size_t(s.statsPerLine), g.cells.size()) : g.cells.size());
        std::vector<float> widths(columns, 0.f);
        for (size_t i = 0; i < g.cells.size(); i++) widths[i % columns] = std::max(widths[i % columns], need(g.cells[i]));
        label(g.label, x, y);
        float left = x;
        for (size_t j = 0; j < columns; left += widths[j++] + between)
            for (size_t i = j; i < g.cells.size(); i += columns) beginAt(g.cells[i], left, y + height * (1 + float(i / columns)));
        bottom = std::max(bottom, y + height * (1 + float((g.cells.size() - 1) / columns + 1)));
        x = std::max(left - between, x + c.measure(g.label, big)) + gap;
    }
    if (curve && !s.graphFirst) made.graph = {x, y, graph, 0}, x += graph + gap;
    if (curve) made.graph.h = bottom - y, bottom += 3 * k;
    made.size = {std::ceil(x - gap + pad + (curve && !s.graphFirst ? 0 : 2 * k)), std::ceil(bottom + 9 * k - top)};
    made.held = {0, 0, made.size.w, made.size.h};
    return made;
}

}  // namespace

size_t Rooms::letters(size_t figure, size_t needed, Ticks at) {
    if (figure >= list_.size()) list_.resize(figure + 1);
    Room& room = list_[figure];
    room.needed = std::max(room.needed, needed);
    if (needed >= room.letters) room = {needed, 0, at};
    else if (at - room.since > 4 * kSecond) room = {room.needed, 0, at};  // the longest since it was last as long as its room
    return room.letters;
}

Statistics arrangeStatistics(Canvas& c, const Readings& r, const Settings& s, Size room, Rooms* rooms, Ticks at) {
    const auto list = groups(r, s);
    if (list.empty()) return {};
    float k = s.statsScale / 100.f;
    for (int i = 0;; i++) {
        Statistics made = single(s) ? arrangeLine(c, r, list, s, room, k, rooms, at) : arrange(c, r, list, s, room, k);
        const float over = std::max(made.held.w / room.w, made.size.h / room.h);
        if (over <= 1 || i == 6) return made;
        k *= 0.99f / over;
    }
}

void drawStatistics(Canvas& c, const Statistics& what, const Settings& s) {
    const float opacity = s.statsBack / 100.f, d = c.line();
    const Rect all{0, 0, what.size.w, what.size.h};
    if (single(s)) return c.glass(all, s.statsGlass / 100.f, s.statsLayout == Settings::Line ? 28 * what.k : 0);
    drawBox(c, all, opacity, false);
    for (float x : what.rules) c.fill({x, 2 * d + 6 * what.k, d, all.h - 4 * d - 12 * what.k}, gray(0x48, std::min(1.f, opacity * 1.5f)));
    if (what.graph.w > 0) {
        c.fill(what.graph, gray(0x0C, 0.55f * opacity));
        c.edge(what.graph, gray(0x32, opacity));
    }
}

void writeStatistics(Canvas& c, const Statistics& what, const Settings& s) {
    const Shadow shadow = (single(s) ? s.statsGlass < 30 : s.statsBack < 50) ? Shadow::Around : Shadow::Below;  // the game behind it may have any colour
    for (auto& word : what.words) c.text(word.text, word.place, word.font, word.color, Align::Left, shadow);
}

Rect graphInside(Canvas& c, const Statistics& what) { return c.snap(what.graph.inset(2 * c.line(), std::min(3 * what.k, what.graph.h * 0.12f))); }

// ---------------------------------------------------------------- the graph

float curveTop(const std::vector<Shot>& shots, Ticks from, Ticks to) {
    double sum = 0;
    int n = 0;
    for (auto& shot : shots) if (shot.at >= from && shot.at <= to) sum += shot.ms, n++;
    return n ? std::clamp(float(sum / n * 3), 9.f, 150.f) : 0;
}

void drawCurve(Canvas& c, Rect r, const std::vector<Shot>& shots, Ticks begin, float speed, float top, const Settings& s, float k) {
    if (shots.empty() || top <= 0) return;
    const Color accent = rgb(s.color);
    const float thick = std::max(1.2f * k, c.line());
    auto x = [&](Ticks at) { return r.x + float(double(at - begin) / kSecond * speed); };
    auto tall = [&](float ms) { return (r.h - thick) * std::min(1.f, ms / top); };
    // Everything is sorted into steps of the same length that keep their place in time, so that nothing flickers when the picture is drawn anew.
    if (s.graphStyle == Settings::Bars) {
        const float bar = std::max(3 * k, 2 * c.line()), step = bar + c.line();
        const Ticks length = std::max<Ticks>(1, Ticks(step / speed * kSecond));
        for (size_t i = 0; i < shots.size();) {
            const Ticks n = shots[i].at / length;
            float most = 0;
            for (; i < shots.size() && shots[i].at / length == n; i++) most = std::max(most, shots[i].ms);
            const float h = tall(most) + thick;
            c.block({x(n * length), r.bottom() - h, bar, h}, accent);
        }
        return;
    }
    // Of the pictures that fall into the same step, only the shortest and the longest can be seen.
    const Ticks length = std::max<Ticks>(1, Ticks(c.pixel() / speed * kSecond));
    auto middle = [&](size_t i) { return shots[i].at - Ticks(shots[i].ms * kMs / 2); };
    std::vector<D2D1_POINT_2F> points;
    auto add = [&](size_t i) { points.push_back({x(middle(i)), r.bottom() - thick / 2 - tall(shots[i].ms)}); };
    for (size_t i = 0; i < shots.size();) {
        const Ticks n = middle(i) / length;
        size_t low = i, high = i;
        for (; i < shots.size() && middle(i) / length == n; i++) {
            if (shots[i].ms < shots[low].ms) low = i;
            if (shots[i].ms > shots[high].ms) high = i;
        }
        add(std::min(low, high));
        if (low != high) add(std::max(low, high));
    }
    if (s.graphStyle == Settings::Area) c.slope(points, r, accent.with(0.55f), accent.with(0.08f));
    c.curve(points, accent, thick);
}

// ---------------------------------------------------------------- smooth figures

void approach(Readings& shown, const Readings& measured, double seconds) {
    // Every figure, the smallest step in which it is written, and whether a nought means that nobody knows it.
    static constexpr struct { double Readings::*value; double step; bool unknown; } figures[] = {
        {&Readings::gpuLoad, 1, false}, {&Readings::gpuTemperature, 1, true}, {&Readings::gpuClock, 1, true}, {&Readings::gpuPower, 1, true}, {&Readings::gpuFan, 1, false}, {&Readings::vram, 0.1, true},
        {&Readings::cpuLoad, 1, false}, {&Readings::cpuTemperature, 1, true}, {&Readings::cpuClock, 1, true}, {&Readings::cpuPower, 1, true}, {&Readings::gpuVoltage, 1, true}, {&Readings::ram, 0.1, true},
        {&Readings::fps, 1, true}, {&Readings::low1, 1, true}, {&Readings::low01, 1, true}, {&Readings::frameTime, 0.1, true}};
    const Readings before = std::exchange(shown, measured);
    if (!before.known || seconds > 1) return;
    const double part = 1 - std::exp(-seconds / 0.12);
    for (auto [value, step, unknown] : figures) {
        const double from = before.*value, to = measured.*value, left = to - from;
        if (unknown && (from <= 0 || to <= 0)) continue;
        // What goes to and fro by less than a digit stays where it is.
        if (std::fabs(left) < 0.65 * step) shown.*value = from;
        else if (std::fabs(left) > 1.2 * step) shown.*value = from + left * part;
    }
}
