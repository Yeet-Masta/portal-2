# AGENTS.md

Guide for AI agents working on this **native Apple Silicon (ARM64) macOS port of Portal 2**.

## Project Layout & Build System

- **Custom build driver:** [build_macos.py](build_macos.py) builds all 45 static libs, dylibs, and `portal2_osx` natively for `arm64` macOS using Xcode clang + Homebrew (`sdl2`, `freetype`, `fontconfig`, `jpeg-turbo`, `libpng`).
- **Build outputs:** `build_macos/game/` (gitignored).
  - Engine/core dylibs: `build_macos/game/bin/` (`engine.dylib`, `vphysics.dylib`, `materialsystem.dylib`, `stdshader_dx9.dylib`, `scenefilecache.dylib`, etc.)
  - Game dylibs: `build_macos/game/portal2/bin/` (`client.dylib`, `server.dylib`, `matchmaking.dylib`)
- **Incremental builds (always prefer targeted rebuilds):**
  ```bash
  python3 build_macos.py server client engine   # fast incremental build
  python3 build_macos.py vphysics               # VPhysics-Jolt only
  python3 build_macos.py -f all                 # full force rebuild
  ```
- **Optimization flags:** `COMMON_CFLAGS` in [build_macos.py](build_macos.py) defaults to `-O1 -g` for fast iteration. For performance testing, switch to `-O3 -mcpu=native -gline-tables-only` and run `python3 build_macos.py -f all`.

## Running & Debugging

- **Interactive launcher:** [start-test.sh](start-test.sh)
  - `./start-test.sh` — interactive level selector with human-friendly chapter/chamber names + windowed/full-res choice
  - `./start-test.sh sp_a1_wakeup` — launch a specific map directly
- **Full-res benchmark launcher:** [start-fullres.sh](start-fullres.sh) (`2560x1600` fullscreen, `+cl_showfps 2 +mat_vsync 0 +fps_max 0`)
- **Logs:**
  - Stdout/stderr + crash handler backtrace: `build_macos/p2run.log`
  - Engine console log (`-condebug`): `build_macos/game/portal2/console.log`
  - macOS crash reports: `~/Library/Logs/DiagnosticReports/portal2_osx*.ips`
- **Autoexec binds:** `build_macos/game/portal2/cfg/autoexec.cfg` (`P` = teleport into chamber, `V` = noclip, `G` = give & upgrade portalgun, `cl_showfps 2`).
- **Never run `portal2_osx` tests while the user is actively playing** — `start-test.sh` runs `pkill -9 portal2_osx`.

## Critical Port Invariants & Gotchas

1. **Always pass `-glmdisablemtgl`:** Valve's `togl/linuxwin/glmgr.cpp` enables undocumented Snow Leopard `kCGLCPGCDMPEngine = 1314`, causing random `GLEngine` heap-corruption crashes on Apple Silicon macOS. Keep `-glmdisablemtgl` in all launch commands.
2. **Consistent `-UPORTAL2_PUZZLEMAKER` across `engine`, `client`, and `server`:** `engine/engine_inc.vpc` defines `PORTAL2_PUZZLEMAKER`, while `client` and `server` undefine it. [build_macos.py](build_macos.py) passes `-UPORTAL2_PUZZLEMAKER` to all three to prevent `IBaseClientDLL` vtable mismatches (e.g. ESC menu, `AutoSave_Silent`). Fallback VScript stubs (`GetMapIndexInPlayOrder`, etc.) live in `game/server/vscript_server.cpp` so retail DLC2 VScripts don't throw Squirrel errors.
3. **Physics (`VPhysics-Jolt` / `JoltPhysics`):**
   - Cloned in `thirdparty/vphysics-jolt/` (gitignored; compiled with `-std=gnu++17` + `GAME_PORTAL2`).
   - `CreateFrictionSnapshot()` is an empty stub upstream, so `JoltPhysicsObject::EnableCollisions(false)` calls `ActivateBodiesInAABox` to wake sleeping objects (e.g. on-demand cube droppers).
   - Zero-length box overlap tests (`isCollide`) use `CollideBoxVsShape` (`sCollideShapeVsShape` with `sTranslation(origin)`) so parented `SOLID_VPHYSICS` triggers work.
   - `JoltPhysicsPlayerController::MaxSpeed` uses a uniform per-axis clamp (`Max(velocity.Length(), 100.0f)`) and `OnPostSimulate` uses `GetLinearVelocity()` to avoid both cube-jump launches and getting stuck on floor bumps/buttons.
4. **64-bit LP64 Traps (macOS `long` is 8 bytes, `int` is 4 bytes):**
   - Never assume `sizeof(long) == 4`, `sizeof(CRC32_t) == 4`, `sizeof(string_t) == 4`, or `sizeof(void*) == 4`.
   - Binary on-disk structs (like `SceneImageEntry_t` in `public/scenefilecache/sceneimagefile.h`), `SaveRestore` `gSizes` (`game/shared/saverestore.cpp`), `bf_write`/`bf_read`, `SendProp`/`RecvProp`, and `CTSListBase` (`public/tier0/tslist.h`) have all required explicit 64-bit fixes. Watch for similar LP64 bugs when investigating new issues.
5. **Missing Proprietary Dependencies:**
   - **No Bink (`g_pBIK == NULL`):** Always null-guard `g_pBIK` dereferences.
   - **No Miles Audio (`vaudio_miles`):** Game currently launches with `-nosound`.
   - **No Steam (`NO_STEAM`):** Runs in LAN/offline mode.
6. **Git & Sandbox:**
   - Default push remote is `origin` (`siemvk/portal-2.git`), **not** `upstream` (`3kh0/portal-2.git`).
   - Compilation runs inside the sandbox; launching `portal2_osx`, reading symlinked retail Steam assets/maps, reading `DiagnosticReports`, and writing `.git/` require running outside the sandbox.
   - When reverting a single file inside the sandbox, `git show HEAD:<path> > <path>` works without `.git/index.lock`.
