#include "canvas.h"

// ---------------------------------------------------------------- graphics

Graphics::Graphics(bool windows) {
    ComPtr<ID3D11DeviceContext> unused;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS;  // for a dozen threads of the driver there is not enough to do
    HRESULT hr = gentle ? E_FAIL : D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &unused);
    if (FAILED(hr)) hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device_, nullptr, &unused);
    check(hr, "graphics device");
    ComPtr<IDXGIDevice> dxgi;
    check(device_.As(&dxgi), "graphics device");
    check(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, d2d_.GetAddressOf()), "drawing");
    ComPtr<ID2D1Device> drawing;
    check(d2d_->CreateDevice(dxgi.Get(), &drawing), "drawing");
    check(drawing->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_), "drawing");
    context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context_->SetUnitMode(D2D1_UNIT_MODE_PIXELS);
    check(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), (IUnknown**)write_.GetAddressOf()), "text");
    check(write_->CreateCustomRenderingParams(1.8f, 0.5f, 0, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_GDI_CLASSIC, &sharp_), "text");
    check(write_->CreateCustomRenderingParams(1, 0, 0, DWRITE_PIXEL_GEOMETRY_FLAT, DWRITE_RENDERING_MODE_GDI_NATURAL, &soft_), "text");
    check(write_->CreateRenderingParams(&usual_), "text");  // without them Windows would look them up again for every symbol
    lettersFor(Face::Regular);
    if (!windows) return;
    ComPtr<IDXGIAdapter> adapter;
    check(dxgi->GetAdapter(&adapter), "graphics card");
    check(adapter->GetParent(IID_PPV_ARGS(&factory_)), "graphics card");
    check(DCompositionCreateDevice(dxgi.Get(), IID_PPV_ARGS(&composition_)), "window composition");
}

IDWriteTextFormat* Graphics::format(Font font) {
    auto& f = formats_[{(int)font.face, (int)std::lround(font.size * 64)}];
    if (f) return f.Get();
    check(write_->CreateTextFormat(font.face == Face::Symbols ? L"Segoe MDL2 Assets" : L"Verdana", nullptr, font.face == Face::Bold ? DWRITE_FONT_WEIGHT_BOLD : DWRITE_FONT_WEIGHT_NORMAL,
                                   DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, font.size, L"", &f), "font");
    ComPtr<IDWriteInlineObject> dots;
    write_->CreateEllipsisTrimmingSign(f.Get(), &dots);
    DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    f->SetTrimming(&trimming, dots.Get());
    return f.Get();
}

