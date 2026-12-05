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
#include <string>
#include <cmath>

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

// Key bindings. The game loop asks about actions (R_FWD is "step forward in the room", whatever key that is
// bound to). Rebound in the window's Controls > Key bindings, saved as driver_vremu/key_<id>.
// F8 (capture) and F11 (fullscreen) are fixed, so a bad binding can't lock you in.
enum {
    R_FWD, R_BACK, R_LEFT, R_RIGHT, K_C, K_PGUP, K_PGDN, K_HOME, K_ALT, K_Z, K_R, K_F,
    M_LEFT, M_RIGHT, M_MIDDLE, K_SPACE, K_I, K_K, K_J, K_L, K_ENTER, K_ESC,
    P_UP, P_DOWN, P_LEFT, P_RIGHT, K_SHIFT, K_E, K_Q, K_TAB, K_COUNT
};
struct Key { const char *id; const wchar_t *what; int def; std::atomic<int> vk; };
static Key g_keys[K_COUNT] = {
    // Arrows walk your body around the 4x4 m room (room-scale: no walls, no stairs).
    {"roomForward", L"Room: step forward", VK_UP}, {"roomBack", L"Room: step back", VK_DOWN},
    {"roomLeft", L"Room: step left", VK_LEFT}, {"roomRight", L"Room: step right", VK_RIGHT},
    {"crouch", L"Crouch (toggle)", 'C'}, {"taller", L"Stand taller", VK_PRIOR}, {"shorter", L"Stand shorter", VK_NEXT},
    {"recenter", L"Recenter view", VK_HOME},
    {"moveRightHand", L"Hold: mouse moves the right hand", VK_LMENU}, {"moveLeftHand", L"Hold: mouse moves the left hand", 'Z'},
    {"reachOut", L"Right hand: reach out", 'R'}, {"reachIn", L"Right hand: pull in", 'F'},
    {"rightTrigger", L"Right trigger", VK_LBUTTON}, {"rightGrip", L"Right grip", VK_RBUTTON},
    {"rightPadClick", L"Right trackpad click", VK_MBUTTON}, {"rightPadClick2", L"Right trackpad click (second key)", VK_SPACE},
    {"rightPadUp", L"Right trackpad up", 'I'}, {"rightPadDown", L"Right trackpad down", 'K'},
    {"rightPadLeft", L"Right trackpad left", 'J'}, {"rightPadRight", L"Right trackpad right", 'L'},
    {"rightMenu", L"Right menu button", VK_RETURN}, {"system", L"System button (SteamVR dashboard)", VK_ESCAPE},
    // WASD is the game's own movement (left trackpad), which climbs stairs and stops at walls.
    {"moveForward", L"Move forward (left trackpad up)", 'W'}, {"moveBack", L"Move back (left trackpad down)", 'S'},
    {"moveLeft", L"Move left (left trackpad left)", 'A'}, {"moveRight", L"Move right (left trackpad right)", 'D'},
    {"leftPadClick", L"Left trackpad click", VK_LSHIFT}, {"leftTrigger", L"Left trigger", 'E'},
    {"leftGrip", L"Left grip", 'Q'}, {"leftMenu", L"Left menu button", VK_TAB},
};

static void LoadKeys() {
    for (Key &k : g_keys) k.vk = SettingI((std::string("key_") + k.id).c_str(), k.def);
}
static void SaveKey(Key &k, int vk) {
    k.vk = vk;
    VRSettings()->SetInt32(kSection, (std::string("key_") + k.id).c_str(), vk);
}

static std::wstring KeyName(int vk) {
    switch (vk) {
    case VK_LBUTTON: return L"Left mouse button";
    case VK_RBUTTON: return L"Right mouse button";
    case VK_MBUTTON: return L"Middle mouse button";
    case VK_XBUTTON1: return L"Mouse button 4";
    case VK_XBUTTON2: return L"Mouse button 5";
    case VK_LMENU: return L"Left Alt";
    case VK_RMENU: return L"Right Alt";
    case VK_LSHIFT: return L"Left Shift";
    case VK_RSHIFT: return L"Right Shift";
    case VK_LCONTROL: return L"Left Ctrl";
    case VK_RCONTROL: return L"Right Ctrl";
    }
    LONG sc = LONG(MapVirtualKeyW(UINT(vk), MAPVK_VK_TO_VSC)) << 16;
    switch (vk) {  // keys on the extended block, which GetKeyNameText would name as numpad keys
    case VK_PRIOR: case VK_NEXT: case VK_END: case VK_HOME: case VK_LEFT: case VK_UP: case VK_RIGHT:
    case VK_DOWN: case VK_INSERT: case VK_DELETE: case VK_DIVIDE: case VK_NUMLOCK: sc |= 1 << 24;
    }
    wchar_t buf[64];
    return GetKeyNameTextW(sc, buf, 64) > 0 ? buf : L"Key " + std::to_wstring(vk);
}

