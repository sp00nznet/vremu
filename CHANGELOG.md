# Changelog

## [Unreleased]

### Added
- README: tested-games table (King Kaiju and Pierhead Arcade work).
- Esc presses the right controller's system button, which opens and closes the SteamVR
  dashboard. While the dashboard is open, games get no input.

### Fixed
- The headset's refresh rate now matches the monitor its window is on (`refreshRate` 0, the
  new default). It was a fixed 90 Hz while SteamVR drew at the monitor's 60 Hz, and
  Half-Life: Alyx then stopped sending frames after its first one: SteamVR kept warping that
  one frame, so the menu looked like a flat screen that stretched at the sides, appeared
  upside down behind you, and never reacted.
- The controllers now have hand skeletons (Valve's BSD-3 hand-simulation sample: index
  finger on the trigger, the rest on the grip). Half-Life: Alyx drives its hands and menu
  pointer from the skeleton; without one its hands stayed put and its menus couldn't be used.
- Mouse look reads raw mouse input. Reading the cursor picked up Windows pointer
  acceleration (about 3x), which snapped the view to the floor or sky, so menus were placed
  overhead and looked upside down; it also lost movement and misbehaved on mixed-DPI desktops.

## [0.1.0] - 2026-12-03

### Added
- SteamVR driver with a desktop-window headset (mono or stereo) and two Vive-wand controllers.
- Mouse look, hand placement and reach, keyboard buttons and trackpads, room-scale walking, crouch.
- The driver places the compositor's window itself (SteamVR ignores the reported bounds).
- `Setup.cmd` / `tools/install.ps1` to register the driver with SteamVR.
- Tested: the SteamVR dashboard, The Lab and Half-Life: Alyx start and render in the vremu window.

### Changed
- WASD walks the body; the arrow keys drive the left trackpad (game locomotion). Home recenters.

### Fixed
- Mouse look drifting into a spin toward the floor on mixed-DPI desktops.
- SteamVR asking for room setup when a game starts: the driver provides a play area.
- Solid red headset window: the HMD now uses debug display mode (docs/red-window.md).
