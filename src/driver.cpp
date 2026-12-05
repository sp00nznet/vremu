// vremu: a SteamVR driver that fakes a headset and two Vive-wand controllers, driven by
// mouse and keyboard, so VR games render into a desktop window. Written against Valve's
// BSD-3 OpenVR SDK header only (third_party/openvr). Design notes: docs/architecture.md.
//
// Windows only. The headset is a virtual display (IVRVirtualDisplay, as wireless headsets do):
// SteamVR's compositor hands each finished frame to the driver, which copies it into its own
// window, and the driver's clock, not a monitor's vsync, sets the frame timing. In mono mode
// both eyes share the whole window and IPD is 0, so the window shows one clean flat view.
#include <openvr_driver.h>
#include "vmath.h"
#include "hand_simulation.h"  // Valve sample (third_party/openvr-samples): finger bones from curls

#include <chrono>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <algorithm>
#include <atomic>
#include <thread>
#include <vector>

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <mutex>
#include <unordered_map>
using Microsoft::WRL::ComPtr;
#define VREMU_EXPORT extern "C" __declspec(dllexport)

using namespace vr;

static const char *kSection = "driver_vremu";
static const uint64_t kUniverse = 7667822125;  // ours alone; must match universeID in the chaperone JSON

static void Log(const char *fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (VRDriverLog()) VRDriverLog()->Log(buf);
}

static float SettingF(const char *key, float fallback) {
    EVRSettingsError e = VRSettingsError_None;
    float v = VRSettings()->GetFloat(kSection, key, &e);
    return e == VRSettingsError_None ? v : fallback;
}
static int SettingI(const char *key, int fallback) {
    EVRSettingsError e = VRSettingsError_None;
    int v = VRSettings()->GetInt32(kSection, key, &e);
    return e == VRSettingsError_None ? v : fallback;
}
static bool SettingB(const char *key, bool fallback) {
    EVRSettingsError e = VRSettingsError_None;
    bool v = VRSettings()->GetBool(kSection, key, &e);
    return e == VRSettingsError_None ? v : fallback;
}

// ---------------------------------------------------------------- input

// One frame of desktop input. Keys are only reported while the mouse is captured (F8),
// so typing in another window never presses a controller button.
struct Input {
    bool captured = false;
    double mouseDx = 0, mouseDy = 0;
    bool key(int vk) const;
};

bool Input::key(int vk) const { return captured && (GetAsyncKeyState(vk) & 0x8000); }

// The headset window, ours: the headset's frames are copied into it (Hmd::Present). It lives
// on the window thread below, together with the raw-mouse window. Closing it does nothing;
// it goes away with SteamVR.
static std::atomic<HWND> g_headset{nullptr};
static std::atomic<bool> g_captured{false};  // hide the cursor over the window while captured

static LRESULT CALLBACK HeadsetWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE) return 0;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_SETCURSOR && g_captured && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
    return DefWindowProcW(hw, msg, wp, lp);
}

// Mouse movement comes from raw input: device counts, before Windows applies pointer
// acceleration. Reading the cursor instead (v0.1.0) turned ordinary moves into 3x jumps that
// pinned the view to the floor or sky, lost moves that landed between read and recenter, and
// broke on mixed-DPI desktops. A message-only window on its own thread receives WM_INPUT
// even while another window has focus (RIDEV_INPUTSINK).
static std::atomic<long> g_rawDx{0}, g_rawDy{0};
static std::atomic<DWORD> g_rawThreadId{0};
static std::thread g_rawThread;

