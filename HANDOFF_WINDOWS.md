# Handoff: get the Windows x64 build of Portal 2 running

You are a Claude Code instance running **on the user's Windows laptop**, in their clone of this repo
(e.g. `C:\Users\<user>\Github\portal-2-modern`). The previous agent worked in a Linux cloud container:
it could cross-compile the Windows build but could never run it. You can. Your job is the run/debug
loop: **build → run under gdb → read the crash or log → fix → push → repeat**, until the game reaches
the main menu and loads `sp_a1_intro1`.

Read [AGENTS.md](AGENTS.md) first, especially "Critical Port Invariants" and the "Windows x64" section.
This file is the short version plus where things stand now.

## Setup on this machine

- Toolchain: **w64devkit** (MinGW-w64 GCC, `gdb`, `make`) on `PATH`, plus Python 3 and git. Use its
  shell (`w64devkit.exe`) or make sure `gcc`, `g++`, `ar`, `gdb` resolve in yours.
- Retail game: Steam's Portal 2 install (default
  `C:\Program Files (x86)\Steam\steamapps\common\Portal 2`). Its content is linked into
  `build_windows\game` by `build_support\link_retail_windows.ps1` (already run once; re-run it if
  `build_windows\game\portal2\pak01_dir.vpk` is missing). Never copy or link the retail `bin\` folders.
- `d3dx9_43.dll` must be installed (DirectX June 2010 runtime); the link script warns if it isn't.

## The loop

```bash
git pull origin main
python build.py all                 # incremental; -k to keep going past failures, -f <target> to force
```

```powershell
powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1                 # +map sp_a1_intro1
powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1 -NoMap          # main menu only
powershell -ExecutionPolicy Bypass -File build_support\debug_windows.ps1 -TimeoutSec 90  # unattended
```

`debug_windows.ps1` runs `portal2.exe` under `gdb -batch` with `-condebug` and writes:

- `build_windows\game\debug_run.log`: everything gdb saw. Engine `Warning()`s arrive as gdb
  `warning:` lines (OutputDebugString); on a crash, the faulting frame, `bt`, registers, the
  instruction at `$pc`, and backtraces of all threads.
- `build_windows\game\portal2\console.log`: the engine console (`Msg()`s are only here, not in gdb).

It prints the tail of both. The game is a GUI app with no console window: if it "does nothing", it
exited; check these two files. If the user is playing or watching the game, don't kill it.

## Where it stands (newest last)

All 53 Windows targets build and link. The fixes so far, each found by running on this laptop:

1. Windows SDK case-alias headers used `#include_next` (self-include on a case-insensitive FS).
2. w64devkit has no zlib: build.py fetches and builds it (`zlib` target).
3. build.py matches `.vpc` file names case-insensitively on every host (Windows compiled
   `vgui2/src/Surface.cpp`, which Linux cross builds silently skipped); fixed that file for Win64.
4. `CEngineAPI::Connect` requires `IAvi` on Windows: build `valve_avi.dll`, and the launcher loads it
   (`AVI_VIDEO` defined for `launcher` on Windows). Connect now says which interface is missing.
5. build.py recompiles when a file's compile command changes (`<obj>.cmd` hash), not only on mtime.
6. One heap: no `memoverride.cpp` on MinGW, so tier0's `g_pMemAlloc` uses the CRT heap
   (`tier0/memstd.cpp`, `COMPILER_GCC` branch); vgui_controls' `_heapmin` check is MSVC-only.
7. `meshdx8.cpp` `FillPreTessPatchIB`: `pIndices[UINT(0) - 1]` indexed +4 GB on 64-bit.
8. VTF header: GCC under `#pragma pack(1)` drops `VectorAligned`'s alignment, so MinGW now uses the
   explicitly padded (POSIX) layout (`VTF_HEADER_EXPLICIT_PADDING` in `public/vtf/vtf.h`).