const Words& Graphics::words(const std::wstring& text, Font font, float scale) {
    sought_.text = text;
    sought_.face = (int)font.face;
    sought_.size = (int)std::lround(font.size * 1024);
    sought_.scale = (int)std::lround(scale * 1024);
    auto found = words_.find(sought_);
    if (found != words_.end()) return found->second;
    if (words_.size() > 3000) words_.clear();  // clocks and figures come here in endless variations
    Words& made = words_[sought_];
    if (font.face == Face::Tiny && font.size * scale < 7.5f && dots(text, scale, made)) return made;
    if (FAILED(write_->CreateGdiCompatibleTextLayout(text.c_str(), (UINT32)text.size(), format(font), 10'000, 0, scale, nullptr, font.face >= Face::Soft, &made.layout))) return made;
    made.layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    DWRITE_TEXT_METRICS metrics{};
    made.layout->GetMetrics(&metrics);
    made.width = metrics.width;
    made.whole = metrics.widthIncludingTrailingWhitespace;
    made.height = metrics.height;
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    made.layout->GetLineMetrics(&line, 1, &lines);
    made.baseline = line.baseline;
    return made;
}

// The smallest capitals. At this size the fonts of Windows blur, so every pixel has its place here.
bool Graphics::dots(const std::wstring& text, float scale, Words& made) {
    constexpr int kTall = 5;
    static const std::map<wchar_t, std::array<const char*, kTall>> letters = {
        {L'A', {" ## ", "#  #", "####", "#  #", "#  #"}}, {L'B', {"### ", "#  #", "### ", "#  #", "### "}}, {L'C', {" ###", "#   ", "#   ", "#   ", " ###"}},
        {L'F', {"###", "#  ", "## ", "#  ", "#  "}}, {L'G', {" ###", "#   ", "# ##", "#  #", " ###"}}, {L'H', {"#  #", "#  #", "####", "#  #", "#  #"}},
        {L'L', {"#  ", "#  ", "#  ", "#  ", "###"}}, {L'M', {"#   #", "## ##", "# # #", "#   #", "#   #"}}, {L'O', {" ## ", "#  #", "#  #", "#  #", " ## "}},
        {L'P', {"### ", "#  #", "### ", "#   ", "#   "}}, {L'R', {"### ", "#  #", "### ", "# # ", "#  #"}}, {L'S', {" ###", "#   ", " ## ", "   #", "### "}},
        {L'U', {"#  #", "#  #", "#  #", "#  #", " ## "}}, {L'V', {"#   #", "#   #", " # # ", " # # ", "  #  "}}, {L'W', {"#   #", "#   #", "# # #", "# # #", " # # "}},
        {L'Z', {"####", "   #", " ## ", "#   ", "####"}}, {L'0', {" ## ", "#  #", "#  #", "#  #", " ## "}}, {L'1', {" #", "##", " #", " #", " #"}},
        {L'%', {"##  #", "## # ", "  #  ", " # ##", "#  ##"}}, {L'.', {" ", " ", " ", " ", "#"}}, {L'\u00B0', {"##", "##", "  ", "  ", "  "}}, {L' ', {"  ", "  ", "  ", "  ", "  "}},
    };
    int width = -1;
    for (wchar_t letter : text) {
        auto found = letters.find(letter);
        if (found == letters.end()) return false;
        width += (int)strlen(found->second[0]) + 1;
    }
    std::vector<uint8_t> mask(size_t(std::max(width, 1)) * kTall);
    int x = 0;
    for (wchar_t letter : text) {
        auto& rows = letters.at(letter);
        const int wide = (int)strlen(rows[0]);
        for (int y = 0; y < kTall; y++) for (int i = 0; i < wide; i++) if (rows[y][i] == '#') mask[size_t(y) * width + x + i] = 255;
        x += wide + 1;
    }
    const D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (width < 1 || FAILED(context_->CreateBitmap({(UINT)width, kTall}, mask.data(), (UINT)width, properties, &made.dots))) return false;
    made.width = made.whole = width / scale;
    made.height = made.baseline = kTall / scale;
    return true;
}

ID2D1SolidColorBrush* Graphics::brush(Color c) {
    if (!brush_) check(context_->CreateSolidColorBrush(D2D1::ColorF(0), &brush_), "brush");
    brush_->SetColor({c.r, c.g, c.b, c.a});
    return brush_.Get();
}

ID2D1GradientStopCollection* Graphics::stops(Color a, Color b) {
    if (stops_.size() > 100) stops_.clear();  // colours that fade come here in endless variations
    auto& s = stops_[{a.r, a.g, a.b, a.a, b.r, b.g, b.b, b.a}];
    if (!s) {
        D2D1_GRADIENT_STOP list[] = {{0, {a.r, a.g, a.b, a.a}}, {1, {b.r, b.g, b.b, b.a}}};
        check(((ID2D1RenderTarget*)context_.Get())->CreateGradientStopCollection(list, 2, &s), "gradient");
    }
    return s.Get();
}

ID2D1GradientStopCollection* Graphics::rainbow() {
    if (!rainbow_) {
        const D2D1_GRADIENT_STOP list[] = {{0, D2D1::ColorF(0x37B1DA)}, {0.5f, D2D1::ColorF(0xCC46CD)}, {1, D2D1::ColorF(0xCCE335)}};
        check(((ID2D1RenderTarget*)context_.Get())->CreateGradientStopCollection(list, 3, &rainbow_), "gradient");
    }
    return rainbow_.Get();
}

ID2D1BitmapBrush1* Graphics::dots() {
    if (!dots_) {
        constexpr uint32_t a = 0x141414, b = 0x0C0C0C;
        const uint32_t pixels[] = {b, a, a, a,  b, a, b, a,  a, a, b, a,  b, a, b, a};
        auto cell = bitmap(4, 4, pixels);
        D2D1_BITMAP_BRUSH_PROPERTIES1 how{D2D1_EXTEND_MODE_WRAP, D2D1_EXTEND_MODE_WRAP, D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR};
        if (!cell) throw Failure{E_FAIL, "pattern"};
        check(context_->CreateBitmapBrush(cell.Get(), &how, nullptr, &dots_), "pattern");
    }
    return dots_.Get();
}

ComPtr<ID2D1Bitmap1> Graphics::bitmap(int width, int height, const uint32_t* pixels) {
    ComPtr<ID2D1Bitmap1> made;
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(context_->CreateBitmap({(UINT)width, (UINT)height}, pixels, UINT(width * 4), properties, &made))) return nullptr;
    return made;
}

ComPtr<ID2D1Bitmap1> Graphics::shared(IDXGISurface* surface) {
    ComPtr<ID2D1Bitmap1> made;
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
    if (FAILED(context_->CreateBitmapFromDxgiSurface(surface, properties, &made))) return nullptr;
    return made;
}

ComPtr<ID2D1Bitmap1> Graphics::target(IDXGISurface* surface) {
    ComPtr<ID2D1Bitmap1> made;
    D2D1_BITMAP_PROPERTIES1 properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                                 D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    check(context_->CreateBitmapFromDxgiSurface(surface, properties, &made), "drawing target");
    return made;
}

// ---------------------------------------------------------------- canvas

static D2D1_RECT_F area(Rect r) { return {r.x, r.y, r.right(), r.bottom()}; }

Canvas::Canvas(Graphics& graphics, float scale, POINT origin)
    : g_(graphics), c_(graphics.context()), scale_(scale), line_(std::max(1.f, std::round(scale * 0.8f)) / scale), shiftX_((float)origin.x), shiftY_((float)origin.y) {
    shift(0, 0);
}

void Canvas::fill(Rect r, Color color) { c_->FillRectangle(area(snap(r)), g_.brush(color)); }

void Canvas::fill(Rect r, Color top, Color bottom) {
    r = snap(r);
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (SUCCEEDED(c_->CreateLinearGradientBrush({{r.x, r.y}, {r.x, r.bottom()}}, g_.stops(top, bottom), &brush))) c_->FillRectangle(area(r), brush.Get());
}

void Canvas::across(Rect r, Color left, Color right) {
    r = snap(r);
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (SUCCEEDED(c_->CreateLinearGradientBrush({{r.x, r.y}, {r.right(), r.y}}, g_.stops(left, right), &brush))) c_->FillRectangle(area(r), brush.Get());
}

void Canvas::edge(Rect r, Color color, int lines) {
    r = snap(r);
    const float d = line_ * lines;
    fill({r.x, r.y, r.w, d}, color);
    fill({r.x, r.bottom() - d, r.w, d}, color);
    fill({r.x, r.y + d, d, r.h - 2 * d}, color);
    fill({r.right() - d, r.y + d, d, r.h - 2 * d}, color);
}

ComPtr<ID2D1LinearGradientBrush> Canvas::across(Rect r, const std::vector<D2D1_GRADIENT_STOP>& stops) {
    ComPtr<ID2D1GradientStopCollection> list;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (SUCCEEDED(((ID2D1RenderTarget*)c_)->CreateGradientStopCollection(stops.data(), (UINT32)stops.size(), &list))) c_->CreateLinearGradientBrush({{r.x, r.y}, {r.right(), r.y}}, list.Get(), &brush);
    return brush;
}

void Canvas::glass(Rect r, float opacity, float fade) {
    r = snap(r);
    if (opacity <= 0 || r.w <= 0) return;
    const float end = std::min(fade / r.w, 0.45f), edge = fade > 0 ? 0.f : 1.f;
    auto brush = across(r, {{0, D2D1::ColorF(0, edge)}, {end, D2D1::ColorF(0, 1.f)}, {1 - end, D2D1::ColorF(0, 1.f)}, {1, D2D1::ColorF(0, edge)}});
    if (!brush) return;
    auto row = [&](float y, float h, float dark) {
        brush->SetOpacity(std::min(1.f, dark * opacity));
        c_->FillRectangle({r.x, y, r.right(), y + h}, brush.Get());
    };
    // Darker towards the bottom. The ends and this together would need a layer of its own, so it goes row by row.
    const int rows = (int)std::lround((r.h - 2 * line_) * scale_);
    for (int i = 0; i < rows; i++) row(r.y + line_ + i * pixel(), pixel(), 0.62f + 0.44f * i / rows);
    row(r.y, line_, 1.04f);
    row(r.bottom() - line_, line_, 1.32f);
}

void Canvas::rainbow(Rect r, float opacity) {
    r = snap(r);
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (FAILED(c_->CreateLinearGradientBrush({{r.x, r.y}, {r.right(), r.y}}, g_.rainbow(), &brush))) return;
    brush->SetOpacity(opacity);
    c_->FillRectangle({r.x, r.y, r.right(), r.y + line_}, brush.Get());
    fill({r.x, r.y + line_, r.w, line_}, black(opacity));
    brush->SetOpacity(opacity * 0.53f);
    c_->FillRectangle({r.x, r.y + line_, r.right(), r.y + 2 * line_}, brush.Get());
}

void Canvas::dots(Rect r) {
    r = snap(r);
    auto brush = g_.dots();
    brush->SetTransform(D2D1::Matrix3x2F::Scale(line_, line_) * D2D1::Matrix3x2F::Translation(r.x, r.y));
    c_->FillRectangle(area(r), brush);
}

void Canvas::block(Rect r, Color color) { c_->FillRectangle(area(r), g_.brush(color)); }

void Canvas::slope(const std::vector<D2D1_POINT_2F>& points, Rect r, Color top, Color bottom) {
    if (points.size() < 2) return;
    ComPtr<ID2D1Factory> factory;
    c_->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    ComPtr<ID2D1LinearGradientBrush> brush;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
    sink->BeginFigure({points.front().x, r.bottom()}, D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(points.data(), UINT32(points.size()));
    sink->AddLine({points.back().x, r.bottom()});
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    if (SUCCEEDED(sink->Close()) && SUCCEEDED(c_->CreateLinearGradientBrush({{r.x, r.y}, {r.x, r.bottom()}}, g_.stops(top, bottom), &brush))) c_->FillGeometry(path.Get(), brush.Get());
}

void Canvas::curve(const std::vector<D2D1_POINT_2F>& points, Color color, float width) {
    if (points.size() < 2) return;
    ComPtr<ID2D1Factory> factory;
    c_->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> path;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory->CreatePathGeometry(&path)) || FAILED(path->Open(&sink))) return;
    sink->BeginFigure(points[0], D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddLines(points.data() + 1, UINT32(points.size() - 1));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    if (SUCCEEDED(sink->Close())) c_->DrawGeometry(path.Get(), g_.brush(color), width);
}

// Letters of whole pixels.
Font Canvas::fitting(Font font) const { return {std::max(6.f, std::round(font.size * scale_)) / scale_, font.face}; }

float Canvas::middle(float room, float size) const { return std::floor((std::round(room * scale_) - size * scale_) / 2 + 0.01f) / scale_; }

float Canvas::baseline(Font font, float height) {
    const Words& words = g_.words(L"0", fitting(font), scale_);
    return middle(height, words.height) + words.baseline;
}

ComPtr<IDWriteTextLayout> Canvas::layout(const std::wstring& s, float w, float h, Font font, bool wrap) {
    ComPtr<IDWriteTextLayout> made;
    font = fitting(font);
    if (FAILED(g_.write()->CreateGdiCompatibleTextLayout(s.c_str(), (UINT32)s.size(), g_.format(font), std::max(w, 0.f), std::max(h, 0.f), scale_, nullptr, FALSE, &made))) return nullptr;
    made->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
    return made;
}

float Canvas::text(const std::wstring& s, Rect r, Font font, Color color, Align align, Shadow shadow) {
    if (s.empty()) return 0;
    const Words& words = g_.words(s, fitting(font), scale_);
    if (words.dots) {
        const float left = align == Align::Left ? snap(r.x) : align == Align::Center ? snap(r.x) + middle(r.w, words.width) : snap(r.right()) - words.width, top = snap(r.y) + middle(r.h, words.height);
        auto put = [&](float dx, float dy, Color ink) {
            const D2D1_RECT_F place{left + dx, top + dy, left + dx + words.width, top + dy + words.height};
            c_->FillOpacityMask(words.dots.Get(), g_.brush(ink), &place, nullptr);
        };
        c_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);  // the only one in which it works
        if (shadow == Shadow::Below) put(line_, line_, black(0.75f * color.a));
        if (shadow == Shadow::Around) for (auto [dx, dy] : {std::pair{-line_, 0.f}, {line_, 0.f}, {0.f, -line_}, {0.f, line_}, {line_, line_}}) put(dx, dy, black(0.7f * color.a));
        put(0, 0, color);
        c_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        return words.width;
    }
    if (!words.layout) return 0;
    if (shortened && words.whole > r.w + 0.6f) shortened->push_back(s);
    ComPtr<IDWriteTextLayout> made = words.layout;
    float x = snap(r.x), y = snap(r.y), width = words.width;
    const float d = line_;
    if (width <= r.w) {
        x = align == Align::Left ? x : align == Align::Center ? x + middle(r.w, width) : snap(r.right()) - width;
        y += middle(r.h, words.height);
    } else {
        made = layout(s, r.w, r.h, font, false);
        if (!made) return 0;
        made->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        width = r.w;
    }
    if (font.face != Face::Regular) g_.lettersFor(font.face);
    if (shadow == Shadow::Below) c_->DrawTextLayout({x + d, y + d}, made.Get(), g_.brush(black(0.75f * color.a)));
    if (shadow == Shadow::Around)
        for (auto [dx, dy] : {std::pair{-d, 0.f}, {d, 0.f}, {0.f, -d}, {0.f, d}, {d, d}}) c_->DrawTextLayout({x + dx, y + dy}, made.Get(), g_.brush(black(0.7f * color.a)));
    c_->DrawTextLayout({x, y}, made.Get(), g_.brush(color));
    if (font.face != Face::Regular) g_.lettersFor(Face::Regular);
    return width;
}

float Canvas::paragraph(const std::wstring& s, Rect r, Font font, Color color, bool draw) {
    if (s.empty()) return 0;
    auto made = layout(s, r.w, 10'000, font, true);
    if (!made) return 0;
    DWRITE_TEXT_METRICS metrics{};
    made->GetMetrics(&metrics);
    if (draw) c_->DrawTextLayout({snap(r.x), snap(r.y)}, made.Get(), g_.brush(color));
    return metrics.height;
}

float Canvas::measure(const std::wstring& s, Font font) {
    return s.empty() ? 0 : g_.words(s, fitting(font), scale_).whole;
}

void Canvas::icon(wchar_t symbol, Rect r, float size, Color color) {
    text(std::wstring(1, symbol), r, {size, Face::Symbols}, color, Align::Center);
}

void Canvas::image(ID2D1Bitmap* bitmap, Rect r, float opacity) {
    if (!bitmap) return;
    r = snap(r);
    auto size = bitmap->GetPixelSize();
    float scale = std::max(r.w / size.width, r.h / size.height);
    auto place = D2D1::Matrix3x2F::Scale(scale, scale) * D2D1::Matrix3x2F::Translation(r.cx() - size.width * scale / 2, r.cy() - size.height * scale / 2);
    ComPtr<ID2D1BitmapBrush1> brush;
    D2D1_BITMAP_BRUSH_PROPERTIES1 how{D2D1_EXTEND_MODE_CLAMP, D2D1_EXTEND_MODE_CLAMP, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC};
    if (FAILED(c_->CreateBitmapBrush(bitmap, &how, nullptr, &brush))) return;
    brush->SetTransform(place);
    brush->SetOpacity(opacity);
    c_->FillRectangle(area(r), brush.Get());
}

void Canvas::push(Rect clip) { c_->PushAxisAlignedClip(area(snap(clip)), D2D1_ANTIALIAS_MODE_ALIASED); }
void Canvas::pop() { c_->PopAxisAlignedClip(); }

void Canvas::shift(float x, float y) {
    shiftX_ += std::round(x * scale_);
    shiftY_ += std::round(y * scale_);
    c_->SetTransform(D2D1::Matrix3x2F::Scale(scale_, scale_) * D2D1::Matrix3x2F::Translation(shiftX_, shiftY_));
}

void Canvas::turn(float x, float y, float size, float degrees) {
    c_->SetTransform(D2D1::Matrix3x2F::Scale(size, size, {x, y}) * D2D1::Matrix3x2F::Rotation(degrees, {x, y}) * D2D1::Matrix3x2F::Scale(scale_, scale_) * D2D1::Matrix3x2F::Translation(shiftX_, shiftY_));
}

void Canvas::veil(float opacity) {
    c_->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_ALIASED, D2D1::IdentityMatrix(), opacity), nullptr);
}