static LRESULT CALLBACK RawWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_INPUT) {
        RAWINPUT ri;
        UINT size = sizeof ri;
        if (GetRawInputData(HRAWINPUT(lp), RID_INPUT, &ri, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            ri.header.dwType == RIM_TYPEMOUSE && !(ri.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            // ponytail: absolute devices (pen tablets, remote desktop) are ignored; map them to
            // deltas if anyone needs them.
            g_rawDx += ri.data.mouse.lLastX;
            g_rawDy += ri.data.mouse.lLastY;
        }
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

// One thread owns both windows: the headset window (client area w x h at x,y, in physical
// pixels) and the message-only raw-mouse window.
static void StartWindows(int x, int y, int w, int h) {
    g_rawThread = std::thread([=] {
        SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        HINSTANCE inst = GetModuleHandleW(nullptr);
        WNDCLASSW wc{};
        wc.lpfnWndProc = RawWndProc;
        wc.hInstance = inst;
        wc.lpszClassName = L"vremu_rawmouse";
        RegisterClassW(&wc);
        HWND hw = CreateWindowExW(0, wc.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, inst, nullptr);
        RAWINPUTDEVICE dev{0x01, 0x02, RIDEV_INPUTSINK, hw};  // generic desktop / mouse
        if (!hw || !RegisterRawInputDevices(&dev, 1, sizeof dev))
            Log("vremu: raw mouse input unavailable (error %lu); mouse look is off\n", GetLastError());

        WNDCLASSW hc{};
        hc.lpfnWndProc = HeadsetWndProc;
        hc.hInstance = inst;
        hc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
        hc.lpszClassName = L"vremu_headset";
        RegisterClassW(&hc);
        RECT r{x, y, x + w, y + h};
        AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
        g_headset = CreateWindowExW(0, hc.lpszClassName, L"Headset Window", WS_OVERLAPPEDWINDOW | WS_VISIBLE,
                                    r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr, inst, nullptr);
        if (!g_headset) Log("vremu: headset window failed (error %lu)\n", GetLastError());
        // SteamVR starts vrserver hidden, and Windows applies that to the process's first
        // ShowWindow; the second one is ours.
        ShowWindow(g_headset, SW_SHOWNOACTIVATE);
        ShowWindow(g_headset, SW_SHOWNOACTIVATE);

        g_rawThreadId = GetCurrentThreadId();
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) { TranslateMessage(&m); DispatchMessageW(&m); }
        if (HWND head = g_headset.exchange(nullptr)) DestroyWindow(head);
        if (hw) DestroyWindow(hw);
        UnregisterClassW(hc.lpszClassName, inst);
        UnregisterClassW(wc.lpszClassName, inst);
    });
}

static void StopRawMouse() {
    if (!g_rawThread.joinable()) return;
    while (!g_rawThreadId) std::this_thread::yield();
    PostThreadMessageW(g_rawThreadId, WM_QUIT, 0, 0);
    g_rawThread.join();
    g_rawThreadId = 0;
}

static void PollInput(Input &in) {
    static bool f8Was = false;
    bool f8 = GetAsyncKeyState(VK_F8) & 0x8000;
    if (f8 && !f8Was) {
        in.captured = !in.captured;
        g_captured = in.captured;
        Log("vremu: mouse %s\n", in.captured ? "captured (F8 to release)" : "released");
    }
    f8Was = f8;
    // Always drain, so movement made while released doesn't land all at once on capture.
    in.mouseDx = g_rawDx.exchange(0);
    in.mouseDy = g_rawDy.exchange(0);
    if (!in.captured) { in.mouseDx = in.mouseDy = 0; return; }
    // Keep the cursor parked on the headset window so clicks land there, not on the desktop.
    auto oldCtx = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT r{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (g_headset) GetWindowRect(g_headset, &r);
    SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    SetThreadDpiAwarenessContext(oldCtx);
}
enum {
    K_W = 'W', K_A = 'A', K_S = 'S', K_D = 'D', K_Q = 'Q', K_E = 'E', K_R = 'R', K_F = 'F',
    K_Z = 'Z', K_C = 'C', K_I = 'I', K_J = 'J', K_K = 'K', K_L = 'L',
    K_TAB = VK_TAB, K_SHIFT = VK_LSHIFT, K_SPACE = VK_SPACE, K_ALT = VK_LMENU, K_ENTER = VK_RETURN,
    K_UP = VK_UP, K_DOWN = VK_DOWN, K_LEFT = VK_LEFT, K_RIGHT = VK_RIGHT, K_PGUP = VK_PRIOR, K_PGDN = VK_NEXT, K_HOME = VK_HOME, K_ESC = VK_ESCAPE,
    M_LEFT = VK_LBUTTON, M_RIGHT = VK_RBUTTON, M_MIDDLE = VK_MBUTTON,
};

// ---------------------------------------------------------------- shared state

struct Body {
    V3 head{0, 1.7, 0};
    double yaw = 0, pitch = 0;
    double standHeight = 1.7;
    bool crouched = false;
    // Hand rest offsets in the head's view frame (meters): x right, y up, z back.
    V3 hand[2] = {{-0.2, -0.25, -0.45}, {0.2, -0.25, -0.45}};
};

static DriverPose_t MakePose(V3 pos, Q4 q) {
    DriverPose_t p{};
    p.qWorldFromDriverRotation.w = 1;
    p.qDriverFromHeadRotation.w = 1;
    p.vecPosition[0] = pos.x; p.vecPosition[1] = pos.y; p.vecPosition[2] = pos.z;
    p.qRotation = {q.w, q.x, q.y, q.z};
    p.poseIsValid = true;
    p.deviceIsConnected = true;
    p.result = TrackingResult_Running_OK;
    return p;
}

// ---------------------------------------------------------------- headset

static DXGI_FORMAT SwapFormat(DXGI_FORMAT f) {  // flip swap chains take no sRGB or typeless formats
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
    default: return f;
    }
}

class Hmd : public ITrackedDeviceServerDriver, public IVRDisplayComponent, public IVRVirtualDisplay {
public:
    // Virtual display: the compositor's frames land on this device, then in our window.
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<IDXGISwapChain1> swap;
    D3D11_TEXTURE2D_DESC swapDesc{};
    std::unordered_map<SharedTextureHandle_t, ComPtr<ID3D11Texture2D>> frames;
    std::mutex mu;
    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const std::chrono::steady_clock::time_point t0 = std::chrono::steady_clock::now();

    uint32_t id = k_unTrackedDeviceIndexInvalid;
    VRInputComponentHandle_t proximity = k_ulInvalidInputComponentHandle;
    int wx, wy, ww, wh, rw, rh;
    bool mono;
    float fovDeg, ipd, hz;

    Hmd() {
        wx = SettingI("windowX", 100); wy = SettingI("windowY", 100);
        ww = SettingI("windowWidth", 1280); wh = SettingI("windowHeight", 720);
        mono = SettingB("monoView", true);
        rw = SettingI("renderWidth", mono ? ww : ww / 2); rh = SettingI("renderHeight", wh);
        fovDeg = SettingF("horizontalFovDegrees", 100);
        ipd = mono ? 0.0f : SettingF("ipdMeters", 0.063f);
        // 0 = the refresh rate of the monitor under the window, so frames reach the screen evenly.
        hz = SettingF("refreshRate", 0);
        if (hz <= 0) hz = MonitorHz(wx, wy, ww, wh);
    }
    static float MonitorHz(int x, int y, int w, int h) {
        RECT r{x, y, x + w, y + h};
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof mi;
        if (!GetMonitorInfoW(MonitorFromRect(&r, MONITOR_DEFAULTTONEAREST), &mi)) return 60.0f;
        // The exact rate (59.94, not the 59 EnumDisplaySettings rounds down to) from the display path.
        UINT32 np = 0, nm = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) == ERROR_SUCCESS) {
            std::vector<DISPLAYCONFIG_PATH_INFO> paths(np);
            std::vector<DISPLAYCONFIG_MODE_INFO> modes(nm);
            if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths.data(), &nm, modes.data(), nullptr) == ERROR_SUCCESS)
                for (UINT32 i = 0; i < np; i++) {
                    DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
                    src.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof src, paths[i].sourceInfo.adapterId, paths[i].sourceInfo.id};
                    auto rr = paths[i].targetInfo.refreshRate;
                    if (DisplayConfigGetDeviceInfo(&src.header) == ERROR_SUCCESS && wcscmp(src.viewGdiDeviceName, mi.szDevice) == 0 && rr.Denominator)
                        return float(double(rr.Numerator) / rr.Denominator);
                }
        }
        DEVMODEW dm{};
        dm.dmSize = sizeof dm;
        return EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) && dm.dmDisplayFrequency > 1 ? float(dm.dmDisplayFrequency) : 60.0f;
    }

    EVRInitError Activate(uint32_t objectId) override {
        id = objectId;
        auto c = VRProperties()->TrackedDeviceToPropertyContainer(id);
        VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, "vremu HMD");
        VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "vremu");
        VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "vremu");
        VRProperties()->SetFloatProperty(c, Prop_UserIpdMeters_Float, ipd);
        VRProperties()->SetFloatProperty(c, Prop_DisplayFrequency_Float, hz);
        VRProperties()->SetFloatProperty(c, Prop_SecondsFromVsyncToPhotons_Float, 0.011f);
        VRProperties()->SetFloatProperty(c, Prop_UserHeadToEyeDepthMeters_Float, 0.0f);
        // Virtual display, not SteamVR's debug display mode: in debug mode the compositor times
        // frames off the monitor under its window, and on a real 60 Hz NVIDIA monitor that timing
        // fell apart (one present every ~300 ms; Half-Life: Alyx then drew a frame only now and
        // then, and SteamVR warped the stale one: a flat, stretched, upside-down-behind-you menu).
        VRProperties()->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
        // Render on the GPU with the most memory and tell the compositor to use the same one, so
        // its frames can be opened here (a laptop's integrated GPU would otherwise compete).
        ComPtr<IDXGIFactory1> fac;
        ComPtr<IDXGIAdapter1> best, a;
        SIZE_T most = 0;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&fac))))
            for (UINT i = 0; fac->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; i++) {
                DXGI_ADAPTER_DESC1 d;
                if (SUCCEEDED(a->GetDesc1(&d)) && !(d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) && d.DedicatedVideoMemory > most) {
                    most = d.DedicatedVideoMemory;
                    best = a;
                }
            }
        DXGI_ADAPTER_DESC1 ad{};
        if (best && SUCCEEDED(best->GetDesc1(&ad)) &&
            SUCCEEDED(D3D11CreateDevice(best.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev, nullptr, &ctx))) {
            VRProperties()->SetUint64Property(c, Prop_GraphicsAdapterLuid_Uint64,
                                              (uint64_t(uint32_t(ad.AdapterLuid.HighPart)) << 32) | ad.AdapterLuid.LowPart);
            Log("vremu: GPU %ls\n", ad.Description);
        } else {
            Log("vremu: no D3D11 device; the headset window will stay black\n");
        }
        // A ready-made play area, so SteamVR never sends the user to room setup: a 4x4 m standing
        // space centered on the origin, under our own universe id, with the walls hidden.
        // Format: SteamVR's chaperone_info.vrchap. Our raw poses are already floor-relative,
        // so the standing transform is identity.
        // ponytail: seated origin is identity too (seated games put you at standing height);
        // give it the head height if a seated title looks wrong.
        VRProperties()->SetUint64Property(c, Prop_CurrentUniverseId_Uint64, kUniverse);
        VRProperties()->SetStringProperty(c, Prop_DriverProvidedChaperoneJson_String, R"({
  "jsonid": "chaperone_info",
  "version": 5,
  "universes": [{
    "universeID": "7667822125",
    "play_area": [4.0, 4.0],
    "collision_bounds": [
      [[-2,0,-2],[-2,2.4,-2],[2,2.4,-2],[2,0,-2]],
      [[2,0,-2],[2,2.4,-2],[2,2.4,2],[2,0,2]],
      [[2,0,2],[2,2.4,2],[-2,2.4,2],[-2,0,2]],
      [[-2,0,2],[-2,2.4,2],[-2,2.4,-2],[-2,0,-2]]
    ],
    "standing": {"translation": [0,0,0], "yaw": 0},
    "seated": {"translation": [0,0,0], "yaw": 0}
  }]
})");
        VRProperties()->SetBoolProperty(c, Prop_DriverProvidedChaperoneVisibility_Bool, false);
        // Games pause when presence is false (headset "taken off"), so report it always on.
        VRDriverInput()->CreateBooleanComponent(c, "/proximity", &proximity);
        VRDriverInput()->UpdateBooleanComponent(proximity, true, 0);
        Log("vremu: HMD window %dx%d at %d,%d, %s, %.0f deg, %.2f Hz\n", ww, wh, wx, wy, mono ? "mono" : "stereo", fovDeg, hz);
        return VRInitError_None;
    }
    void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void *GetComponent(const char *name) override {
        if (std::strcmp(name, IVRDisplayComponent_Version) == 0) return static_cast<IVRDisplayComponent *>(this);
        if (std::strcmp(name, IVRVirtualDisplay_Version) == 0) return static_cast<IVRVirtualDisplay *>(this);
        return nullptr;
    }
    void DebugRequest(const char *, char *resp, uint32_t size) override { if (size) resp[0] = 0; }
    DriverPose_t GetPose() override { return pose; }

    // IVRDisplayComponent
    void GetWindowBounds(int32_t *x, int32_t *y, uint32_t *w, uint32_t *h) override { *x = wx; *y = wy; *w = ww; *h = wh; }
    bool IsDisplayOnDesktop() override { return false; }
    bool IsDisplayRealDisplay() override { return false; }
    void GetRecommendedRenderTargetSize(uint32_t *w, uint32_t *h) override { *w = rw; *h = rh; }
    void GetEyeOutputViewport(EVREye eye, uint32_t *x, uint32_t *y, uint32_t *w, uint32_t *h) override {
        *y = 0; *h = wh;
        if (mono) { *x = 0; *w = ww; return; }  // both eyes draw the same full-window view
        *w = ww / 2; *x = eye == Eye_Left ? 0 : ww / 2;
    }
    void GetProjectionRaw(EVREye, float *l, float *r, float *t, float *b) override {
        // Symmetric frustum; vertical extent follows the per-eye viewport's aspect.
        float tx = std::tan(fovDeg * 3.14159265f / 360.0f);
        float ty = tx * float(wh) / float(mono ? ww : ww / 2);
        *l = -tx; *r = tx; *t = -ty; *b = ty;  // OpenVR: top is negative
    }
    DistortionCoordinates_t ComputeDistortion(EVREye, float u, float v) override {
        DistortionCoordinates_t d{};
        d.rfRed[0] = d.rfGreen[0] = d.rfBlue[0] = u;
        d.rfRed[1] = d.rfGreen[1] = d.rfBlue[1] = v;
        return d;
    }
    bool ComputeInverseDistortion(HmdVector2_t *out, EVREye, uint32_t, float u, float v) override {
        out->v[0] = u; out->v[1] = v;
        return true;
    }

    // IVRVirtualDisplay. The compositor renders into a shared texture and hands it over here.
    void Present(const PresentInfo_t *info, uint32_t) override {
        std::lock_guard<std::mutex> lock(mu);
        HWND hw = g_headset;
        if (!dev || !hw) return;
        auto &tex = frames[info->backbufferTextureHandle];
        if (!tex && FAILED(dev->OpenSharedResource(HANDLE(info->backbufferTextureHandle), IID_PPV_ARGS(&tex)))) {
            static bool told = false;
            if (!told) Log("vremu: can't open the compositor's frame (wrong GPU?)\n");
            told = true;
            frames.erase(info->backbufferTextureHandle);
            return;
        }
        if (frames.size() > 16) frames.clear();  // ponytail: the compositor reuses a few; drop stale ones
        D3D11_TEXTURE2D_DESC d;
        tex->GetDesc(&d);
        if (!swap || d.Width != swapDesc.Width || d.Height != swapDesc.Height || d.Format != swapDesc.Format) {
            swap.Reset();
            ComPtr<IDXGIDevice> dd;
            ComPtr<IDXGIAdapter> ad;
            ComPtr<IDXGIFactory2> f;
            DXGI_SWAP_CHAIN_DESC1 sd{};
            sd.Width = d.Width;
            sd.Height = d.Height;
            sd.Format = SwapFormat(d.Format);
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = 2;
            sd.Scaling = DXGI_SCALING_STRETCH;  // the window may be resized freely
            sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            if (FAILED(dev.As(&dd)) || FAILED(dd->GetAdapter(&ad)) || FAILED(ad->GetParent(IID_PPV_ARGS(&f))) ||
                FAILED(f->CreateSwapChainForHwnd(dev.Get(), hw, &sd, nullptr, nullptr, &swap))) {
                Log("vremu: swap chain failed (%ux%u format %d)\n", d.Width, d.Height, int(d.Format));
                return;
            }
            f->MakeWindowAssociation(hw, DXGI_MWA_NO_ALT_ENTER);
            swapDesc = d;
            Log("vremu: showing %ux%u frames (format %d)\n", d.Width, d.Height, int(d.Format));
        }
        ComPtr<IDXGIKeyedMutex> km;
        tex.As(&km);
        if (km && km->AcquireSync(0, 100) != S_OK) return;
        ComPtr<ID3D11Texture2D> back;
        if (SUCCEEDED(swap->GetBuffer(0, IID_PPV_ARGS(&back)))) ctx->CopyResource(back.Get(), tex.Get());
        if (km) km->ReleaseSync(0);
        swap->Present(0, 0);  // no vsync wait: our own clock paces the compositor
    }
    // "Scanout" starts at the next tick of our clock.
    void WaitForPresent() override {
        float since;
        uint64_t n;
        GetTimeSinceLastVsync(&since, &n);
        LARGE_INTEGER due;
        due.QuadPart = -LONGLONG((1.0 / hz - since) * 1e7);  // relative, 100 ns units
        if (timer && due.QuadPart < 0 && SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE))
            WaitForSingleObject(timer, 100);
    }
    bool GetTimeSinceLastVsync(float *since, uint64_t *frame) override {
        double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count(), period = 1.0 / hz;
        uint64_t n = uint64_t(t / period);
        *since = float(t - double(n) * period);
        *frame = n;
        return true;
    }

    ~Hmd() { if (timer) CloseHandle(timer); }

    DriverPose_t pose = MakePose({0, 1.7, 0}, {1, 0, 0, 0});
};

