# vremu

Play SteamVR games without a VR headset. vremu is a SteamVR driver that pretends to be a
headset and two controllers: the game renders into a normal desktop window, and you look,
aim, grab and walk with the mouse and keyboard. The goal is Half-Life: Alyx played flat.

## Status

v0.1.0-dev, **alpha.** SteamVR runs on vremu: the headset window renders the SteamVR
dashboard, both controllers track and point, and an OpenVR test app's frames reach the window.
The Lab and Half-Life: Alyx both start and render. Playing them with mouse and keyboard is next (ROADMAP). Windows only for input; Linux builds
but has no mouse/keyboard input yet. macOS is out of reach: Valve dropped SteamVR for macOS in
2020, and Alyx doesn't run there.

## Screenshots

The SteamVR dashboard in the vremu window, with both emulated Vive wands and the right hand's laser:

![SteamVR dashboard in the vremu window](docs/screenshots/steamvr-dashboard.png)

The Lab's title room, running on vremu:

![The Lab in the vremu window](docs/screenshots/the-lab.png)

Half-Life: Alyx's start area (step onto the footprints), running on vremu:

![Half-Life: Alyx in the vremu window](docs/screenshots/alyx-start.png)

## Getting Started

### Quick start (Windows)

1. Install Steam, then **SteamVR** from Steam (free).
2. Download this repo and build it (below), or use a release build when there is one.
3. Double-click `Setup.cmd`. It finds SteamVR, offers to install it if it's missing, and
   registers vremu with it.
4. Start SteamVR. A window opens showing what the "headset" sees; after about 3 seconds
   vremu moves it to its configured place and size (1280x720 at 100,100).
5. Click into the window and press **F8** to capture the mouse. Press F8 again to let go.

### Step by step

1. Prerequisites: Windows 10/11, Steam, SteamVR, Visual Studio 2022 (Desktop C++), CMake 3.20+.
2. Build (from a "x64 Native Tools Command Prompt for VS 2022"):
   ```
   cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
   cmake --build build
   ctest --test-dir build
   ```
   Expected: `Linking CXX shared library ...\driver\vremu\bin\win64\driver_vremu.dll` and
   `100% tests passed`.
3. Register: `powershell -ExecutionPolicy Bypass -File tools\install.ps1`
   (`-Remove` to unregister). It runs SteamVR's own `vrpathreg adddriver driver\vremu`.
4. Start SteamVR, then the game.

Trip-ups: build from the VS developer prompt or `cl.exe` isn't found. If you also own a real
headset, unplug it or SteamVR may pick it over vremu.

## Usage

| Input | Does |
|---|---|
| F8 | Capture / release the mouse. Nothing reaches the game while released. |
| Mouse | Look (both hands follow your aim) |
| W A S D | Walk (your body moves, as in room-scale VR) |
| C | Crouch toggle. PgUp / PgDn: standing height |
| Home | Back to the middle of the play area, looking ahead |
| Hold Alt + mouse | Move the right hand. Hold Z + mouse: the left hand |
| R / F | Push the right hand out / pull it in |
| Left / right click | Right trigger / right grip |
| Middle click or Space | Right trackpad click |
| I J K L | Right trackpad |
| Enter | Right menu button |
| Arrow keys | Left trackpad (the game's own locomotion: smooth move or teleport) |
| Shift | Left trackpad click |
| E / Q | Left trigger / left grip |
| Tab | Left menu button |

vremu also gives SteamVR a ready-made 4x4 m play area, so SteamVR never asks for room setup.

The controllers are reported as Vive wands, so each game's own wand bindings apply, and
SteamVR's controller binding screen can remap any of it.

Settings live in SteamVR's `steamvr.vrsettings` under `driver_vremu`
(defaults: `driver/vremu/resources/settings/default.vrsettings`): window position and size,
`monoView` (one flat view, default) or side-by-side stereo, field of view, mouse sensitivity,
standing height.

## Building from source

See Step by step above. Linux: `cmake -S . -B build && cmake --build build` puts
`driver_vremu.so` in `driver/vremu/bin/linux64`; register with SteamVR's `vrpathreg.sh adddriver`.

## License

MIT (LICENSE). Includes Valve's OpenVR driver header under BSD-3-Clause (NOTICE, LICENSES/).
