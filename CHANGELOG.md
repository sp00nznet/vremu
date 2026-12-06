# Changelog

## [Unreleased]

## [0.2.0] - 2026-12-06

### Added
- README: tested-games table (King Kaiju and Pierhead Arcade work).
- The headset window has a menu bar. Video: window size presets, fullscreen (also F11),
  field of view. Controls: key bindings (rebind every key and mouse button), mouse
  faster/slower, invert Y. The window remembers its position and size, and keeps the
  render's aspect while resized.
- Esc presses the right controller's system button, which opens and closes the SteamVR
  dashboard. While the dashboard is open, games get no input.

### Changed
- WASD now drives the game's own movement (left trackpad, touched and pressed, since Vive
  games walk on pad click), which climbs stairs and stops at walls; the arrow keys take over
  room-scale stepping. Walking far in room-scale went through walls and never climbed stairs
  (Half-Life: Alyx left you too low to reach things).

### Fixed
- The headset is now a virtual display that draws its own window, with frame timing from
  vremu's own clock. In SteamVR's debug display mode the compositor timed frames off the
  monitor, and on a real 60 Hz monitor that broke: Half-Life: Alyx drew a frame only now and
  then, and SteamVR kept warping the stale one, so menus looked like a flat screen that
  stretched at the sides, showed upside down behind you, and never reacted.
- The refresh rate now matches the monitor the window is on (`refreshRate` 0, the new
  default) instead of a fixed 90 Hz.
- Hands point where you aim. The finger skeleton came from Valve's sample, which places the
  wrist for an Index controller (it points 40 deg below its pose); on our Vive wands Half-Life:
  Alyx drew the hands pointing at the floor, so its menu pointer and buttons missed. The
  sample's unset aux bones are now zeroed too.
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
