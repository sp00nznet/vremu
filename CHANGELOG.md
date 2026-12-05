# Changelog

## [Unreleased]

### Added
- README: tested-games table (King Kaiju and Pierhead Arcade work).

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
