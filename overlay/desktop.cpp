#include "desktop.h"

namespace {

struct Found {
    ComPtr<IDXGIAdapter1> adapter;
    ComPtr<IDXGIOutput1> output;
    DXGI_OUTPUT_DESC desc{};
};

std::vector<Found> outputs() {
    std::vector<Found> list;
    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return list;
    ComPtr<IDXGIAdapter1> adapter;
    for (UINT a = 0; factory->EnumAdapters1(a, &adapter) == S_OK; a++, adapter.Reset()) {
        ComPtr<IDXGIOutput> output;
        for (UINT o = 0; adapter->EnumOutputs(o, &output) == S_OK; o++, output.Reset()) {
            Found f;
            f.adapter = adapter;
            if (SUCCEEDED(output.As(&f.output)) && SUCCEEDED(output->GetDesc(&f.desc)) && f.desc.AttachedToDesktop) list.push_back(std::move(f));
        }
    }
    return list;
}

// How a monitor hangs on its card. There are several ways if others show the same picture.
std::vector<DISPLAYCONFIG_PATH_INFO> pathsOf(const wchar_t* device) {
    UINT32 paths = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &paths, &modes)) return {};
    std::vector<DISPLAYCONFIG_PATH_INFO> list(paths);
    std::vector<DISPLAYCONFIG_MODE_INFO> mode(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &paths, list.data(), &modes, mode.data(), nullptr)) return {};
    list.resize(paths);
    std::erase_if(list, [&](const DISPLAYCONFIG_PATH_INFO& path) {
        DISPLAYCONFIG_SOURCE_DEVICE_NAME name{};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof name, path.sourceInfo.adapterId, path.sourceInfo.id};
        return DisplayConfigGetDeviceInfo(&name.header) || wcscmp(name.viewGdiDeviceName, device);
    });
    return list;
}

double refreshOf(const wchar_t* device) {
    // The exact rate, for example 143.97 Hz. The older call below rounds it.
    for (auto& path : pathsOf(device))
        if (auto& rate = path.targetInfo.refreshRate; rate.Numerator && rate.Denominator) return double(rate.Numerator) / rate.Denominator;
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    if (EnumDisplaySettingsW(device, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) return mode.dmDisplayFrequency;
    return 60;
}

float whiteLevel(const wchar_t* device) {
    for (auto& path : pathsOf(device)) {
        DISPLAYCONFIG_SDR_WHITE_LEVEL level{};
        level.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL, sizeof level, path.targetInfo.adapterId, path.targetInfo.id};
        if (!DisplayConfigGetDeviceInfo(&level.header) && level.SDRWhiteLevel) return level.SDRWhiteLevel / 1000.0f;
    }
    return 2.5f;
}

}  // namespace

std::vector<MonitorInfo> listMonitors() {
    std::vector<MonitorInfo> list;
    for (auto& f : outputs()) {
        MonitorInfo m;
        m.handle = f.desc.Monitor;
        m.area = f.desc.DesktopCoordinates;
        m.refresh = refreshOf(f.desc.DeviceName);
        m.primary = !m.area.left && !m.area.top;
        DISPLAY_DEVICEW device{sizeof device};
        m.name = EnumDisplayDevicesW(f.desc.DeviceName, 0, &device, 0) && *device.DeviceString ? device.DeviceString : f.desc.DeviceName;
        list.push_back(std::move(m));
    }
    return list;
}

std::wstring deviceOf(HMONITOR monitor) {
    MONITORINFOEXW info{};
    info.cbSize = sizeof info;
    return GetMonitorInfoW(monitor, &info) ? info.szDevice : L"";
}

HMONITOR monitorOf(const std::wstring& device) {
    DEVMODEW mode{};
    mode.dmSize = sizeof mode;
    if (!EnumDisplaySettingsW(device.c_str(), ENUM_CURRENT_SETTINGS, &mode)) return nullptr;
    return MonitorFromPoint({mode.dmPosition.x, mode.dmPosition.y}, MONITOR_DEFAULTTONULL);
}

std::wstring modelOf(const std::wstring& device) {
    for (auto& path : pathsOf(device.c_str())) {
        DISPLAYCONFIG_TARGET_DEVICE_NAME name{};
        name.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof name, path.targetInfo.adapterId, path.targetInfo.id};
        if (!DisplayConfigGetDeviceInfo(&name.header) && *name.monitorFriendlyDeviceName) return name.monitorFriendlyDeviceName;
    }
    return {};
}

void raiseGpuPriority() {
    static bool done = false;
    if (done) return;
    done = true;
    // High is enough here. The next step up can freeze some drivers under hardware scheduling.
    constexpr int kHigh = 4;  // D3DKMT_SCHEDULINGPRIORITYCLASS_HIGH
    auto set = (LONG(APIENTRY*)(HANDLE, int))GetProcAddress(GetModuleHandleW(L"gdi32.dll"), "D3DKMTSetProcessSchedulingPriorityClass");
    LONG status = set ? set(GetCurrentProcess(), kHigh) : -1;
    logLine("graphics priority: %s", status ? "normal (no administrator rights)" : "high");
}

Desktop::Desktop(HMONITOR monitor) : monitor_(monitor) {
    locate();
    if (!output_) throw Failure{DXGI_ERROR_NOT_FOUND, "the monitor is not connected"};
    DXGI_ADAPTER_DESC1 desc;
    adapter_->GetDesc1(&desc);
    nvidia_ = desc.VendorId == 0x10DE && !foreign;
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    // The driver would start a dozen threads to share the work. There is so little of it here that they only cost time.
    check(D3D11CreateDevice(adapter_.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, &level, 1, D3D11_SDK_VERSION, &device_, nullptr, &context_),
          "graphics device");
    ComPtr<ID3D11Multithread> safe;
    if (SUCCEEDED(context_.As(&safe))) safe->SetMultithreadProtected(TRUE);
    raiseGpuPriority();
    ComPtr<IDXGIDevice> priority;
    if (SUCCEEDED(device_.As(&priority))) priority->SetGPUThreadPriority(7);
}

