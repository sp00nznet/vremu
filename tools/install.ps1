# Registers (or with -Remove, unregisters) the vremu driver with SteamVR.
# Run from anywhere: powershell -ExecutionPolicy Bypass -File tools\install.ps1
param([switch]$Remove)
$ErrorActionPreference = 'Stop'
$driver = (Resolve-Path "$PSScriptRoot\..\driver\vremu").Path
if (-not (Test-Path "$driver\bin\win64\driver_vremu.dll")) {
    Write-Host "driver_vremu.dll isn't built yet. Build it first (README, 'Building from source')."; exit 1
}
$steam = (Get-ItemProperty HKCU:\Software\Valve\Steam -ErrorAction SilentlyContinue).SteamPath
if (-not $steam) { Write-Host "Steam isn't installed. Install it from https://store.steampowered.com/about/"; exit 1 }
# Steam keeps games in several libraries; SteamVR can be in any of them.
$libs = @($steam) + (Select-String -Path "$steam\steamapps\libraryfolders.vdf" -Pattern '"path"\s+"(.+)"' |
        ForEach-Object { $_.Matches[0].Groups[1].Value -replace '\\', '\' })
$vrpathreg = $libs | ForEach-Object { "$_\steamapps\common\SteamVR\bin\win64\vrpathreg.exe" } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $vrpathreg) {
    $a = Read-Host "SteamVR isn't installed. It's free (about 5 GB). Open Steam to install it? [y/N]"
    if ($a -eq 'y') { Start-Process 'steam://install/250820' }
    Write-Host "Run this script again once SteamVR has finished installing."; exit 1
}
if ($Remove) { & $vrpathreg removedriver $driver; Write-Host "vremu removed from SteamVR."; exit 0 }
# An older copy unzipped somewhere else would load as a second "vremu"; drop those first.
& $vrpathreg show | Select-String '^\s*vremu : (.+)$' | ForEach-Object { $_.Matches[0].Groups[1].Value.Trim() } |
        Where-Object { $_ -ne $driver } | ForEach-Object { & $vrpathreg removedriver $_; Write-Host "Removed older vremu at $_" }
& $vrpathreg adddriver $driver
Write-Host "vremu registered. Start SteamVR; press F8 in its window to capture the mouse."
& $vrpathreg show