// One frame of desktop input. Keys are only reported while the mouse is captured (F8),
// so typing in another window never presses a controller button.
struct Input {
    bool captured = false;
    double mouseDx = 0, mouseDy = 0;
    bool key(int action) const { return captured && (GetAsyncKeyState(g_keys[action].vk) & 0x8000); }
};

// Live settings the window's menus change (and save) while the game loop reads them.
static std::atomic<float> g_sens{0.0025f};
static std::atomic<bool> g_invertY{false};

// ---------------------------------------------------------------- the headset window

// The headset window, ours: the headset's frames are copied into it (Hmd::Present). It lives
// on the window thread below, together with the raw-mouse window, and has a menu bar for the
// video and control settings. Closing it does nothing; it goes away with SteamVR.
static std::atomic<HWND> g_headset{nullptr};
static std::atomic<bool> g_captured{false};  // hide the cursor over the window while captured
static HMENU g_menu = nullptr;
static double g_aspect = 16.0 / 9.0;  // the render's aspect; window resizes keep it
static const UINT WM_APP_FULLSCREEN = WM_APP + 1;
enum { ID_SIZE = 100, ID_FULLSCREEN = 110, ID_FOV = 120, ID_KEYS = 200, ID_FASTER, ID_SLOWER, ID_INVERT };
static const int kSizes[][2] = {{1280, 720}, {1600, 900}, {1920, 1080}, {2560, 1440}};
static const int kFovs[] = {90, 100, 110, 120};

static void SaveWindowRect(HWND hw) {
    if (!(GetWindowLongW(hw, GWL_STYLE) & WS_CAPTION) || IsIconic(hw) || IsZoomed(hw)) return;
    RECT r;
    GetClientRect(hw, &r);
    MapWindowPoints(hw, nullptr, reinterpret_cast<POINT *>(&r), 2);
    VRSettings()->SetInt32(kSection, "windowX", r.left);
    VRSettings()->SetInt32(kSection, "windowY", r.top);
    VRSettings()->SetInt32(kSection, "windowWidth", r.right - r.left);
    VRSettings()->SetInt32(kSection, "windowHeight", r.bottom - r.top);
}