void Desktop::locate() {
    for (auto& f : outputs())
        if (f.desc.Monitor == monitor_) {
            // A resolution change invalidates the old output object, not the device.
            adapter_ = f.adapter;
            output_ = f.output;
            area_ = f.desc.DesktopCoordinates;
            refresh_ = refreshOf(f.desc.DeviceName);
            return;
        }
    output_.Reset();
}

bool Desktop::open() {
    if (duplication_) return true;
    locate();
    if (!output_) {
        problem_ = DXGI_ERROR_NOT_FOUND;
        return false;
    }
    DXGI_OUTPUT_DESC desc;
    output_->GetDesc(&desc);
    ComPtr<IDXGIOutput6> modern;
    DXGI_OUTPUT_DESC1 color{};
    bool hdr = SUCCEEDED(output_.As(&modern)) && SUCCEEDED(modern->GetDesc1(&color)) && color.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020;
    problem_ = E_FAIL;
    if (hdr) {
        const DXGI_FORMAT formats[] = {DXGI_FORMAT_R16G16B16A16_FLOAT, DXGI_FORMAT_B8G8R8A8_UNORM};
        problem_ = modern->DuplicateOutput1(device_.Get(), 0, 2, formats, &duplication_);
    }
    if (FAILED(problem_)) problem_ = output_->DuplicateOutput(device_.Get(), &duplication_);
    if (FAILED(problem_)) {
        duplication_.Reset();
        return false;
    }
    source_.white = hdr ? whiteLevel(desc.DeviceName) : 1;
    fresh_ = true;
    return true;
}

void Desktop::close() {
    release();
    view_.Reset();
    texture_.Reset();
    duplication_.Reset();
}

void Desktop::release() {
    held_.Reset();
    if (duplication_ && holding_) duplication_->ReleaseFrame();
    holding_ = false;
}

void Desktop::skip() {
    fresh_ = false;
    release();
}

ScreenNews Desktop::news(const Arrival& arrival) {
    ScreenNews result{0, refresh_, area_};
    if (!arrival.image) return result;
    result.image = arrival.time;
    if (!news_.TotalMetadataBufferSize) return result;
    changes_.resize(news_.TotalMetadataBufferSize);
    UINT bytes = 0;
    // Whatever is moved, by scrolling for example, counts as a change of everything.
    if (FAILED(duplication_->GetFrameMoveRects((UINT)changes_.size(), (DXGI_OUTDUPL_MOVE_RECT*)changes_.data(), &bytes)) || bytes) return result;
    if (FAILED(duplication_->GetFrameDirtyRects((UINT)changes_.size(), (RECT*)changes_.data(), &bytes)) || !bytes) return result;
    result.changed = {};
    for (UINT i = 0; i < bytes / sizeof(RECT); i++) UnionRect(&result.changed, &result.changed, (const RECT*)changes_.data() + i);
    OffsetRect(&result.changed, area_.left, area_.top);
    return result;
}

Desktop::Arrival Desktop::wait(DWORD ms) {
    Arrival result;
    HRESULT hr = duplication_->AcquireNextFrame(ms, &news_, &held_);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return result;
    if (FAILED(hr)) {
        problem_ = hr;
        close();
        result.lost = true;
        return result;
    }
    holding_ = true;
    // Right after opening Windows may tell of the pointer first, with a picture that is still black. The whole desktop
    // follows some ten milliseconds later, even if nothing has changed on it.
    result.image = news_.LastPresentTime.QuadPart != 0;
    result.pointer = !result.image;
    result.time = result.image ? fromQpc(news_.LastPresentTime.QuadPart) : now();
    return result;
}

void Desktop::accept() {
    if (!holding_) return;
    ComPtr<ID3D11Texture2D> texture;
    if (held_ && SUCCEEDED(held_.As(&texture)) && texture != texture_) {
        D3D11_TEXTURE2D_DESC desc;
        texture->GetDesc(&desc);
        DXGI_OUTDUPL_DESC mode;
        duplication_->GetDesc(&mode);
        view_.Reset();
        check(device_->CreateShaderResourceView(texture.Get(), nullptr, &view_), "view of the screen");
        texture_ = texture;
        source_.width = desc.Width;
        source_.height = desc.Height;
        source_.format = desc.Format;
        source_.rotation = mode.Rotation;
    }
    if (texture && news_.LastPresentTime.QuadPart) fresh_ = false;
    if (news_.LastMouseUpdateTime.QuadPart) {
        const bool visible = news_.PointerPosition.Visible;
        const POINT at = news_.PointerPosition.Position;
        if (visible != pointerVisible_ || (visible && (at.x != pointerAt_.x || at.y != pointerAt_.y))) pointerChanges_++;
        pointerVisible_ = visible;
        pointerAt_ = at;
    }
    if (news_.PointerShapeBufferSize) {
        Bytes data(news_.PointerShapeBufferSize);
        UINT needed = 0;
        DXGI_OUTDUPL_POINTER_SHAPE_INFO info;
        if (SUCCEEDED(duplication_->GetFramePointerShape((UINT)data.size(), data.data(), &needed, &info))) {
            shape_ = decodePointer(info, data.data());
            shapeVersion_++;
            if (pointerVisible_) pointerChanges_++;
        }
    }
}
