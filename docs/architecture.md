# Architecture

One shared library, `driver_vremu.dll` (`src/driver.cpp`), loaded by SteamVR's `vrserver`
from the driver folder `driver/vremu` (manifest + default settings + `bin/<platform>`).

## Parts

- **Provider** (`IServerTrackedDeviceProvider`). Adds three devices at `Init`, then every
  `RunFrame` (called by vrserver at roughly display rate) polls desktop input, moves the
  "body" and pushes three poses.
- **Hmd** (`ITrackedDeviceServerDriver` + `IVRDisplayComponent` + `IVRVirtualDisplay`). A
  virtual display, the way wireless headsets work: the compositor renders each frame into a
  shared texture and calls `Present`; the driver opens it on its own D3D11 device (same GPU,
  via `Prop_GraphicsAdapterLuid_Uint64`), copies it into a flip swap chain on its own
  "Headset Window", and presents without waiting for vsync. `GetTimeSinceLastVsync` and
  `WaitForPresent` run on the driver's clock at `refreshRate` (default: the monitor's rate), so
  frame pacing doesn't depend on any monitor. No distortion.

  Until 2026-12-04 the headset was a desktop display in debug display mode
  (docs/red-window.md). There the compositor timed frames off the monitor under its window; on
  a 60 Hz 4K NVIDIA monitor it presented each frame ~19 times (~300 ms) before moving on, and
  Half-Life: Alyx, waiting on that clock, drew a frame only now and then while SteamVR
  reprojected the stale one.
- **Wand x2**. Vive wands: the input profile, render model and controller type that ship in
  SteamVR's own `htc` driver, so every game's existing wand bindings work without anything
  of ours. Reported as `/proximity` always on so games don't pause.

## Why mono by default

Flat play wants one image. With `monoView` both eyes get the whole window as their output
viewport and IPD is 0, so both eye renders are the same picture and the second simply
overwrites the first. Stereo (side by side) stays available for 3D displays.

## Why hands aim at a point, not along the view

Each hand sits at an offset from the eyes (right hand 20 cm right, 25 cm down). Pointing it
parallel to the view would put every shot 20 cm right of the screen center. Instead each hand
is rotated to aim at the point 10 m along the view ray (`vmath.h` `aim`), so what's under the
center of the screen is what you hit.

## Input

Windows: `GetAsyncKeyState` for keys and buttons, polled inside vrserver, and raw input for
mouse movement: a message-only window on its own thread registers for WM_INPUT with
`RIDEV_INPUTSINK`, so it gets device counts (no pointer acceleration) whichever window has
focus. The window thread also owns the headset window. The cursor is still parked on the
headset window (and hidden there) so clicks land there. All input is
ignored until F8 captures the mouse. Keys are looked up through a bindings table (`g_keys`:
action id, label, default key), which the Controls > Key bindings window edits and saves as
`key_<id>`; F8 and F11 are fixed.

## Where the knowledge came from

Valve's OpenVR SDK header and its public documentation and wiki (BSD-3 / public docs). No
GPL driver source was read or used (OpenVR-InputEmulator, OpenComposite and VRto3D are
copyleft; see docs/prior-art.md).