Picture paint(Graphics& graphics, int width, int height, float scale, const std::function<void(Canvas&)>& draw) {
    D3D11_TEXTURE2D_DESC desc{(UINT)width, (UINT)height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
    ComPtr<ID3D11Texture2D> texture, copy;
    check(graphics.device()->CreateTexture2D(&desc, nullptr, &texture), "picture");
    ComPtr<IDXGISurface> surface;
    check(texture.As(&surface), "picture");
    auto target = graphics.target(surface.Get());
    auto context = graphics.context();
    context->SetTarget(target.Get());
    context->BeginDraw();
    context->Clear(D2D1::ColorF(0, 0));
    {
        Canvas canvas(graphics, scale);
        draw(canvas);
    }
    HRESULT hr = context->EndDraw();
    context->SetTarget(nullptr);
    check(hr, "picture");
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    check(graphics.device()->CreateTexture2D(&desc, nullptr, &copy), "picture");
    ComPtr<ID3D11DeviceContext> card;
    graphics.device()->GetImmediateContext(&card);
    card->CopyResource(copy.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE map;
    check(card->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &map), "picture");
    Picture picture{width, height, std::vector<uint32_t>(size_t(width) * height)};
    for (int y = 0; y < height; y++) memcpy(&picture.pixels[size_t(y) * width], (const uint8_t*)map.pData + size_t(y) * map.RowPitch, size_t(width) * 4);
    card->Unmap(copy.Get(), 0);
    return picture;
}

// ---------------------------------------------------------------- windows

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x11
#endif

LRESULT CALLBACK Layer::entry(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)((CREATESTRUCTW*)l)->lpCreateParams);
    auto layer = (Layer*)GetWindowLongPtrW(window, GWLP_USERDATA);
    LRESULT result = 0;
    if (layer && layer->message && layer->message(message, w, l, result)) return result;
    switch (message) {
        case WM_NCHITTEST:
            if (layer && !layer->input_) return HTTRANSPARENT;
            break;
        case WM_MOUSEACTIVATE:
            if (layer && !layer->input_) return MA_NOACTIVATE;
            break;
        case WM_ERASEBKGND: return 1;
        case WM_CLOSE: return 0;  // only the program decides
    }
    return DefWindowProcW(window, message, w, l);
}