9. `CPortalLeaderboardManager` dtor null-guards `m_pKVChallengeMapNames`.
10. The silent shutdown: `server.dll`'s `DllMain` (`game/server/h_export.cpp`) returned FALSE because
    of a 32-bit `sizeof(inputfunc_t) == sizeof(int)` check, so `LoadLibrary` failed with
    `ERROR_DLL_INIT_FAILED` (1114) and `CModAppSystemGroup::Create` → `ServerDLL_Load` failed.
11. `CPropFadeUIPanel` (`engine/perfuipanel.cpp`) read past its 3-entry label array (loop bound
    `PERF_TOOL_COUNT`).
12. **Null `this`:** Valve code tests `if ( !this )` (`KeyValues::FindKey`) and calls
    `p->deleteThis()` on NULL, which MSVC tolerates. GCC 6+/clang assume `this != NULL` and delete
    those checks, so build.py now passes `-fno-delete-null-pointer-checks` everywhere. (One call site,
    `LoadHudTextures` in `game/client/hud.cpp`, was also null-guarded before this was found.)

Debugging tip: gdb file:line breakpoints on a function's failure `return false;` lines find a silent
failure fast (`break sys_dll2.cpp:2135` with `set breakpoint pending on`, then `bt`). To see why a DLL
won't load, `LoadLibraryW` it from a child PowerShell and read `GetLastWin32Error()`.

13. VScript member-function bindings (`public/vscript/vscript_templates.h`): MinGW took the MSVC
    member-pointer branch (MinGW defines `MSVC`), found no MSVC layout for GCC's 16-byte Itanium
    member pointer and stored NULL, so the first script call into e.g. `CBaseEntity::GetScriptScope`
    jumped to 0. The Itanium (`POSIX`) path is now used for `COMPILER_GCC` too.
14. `Hunk_AllocNameAlignedClear_` (`engine/modelloader.cpp`) aligned with `( unsigned long )pMem`,
    which is 32-bit on Windows: crash in `Mod_LoadFaces` whenever the hunk sat above 4 GB
    (under gdb it was often below, so it looked intermittent). Uses `uintp` now.

15. **No sound** ("File is missing from disk/repository" for every .wav): `FileNameHandle_t` is a
    `void *` but `CUtlFilenameSymbolTable` built it from a 4-byte `{path, file}` struct, so its top
    half was stack garbage and equal names gave unequal handles (audio source cache lookups all
    missed). `FileNameHandleInternal_t` is padded to pointer size (`public/tier1/utlsymbol.h`).
    Affects every 64-bit build, Linux included.
16. Paint gel never rendered (`Didn't find particle function render_blobs`): build.py ignored
    unquoted `$Macro` values, so particles.vpc's `USE_BLOBULATOR` was dropped. Fixed in `parse_vpc`.
17. `stdshader_dbg` is built now (`DebugLuxels`, `mat_luxels`, ...).
18. Plain `.ttf` custom fonts register (retail lists `resource/linux_fonts/*.ttf`); `[$DECK]` is a
    known-false KeyValues conditional.
19. Save/restore: `FIELD_FUNCTION` is two pointers wide under any GCC (`public/datamap.h`), and
    `PhysBlockHeader_t::pWorldObject` is saved as `FIELD_INTEGER64` on 64-bit. Saving printed
    "Field m_pfnMoveDone is using the wrong FIELD_ type!".
20. Raw mouse input (`m_rawinput 1`) was dead: the `WM_INPUT` handler read into a fixed 40-byte
    buffer, the 32-bit `sizeof(RAWINPUT)`. It now asks `GetRawInputData` for the size first
    (`inputsystem/inputsystem.cpp`). This also fixed laptop trackpad mouselook.
21. Smaller fixes: unsupported main-menu buttons no longer leave a gap, localization files with
    escape sequences or a missing closing brace still load, `load_recent_checkpoint` is handled,
    and the launcher declares DPI awareness.

