#pragma once
#include "convert.h"

struct MonitorInfo {
    HMONITOR handle = nullptr;
    std::wstring name;
    RECT area{};
    double refresh = 60;
    bool primary = false;
};
std::vector<MonitorInfo> listMonitors();

// Windows calls a monitor \\.\DISPLAY1. That stays when its handle changes.
std::wstring deviceOf(HMONITOR monitor);
HMONITOR monitorOf(const std::wstring& device);    // null if it is gone
std::wstring modelOf(const std::wstring& device);  // what it calls itself, such as LG ULTRAGEAR

// The image of one monitor through desktop duplication. Nothing is put into any other process.
class Desktop {
public:
    explicit Desktop(HMONITOR monitor);
    ID3D11Device* device() const { return device_.Get(); }
    ID3D11DeviceContext* context() const { return context_.Get(); }
    int seenWidth() const { return area_.right - area_.left; }
    int seenHeight() const { return area_.bottom - area_.top; }
    double refresh() const { return refresh_; }
    bool nvidia() const { return nvidia_; }  // others can be looked at, but not recorded
    static inline bool foreign = false;      // for checks: every card counts as one of the others

    // Starts or restarts duplication. False while Windows does not allow it, for example on the lock screen.
    bool open();
    void close();
    bool isOpen() const { return !!duplication_; }
    HRESULT problem() const { return problem_; }

    struct Arrival {
        bool image = false;    // a new picture
        bool pointer = false;  // nothing but the pointer has changed
        Ticks time = 0;        // when Windows showed it
        int left = 0;          // so many others came since the last one, and Windows left them out
        bool lost = false;     // duplication ended and has to be opened again
    };
    // Windows hands out the next picture only when the device has finished everything that it was given to do before
    // release(), so nothing big may be done with it. Pictures that come in the meantime are left out.
    // Waits for news and holds on to it until release(). accept() takes notice of it. From then on image() is the whole
    // picture on the monitor, also after news of the pointer alone. Windows changes nothing on it as long as it is held.
    Arrival wait(DWORD ms);
    void accept();
    void release();
    void skip();  // goes on without the picture
    ScreenNews news(const Arrival& arrival);

    ID3D11ShaderResourceView* image() const { return holding_ && !fresh_ ? view_.Get() : nullptr; }
    int pointerChanges() const { return pointerChanges_; }  // grows whenever the visible pointer looks different
    const Converter::Source& source() const { return source_; }
    const POINT* pointer() const { return pointerVisible_ ? &pointerAt_ : nullptr; }
    const PointerShape& shape() const { return shape_; }
    int shapeVersion() const { return shapeVersion_; }

private:
    void locate();
    HMONITOR monitor_;
    RECT area_{};
    double refresh_ = 60;
    bool nvidia_ = false;
    ComPtr<IDXGIAdapter1> adapter_;
    ComPtr<IDXGIOutput1> output_;
    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
    ComPtr<IDXGIOutputDuplication> duplication_;
    HRESULT problem_ = S_OK;
    ComPtr<IDXGIResource> held_;
    DXGI_OUTDUPL_FRAME_INFO news_{};
    bool holding_ = false;
    Bytes changes_;
    ComPtr<ID3D11Texture2D> texture_;  // the one that Windows hands out every time
    ComPtr<ID3D11ShaderResourceView> view_;
    bool fresh_ = false;               // opened again, and the picture has not come yet
    int pointerChanges_ = 0;
    Converter::Source source_;
    bool pointerVisible_ = false;
    POINT pointerAt_{};
    PointerShape shape_;
    int shapeVersion_ = 0;
};