Layer::Layer(Graphics& graphics, bool input) : g_(graphics), input_(input) {
    static const ATOM type = [] {
        WNDCLASSEXW c{sizeof c};
        c.lpfnWndProc = entry;
        c.hInstance = GetModuleHandleW(nullptr);
        c.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        c.lpszClassName = L"Frame.Overlay.Layer";
        return RegisterClassExW(&c);
    }();
    DWORD style = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP | (input ? 0 : WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE);
    window_ = CreateWindowExW(style, MAKEINTATOM(type), L"Frame", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, GetModuleHandleW(nullptr), this);
    if (!window_) throw Failure{HRESULT_FROM_WIN32(GetLastError()), "overlay window"};
    if (!input) SetLayeredWindowAttributes(window_, 0, 255, LWA_ALPHA);
    setCaptured(false);
    check(g_.composition()->CreateTargetForHwnd(window_, TRUE, &target_), "window composition");
    check(g_.composition()->CreateVisual(&visual_), "window composition");
    check(g_.composition()->CreateEffectGroup(&effect_), "window composition");
    check(visual_->SetEffect(effect_.Get()), "window composition");
    check(target_->SetRoot(visual_.Get()), "window composition");
}

Layer::~Layer() {
    message = nullptr;
    if (pace_) CloseHandle(pace_);
    if (window_) DestroyWindow(window_);
}

