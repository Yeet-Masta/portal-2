# Run portal2.exe under gdb non-interactively and collect everything needed to
# debug a failed start: gdb output (OutputDebugString warnings, crash location,
# backtraces of all threads) and the engine console log.
#
#   powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1
#   powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1 -Map sp_a1_intro2 -Extra "-nosound"
#   powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1 -NoMap      # main menu only
#
# Output: build_windows\game\debug_run.log (gdb) and build_windows\game\portal2\console.log
# (engine console, from -condebug). The tail of both is printed at the end.

param(
    [string]$Map = "sp_a1_intro1",
    [switch]$NoMap,
    [string]$Extra = "",
    [int]$TimeoutSec = 0   # >0: kill the game after this many seconds (for unattended runs)
)

$ErrorActionPreference = "Stop"
$Game = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "..\build_windows\game"))
$Exe = Join-Path $Game "portal2.exe"
if (-not (Test-Path $Exe)) { Write-Error "$Exe not found. Build first: python build.py all" }
if (-not (Get-Command gdb -ErrorAction SilentlyContinue)) { Write-Error "gdb not on PATH (w64devkit/MSYS2 ship it)" }

$log = Join-Path $Game "debug_run.log"
$con = Join-Path $Game "portal2\console.log"
Remove-Item -ErrorAction SilentlyContinue $log, $con

$gameArgs = @("-game", "portal2", "-novid", "-windowed", "-w", "1280", "-h", "720", "-condebug")
if ($Extra) { $gameArgs += $Extra.Split(" ", [System.StringSplitOptions]::RemoveEmptyEntries) }
if (-not $NoMap) { $gameArgs += @("+map", $Map) }

# On a crash gdb stops, prints the faulting frame, then these commands run. After a
# clean exit the bt commands just report "No stack".
$gdbArgs = @(
    "-batch",
    "-ex", "set pagination off",
    "-ex", "set print thread-events off",
    "-ex", "run",
    "-ex", "echo \n===== CRASH: backtrace =====\n",
    "-ex", "bt 60",
    "-ex", "echo \n===== registers =====\n",
    "-ex", "info registers rip rsp rbp rax rcx rdx",
    "-ex", "echo \n===== disassembly at crash =====\n",
    "-ex", "x/6i `$pc",
    "-ex", "echo \n===== all threads =====\n",
    "-ex", "thread apply all bt 25",
    "--args", $Exe
) + $gameArgs

Write-Host "Running: gdb $($gameArgs -join ' ')"
Push-Location $Game
try {
    $p = Start-Process -FilePath "gdb" -ArgumentList ($gdbArgs | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) `
        -NoNewWindow -PassThru -RedirectStandardOutput $log -RedirectStandardError "$log.err"
    if ($TimeoutSec -gt 0) {
        if (-not $p.WaitForExit($TimeoutSec * 1000)) {
            Write-Warning "Timeout after $TimeoutSec s: killing portal2.exe (game was still running = it did not crash at startup)"
            Get-Process portal2 -ErrorAction SilentlyContinue | Stop-Process -Force
            $p.WaitForExit()
        }
    } else {
        $p.WaitForExit()
    }
} finally {
    Pop-Location
}
if (Test-Path "$log.err") { Get-Content "$log.err" | Add-Content $log; Remove-Item "$log.err" }

Write-Host "`n===== gdb (warnings / crash), filtered: $log ====="
Get-Content $log | Where-Object { $_ -notmatch '^\[(New Thread|Thread .* exited)' } | Select-Object -Last 120
if (Test-Path $con) {
    Write-Host "`n===== console.log (last 80 lines): $con ====="
    Get-Content $con | Select-Object -Last 80
} else {
    Write-Host "`n(no console.log: the engine stopped before its console started)"
}