// Borderless fullscreen on the window's monitor, and back (F11).
static void ToggleFullscreen(HWND hw) {
    static WINDOWPLACEMENT before{sizeof before};
    LONG style = GetWindowLongW(hw, GWL_STYLE);
    MONITORINFO mi{sizeof mi};
    if (style & WS_CAPTION) {
        if (!GetWindowPlacement(hw, &before) || !GetMonitorInfoW(MonitorFromWindow(hw, MONITOR_DEFAULTTONEAREST), &mi)) return;
        SetMenu(hw, nullptr);
        SetWindowLongW(hw, GWL_STYLE, (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP);
        SetWindowPos(hw, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_FRAMECHANGED);
    } else {
        SetWindowLongW(hw, GWL_STYLE, (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
        SetMenu(hw, g_menu);
        SetWindowPlacement(hw, &before);
        SetWindowPos(hw, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    }
    CheckMenuItem(g_menu, ID_FULLSCREEN, (style & WS_CAPTION) ? MF_CHECKED : MF_UNCHECKED);
}

static void SetClientSize(HWND hw, int w, int h) {
    if (!(GetWindowLongW(hw, GWL_STYLE) & WS_CAPTION)) ToggleFullscreen(hw);
    ShowWindow(hw, SW_RESTORE);
    RECT r{0, 0, w, h};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(hw));
    SetWindowPos(hw, nullptr, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
    SaveWindowRect(hw);
}

static void ShowKeyBindings(HWND owner);

static LRESULT CALLBACK HeadsetWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CLOSE: return 0;
    case WM_ERASEBKGND: return 1;
    case WM_SETCURSOR:
        if (g_captured && LOWORD(lp) == HTCLIENT) { SetCursor(nullptr); return TRUE; }
        break;
    case WM_KEYDOWN:
        if (wp == VK_F11 && !g_captured) ToggleFullscreen(hw);  // while captured, PollInput sees F11
        return 0;
    case WM_SYSKEYDOWN: case WM_SYSKEYUP: case WM_SYSCHAR:
        if (wp == VK_MENU || wp == VK_F10 || msg == WM_SYSCHAR) return 0;  // Alt moves a hand; don't open the menu
        break;
    case WM_APP_FULLSCREEN: ToggleFullscreen(hw); return 0;
    case WM_EXITSIZEMOVE: SaveWindowRect(hw); return 0;
    case WM_SIZING: {  // keep the render's aspect while dragging an edge
        RECT &r = *reinterpret_cast<RECT *>(lp), frame{0, 0, 0, 0};
        AdjustWindowRectExForDpi(&frame, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(hw));
        int fw = frame.right - frame.left, fh = frame.bottom - frame.top;
        int cw = r.right - r.left - fw, ch = r.bottom - r.top - fh;
        if (wp == WMSZ_TOP || wp == WMSZ_BOTTOM) cw = int(ch * g_aspect + 0.5);
        else ch = int(cw / g_aspect + 0.5);
        if (wp == WMSZ_TOP || wp == WMSZ_TOPLEFT || wp == WMSZ_TOPRIGHT) r.top = r.bottom - ch - fh;
        else r.bottom = r.top + ch + fh;
        if (wp == WMSZ_LEFT || wp == WMSZ_TOPLEFT || wp == WMSZ_BOTTOMLEFT) r.left = r.right - cw - fw;
        else r.right = r.left + cw + fw;
        return TRUE;
    }
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id >= ID_SIZE && id < ID_SIZE + 4) SetClientSize(hw, kSizes[id - ID_SIZE][0], kSizes[id - ID_SIZE][1]);
        if (id == ID_FULLSCREEN) ToggleFullscreen(hw);
        if (id >= ID_FOV && id < ID_FOV + 4) {
            VRSettings()->SetFloat(kSection, "horizontalFovDegrees", float(kFovs[id - ID_FOV]));
            CheckMenuRadioItem(g_menu, ID_FOV, ID_FOV + 3, id, MF_BYCOMMAND);
            MessageBoxW(hw, L"The new field of view applies the next time SteamVR starts.", L"vremu", MB_OK | MB_ICONINFORMATION);
        }
        if (id == ID_KEYS) ShowKeyBindings(hw);
        if (id == ID_FASTER || id == ID_SLOWER) {
            g_sens = g_sens * (id == ID_FASTER ? 1.25f : 0.8f);
            VRSettings()->SetFloat(kSection, "mouseSensitivity", g_sens);
        }
        if (id == ID_INVERT) {
            g_invertY = !g_invertY;
            VRSettings()->SetBool(kSection, "invertMouseY", g_invertY);
            CheckMenuItem(g_menu, ID_INVERT, g_invertY ? MF_CHECKED : MF_UNCHECKED);
        }
        return 0;
    }
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

static HMENU MakeMenu(float fovDeg) {
    HMENU video = CreatePopupMenu(), controls = CreatePopupMenu(), bar = CreateMenu();
    for (int i = 0; i < 4; i++)
        AppendMenuW(video, MF_STRING, ID_SIZE + i, (L"Window " + std::to_wstring(kSizes[i][0]) + L" x " + std::to_wstring(kSizes[i][1])).c_str());
    AppendMenuW(video, MF_STRING, ID_FULLSCREEN, L"Fullscreen\tF11");
    AppendMenuW(video, MF_SEPARATOR, 0, nullptr);
    for (int i = 0; i < 4; i++)
        AppendMenuW(video, MF_STRING, ID_FOV + i, (L"Field of view " + std::to_wstring(kFovs[i]) + L"° (next SteamVR start)").c_str());
    for (int i = 0; i < 4; i++)
        if (std::abs(kFovs[i] - fovDeg) < 0.5f) CheckMenuRadioItem(video, ID_FOV, ID_FOV + 3, ID_FOV + i, MF_BYCOMMAND);
    AppendMenuW(controls, MF_STRING, ID_KEYS, L"Key bindings...");
    AppendMenuW(controls, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(controls, MF_STRING, ID_FASTER, L"Mouse faster");
    AppendMenuW(controls, MF_STRING, ID_SLOWER, L"Mouse slower");
    AppendMenuW(controls, MF_STRING | (g_invertY ? MF_CHECKED : 0), ID_INVERT, L"Invert mouse Y");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(video), L"&Video");
    AppendMenuW(bar, MF_POPUP, UINT_PTR(controls), L"&Controls");
    return bar;
}

// Controls > Key bindings: a list of actions and their keys. Pick one, press Change (or
// double-click), then press the new key or mouse button. F8 cancels.
static HWND g_keysWnd = nullptr;
static int g_waitingFor = -1;  // action waiting for a key, or -1
static bool g_downBefore[256];
enum { IDC_LIST = 1, IDC_CHANGE, IDC_RESET, IDC_STATUS };

static void FillKeyList(HWND list) {
    int sel = int(SendMessageW(list, LB_GETCURSEL, 0, 0));
    SendMessageW(list, LB_RESETCONTENT, 0, 0);
    for (Key &k : g_keys) SendMessageW(list, LB_ADDSTRING, 0, LPARAM((std::wstring(k.what) + L"\t" + KeyName(k.vk)).c_str()));
    SendMessageW(list, LB_SETCURSEL, sel, 0);
}

static void Status(HWND dlg, const std::wstring &s) { SetDlgItemTextW(dlg, IDC_STATUS, s.c_str()); }

static LRESULT CALLBACK KeysWndProc(HWND hw, UINT msg, WPARAM wp, LPARAM lp) {
    HWND list = GetDlgItem(hw, IDC_LIST);
    switch (msg) {
    case WM_COMMAND: {
        int id = LOWORD(wp);
        if (id == IDC_CHANGE || (id == IDC_LIST && HIWORD(wp) == LBN_DBLCLK)) {
            int sel = int(SendMessageW(list, LB_GETCURSEL, 0, 0));
            if (sel < 0) { Status(hw, L"Pick an action first."); return 0; }
            g_waitingFor = sel;
            for (int vk = 1; vk < 256; vk++) g_downBefore[vk] = GetAsyncKeyState(vk) & 0x8000;
            Status(hw, std::wstring(L"Press the new key or mouse button for \"") + g_keys[sel].what + L"\". F8 cancels.");
            SetTimer(hw, 1, 15, nullptr);
        }
        if (id == IDC_RESET) {
            for (Key &k : g_keys) SaveKey(k, k.def);
            FillKeyList(list);
            Status(hw, L"All keys are back to the defaults.");
        }
        return 0;
    }
    case WM_TIMER:  // watch every key and mouse button for a new press
        for (int vk = 1; vk < 256 && g_waitingFor >= 0; vk++) {
            bool down = GetAsyncKeyState(vk) & 0x8000;
            bool fresh = down && !g_downBefore[vk];
            g_downBefore[vk] = down;
            // Skip the generic Shift/Ctrl/Alt codes; their left/right versions are reported too.
            if (!fresh || vk == VK_SHIFT || vk == VK_CONTROL || vk == VK_MENU) continue;
            KillTimer(hw, 1);
            if (vk == VK_F8 || vk == VK_F11) {
                Status(hw, vk == VK_F8 ? L"Cancelled." : L"F11 is fullscreen; pick another key.");
            } else {
                SaveKey(g_keys[g_waitingFor], vk);
                Status(hw, std::wstring(g_keys[g_waitingFor].what) + L": " + KeyName(vk));
                FillKeyList(list);
            }
            g_waitingFor = -1;
        }
        return 0;
    case WM_CLOSE: KillTimer(hw, 1); g_waitingFor = -1; DestroyWindow(hw); return 0;
    case WM_DESTROY: g_keysWnd = nullptr; return 0;
    }
    return DefWindowProcW(hw, msg, wp, lp);
}

static void ShowKeyBindings(HWND owner) {
    if (g_keysWnd) { SetForegroundWindow(g_keysWnd); return; }
    HINSTANCE inst = GetModuleHandleW(nullptr);
    static bool registered = false;
    if (!registered) {
        WNDCLASSW kc{};
        kc.lpfnWndProc = KeysWndProc;
        kc.hInstance = inst;
        kc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));  // IDC_ARROW
        kc.hbrBackground = GetSysColorBrush(COLOR_BTNFACE);
        kc.lpszClassName = L"vremu_keys";
        registered = RegisterClassW(&kc) != 0;
    }
    UINT dpi = GetDpiForWindow(owner);
    auto px = [dpi](int v) { return MulDiv(v, int(dpi), 96); };
    RECT r{0, 0, px(520), px(560)};
    AdjustWindowRectExForDpi(&r, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU, FALSE, 0, dpi);
    RECT o;  // centered over the headset window
    GetWindowRect(owner, &o);
    int w = r.right - r.left, h = r.bottom - r.top;
    g_keysWnd = CreateWindowExW(0, L"vremu_keys", L"vremu key bindings", WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_VISIBLE,
                                (o.left + o.right - w) / 2, std::max(o.top, (o.top + o.bottom - h) / 2), w, h, owner, nullptr, inst, nullptr);
    NONCLIENTMETRICSW ncm{sizeof ncm};
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0, dpi);
    static HFONT font = CreateFontIndirectW(&ncm.lfMessageFont);
    HWND list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", nullptr,
                                WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY | LBS_USETABSTOPS | LBS_NOINTEGRALHEIGHT,
                                px(10), px(10), px(500), px(450), g_keysWnd, HMENU(IDC_LIST), inst, nullptr);
    int tab = 125;  // dialog units: the key column
    SendMessageW(list, LB_SETTABSTOPS, 1, LPARAM(&tab));
    HWND change = CreateWindowExW(0, L"BUTTON", L"Change...", WS_CHILD | WS_VISIBLE | BS_DEFPUSHBUTTON,
                                  px(10), px(470), px(120), px(30), g_keysWnd, HMENU(IDC_CHANGE), inst, nullptr);
    HWND reset = CreateWindowExW(0, L"BUTTON", L"Reset all", WS_CHILD | WS_VISIBLE,
                                 px(140), px(470), px(120), px(30), g_keysWnd, HMENU(IDC_RESET), inst, nullptr);
    HWND status = CreateWindowExW(0, L"STATIC", L"Pick an action, then Change (or double-click it).", WS_CHILD | WS_VISIBLE,
                                  px(10), px(512), px(500), px(40), g_keysWnd, HMENU(IDC_STATUS), inst, nullptr);
    for (HWND c : {list, change, reset, status}) SendMessageW(c, WM_SETFONT, WPARAM(font), TRUE);
    FillKeyList(list);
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
static void StartWindows(int x, int y, int w, int h, float fovDeg) {
    g_aspect = double(w) / h;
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
        g_menu = MakeMenu(fovDeg);
        g_headset = CreateWindowExW(0, hc.lpszClassName, L"vremu  (F8: capture the mouse, F11: fullscreen)", WS_OVERLAPPEDWINDOW,
                                    x, y, w, h, nullptr, g_menu, inst, nullptr);
        if (g_headset) {  // now the frame can be sized for the DPI of the monitor it landed on
            RECT r{x, y, x + w, y + h};
            AdjustWindowRectExForDpi(&r, WS_OVERLAPPEDWINDOW, TRUE, 0, GetDpiForWindow(g_headset));
            SetWindowPos(g_headset, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        }
        if (!g_headset) Log("vremu: headset window failed (error %lu)\n", GetLastError());
        // SteamVR starts vrserver hidden, and Windows applies that to the process's first
        // ShowWindow; the second one is ours.
        ShowWindow(g_headset, SW_SHOWNOACTIVATE);
        ShowWindow(g_headset, SW_SHOWNOACTIVATE);

        g_rawThreadId = GetCurrentThreadId();
        MSG m;
        while (GetMessageW(&m, nullptr, 0, 0) > 0) {
            if (g_keysWnd && IsDialogMessageW(g_keysWnd, &m)) continue;
            TranslateMessage(&m);
            DispatchMessageW(&m);
        }
        if (g_keysWnd) DestroyWindow(g_keysWnd);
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
    static bool f11Was = false;
    bool f11 = GetAsyncKeyState(VK_F11) & 0x8000;
    if (f11 && !f11Was && in.captured && g_headset) PostMessageW(g_headset, WM_APP_FULLSCREEN, 0, 0);
    f11Was = f11;
    // Always drain, so movement made while released doesn't land all at once on capture.
    in.mouseDx = g_rawDx.exchange(0);
    in.mouseDy = g_rawDy.exchange(0) * (g_invertY ? -1.0 : 1.0);
    if (!in.captured) { in.mouseDx = in.mouseDy = 0; return; }
    // Keep the cursor parked on the headset window so clicks land there, not on the desktop.
    auto oldCtx = SetThreadDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    RECT r{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    if (g_headset) GetWindowRect(g_headset, &r);
    SetCursorPos((r.left + r.right) / 2, (r.top + r.bottom) / 2);
    SetThreadDpiAwarenessContext(oldCtx);
}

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
        VRBoneTransform_t bones[eBone_Count] = {};
        for (auto &b : bones) b.orientation.w = 1;  // the sample leaves the aux bones unset
        hand.ComputeSkeletonTransforms(left ? TrackedControllerRole_LeftHand : TrackedControllerRole_RightHand,
                                       {0.5f, index, rest, rest, rest}, {0, 0, 0, 0, 0}, bones);
        // The sample places the wrist for a Valve Index controller, which points (its render
        // model's "tip") 40 deg below its /pose/raw -Z. A Vive wand points along -Z, and our poses
        // aim -Z at what you look at, so turn the hand up 40 deg about X. Without this, games that
        // draw the hand from the skeleton (Half-Life: Alyx) point it at the floor.
        const float c = 0.9396926f, s = 0.3420201f;  // cos, sin of 20 deg: a 40 deg turn
        VRBoneTransform_t &w = bones[eBone_Wrist];
        HmdQuaternionf_t q = w.orientation;
        w.orientation = {c * q.w - s * q.x, c * q.x + s * q.w, c * q.y - s * q.z, c * q.z + s * q.y};
        float y = w.position.v[1], z = w.position.v[2], c2 = 0.7660444f, s2 = 0.6427876f;  // cos, sin 40
        w.position.v[1] = c2 * y - s2 * z;
        w.position.v[2] = s2 * y + c2 * z;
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
    float moveSpeed = 1.5f;
    std::chrono::steady_clock::time_point last;

public:
    EVRInitError Init(IVRDriverContext *ctx) override {
        VR_INIT_SERVER_DRIVER_CONTEXT(ctx);
        g_sens = SettingF("mouseSensitivity", g_sens);
        g_invertY = SettingB("invertMouseY", false);
        LoadKeys();
        moveSpeed = SettingF("headMoveSpeed", moveSpeed);
        body.standHeight = body.head.y = SettingF("standingHeight", 1.7f);
        hmd = new Hmd();
        wand[0] = new Wand(true);
        wand[1] = new Wand(false);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-hmd", TrackedDeviceClass_HMD, hmd);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-left", TrackedDeviceClass_Controller, wand[0]);
        VRServerDriverHost()->TrackedDeviceAdded("vremu-right", TrackedDeviceClass_Controller, wand[1]);
        last = std::chrono::steady_clock::now();
        StartWindows(hmd->wx, hmd->wy, hmd->ww, hmd->wh, hmd->fovDeg);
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
            double sens = g_sens;
            body.yaw -= in.mouseDx * sens;
            body.pitch = std::clamp(body.pitch - in.mouseDy * sens, -1.5, 1.5);
        }

        // R/F: push the right hand out / pull it in (reach).
        double reach = (in.key(K_R) ? -1 : 0) + (in.key(K_F) ? 1 : 0);
        body.hand[1].z = std::clamp(body.hand[1].z + reach * dt * 0.8, -0.75, -0.15);

        // Home: stand back up at the center of the play area, looking ahead.
        if (in.key(K_HOME)) { body.head.x = body.head.z = 0; body.yaw = body.pitch = 0; }

        // Arrows / PgUp / PgDn: physically walk the body (room-scale), so it works in every game
        // and in the SteamVR dashboard. C toggles crouch.
        static bool cWas = false;
        bool c = in.key(K_C);
        if (c && !cWas) body.crouched = !body.crouched;
        cWas = c;
        V3 step{double(in.key(R_RIGHT) - in.key(R_LEFT)), 0, double(in.key(R_BACK) - in.key(R_FWD))};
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

        // Left wand: WASD = trackpad (the game's own locomotion), Shift = pad click, E trigger,
        // Q grip, Tab menu.
        float lx = float(in.key(P_RIGHT) - in.key(P_LEFT)), ly = float(in.key(P_UP) - in.key(P_DOWN));
        if (lx && ly) { lx *= 0.7071f; ly *= 0.7071f; }  // diagonals stay on the pad's unit circle
        // Moving also presses the pad: Vive games (Half-Life: Alyx among them) walk on pad click
        // and take the direction from the touch position, so touch alone never moves you.
        // ponytail: games that move on touch alone and teleport on click would teleport here;
        // add a setting if one turns up.
        wand[0]->Buttons(false, in.key(K_TAB), in.key(K_Q), in.key(K_E), lx, ly, in.key(K_SHIFT) || lx || ly);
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