void Layer::setCaptured(bool captured) {
    if (captured_ == captured) return;
    if (SetWindowDisplayAffinity(window_, captured ? WDA_NONE : WDA_EXCLUDEFROMCAPTURE)) captured_ = captured;
}

void Layer::place(const RECT& area) {
    if (EqualRect(&area, &area_)) return;
    area_ = area;
    SetWindowPos(window_, nullptr, area.left, area.top, area.right - area.left, area.bottom - area.top, SWP_NOACTIVATE | SWP_NOREDRAW | SWP_NOZORDER);
}

void Layer::raise(HWND under) { SetWindowPos(window_, under ? under : HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING); }

void Layer::draw(float scale, const std::function<void(Canvas&)>& paint) {
    int w = std::max(1L, area_.right - area_.left), h = std::max(1L, area_.bottom - area_.top);
    const UINT flags = input_ ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
    try {
        if (!chain_) {
            DXGI_SWAP_CHAIN_DESC1 desc{(UINT)w, (UINT)h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, {1, 0}, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                                       DXGI_SCALING_STRETCH, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_ALPHA_MODE_PREMULTIPLIED, flags};
            check(g_.factory()->CreateSwapChainForComposition(g_.device(), &desc, nullptr, &chain_), "overlay buffers");
            if (input_) {
                ComPtr<IDXGISwapChain2> paced;
                check(chain_.As(&paced), "overlay buffers");
                paced->SetMaximumFrameLatency(1);
                pace_ = paced->GetFrameLatencyWaitableObject();
                if (pace_) WaitForSingleObject(pace_, 100);  // the permission for this very picture
            }
            check(visual_->SetContent(chain_.Get()), "window composition");
            check(g_.composition()->Commit(), "window composition");
        } else if (w != width_ || h != height_) check(chain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, flags), "overlay buffers");
        width_ = w;
        height_ = h;
        ComPtr<IDXGISurface> surface;
        check(chain_->GetBuffer(0, IID_PPV_ARGS(&surface)), "overlay buffers");
        auto target = g_.target(surface.Get());
        auto context = g_.context();
        context->SetTarget(target.Get());
        context->BeginDraw();
        context->Clear(D2D1::ColorF(0, 0));
        {
            Canvas canvas(g_, scale);
            paint(canvas);
        }
        HRESULT hr = context->EndDraw();
        context->SetTarget(nullptr);
        check(hr, "overlay drawing");
        check(chain_->Present(0, 0), "overlay buffers");
        pictures++;
    } catch (const Failure& f) {
        logLine("overlay: %s %08lx", f.what.c_str(), f.code);
        g_.context()->SetTarget(nullptr);
        g_.lost = true;
    }
}

