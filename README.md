# Portal 2 — Native Apple Silicon (ARM64) macOS Slopport

> [!CAUTION]
> **AI SLOP WARNING**
> This port was vibe-coded / agent-ported at breakneck speed from the leaked 32-bit Portal 2 source tree to **native 64-bit ARM64 macOS (Apple Silicon)** with zero regard for upstream cleanliness. Expect cursed 64-bit casts, duct-taped stubs, `#if 0` crimes, and "it compiles and runs so ship it" energy. Do **not** use this as a reference for clean C++ engineering.

## What Actually Works

Surprisingly, a lot of the game is genuinely playable natively on Apple Silicon (no Rosetta, no Wine, no Crossover):

- **Native ARM64 macOS binaries** (`portal2_osx`, `engine.dylib`, `client.dylib`, `server.dylib`, `materialsystem.dylib`, `stdshader_dx9.dylib`, `scenefilecache.dylib`, etc.) built via [build_macos.py](build_macos.py).
- **Real 64-bit Physics via [VPhysics-Jolt](https://github.com/misyltoad/VPhysics-Jolt) (`JoltPhysics`)** replacing the missing 32-bit Havok `vphysics`:
  - Cubes, gravity, picking up/dropping cubes (`E`), on-demand cube droppers
  - Floor buttons, pedestal buttons, triggers, elevators & level transitions
  - Walking/shooting through portals
- **Choreographed scenes (`scenes.image`)** fixed for 64-bit (`CRC32_t` stride bug), so dialogue, subtitles, and scripted sequences (Wheatley, GLaDOS wakeup, etc.) actually play.
- **Native 2560x1600 Retina fullscreen** support + FPS counter (`cl_showfps 2`).
- **Chapter 1** Maybe more works? its mostly testing that needs to be done for the rest of the game.

## Known Limitations / Quirks

- **No audio yet** (`-nosound` by default; Miles `vaudio_miles` is 32-bit proprietary and not ported).
- **No Bink video** (`g_pBIK` is `NULL`-guarded; elevator/background `.bik` screens don't play video).
- **No Steam / Co-op / Puzzle Maker** (`-UPORTAL2_PUZZLEMAKER`, `NO_STEAM`).
- **Must pass `-glmdisablemtgl`** on Apple Silicon macOS to avoid random `GLEngine` MTGL startup heap-corruption crashes (already handled in the launch scripts).

## Building

Requires Xcode Command Line Tools + Homebrew (`sdl2`, `freetype`, `fontconfig`, `jpeg-turbo`, `libpng`), a local copy of Portal 2's retail game assets (`portal2/`), and `VPhysics-Jolt` cloned into `thirdparty/vphysics-jolt`.

```bash
# Build all targets (default: -O1 -g for fast incremental builds)
python3 build_macos.py all

# Build specific targets
python3 build_macos.py server client engine vphysics

# Clean/force rebuild everything
python3 build_macos.py -f all
```

## Running

```bash
# Interactive level selector (with human-readable chapter/chamber names + windowed/full-res choice)
./start-test.sh

# Launch a specific map directly
./start-test.sh sp_a1_wakeup

# Launch full-res 2560x1600 fullscreen with uncapped FPS counter
./start-fullres.sh sp_a1_intro5
```