// ---------------------------------------------------------------- controllers (Vive wand)

class Wand : public ITrackedDeviceServerDriver {
public:
    explicit Wand(bool left) : left(left) {}
    bool left;
    uint32_t id = k_unTrackedDeviceIndexInvalid;
    VRInputComponentHandle_t sys, menu, grip, trigClick, trigValue, padX, padY, padTouch, padClick, haptic, skeleton;
    MyHandSimulation hand;
    DriverPose_t pose = MakePose({0, 1.4, -0.4}, {1, 0, 0, 0});

    EVRInitError Activate(uint32_t objectId) override {
        id = objectId;
        auto c = VRProperties()->TrackedDeviceToPropertyContainer(id);
        // Reuse the Vive wand profile, model and bindings that ship with SteamVR's htc driver,
        // so every game's existing wand bindings apply unchanged.
        VRProperties()->SetStringProperty(c, Prop_ModelNumber_String, "Vive. Controller MV");
        VRProperties()->SetStringProperty(c, Prop_ManufacturerName_String, "HTC");
        VRProperties()->SetStringProperty(c, Prop_TrackingSystemName_String, "vremu");
        VRProperties()->SetStringProperty(c, Prop_RenderModelName_String, "vr_controller_vive_1_5");
        VRProperties()->SetStringProperty(c, Prop_ControllerType_String, "vive_controller");
        VRProperties()->SetStringProperty(c, Prop_InputProfilePath_String, "{htc}/input/vive_controller_profile.json");
        VRProperties()->SetInt32Property(c, Prop_ControllerRoleHint_Int32,
                                         left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand);
        auto in = VRDriverInput();
        in->CreateBooleanComponent(c, "/input/system/click", &sys);
        in->CreateBooleanComponent(c, "/input/application_menu/click", &menu);
        in->CreateBooleanComponent(c, "/input/grip/click", &grip);
        in->CreateBooleanComponent(c, "/input/trigger/click", &trigClick);
        in->CreateScalarComponent(c, "/input/trigger/value", &trigValue, VRScalarType_Absolute, VRScalarUnits_NormalizedOneSided);
        in->CreateScalarComponent(c, "/input/trackpad/x", &padX, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
        in->CreateScalarComponent(c, "/input/trackpad/y", &padY, VRScalarType_Absolute, VRScalarUnits_NormalizedTwoSided);
        in->CreateBooleanComponent(c, "/input/trackpad/touch", &padTouch);
        in->CreateBooleanComponent(c, "/input/trackpad/click", &padClick);
        in->CreateHapticComponent(c, "/output/haptic", &haptic);
        // A hand skeleton, as real Vive wands get one: Half-Life: Alyx places and draws its hands
        // (and its menu pointer) from it, and without one the hands hang still and nothing can
        // be pointed at.
        EVRInputError err = in->CreateSkeletonComponent(c, left ? "/input/skeleton/left" : "/input/skeleton/right",
                                    left ? "/skeleton/hand/left" : "/skeleton/hand/right", "/pose/raw",
                                    VRSkeletalTracking_Estimated, nullptr, 0, &skeleton);
        if (err != VRInputError_None) Log("vremu: %s hand skeleton failed (error %d)\n", left ? "left" : "right", int(err));
        Fingers(false, false);  // SteamVR wants skeleton data right away
        return VRInitError_None;
    }
    void Deactivate() override { id = k_unTrackedDeviceIndexInvalid; }
    void EnterStandby() override {}
    void *GetComponent(const char *) override { return nullptr; }
    void DebugRequest(const char *, char *resp, uint32_t size) override { if (size) resp[0] = 0; }
    DriverPose_t GetPose() override { return pose; }

    // Index finger follows the trigger, the other three the grip; the thumb rests on the pad.
    void Fingers(bool trig, bool g) {
        float rest = g ? 1.0f : 0.3f, index = trig ? 1.0f : 0.0f;
        VRBoneTransform_t bones[eBone_Count];
        hand.ComputeSkeletonTransforms(left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand,
                                       {0.5f, index, rest, rest, rest}, {0, 0, 0, 0, 0}, bones);
        VRDriverInput()->UpdateSkeletonComponent(skeleton, VRSkeletalMotionRange_WithController, bones, eBone_Count);
        VRDriverInput()->UpdateSkeletonComponent(skeleton, VRSkeletalMotionRange_WithoutController, bones, eBone_Count);
    }

    void Buttons(bool s, bool m, bool g, bool trig, float px, float py, bool pclick) {
        auto in = VRDriverInput();
        Fingers(trig, g);
        bool touch = px != 0 || py != 0 || pclick;
        in->UpdateBooleanComponent(sys, s, 0);
        in->UpdateBooleanComponent(menu, m, 0);
        in->UpdateBooleanComponent(grip, g, 0);
        in->UpdateBooleanComponent(trigClick, trig, 0);
        in->UpdateScalarComponent(trigValue, trig ? 1.0f : 0.0f, 0);
        in->UpdateScalarComponent(padX, px, 0);
        in->UpdateScalarComponent(padY, py, 0);
        in->UpdateBooleanComponent(padTouch, touch, 0);
        in->UpdateBooleanComponent(padClick, pclick, 0);
    }
};

// ---------------------------------------------------------------- provider

class Provider : public IServerTrackedDeviceProvider {
    Hmd *hmd = nullptr;
    Wand *wand[2] = {};
    Input input;
    Body body;
    float sens = 0.0025f, moveSpeed = 1.5f;
    std::chrono::steady_clock::time_point last;

public:
    EVRInitError Init(IVRDriverContext *ctx) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(ctx);
        sens = SettingF("mouseSensitivity", sens);
        moveSpeed = SettingF("headMoveSpeed", moveSpeed);
        body.standHeight = body.head.y = SettingF("standingHeight", 1.7f);
        hmd = new Hmd();
        wand[0] = new Wand(true);
        wand[1] = new Wand(false);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-hmd", TrackedDeviceClass_HMD, hmd);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-left", TrackedDeviceClass_Controller, wand[0]);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-right", TrackedDeviceClass_Controller, wand[1]);
        last = std::chrono::steady_clock::now();
        StartWindows(hmd->wx, hmd->wy, hmd->ww, hmd->wh);
        Log("vremu: ready. Press F8 to capture the mouse.\n");
        return VRInitError_None;
    }
    void Cleanup() override {
        delete hmd; delete wand[0]; delete wand[1];  // the swap chain goes before its window
        StopRawMouse();
        hmd = nullptr; wand[0] = wand[1] = nullptr;
        VR_CLEANUP_SERVER_DRIVER_CONTEXT();
    }
    const char *const *GetInterfaceVersions() override { return k_InterfaceVersions; }
    bool ShouldBlockStandbyMode() override { return true; }  // a still desk "headset" must not doze off
    void EnterStandby() override {}
    void LeaveStandby() override {}

    void RunFrame() override {
        auto now = std::chrono::steady_clock::now();
        double dt = std::min(std::chrono::duration<double>(now - last).count(), 0.1);
        last = now;

        VREvent_t ev;
        while (VRServerDriverHost()->PollNextEvent(&ev, sizeof ev)) {}

        PollInput(input);
        const Input &in = input;

        // Mouse: look, or with Alt/Z held, move the right/left hand in the view plane.
        int handMouse = in.key(K_ALT) ? 1 : in.key(K_Z) ? 0 : -1;
        if (handMouse >= 0) {
            V3 &h = body.hand[handMouse];
            h.x = std::clamp(h.x + in.mouseDx * 0.0008, -0.6, 0.6);
            h.y = std::clamp(h.y - in.mouseDy * 0.0008, -0.7, 0.4);
        } else {
            body.yaw -= in.mouseDx * sens;
            body.pitch = std::clamp(body.pitch - in.mouseDy * sens, -1.5, 1.5);
        }

        // R/F: push the right hand out / pull it in (reach).
        double reach = (in.key(K_R) ? -1 : 0) + (in.key(K_F) ? 1 : 0);
        body.hand[1].z = std::clamp(body.hand[1].z + reach * dt * 0.8, -0.75, -0.15);

        // Home: stand back up at the center of the play area, looking ahead.
        if (in.key(K_HOME)) { body.head.x = body.head.z = 0; body.yaw = body.pitch = 0; }

        // WASD / PgUp / PgDn: physically walk the body (room-scale), so it works in every game
        // and in the SteamVR dashboard. C toggles crouch.
        static bool cWas = false;
        bool c = in.key(K_C);
        if (c && !cWas) body.crouched = !body.crouched;
        cWas = c;
        V3 step{double(in.key(K_D) - in.key(K_A)), 0, double(in.key(K_S) - in.key(K_W))};
        step = rotate(body.yaw, 0, step);
        body.head.x += step.x * moveSpeed * dt;
        body.head.z += step.z * moveSpeed * dt;
        body.standHeight += (in.key(K_PGUP) - in.key(K_PGDN)) * dt * 0.5;
        double targetY = body.crouched ? body.standHeight * 0.6 : body.standHeight;
        body.head.y += (targetY - body.head.y) * std::min(1.0, dt * 10);

        hmd->pose = MakePose(body.head, quat(body.yaw, body.pitch));

        // Hands sit in the view frame and aim at the point 10 m ahead of the eyes, so what
        // you point at is what's under the screen center.
        V3 target = add(body.head, rotate(body.yaw, body.pitch, {0, 0, -10}));
        for (int i = 0; i < 2; i++) {
            V3 pos = add(body.head, rotate(body.yaw, body.pitch, body.hand[i]));
            double hy = body.yaw, hp = body.pitch;
            aim(sub(target, pos), hy, hp);
            wand[i]->pose = MakePose(pos, quat(hy, hp));
        }

        // Left wand: arrows = trackpad (the game's own locomotion), Shift = pad click, E trigger,
        // Q grip, Tab menu.
        float lx = float(in.key(K_RIGHT) - in.key(K_LEFT)), ly = float(in.key(K_UP) - in.key(K_DOWN));
        wand[0]->Buttons(false, in.key(K_TAB), in.key(K_Q), in.key(K_E), lx, ly, in.key(K_SHIFT));
        // Right wand: LMB trigger, RMB grip, IJKL trackpad, MMB/Space pad click, Enter menu,
        // Esc system button (opens and closes the SteamVR dashboard).
        float rx = float(in.key(K_L) - in.key(K_J)), ry = float(in.key(K_I) - in.key(K_K));
        wand[1]->Buttons(in.key(K_ESC), in.key(K_ENTER), in.key(M_RIGHT), in.key(M_LEFT), rx, ry,
                         in.key(M_MIDDLE) || in.key(K_SPACE));

        auto host = VRServerDriverHost();
        if (hmd->id != k_unTrackedDeviceIndexInvalid) host->TrackedDevicePoseUpdated(hmd->id, hmd->pose, sizeof(DriverPose_t));
        for (Wand *w : wand)
            if (w->id != k_unTrackedDeviceIndexInvalid) host->TrackedDevicePoseUpdated(w->id, w->pose, sizeof(DriverPose_t));
    }
};

static Provider g_provider;

VREMU_EXPORT void *HmdDriverFactory(const char *name, int *ret) {
    if (std::strcmp(name, IServerTrackedDeviceProvider_Version) == 0) return &g_provider;
    if (ret) *ret = VRInitError_Init_InterfaceNotFound;
    return nullptr;
}
