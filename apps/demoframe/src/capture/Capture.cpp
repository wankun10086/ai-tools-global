#include "Capture.h"

#include <dwmapi.h>
#include <shellscalingapi.h>
#include <windows.graphics.capture.interop.h>
#include <windows.graphics.directx.direct3d11.interop.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>
#include <winrt/Windows.Graphics.Capture.h>
#include <winrt/Windows.Graphics.DirectX.h>
#include <winrt/Windows.Graphics.DirectX.Direct3D11.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cwchar>
#include <exception>
#include <stdexcept>
#include <utility>

#pragma comment(lib, "shcore.lib")

namespace df {
namespace {
using Microsoft::WRL::ComPtr;
using namespace winrt::Windows::Graphics::Capture;
using winrt::Windows::Graphics::DirectX::DirectXPixelFormat;
using winrt::Windows::Graphics::DirectX::Direct3D11::IDirect3DDevice;
using ::Windows::Graphics::DirectX::Direct3D11::IDirect3DDxgiInterfaceAccess;

constexpr int bufferCount = 3;
constexpr auto changed = L"Capture size, display or scale changed. Select the source and check your masks again.";
constexpr auto lost = L"Capture source closed, minimized or unavailable. Select the source again.";

int64_t qpcMicroseconds() {
    LARGE_INTEGER counter{}, frequency{};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&counter);
    return (counter.QuadPart / frequency.QuadPart) * 1'000'000LL +
           (counter.QuadPart % frequency.QuadPart) * 1'000'000LL / frequency.QuadPart;
}

bool windowBounds(HWND window, RECT& bounds) {
    // GetWindowRect includes invisible resize margins and may return DPI-virtualized pixels.
    return IsWindowVisible(window) && !IsIconic(window) &&
           SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS,
                                           &bounds, sizeof(bounds))) &&
           bounds.right > bounds.left && bounds.bottom > bounds.top;
}

bool monitorInfo(HMONITOR monitor, MONITORINFOEXW& info) {
    info.cbSize = sizeof(info);
    return GetMonitorInfoW(monitor, &info) != FALSE;
}

struct Enumeration {
    std::vector<Source> items;
    HWND exclude;
    std::exception_ptr error;
};

BOOL CALLBACK addMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM data) {
    auto& list = *reinterpret_cast<Enumeration*>(data);
    try {
        MONITORINFOEXW info{};
        if (!monitorInfo(monitor, info)) return TRUE;
        const RECT& r = info.rcMonitor;
        std::wstring title = L"Display " + std::to_wstring(list.items.size() + 1);
        if (info.dwFlags & MONITORINFOF_PRIMARY) title += L" (primary)";
        title += L" - " + std::to_wstring(r.right - r.left) + L" x " +
                 std::to_wstring(r.bottom - r.top);
        list.items.push_back({nullptr, monitor, std::move(title)});
        return TRUE;
    } catch (...) {
        list.error = std::current_exception();
        return FALSE;
    }
}

BOOL CALLBACK addWindow(HWND window, LPARAM data) {
    auto& list = *reinterpret_cast<Enumeration*>(data);
    try {
        DWORD pid{};
        if (window == list.exclude || window == GetShellWindow() ||
            !GetWindowThreadProcessId(window, &pid) || pid == GetCurrentProcessId() ||
            (GetWindowLongPtrW(window, GWL_EXSTYLE) & WS_EX_TOOLWINDOW)) return TRUE;

        RECT bounds{};
        DWORD cloaked{};
        if (!windowBounds(window, bounds) ||
            FAILED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) ||
            cloaked) return TRUE;
        wchar_t title[512]{};
        if (GetWindowTextW(window, title, 512) > 0) list.items.push_back({window, nullptr, title});
        return TRUE;
    } catch (...) {
        list.error = std::current_exception();
        return FALSE;
    }
}

struct Geometry {
    RECT bounds{};
    HMONITOR displayHandle{};
    DWORD pid{};
    DWORD tid{};
    UINT dpi{};
    wchar_t display[CCHDEVICENAME]{};
    DEVICE_SCALE_FACTOR scale{};
    DWORD orientation{};

