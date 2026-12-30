#include "card.h"
#include <winternl.h>
#include <d3dkmthk.h>

namespace {

// Raises this process on the card. Windows allows it only to administrators; without the right nothing changes.
void raiseProcess() {
    static std::atomic<bool> done = false;
    if (done.exchange(true)) return;
    // High is enough here. The next step up can freeze some drivers under hardware scheduling.
    const LONG status = D3DKMTSetProcessSchedulingPriorityClass(GetCurrentProcess(), D3DKMT_SCHEDULINGPRIORITYCLASS_HIGH);
    logLine("graphics priority: %s", status ? "normal (no administrator rights)" : "high");
}

// Since 2020 the card itself can decide whose turn it is, if the user wants it so.
bool schedulesItself(IDXGIAdapter* adapter) {
    DXGI_ADAPTER_DESC desc;
    if (FAILED(adapter->GetDesc(&desc))) return true;
    D3DKMT_OPENADAPTERFROMLUID open{desc.AdapterLuid};
    if (D3DKMTOpenAdapterFromLuid(&open)) return true;
    D3DKMT_WDDM_2_7_CAPS able{};
    D3DKMT_QUERYADAPTERINFO question{open.hAdapter, KMTQAITYPE_WDDM_2_7_CAPS, &able, sizeof able};
    const bool answered = !D3DKMTQueryAdapterInfo(&question);  // an older Windows does not know what this is about
    D3DKMT_CLOSEADAPTER close{open.hAdapter};
    D3DKMTCloseAdapter(&close);
    return answered && able.HwSchEnabled;
}

// Every device has a level. Windows gives the program in front 15 and draws the desktop with more. "High" for the whole
// process comes to less than 15 whatever a device adds to it, so its work had to wait for the gaps that a game leaves, and
// a game that needs all of the card leaves hardly any.
// Where the card decides itself, such levels have frozen the encoder with some drivers.
void raise(ID3D11Device* device, IDXGIAdapter* adapter) {
    constexpr INT kBeforeGames = D3DKMT_SETCONTEXTSCHEDULINGPRIORITY_ABSOLUTE | 16;
    ComPtr<IDXGIDevice> own;
    if (FAILED(device->QueryInterface(IID_PPV_ARGS(&own)))) return;
    const bool before = !schedulesItself(adapter) && SUCCEEDED(own->SetGPUThreadPriority(kBeforeGames));
    if (!before) own->SetGPUThreadPriority(7);
    static std::atomic<int> told = -1;
    if (told.exchange(before) != (int)before) logLine("on the graphics card this program goes %s the game in front", before ? "before" : "after");
}

}  // namespace

ComPtr<ID3D11Device> makeDevice(IDXGIAdapter* adapter, ComPtr<ID3D11DeviceContext>& context) {
    raiseProcess();
    const D3D_FEATURE_LEVEL level = D3D_FEATURE_LEVEL_11_0;
    ComPtr<ID3D11Device> device;
    // The driver would start a dozen threads to share the work. There is so little of it here that they only cost time.
    check(D3D11CreateDevice(adapter, D3D_DRIVER_TYPE_UNKNOWN, nullptr, D3D11_CREATE_DEVICE_PREVENT_INTERNAL_THREADING_OPTIMIZATIONS, &level, 1, D3D11_SDK_VERSION, &device, nullptr, &context),
          "graphics device");
    ComPtr<ID3D11Multithread> safe;
    if (SUCCEEDED(context.As(&safe))) safe->SetMultithreadProtected(TRUE);
    raise(device.Get(), adapter);
    return device;
}
