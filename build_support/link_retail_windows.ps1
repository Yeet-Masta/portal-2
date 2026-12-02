# Link a retail Portal 2 install (Steam) into build_windows\game so our
# 64-bit build can run with the real game content.
#
#   powershell -ExecutionPolicy Bypass -File build_support\link_retail_windows.ps1
#   powershell -ExecutionPolicy Bypass -File build_support\link_retail_windows.ps1 -Retail "D:\SteamLibrary\steamapps\common\Portal 2"
#
# Directories become junctions (no admin rights needed). Files inside portal2\
# become hard links (same drive) or are copied. The retail bin\ folders are
# NEVER linked: they hold the 32-bit retail binaries and would replace ours.
# cfg\ is copied (the game writes config.cfg there) and SAVE\ is skipped, so
# nothing is written into the Steam install.

param(
    [string]$Retail = "C:\Program Files (x86)\Steam\steamapps\common\Portal 2",
    [string]$Game = (Join-Path $PSScriptRoot "..\build_windows\game")
)

$ErrorActionPreference = "Stop"
$Game = [System.IO.Path]::GetFullPath($Game)

if (-not (Test-Path (Join-Path $Retail "portal2\pak01_dir.vpk"))) {
    Write-Error "No Portal 2 install at '$Retail'. Pass -Retail `"<path to ...\steamapps\common\Portal 2>`"."
}
if (-not (Test-Path (Join-Path $Game "portal2.exe"))) {
    Write-Error "'$Game\portal2.exe' not found. Build first: python build.py all"
}

$skip = @("bin", "portal2", "sdk_tools", "_CommonRedist")
$copyDirs = @("cfg")
$skipInGame = @("bin", "SAVE", "console.log")

function Link-Dir($src, $dst) {
    if (Test-Path $dst) { return }
    New-Item -ItemType Junction -Path $dst -Target $src | Out-Null
    Write-Host "  junction  $dst"
}

# Top-level content folders: portal2_dlc1, portal2_dlc2, update, platform, ...
foreach ($d in Get-ChildItem -Directory $Retail) {
    if ($skip -contains $d.Name) { continue }
    Link-Dir $d.FullName (Join-Path $Game $d.Name)
}

# portal2\ itself is ours (it holds our portal2\bin); link its contents in.
$gp = Join-Path $Game "portal2"
New-Item -ItemType Directory -Force -Path $gp | Out-Null
foreach ($e in Get-ChildItem (Join-Path $Retail "portal2")) {
    if ($skipInGame -contains $e.Name) { continue }
    $dst = Join-Path $gp $e.Name
    if (Test-Path $dst) { continue }
    if ($e.PSIsContainer) {
        if ($copyDirs -contains $e.Name) {
            Copy-Item -Recurse $e.FullName $dst
            Write-Host "  copied    $dst"
        } else {
            Link-Dir $e.FullName $dst
        }
    } else {
        try {
            New-Item -ItemType HardLink -Path $dst -Target $e.FullName | Out-Null
            Write-Host "  hardlink  $dst"
        } catch {
            Copy-Item $e.FullName $dst
            Write-Host "  copied    $dst"
        }
    }
}

# Direct3D 9 extension runtime (d3dx9_43.dll) from the DirectX June 2010 redist.
$sys = Join-Path $env:WINDIR "System32\d3dx9_43.dll"
if (-not (Test-Path $sys)) {
    $redist = Get-ChildItem -Recurse -Filter DXSETUP.exe (Join-Path $Retail "_CommonRedist") -ErrorAction SilentlyContinue | Select-Object -First 1
    Write-Warning "d3dx9_43.dll is not installed. Run the DirectX June 2010 redist$(if ($redist) { ": $($redist.FullName)" } else { ' (Microsoft DirectX End-User Runtime)' })"
}

Write-Host ""
Write-Host "Done. Run:"
Write-Host "  cd `"$Game`""
Write-Host "  .\portal2.exe -game portal2 -novid -windowed -w 1280 -h 720 -condebug +map sp_a1_intro1"