    bool read(const Source& source) {
        HMONITOR monitor = source.monitor;
        if (source.window) {
            DWORD cloaked{};
            if (!windowBounds(source.window, bounds) ||
                FAILED(DwmGetWindowAttribute(source.window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) ||
                cloaked) return false;
            tid = GetWindowThreadProcessId(source.window, &pid);
            dpi = GetDpiForWindow(source.window);
            if (!tid || !dpi) return false;
            monitor = MonitorFromWindow(source.window, MONITOR_DEFAULTTONULL);
        }
        MONITORINFOEXW info{};
        if (!monitor || !monitorInfo(monitor, info) ||
            FAILED(GetScaleFactorForMonitor(monitor, &scale))) return false;
        displayHandle = monitor;
        if (!source.window) bounds = info.rcMonitor;
        std::wmemcpy(display, info.szDevice, CCHDEVICENAME);
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (!EnumDisplaySettingsW(display, ENUM_CURRENT_SETTINGS, &mode)) return false;
        orientation = mode.dmDisplayOrientation;
        return true;
    }

    bool matches(const Geometry& other) const {
        // Moving a fixed-size window on the same monitor preserves source-local masks.
        return pid == other.pid && tid == other.tid && dpi == other.dpi &&
               displayHandle == other.displayHandle &&
               (pid || (bounds.left == other.bounds.left && bounds.top == other.bounds.top)) &&
               std::wcscmp(display, other.display) == 0 && scale == other.scale &&
               orientation == other.orientation &&
               bounds.right - bounds.left == other.bounds.right - other.bounds.left &&
               bounds.bottom - bounds.top == other.bounds.bottom - other.bounds.top;
    }
};

GraphicsCaptureItem captureItem(const Source& source) {
    auto factory = winrt::get_activation_factory<GraphicsCaptureItem, IGraphicsCaptureItemInterop>();
    GraphicsCaptureItem item{nullptr};
    const auto iid = winrt::guid_of<IGraphicsCaptureItem>();
    if (source.window) {
        winrt::check_hresult(factory->CreateForWindow(source.window, iid, winrt::put_abi(item)));
    } else {
        winrt::check_hresult(factory->CreateForMonitor(source.monitor, iid, winrt::put_abi(item)));
    }
    return item;
}

IDirect3DDevice captureDevice(ID3D11Device* device) {
    winrt::com_ptr<IDXGIDevice> dxgi;
    winrt::check_hresult(device->QueryInterface(IID_PPV_ARGS(dxgi.put())));
    winrt::com_ptr<::IInspectable> inspectable;
    winrt::check_hresult(CreateDirect3D11DeviceFromDXGIDevice(dxgi.get(), inspectable.put()));
    return inspectable.as<IDirect3DDevice>();
}
} // namespace

std::vector<Source> sources(HWND exclude) {
    Enumeration list{{}, exclude, {}};
    const auto data = reinterpret_cast<LPARAM>(&list);
    if (!EnumDisplayMonitors(nullptr, nullptr, addMonitor, data) || !EnumWindows(addWindow, data)) {
        if (list.error) std::rethrow_exception(list.error);
        throw std::runtime_error("Could not list windows and displays.");
    }
    return std::move(list.items);
}

struct Capture::State {
    Source source{};
    Geometry initial{};
    int width{};
    int height{};
    std::wstring issue;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<ID3D11Texture2D> frameCopy;
    int64_t earliestFrameUs{};
    GraphicsCaptureItem item{nullptr};
    Direct3D11CaptureFramePool pool{nullptr};
    GraphicsCaptureSession session{nullptr};
    std::shared_ptr<std::atomic_bool> closed = std::make_shared<std::atomic_bool>(false);
    winrt::event_token closedToken{};

    ~State() {
        if (item && closedToken.value) item.Closed(closedToken);
        try { if (session) session.Close(); } catch (...) {}
        try { if (pool) pool.Close(); } catch (...) {}
    }

    bool fail(const wchar_t* reason) {
        issue = reason;
        return false;
    }

    bool valid() {
        if (!issue.empty()) return false;
        if (FAILED(device->GetDeviceRemovedReason())) {
            return fail(L"The graphics device was lost. Restart recording.");
        }
        Geometry current{};
        if (closed->load() || !current.read(source)) return fail(lost);
        if (!initial.matches(current)) return fail(changed);
        return true;
    }

    void openStream() {
        const auto size = item.Size();
        if (size.Width != width || size.Height != height) {
            fail(changed);
            throw std::runtime_error("Capture dimensions changed. Select the source again.");
        }
        pool = Direct3D11CaptureFramePool::CreateFreeThreaded(
            captureDevice(device.Get()), DirectXPixelFormat::B8G8R8A8UIntNormalized, bufferCount, size);
        session = pool.CreateCaptureSession(item);
        session.IsCursorCaptureEnabled(false);
        // Do not throttle the producer at exactly the output rate. A jittery
        // 60 Hz source on a 120 Hz display can otherwise lose alternating
        // compositor updates before our output clock ever sees them.
        if (auto timing=session.try_as<IGraphicsCaptureSession5>()) {
            try { timing.MinUpdateInterval(std::chrono::milliseconds(4)); }
            catch (const winrt::hresult_error&) { /* retain system default */ }
        }
        session.StartCapture();
    }