void Layer::show() {
    if (shown_) return;
    shown_ = true;
    if (quiet) return;
    ShowWindow(window_, input_ ? SW_SHOW : SW_SHOWNOACTIVATE);
    raise();
}

void Layer::hide() {
    if (!shown_) return;
    shown_ = false;
    if (!quiet) ShowWindow(window_, SW_HIDE);
}

void Layer::release() {
    if (shown_ || !chain_) return;
    visual_->SetContent(nullptr);
    g_.composition()->Commit();
    if (pace_) CloseHandle(pace_);
    pace_ = nullptr;
    chain_.Reset();
}

void Layer::fade(float from, float to, float seconds) {
    auto way = Motion(from).to(to, 0, seconds).play(g_.composition());
    if (way) effect_->SetOpacity(way.Get());
    else effect_->SetOpacity(to);
    g_.composition()->Commit();
}

// ---------------------------------------------------------------- what moves by itself

Motion& Motion::to(float value, double begin, double seconds, Pace pace) {
    begin = std::max(begin, end());
    if (seconds <= 0 && begin <= 0) pieces_.clear(), first_ = value;
    else pieces_.push_back({pieces_.empty() ? first_ : pieces_.back().to, value, begin, std::max(seconds, 0.001), pace});
    return *this;
}

float Motion::at(double t) const {
    float value = first_;
    for (auto& p : pieces_) {
        if (t < p.begin) break;
        const double u = std::min(1.0, (t - p.begin) / p.seconds);
        value = p.from + float((p.to - p.from) * (p.pace == Even ? u : p.pace == Gathering ? u * u * u : 1 - (1 - u) * (1 - u) * (1 - u)));
    }
    return value;
}

