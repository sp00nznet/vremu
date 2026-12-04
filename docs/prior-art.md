# Prior art

What already exists, checked 2026-12-03. Licenses are from each repo's GitHub license field;
check the file headers before taking anything (REPO_RULES section 3).

## The same goal: VR games without a headset

| Project | License | Notes |
|---|---|---|
| [DiscreteTom/openxr-simulator-rs](https://github.com/DiscreteTom/openxr-simulator-rs) | MIT | OpenXR runtime in a desktop window, D3D11, mouse look, two emulated controllers. OpenXR only, so it can't run Alyx (OpenVR). Closest to an OpenXR fallback we might build. |
| [FlexW/puppetxr](https://github.com/FlexW/puppetxr) | MIT | OpenXR simulator runtime with keyboard and mouse, record and replay, deterministic. Also OpenXR only. |
| Monado (freedesktop GitLab) | BSL-1.0 | OpenXR runtime, Linux first. Its "qwerty" driver is keyboard/mouse headset + controllers. Permissive, so readable, but OpenXR. |
| Meta XR Simulator, Windows Mixed Reality simulator | proprietary | Developer tools. Neither runs SteamVR games. |
| Driver4VR, VRidge, Trinus | commercial | Phone or Kinect "headsets". Not open. |
| [oneup03/VRto3D](https://github.com/oneup03/VRto3D) | **LGPL-3.0** | OpenVR driver for 3D monitors, played with gamepad. The closest thing to vremu. Copyleft: not read. |
| [matzman666/OpenVR-InputEmulator](https://github.com/matzman666/OpenVR-InputEmulator) | **GPL-3.0** | Virtual controllers. Not read. |
| r57zone/OpenVR-driver-for-DIY | **GPL-3.0** | Not read. |
| [Villagers654/Venture](https://github.com/Villagers654/Venture) | **GPL-3.0** | Runs Quest games on PC VR. Still needs a headset, so it's a different problem. Not read. |

## Building blocks we can use

| Project | License | Use |
|---|---|---|
| [ValveSoftware/openvr](https://github.com/ValveSoftware/openvr) | BSD-3-Clause | `openvr_driver.h` (vendored), the driver samples (`simplehmd`, `simplecontroller`, `handskeletonsimulation`) and `hellovr_*` test apps. |
| [alvr-org/ALVR](https://github.com/alvr-org/ALVR) | MIT | A production OpenVR driver: virtual HMD, controllers, skeletal hands. Good reference for Index-style hand emulation. |
| [mbucchia/OpenXR-Toolkit](https://github.com/mbucchia/OpenXR-Toolkit), [VirtualDesktop-OpenXR](https://github.com/mbucchia/VirtualDesktop-OpenXR) | MIT | OpenXR runtime and layer references. |
| [KhronosGroup/OpenXR-SDK-Source](https://github.com/KhronosGroup/OpenXR-SDK-Source) | Apache-2.0 | OpenXR loader and `hello_xr`. |

## Why an OpenVR driver first

Half-Life: Alyx speaks OpenVR (SteamVR), not OpenXR. A SteamVR driver gets SteamVR's
compositor, input binding UI and controller models for free and runs every SteamVR title.
An OpenXR runtime would only serve OpenXR-native games (OpenComposite, which bridges OpenVR to
OpenXR, is GPL).

## License audit

mitaudit scan, 2026-12-03, before going public: 8 hits, all triaged. The BSD-3 license text
(`LICENSES/`), this file and `architecture.md` naming GPL projects as not read (reference only),
and `red-window.md` mentioning ffmpeg as a capture tool (not linked). Verdict: clean.

## Test ladder

1. SteamVR Home (comes with SteamVR): the window, head and hands.
2. The Lab (free, ~6.6 GB): Longbow and Xortex test two-handed aim and buttons.
3. Half-Life: Alyx: the goal.