    bool next(ComPtr<ID3D11Texture2D>& texture, int64_t& qpcUs, bool drain) {
        if (!issue.empty()) return false;
        if (closed->load()) return fail(lost);
        Direct3D11CaptureFrame latest{nullptr};
        // Bound this loop even when the display refresh rate exceeds the poll rate.
        for (int i = 0; i < bufferCount; ++i) {
            auto frame = pool.TryGetNextFrame();
            if (!frame) break;
            const auto size = frame.ContentSize();
            if (latest) latest.Close();
            if (size.Width != width || size.Height != height) {
                frame.Close();
                return fail(changed);
            }
            latest = std::move(frame);
            if (!drain) break;
        }
        if (!latest) {
            if(drain) valid();
            return false;
        }
        if (!valid()) { latest.Close(); return false; }
        const auto time = std::chrono::duration_cast<std::chrono::microseconds>(
            latest.SystemRelativeTime()).count();
        if (time < earliestFrameUs) {
            latest.Close();
            return false;
        }
        const auto access = latest.Surface().as<IDirect3DDxgiInterfaceAccess>();
        ComPtr<ID3D11Texture2D> input;
        winrt::check_hresult(access->GetInterface(IID_PPV_ARGS(input.GetAddressOf())));
        D3D11_TEXTURE2D_DESC desc{};
        input->GetDesc(&desc);
        if (desc.Width != static_cast<UINT>(width) || desc.Height != static_cast<UINT>(height) ||
            desc.Format != DXGI_FORMAT_B8G8R8A8_UNORM || desc.SampleDesc.Count != 1 ||
            desc.ArraySize != 1 || desc.MipLevels != 1) {
            latest.Close();
            return fail(changed);
        }
        // This texture is for the synchronous privacy pass only. The encoder
        // consumes a separate protected texture and never retains frameCopy.
        if (!frameCopy) {
            desc.Usage = D3D11_USAGE_DEFAULT;
            desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
            desc.MiscFlags = 0;
            desc.CPUAccessFlags = 0;
            winrt::check_hresult(device->CreateTexture2D(&desc, nullptr, frameCopy.GetAddressOf()));
        }
        context->CopyResource(frameCopy.Get(), input.Get());
        latest.Close();
        if (closed->load()) return fail(lost);
        if (FAILED(device->GetDeviceRemovedReason())) {
            return fail(L"The graphics device was lost. Restart recording.");
        }
        texture = frameCopy;
        qpcUs = time;
        return true;
    }
};

Capture::Capture() = default;
Capture::~Capture() = default;

void Capture::start(ID3D11Device* device, const Source& source) {
    stop();
    if (!device || (source.window == nullptr) == (source.monitor == nullptr)) {
        throw std::runtime_error("Select one window or display and initialize the graphics device.");
    }
    try {
        if (!GraphicsCaptureSession::IsSupported()) {
            throw std::runtime_error("Windows Graphics Capture is not supported on this device.");
        }
        auto s = std::make_unique<State>();
        s->source = source;
        if (!s->initial.read(source)) {
            throw std::runtime_error("Source is unavailable. Restore the window or choose another source.");
        }
        s->device = device;
        device->GetImmediateContext(s->context.GetAddressOf());
        s->item = captureItem(source);
        // The callback may outlive stop(). It only retains a flag unique to this session.
        s->closedToken = s->item.Closed([closed = s->closed](auto const&, auto const&) noexcept {
            closed->store(true);
        });
        const auto size = s->item.Size();
        if (size.Width <= 0 || size.Height <= 0) throw std::runtime_error("Invalid capture dimensions.");
        s->width = size.Width;
        s->height = size.Height;
        s->openStream();
        state_ = std::move(s);
    } catch (const winrt::hresult_error&) {
        throw std::runtime_error("Windows could not start capture. Check screen capture permissions and the selected source.");
    }
}

bool Capture::validate() { return state_ && state_->valid(); }