**Where it is now:** main menu, save and load, and these maps load and run without a crash:
`sp_a1_intro1`, `sp_a1_intro3`, `sp_a2_laser_intro`, `sp_a2_bridge_intro`, `sp_a3_jump_intro`
(gel). The user has played it by hand, mouse and trackpad. Next: a long play session.
`prop_weighted_cube ... has no model name!` is retail behaviour (the cube precaches before
`SetCubeType()` picks its model).

Testing tips:
- `build.py` relinks every DLL each run. While the game runs (e.g. the user is playing), its DLLs
  are locked: build only the targets you changed, after renaming the locked DLL aside
  (`Rename-Item server.dll server.dll.old` works on a loaded DLL).
- To see the game, capture its window with `PrintWindow(hwnd, hdc, 3)` (client area + DirectX
  content); a desktop screenshot shows whatever window is on top.
- `+developer 1` shows `DevWarning`s (e.g. audio cache misses) in the gdb log.

When the game only crashes *without* gdb, start it normally and attach after a few seconds
(`gdb -batch -p <pid> -ex continue -ex bt`): address-space layout differs under `gdb run`.

Harmless warnings you'll see every run:
- `Can't find steam.dll`: Steam is off (`NO_STEAM`).
- `bogus file type 'new_sound_scripts_must_go_below_here'`: a divider in retail's sound manifest.
- `Convar ... has conflicting FCVAR_CHEAT flags`: client/engine definitions disagree.
- `VerifyDefaultVideoConfig ... updating`: first run.

## What breaks on Win64 + MinGW (look here first)

- **LLP64:** on Windows `long`/`DWORD`/`ULONG` are **32-bit** while pointers are 64-bit (on Linux
  `long` is 64-bit, so Linux doesn't hit these). Look for pointer ↔ `long`/`int`/`DWORD` casts,
  `GWL_*`/`SetWindowLong` (use `*LongPtr`/`GWLP_*`), unsigned 32-bit arithmetic used as an offset
  (fix 7), `%d`/`%x` with pointers or `size_t`.
- **GCC vs MSVC layout:** `#pragma pack` + `__declspec(align)` and base-class tail padding differ.
  Any on-disk or network struct with a `#if !defined( POSIX )` (MSVC) layout branch is suspect (fix 8).
  Check with `offsetof`/`sizeof` against the file format.
- **`_WIN32` code that is really `_MSC_VER` code:** SEH, inline asm, CRT debug hooks, `memoverride`
  assumptions, MSVC-only class-layout tricks. Gate on `COMPILER_MSVC` and give MinGW the portable path.
  Note MinGW defines `MSVC` too (tier0 uses it to mean "Win32 sync primitives"); see AGENTS.md.
- **Proprietary pieces are missing:** no Bink (null-guard `g_pBIK`), no Steam, no Miles (dr_mp3
  replacement), no Havok (Jolt). Retail code paths that assume them must fail soft.

## Rules

- **Commit and push straight to `main`** (`git push origin HEAD:main`) after each working fix; the
  user wants that, not feature branches or PRs. Small commits with a message explaining the bug.
- The Linux build must keep working (another agent tests it): keep changes `#ifdef`-gated
  (`COMPILER_GCC`, `_WIN32`, `COMPILER_MSVC`) when they shouldn't affect other platforms.
- Many sources are **CRLF and/or Latin-1**. Edit byte-preserving; don't let an editor convert line
  endings or re-encode.
- Fix root causes over band-aids, but a null-guard on a shutdown/cleanup path is fine.
- Keep [AGENTS.md](AGENTS.md)'s Windows section current, and update "Where it stands" above as you go.
- Don't commit build output (`build_windows/`) or fetched deps (`thirdparty/vphysics-jolt/`,
  `thirdparty/mapbase-rr/`, `build_support/deps/`).

## Done means

1. `portal2.exe -game portal2 -windowed` reaches the main menu.
2. `+map sp_a1_intro1` loads and you can walk around; then smoke-test the maps listed in AGENTS.md
   (`sp_a1_intro2` cube/button, `sp_a1_intro3` portal gun, `sp_a2_bridge_intro`, an `sp_a3_*` gel map).
3. Then save/load, sound, and the ESC menu.