Motion Motion::rest(double t) const {
    Motion left(at(t));
    for (auto& p : pieces_)
        if (const double end = p.begin + p.seconds; end > t) left.to(p.to, std::max(0.0, p.begin - t), std::min(p.seconds, end - t), p.pace);
    return left;
}

Motion Motion::times(float factor, float more) const {
    Motion other(first_ * factor + more);
    for (auto& p : pieces_) other.pieces_.push_back({p.from * factor + more, p.to * factor + more, p.begin, p.seconds, p.pace});
    return other;
}

ComPtr<IDCompositionAnimation> Motion::play(IDCompositionDevice* device, Ticks since) const {
    if (pieces_.empty()) return nullptr;
    ComPtr<IDCompositionAnimation> made;
    check(device->CreateAnimation(&made), "window composition");
    if (since) {
        LARGE_INTEGER begin;
        begin.QuadPart = toQpc(since);
        check(made->SetAbsoluteBeginTime(begin), "window composition");
    }
    double done = 0;
    float value = first_;
    bool any = false;
    for (auto& p : pieces_) {
        // Every segment counts its time from its own beginning.
        if (p.begin > done || (!any && p.begin > 0)) check(made->AddCubic(done, value, 0, 0, 0), "window composition");
        const float d = p.to - p.from, t = float(p.seconds);
        check(p.pace == Even ? made->AddCubic(p.begin, p.from, d / t, 0, 0) : p.pace == Gathering ? made->AddCubic(p.begin, p.from, 0, 0, d / (t * t * t))
                             : made->AddCubic(p.begin, p.from, 3 * d / t, -3 * d / (t * t), d / (t * t * t)), "window composition");
        any = true;
        done = p.begin + p.seconds;
        value = p.to;
    }
    check(made->End(done, value), "window composition");
    return made;
}

