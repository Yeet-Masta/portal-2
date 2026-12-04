# Portal 2: Native 64-bit Windows and Linux Port

> [!CAUTION]
> **AI SLOP WARNING**
> This port was agent-ported at speed from the leaked 32-bit Portal 2 source tree to **native 64-bit x86_64 Windows and Linux**. Expect odd 64-bit casts, stubs and "it compiles and runs, ship it" code. Do **not** use it as a reference for clean C++.

You need your own retail copy of Portal 2 (Steam) for the game assets. This repository holds only code.

## Status

| Platform | Builds | Runs |
| --- | --- | --- |
| **Windows x64** (native Direct3D 9, MinGW-w64) | Yes, all targets | Yes: main menu, chapter 1 played through, sound, Bink videos |
| **Linux x86_64** (OpenGL via togl, SDL2, clang) | Yes, all targets | Not yet tested with game assets |
| macOS ARM64 (forked from [siemvk/portal-2-modern-Macos](https://github.com/siemvk/portal-2-modern-Macos)) | Legacy, no longer the focus | See the upstream fork |

## What Works

- **Native 64-bit binaries**: no Wine, no 32-bit runtime.
- **Physics via [VPhysics-Jolt](https://github.com/RaphaelIT7/VPhysics-Jolt)**, which replaces the missing 32-bit Havok `vphysics`: cubes, buttons, droppers, elevators and portals.
- **Choreographed scenes and VScript**: Wheatley and GLaDOS dialogue and scripted sequences, with 64-bit Squirrel fixes.
- **Bink videos** decoded through FFmpeg (`avi/bik_ffmpeg.cpp`), with audio.
- **Sound**: DirectSound/WASAPI on Windows, SDL on Linux, MP3 via dr_mp3.
- **Optional Vulkan renderer through [DXVK](https://github.com/doitsujin/dxvk)**:
  - On Windows it loads DXVK's `d3d9.dll`. This path is tested.
  - On Linux togl forwards to DXVK-native. This path has not run yet.

## Known Limitations

- **No Steam**: no co-op over Steam, no workshop, no achievements. LAN and offline only.
- **No Puzzle Maker**.
- Levels after chapter 1 need more testing. Please report bugs.

## Building

### Windows

Install [MSYS2](https://www.msys2.org/). In its **MINGW64** shell, run:

```bash
pacman -S --needed mingw-w64-x86_64-toolchain mingw-w64-x86_64-python git
python build.py all
```

Any x86_64 MinGW-w64 toolchain on `PATH` also works, for example w64devkit.

Output: `build_windows/game/` (`portal2.exe`, `bin/*.dll`, `portal2/bin/*.dll`).

### Linux (Ubuntu/Debian)

```bash
sudo apt install clang libsdl2-dev libfreetype-dev libfontconfig-dev libjpeg-turbo8-dev \
                 libcurl4-openssl-dev libbz2-dev uuid-dev zlib1g-dev \
                 libavformat-dev libavcodec-dev libswscale-dev libswresample-dev libavutil-dev
sudo apt install meson ninja-build glslang-tools   # optional Vulkan renderer
python3 build.py --platform linux all
```

Output: `build_linux/game/` (`portal2_linux`, `bin/*.so`, `portal2/bin/*.so`).

Build from a Linux clone, not from a copy of a Windows checkout.

## Running

Link your retail Portal 2 content next to the built game. **Never copy the retail `bin/` folders**: they are 32-bit and would replace the 64-bit builds.

**Windows**:

```powershell
powershell -ExecutionPolicy Bypass -File build_support\link_retail_windows.ps1
cd build_windows\game
.\portal2.exe -game portal2 -novid -windowed -w 1280 -h 720
```

**Linux**: see "Running With Retail Assets" in [AGENTS.md](AGENTS.md) for the symlink commands. Then run:

```bash
cd build_linux/game
./portal2_linux -game portal2 -novid -windowed -w 1280 -h 720
```

**Vulkan**: add `-vulkan` to the command line, or put `vulkan` on the first line of `portal2/cfg/renderer.txt`.

## More

- [AGENTS.md](AGENTS.md): port internals, invariants and gotchas.
- [HANDOFF_WINDOWS.md](HANDOFF_WINDOWS.md): Windows status and debugging.
