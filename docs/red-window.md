# The red headset window, and why vremu used debug display mode

History: since 2026-12-04 vremu is a virtual display and draws its own window
(docs/architecture.md), so none of this applies any more.

Found 2026-12-03 on SteamVR (fresh install), Windows 11, RTX 5070.

## Symptom

With the HMD reporting `IsDisplayOnDesktop() = true`, `IsDisplayRealDisplay() = false` and
`Prop_IsOnDesktop_Bool = true`, SteamVR opens a "Headset Window" at exactly our
`GetWindowBounds`, but the window is solid dark red (RGB about 123,0,0). It stays red with
focus, and with a scene app submitting frames. The compositor is healthy the whole time:

```
[Info] - Headset display is on desktop
...
[Info] - Total..................   721 presents.    0 dropped.  112 reprojected
```

and the client API says tracking is fine (`getCurrentFadeColor` is dark blue-gray, all three
devices `TrackingResult_Running_OK`). So the red is the compositor's choice, not a broken present.

## Fix

Do what Valve's `simplehmd` sample does:

```cpp
VRProperties()->SetBoolProperty(c, Prop_IsOnDesktop_Bool, false);
VRProperties()->SetBoolProperty(c, Prop_DisplayDebugMode_Bool, true);
```

Now the compositor renders into an ordinary window. Two catches, both handled in
`src/driver.cpp` `PlaceWindow`:

- The window ignores `GetWindowBounds`. It opens at **half** the reported size, centered on
  the primary monitor (1280x720 bounds gave a 640x360 window at 640,360 on a 1920x1080 screen).
- Resizing it in the first second or two, while the compositor is still starting up, leaves it
  1280x65535 and drawing nothing. Resizing it after that works. So the driver finds the window
  (`FindWindowW(nullptr, L"Headset Window")`), waits 3 s, then sets position and size once per
  new window. After that the user can move and resize it.

## How it was tested

Without touching the real screens (REPO_RULES section 13): offstage `hold 1920x1080` makes a
virtual monitor, the window bounds point at it, ffmpeg `ddagrab=output_idx=<n>` grabs frames.
A whole-monitor window can't be captured this way (it goes independent-flip and the grab sees
stale pixels), so test with a window smaller than the monitor.