// Something of a visual, still or moving.
template <class Set> static void give(Graphics& g, const Motion& way, Ticks since, Set set) {
    if (auto played = way.play(g.composition(), since)) check(set(played.Get()), "window composition");
    else check(set(way.at(0)), "window composition");
}

Sprite::Sprite(Graphics& graphics, IDCompositionVisual* parent) : g_(graphics) {
    check(g_.composition()->CreateVisual(&visual_), "window composition");
    check(visual_->SetBitmapInterpolationMode(DCOMPOSITION_BITMAP_INTERPOLATION_MODE_LINEAR), "window composition");
    check(parent->AddVisual(visual_.Get(), FALSE, nullptr), "window composition");  // below no sister means above all of them
}

void Sprite::draw(int w, int h, float scale, const std::function<void(Canvas&)>& paint) {
    w = std::max(w, 1), h = std::max(h, 1);
    if (!surface_ || w != width_ || h != height_) {
        surface_.Reset();
        check(g_.composition()->CreateSurface(w, h, DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_ALPHA_MODE_PREMULTIPLIED, &surface_), "overlay picture");
        check(visual_->SetContent(surface_.Get()), "window composition");
        width_ = w, height_ = h;
    }
    // Windows lends a place in a larger picture.
    ComPtr<IDXGISurface> lent;
    POINT at{};
    check(surface_->BeginDraw(nullptr, IID_PPV_ARGS(&lent), &at), "overlay picture");
    auto target = g_.target(lent.Get());
    auto context = g_.context();
    context->SetTarget(target.Get());
    context->BeginDraw();
    context->SetTransform(D2D1::IdentityMatrix());
    context->PushAxisAlignedClip({(float)at.x, (float)at.y, float(at.x + w), float(at.y + h)}, D2D1_ANTIALIAS_MODE_ALIASED);
    context->Clear(D2D1::ColorF(0, 0));
    {
        Canvas canvas(g_, scale, at);
        paint(canvas);
    }
    context->PopAxisAlignedClip();
    const HRESULT hr = context->EndDraw();
    context->SetTarget(nullptr);
    check(surface_->EndDraw(), "overlay picture");
    check(hr, "overlay drawing");
    Layer::pictures++;
}

void Sprite::move(const Motion& x, const Motion& y, Ticks since) {
    give(g_, x, since, [&](auto v) { return visual_->SetOffsetX(v); });
    give(g_, y, since, [&](auto v) { return visual_->SetOffsetY(v); });
}

void Sprite::cut(const Motion& left, const Motion& top, const Motion& right, const Motion& bottom) {
    if (!clip_) {
        check(g_.composition()->CreateRectangleClip(&clip_), "window composition");
        check(visual_->SetClip(clip_.Get()), "window composition");
    }
    give(g_, left, 0, [&](auto v) { return clip_->SetLeft(v); });
    give(g_, top, 0, [&](auto v) { return clip_->SetTop(v); });
    give(g_, right, 0, [&](auto v) { return clip_->SetRight(v); });
    give(g_, bottom, 0, [&](auto v) { return clip_->SetBottom(v); });
}

void Sprite::turn(const Motion& degrees, float x, float y) {
    if (!turn_) {
        check(g_.composition()->CreateRotateTransform(&turn_), "window composition");
        check(visual_->SetTransform(turn_.Get()), "window composition");
    }
    check(turn_->SetCenterX(x), "window composition");
    check(turn_->SetCenterY(y), "window composition");
    give(g_, degrees, 0, [&](auto v) { return turn_->SetAngle(v); });
}

void Sprite::fade(const Motion& opacity) {
    if (!effect_) {
        check(g_.composition()->CreateEffectGroup(&effect_), "window composition");
        check(visual_->SetEffect(effect_.Get()), "window composition");
    }
    give(g_, opacity, 0, [&](auto v) { return effect_->SetOpacity(v); });
}
