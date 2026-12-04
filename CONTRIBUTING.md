# Contributing

Bug reports and pull requests are welcome.

## Reporting a problem

Open an issue with: the game, what you did, what happened, and the vremu lines from SteamVR's
log (`Steam\logs\vrserver.txt`, search for `vremu:`).

## Pull requests

1. Build and test (README, "Step by step"): `cmake --build build` and `ctest --test-dir build`.
2. Try the change in SteamVR, and say which game you tried it in.
3. Keep `README.md`, `CHANGELOG.md` (under Unreleased) and `docs/` true to what the code does.

## Code you may not bring in

vremu is MIT. Don't contribute code copied from, or written while reading, GPL, LGPL, AGPL or
MPL projects, or projects with no license. That includes OpenVR-InputEmulator, OpenComposite,
VRto3D and Venture. Valve's OpenVR SDK (BSD-3), ALVR (MIT) and other permissive projects are
fine with their notice kept: add a row to `NOTICE` and the license text under `LICENSES/`.

Write in American English.
