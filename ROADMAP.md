# Roadmap

## Next
1. ~~First run in SteamVR~~ done 2026-12-03. Next: drive the dashboard with the keyboard and mouse (F8).
2. The Lab (free) as the light test game (starts and renders, 2026-12-03; play it next): Longbow and Xortex need two-hand aim.
3. Half-Life: Alyx (starts and renders its start area, 2026-12-03): menus, gravity gloves (point + flick), shooting, reloading, climbing ladders.
   Expect to need: a "flick" key for gravity gloves, a reload gesture, Index-controller
   emulation with skeletal input if wand bindings fall short.
4. Real screenshots in the README.

## Later
- Gamepad input (XInput / SDL).
- Raw mouse input instead of cursor recentering.
- Per-game key profiles (an Alyx profile first).
- An OpenXR runtime for OpenXR-only games (the OpenVR driver covers SteamVR titles, including Alyx).

## Out of scope
- Linux. SteamVR runs there, but vremu is Windows only for now.
- macOS: no SteamVR on macOS since 2020.
- Game-specific mods or patches. vremu only pretends to be hardware.
