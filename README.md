# vremu

Play SteamVR games without a VR headset. vremu is a SteamVR driver that pretends to be a
headset and two controllers: the game renders into a normal desktop window, and you look,
aim, grab and walk with the mouse and keyboard. The goal is Half-Life: Alyx played flat.

## Status

v0.1.0, **alpha.** Windows 10/11 only. SteamVR runs on vremu: the headset window renders the SteamVR
dashboard, both controllers track and point, and an OpenVR test app's frames reach the window.
The Lab and Half-Life: Alyx both start and render. Playing them with mouse and keyboard is next (ROADMAP). Not supported: Linux and macOS
(Valve dropped SteamVR for macOS in 2020).

### Tested games

| Game | Result |
|---|---|
| King Kaiju | Starts and renders; both hands track. Uses SteamVR's stock Vive bindings. |
| Pierhead Arcade | Starts and renders the main menu; both hands track. Uses SteamVR's stock Vive bindings. |

Only games that use SteamVR (OpenVR) can work. Games built only for the Oculus SDK, such as
Shufflepuck Cantina Deluxe, never talk to SteamVR.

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
2. Download `vremu-v0.1.0-windows.zip` from
   [Releases](https://github.com/sp00nznet/vremu/releases/latest) and unzip it somewhere it can
   stay (SteamVR loads the driver from that folder).
3. Double-click `Setup.cmd`. It finds SteamVR, offers to install it if it's missing, and
   registers vremu with it.
4. Start SteamVR. A window opens showing what the "headset" sees, at its configured place
   and size (1280x720 at 100,100).
5. Click into the window and press **F8** to capture the mouse. Press F8 again to let go.
   Drag the window by its title bar and resize it from its edges; it reopens where you left it.
   **F11** toggles fullscreen.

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
| W A S D | Move with the game's own locomotion (left trackpad, pressed): climbs stairs, stops at walls |
| C | Crouch toggle. PgUp / PgDn: standing height |
| Home | Back to the middle of the play area, looking ahead |
| Hold Alt + mouse | Move the right hand. Hold Z + mouse: the left hand |
| R / F | Push the right hand out / pull it in |
| Left / right click | Right trigger / right grip |
| Middle click or Space | Right trackpad click |
| I J K L | Right trackpad |
| Enter | Right menu button |
| Esc | System button: opens and closes the SteamVR dashboard |
| Arrow keys | Step around the 4x4 m room (room-scale: no walls, no stairs; for small moves) |
| Shift | Left trackpad click |
| E / Q | Left trigger / left grip |
| Tab | Left menu button |

In Half-Life: Alyx, set Options > Movement to continuous so WASD walks; in its default
teleport mode the left trackpad aims a teleport instead.

Every key above can be rebound: release the mouse (F8), then **Controls > Key bindings** in
the window's menu. Pick an action, press Change, press the new key or mouse button. The
Controls menu also has mouse faster/slower and invert Y. The **Video** menu has window size
presets, fullscreen and the field of view (applies the next time SteamVR starts). F8 and F11
can't be rebound.

vremu also gives SteamVR a ready-made 4x4 m play area, so SteamVR never asks for room setup.

If the game ignores the trigger, the SteamVR dashboard is probably open somewhere around you
(SteamVR opens it on its own at times, and while it is open the game gets no input): press Esc.
If a menu ended up above or below you, press Home to look straight ahead again, then Esc twice
to bring the dashboard back in front of you.

The controllers are reported as Vive wands, so each game's own wand bindings apply, and
SteamVR's controller binding screen can remap any of it.

Settings live in SteamVR's `steamvr.vrsettings` under `driver_vremu`
(defaults: `driver/vremu/resources/settings/default.vrsettings`): window position and size,
`monoView` (one flat view, default) or side-by-side stereo, field of view, `refreshRate`
(0, the default, matches the monitor under the window), mouse sensitivity, `invertMouseY`,
standing height, and the key bindings (`key_<action>`, Windows virtual-key codes). The window's
menus write these for you.

## Building from source

See Step by step above. CI builds every push and makes the release zip from a `v*` tag
(`.github/workflows/build.yml`).

## License

MIT (LICENSE). Includes Valve's OpenVR driver header under BSD-3-Clause (NOTICE, LICENSES/).