void Capture::restart() {
    const auto boundary = qpcMicroseconds();
    if (!validate()) throw std::runtime_error("Capture source changed or unavailable. Check the masks again.");
    auto& s = *state_;
    try {
        // Never resolve the HWND or HMONITOR into a new item here. A recycled
        // handle must not silently switch to a different capture target.
        s.session.Close();
        s.session = nullptr;
        s.pool.Close();
        s.pool = nullptr;
        s.frameCopy.Reset();
        s.earliestFrameUs = boundary;
        s.openStream();
        if (!validate()) throw std::runtime_error("Capture source changed during restart. Check the masks again.");
    } catch (const winrt::hresult_error&) {
        s.fail(L"Capture could not resume. Select the source and check your masks again.");
        throw std::runtime_error("Windows could not restart capture. Select the source again.");
    }
}

void Capture::stop() { state_.reset(); }

bool Capture::poll(ComPtr<ID3D11Texture2D>& texture, int64_t& qpcUs,bool latest) {
    if (!state_) return false;
    try {
        return state_->next(texture, qpcUs, latest);
    } catch (const winrt::hresult_error&) {
        return state_->fail(L"Windows stopped delivering capture frames. Select the source again.");
    }
}

std::wstring Capture::problem() const { return state_ ? state_->issue : std::wstring{}; }
int Capture::width() const { return state_ ? state_->width : 0; }
int Capture::height() const { return state_ ? state_->height : 0; }

Mouse::~Mouse() {
    try { stop(); } catch (...) {}
}

void Mouse::start(HWND receiver) {
    stop();
    RAWINPUTDEVICE mouse{0x01, 0x02, RIDEV_INPUTSINK, receiver};
    if (!receiver || !RegisterRawInputDevices(&mouse, 1, sizeof(mouse))) {
        throw std::runtime_error("Cannot register for mouse input.");
    }
    active_ = true;
}

void Mouse::stop() {
    if (!active_) return;
    RAWINPUTDEVICE mouse{0x01, 0x02, RIDEV_REMOVE, nullptr};
    if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse))) {
        throw std::runtime_error("Cannot unregister mouse input.");
    }
    active_ = false;
}

int Mouse::onInput(LPARAM lp) {
    if (!active_) return 0;
    RAWINPUT input{};
    UINT size = sizeof(input);
    if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &input, &size,
                        sizeof(RAWINPUTHEADER)) == static_cast<UINT>(-1)) {
        throw std::runtime_error("Cannot read mouse input.");
    }
    if (input.header.dwType != RIM_TYPEMOUSE) return 0;
    const auto flags = input.data.mouse.usButtonFlags;
    if (flags & RI_MOUSE_LEFT_BUTTON_DOWN) return 1;
    if (flags & RI_MOUSE_RIGHT_BUTTON_DOWN) return 2;
    return 0;
}

Pointer Mouse::sample(const Source& source, const std::vector<Mask>& masks,
                      int64_t us, int buttons) const {
    POINT pt{};
    if (!active_ || !GetPhysicalCursorPos(&pt)) return {us, 0.f, 0.f, -1};
    return sampleAt(source,masks,us,buttons,pt);
}
Pointer Mouse::sampleAt(const Source& source, const std::vector<Mask>& masks,
                        int64_t us, int buttons, POINT pt) const {
    const Pointer hidden{us, 0.f, 0.f, -1};
    if (!active_) return hidden;
    RECT bounds{};
    if (source.window) {
        if (GetForegroundWindow() != source.window || !windowBounds(source.window, bounds)) return hidden;
        const HWND hit = WindowFromPoint(pt);
        if (!hit || GetAncestor(hit, GA_ROOT) != source.window) return hidden;
    } else {
        MONITORINFOEXW info{};
        if (!source.monitor || !monitorInfo(source.monitor, info)) return hidden;
        // Display affinity hides our control strip from the image, but Raw
        // Input still reports clicks on it. Suppress those samples as well.
        DWORD pid{};
        const HWND hit = WindowFromPoint(pt);
        if (!hit || !GetWindowThreadProcessId(hit, &pid) || pid == GetCurrentProcessId()) return hidden;
        bounds = info.rcMonitor;
    }
    if (!PtInRect(&bounds, pt)) return hidden;
    const float width = static_cast<float>(bounds.right - bounds.left);
    const float height = static_cast<float>(bounds.bottom - bounds.top);
    const float x = static_cast<float>(pt.x - bounds.left) / width;
    const float y = static_cast<float>(pt.y - bounds.top) / height;
    for (const auto& m : masks) {
        // Suppress both the point and the click. Include fractional edge pixels.
        if (!std::isfinite(m.x + m.w) || !std::isfinite(m.y + m.h) ||
            (x >= m.x - 1.f / width && x <= m.x + m.w &&
             y >= m.y - 1.f / height && y <= m.y + m.h)) return hidden;
    }
    return {us, x, y, buttons};
}
} // namespace df
