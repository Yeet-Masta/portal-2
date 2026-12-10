#!/usr/bin/env python3
"""
Cross-platform (Linux x86_64 / Windows x64) build driver for the Portal 2 port.

    python3 build.py --platform linux all
    python3 build.py --platform windows tier0 vstdlib      # MinGW-w64 cross build
    python3 build.py --platform linux -f server client      # force rebuild

Outputs go to build_<platform>/game/ (gitignored).

The "Critical Port Invariants" from AGENTS.md are carried over here:
  * -UPORTAL2_PUZZLEMAKER on engine, client AND server (IBaseClientDLL vtable must match).
  * NO_STEAM for client/server/matchmaking, steam_api is a local stub.
  * VPhysics-Jolt is cloned at a pinned commit and patched from
    thirdparty/patches/vphysics-jolt-portal2.patch, built with -std=gnu++17 + GAME_PORTAL2.
  * No Bink / Miles: vaudio_miles is the dr_mp3 replacement.
  * Linux: togl is built with DXVK_BRIDGE (optional Vulkan renderer, `-vulkan`); the
    `dxvk` target builds DXVK-native's libdxvk_d3d9.so with meson/ninja.
"""

import argparse
import hashlib
import concurrent.futures
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
SUPPORT_DIR = ROOT / "build_support"
STUB_DIR = SUPPORT_DIR / "stubs"

# ResponseRules runtime (rule parser/matcher). Retail Portal 2 links a prebuilt
# Windows-only .lib; Mapbase ships the Source SDK-licensed source of the same
# runtime (from the Alien Swarm SDK). We compile it against this tree's headers.
RR_DIR = ROOT / "thirdparty" / "mapbase-rr"
RR_REPO = "https://github.com/mapbase-source/source-sdk-2013"
RR_COMMIT = "757d6d80cc48df680373f81fd09c7e96a9c6e2cb"
RR_SUBDIR = "sp/src/responserules/runtime"
RR_PATCH = ROOT / "thirdparty" / "patches" / "responserules-runtime-portal2.patch"

# zlib for Windows toolchains that ship without it (e.g. w64devkit); MSYS2 and
# Debian's libz-mingw-w64-dev provide their own libz.a, which is used instead.
ZLIB_DIR = ROOT / "build_support" / "deps" / "zlib"
ZLIB_REPO = "https://github.com/madler/zlib"
ZLIB_TAG = "v1.3.1"
ZLIB_SOURCES = ["adler32", "compress", "crc32", "deflate", "gzclose", "gzlib", "gzread", "gzwrite",
                "infback", "inffast", "inflate", "inftrees", "trees", "uncompr", "zutil"]
BUNDLED_ZLIB = False

# Optional Vulkan renderer on Windows: DXVK's prebuilt d3d9.dll, copied to
# bin/dxvk/d3d9.dll and loaded by shaderapidx9 when the game runs with -vulkan.
# Set P2_NO_DXVK=1 to skip the download.
DXVK_VERSION = "3.2"
DXVK_URL = f"https://github.com/doitsujin/dxvk/releases/download/v{DXVK_VERSION}/dxvk-{DXVK_VERSION}.tar.gz"
DXVK_SHA256 = "d96bbb820d63b6a6eda58631136f16165776b2d2d6271da3f519825b27130b9d"  # of x64/d3d9.dll
DXVK_DIR = ROOT / "build_support" / "deps" / f"dxvk-{DXVK_VERSION}"

# Bink videos play through FFmpeg (avi/bik_ffmpeg.cpp in valve_avi). Linux links the
# system FFmpeg; Windows builds a small static LGPL FFmpeg (Bink decoders only).
FFMPEG_REPO = "https://github.com/FFmpeg/FFmpeg"
FFMPEG_TAG = "n7.1"
FFMPEG_SRC = ROOT / "build_support" / "deps" / "ffmpeg-src"
FFMPEG_BUILD = ROOT / "build_support" / "deps" / "ffmpeg-build"
FFMPEG_PREFIX = ROOT / "build_support" / "deps" / "ffmpeg"
FFMPEG_LIBS = ["avformat", "avcodec", "swscale", "swresample", "avutil"]
FFMPEG_CONFIGURE = [
    "--enable-static", "--disable-shared", "--disable-programs", "--disable-doc", "--disable-network",
    "--disable-autodetect", "--disable-debug", "--disable-x86asm", "--disable-everything",
    "--disable-avdevice", "--disable-avfilter", "--disable-postproc",
    "--enable-avformat", "--enable-avcodec", "--enable-swscale", "--enable-swresample",
    "--enable-decoder=bink,binkaudio_rdft,binkaudio_dct", "--enable-demuxer=bink", "--enable-protocol=file",
]

JOLT_DIR = ROOT / "thirdparty" / "vphysics-jolt"
# RaphaelIT7's fork ("fixed" branch): drag controller, IVP-style shadow clamping, friction
# snapshots, vehicle work and a much newer Jolt. Tailored to Portal 2 by JOLT_PATCH.
JOLT_REPO = "https://github.com/RaphaelIT7/VPhysics-Jolt"
JOLT_COMMIT = "cfabd9b3dcff90227ff2f342e8970fc89f2a638e"
JOLT_PATCH = ROOT / "thirdparty" / "patches" / "vphysics-jolt-portal2.patch"

# DXVK-native (Linux): optional Vulkan renderer. togl's DXVK_BRIDGE (togl/linuxwin/dxvk_bridge.cpp)
# compiles against DXVK's d3d9 headers and dlopens bin/libdxvk_d3d9.so when run with -vulkan.
DXVK_SRC_DIR = ROOT / "thirdparty" / "dxvk"
DXVK_REPO = "https://github.com/doitsujin/dxvk"
DXVK_TAG = "v3.2"
DXVK_MESON_OPTS = [
    "--buildtype=release", "-Dbuild_id=false",
    "-Denable_d3d9=true", "-Denable_d3d8=false", "-Denable_d3d10=false",
    "-Denable_d3d11=false", "-Denable_dxgi=false",
    # togl passes an SDL_Window* as the HWND: the SDL2 WSI is required.
    "-Dnative_sdl2=enabled", "-Dnative_sdl3=disabled", "-Dnative_glfw=disabled",
]

# ---------------------------------------------------------------------------
# Platform tables. PLATFORM is selected in main(); everything below reads the
# globals that configure_platform() fills in.
# ---------------------------------------------------------------------------

_COMMON_VPC_CONDS = {
    "GL": True, "PORTAL2": True, "USE_SDL": True, "SDL": True,
    "NO_STEAM": False, "NO_CEG": True,
    "OSX": False, "OSX32": False, "OSX64": False, "OSXALL": False,
    "LINUX": False, "LINUX32": False, "LINUX64": False, "LINUXALL": False,
    "WIN32": False, "WIN64": False, "WINDOWS": False, "POSIX": False,
    "X360": False, "PS3": False, "DEDICATED": False, "CYGWIN": False,
    "QT": False, "SOB": False, "INFESTED": False, "SWARM": False, "DOTA": False,
    "CSTRIKE": False, "CSTRIKE15": False, "TF": False, "HL2": False,
    "EPISODIC": False, "L4D": False, "TERROR": False, "NOFPO": False,
    "IS_LIB_PROJECT": False, "STATIC_TIER0": False, "BINK_VIDEO": False,
    "QUICKTIME_VIDEO": False, "AVI_VIDEO": False, "THEORA_VIDEO": False,
    "WEBM_VIDEO": False, "NO_X360": True, "GAMECONSOLE": False,
    "STAGING_ONLY": False, "CERT": False, "RETAIL": False,
    "DEBUG": False, "RELEASE": True,
}

PLATFORMS = {
    "linux": {
        "vpc_conds": {"LINUX": True, "LINUX64": True, "LINUXALL": True, "POSIX": True},
        "defines": [
            "GNUC", "POSIX", "_POSIX", "COMPILER_GCC", "_LINUX", "LINUX",
            "PLATFORM_64BITS", "X64BITS", "PLATFORM_POSIX",
            "USE_SDL", "DX_TO_GL_ABSTRACTION", "GL_GLEXT_PROTOTYPES",
            "NDEBUG", "_DLL_EXT=.so", "NO_CEG", "PORTAL2", "USE_POSIX_MMAP",
            "_FILE_OFFSET_BITS=64",
            # togl can forward D3D9 to DXVK-native (Vulkan) with -vulkan; OpenGL stays the default.
            # Global, because it changes the layout of togl's IUnknown (dxabstract.h).
            "DXVK_BRIDGE",
        ],
        "includes": ["/usr/include/SDL2", "/usr/include/freetype2"],
        "libdirs": [],
        "cc": "clang", "cxx": "clang++", "ar": "ar",
        "arch_flags": ["-m64", "-msse2", "-msse3", "-mssse3"],
        "pic": ["-fPIC"],
        "strip_defines": [],
        "strip_include_dirs": [],
        "dll_ext": ".so", "exe_name": "portal2_linux", "exe_ext": "",
        "tier_prefix": "lib",   # libtier0.so / libvstdlib.so like Valve's Linux builds
        "base_sys_libs": ["dl", "pthread", "rt", "m"],
        "drop_libs": [],
    },
    "windows": {
        "vpc_conds": {"WIN32": True, "WIN64": True, "WINDOWS": True, "GL": False, "USE_SDL": False, "SDL": False},
        # MinGW-w64 build using the retail Windows code paths: Win32 windowing
        # and input, native Direct3D 9 (shaderapidx9), DirectSound/XInput.
        # No SDL and no togl on Windows.
        "defines": [
            "WIN32", "_WIN32", "_WINDOWS", "WIN64", "_WIN64",
            "COMPILER_MINGW", "COMPILER_GCC", "GNUC", "MSVC",  # MSVC == "use Win32 sync primitives" in tier0
            "PLATFORM_64BITS", "X64BITS",
            "NDEBUG", "_DLL_EXT=.dll", "NO_CEG", "PORTAL2",
            "_CRT_SECURE_NO_WARNINGS", "_WIN32_WINNT=0x0601",
        ],
        "includes": [],
        "libdirs": [],
        "cc": "x86_64-w64-mingw32-gcc-posix", "cxx": "x86_64-w64-mingw32-g++-posix",
        "ar": "x86_64-w64-mingw32-ar",
        "arch_flags": ["-m64", "-msse2", "-msse3", "-mssse3"],
        "pic": ["-include", str(SUPPORT_DIR / "compat_inc" / "windows" / "mingw_compat.h")],
        # 32-bit time_t is rejected by the Win64 CRT (filesystem_stdio.vpc sets it)
        # Lint-style poison defines (strncpy=use_Q_strncpy_instead, ...) break the
        # CRT headers under GCC; MSVC only escaped them through precompiled headers.
        # The bundled 2010 DirectX SDK headers (dx9sdk/, common/dx11sdk/) clash with
        # MinGW's own, newer DirectX headers; MinGW always uses its own.
        "strip_include_dirs": ["dx9sdk/include", "common/dx11sdk"],
        "strip_defines": ["_USE_32BIT_TIME_T", "fopen", "strncpy", "_snprintf", "sprintf", "strcpy", "strcat", "vsprintf", "_vsnprintf"],
        "dll_ext": ".dll", "exe_name": "portal2", "exe_ext": ".exe",
        "tier_prefix": "",
        "base_sys_libs": ["ws2_32", "winmm", "user32", "gdi32", "advapi32", "shell32", "ole32", "oleaut32", "uuid", "psapi", "dbghelp", "imm32", "version"],
        "drop_libs": ["SDL2", "togl"],   # Windows uses Win32 + native D3D9
    },
}

HOST_WINDOWS = os.name == "nt"   # running build.py on Windows (MSYS2 / standalone MinGW-w64)

PLATFORM = None
P = None
VPC_CONDS = None
BASE_DEFINES = None
BASE_INCLUDES = None
BUILD_DIR = OBJ_DIR = LIB_DIR = GAME_DIR = BIN_DIR = PORTAL2_BIN_DIR = None
CC = CXX = AR = None

WARN_FLAGS = [
    "-fno-strict-aliasing",
    # Valve code tests `if ( !this )` (KeyValues::FindKey, ...) and relies on `delete this`
    # with a NULL this being a no-op, as MSVC does. GCC 6+ and clang assume this != NULL and
    # delete those checks; this flag keeps them.
    "-fno-delete-null-pointer-checks",
    "-Wno-deprecated-declarations", "-Wno-switch", "-Wno-unused-value",
    "-Wno-format-security", "-Wno-format", "-Wno-parentheses",
    "-Wno-unknown-pragmas", "-Wno-char-subscripts", "-Wno-sign-compare",
    "-Wno-unused-variable", "-Wno-unused-function", "-Wno-int-to-pointer-cast",
    "-Wno-pointer-to-int-cast", "-Wno-address", "-Wno-narrowing",
]
CLANG_WARN_FLAGS = [
    "-Wno-writable-strings", "-Wno-tautological-compare", "-Wno-nonportable-include-path",
    "-Wno-bitfield-constant-conversion", "-Wno-return-type-c-linkage",
    "-Wno-logical-op-parentheses", "-Wno-bitwise-op-parentheses", "-Wno-dangling-else",
    "-Wno-macro-redefined", "-Wno-pragma-pack", "-Wno-ignored-attributes",
    "-Wno-null-dereference", "-Wno-missing-braces", "-Wno-reorder",
    "-Wno-unused-private-field", "-Wno-undefined-bool-conversion", "-Wno-null-conversion",
    "-Wno-pointer-bool-conversion", "-Wno-tautological-undefined-compare",
    "-Wno-constant-logical-operand", "-Wno-int-to-void-pointer-cast",
    "-Wno-void-pointer-to-int-cast", "-Wno-unknown-warning-option",
]
CLANG_CXX_FLAGS = [
    "-Wno-expansion-to-defined", "-Wno-c++11-narrowing", "-Wno-register",
    "-Wno-invalid-offsetof", "-Wno-non-pod-varargs", "-Wno-overloaded-virtual",
    "-Wno-delete-non-virtual-dtor", "-Wno-inconsistent-missing-override",
    "-Wno-return-type", "-Wno-vexing-parse", "-Wno-enum-compare",
    "-Wno-dynamic-class-memaccess", "-Wno-reinterpret-base-class",
    "-Wno-invalid-source-encoding", "-Wno-unsequenced", "-Wno-varargs",
    "-Wno-for-loop-analysis", "-Wno-shift-negative-value", "-Wno-absolute-value",
    "-Wno-reserved-user-defined-literal", "-Wno-c++11-compat-deprecated-writable-strings",
    "-Wno-enum-constexpr-conversion", "-Wno-implicit-const-int-float-conversion",
]
GCC_CXX_FLAGS = [
    "-fpermissive", "-Wno-write-strings", "-Wno-invalid-offsetof", "-Wno-class-memaccess",
    "-Wno-return-type", "-Wno-reorder", "-Wno-literal-suffix", "-Wno-register",
    "-Wno-attributes", "-Wno-ignored-attributes", "-Wno-conversion-null",
    "-Wno-delete-non-virtual-dtor", "-Wno-template-body", "-Wno-changes-meaning",
    "-Wno-subobject-linkage", "-Wno-misleading-indentation", "-Wno-nonnull-compare",
]

COMMON_CFLAGS = []
COMMON_CXXFLAGS = []


def configure_platform(name: str, opt: bool):
    global PLATFORM, P, VPC_CONDS, BASE_DEFINES, BASE_INCLUDES
    global BUILD_DIR, OBJ_DIR, LIB_DIR, GAME_DIR, BIN_DIR, PORTAL2_BIN_DIR
    global CC, CXX, AR, COMMON_CFLAGS, COMMON_CXXFLAGS
    PLATFORM = name
    P = PLATFORMS[name]
    VPC_CONDS = dict(_COMMON_VPC_CONDS)
    VPC_CONDS.update(P["vpc_conds"])
    BASE_DEFINES = list(P["defines"])

    BUILD_DIR = ROOT / f"build_{name}"
    # -O2 objects get their own folder, so switching between --opt and normal
    # builds relinks instead of recompiling everything.
    OBJ_DIR = BUILD_DIR / ("obj_opt" if opt else "obj")
    LIB_DIR = BUILD_DIR / "lib"
    GAME_DIR = BUILD_DIR / "game"
    BIN_DIR = GAME_DIR / "bin"
    PORTAL2_BIN_DIR = GAME_DIR / "portal2" / "bin"

    BASE_INCLUDES = [
        str(SUPPORT_DIR / "compat_inc"),
        str(SUPPORT_DIR / "compat_inc" / name),
        str(ROOT / "common"),
        str(ROOT / "public"),
        str(ROOT / "public" / "tier0"),
        str(ROOT / "public" / "tier1"),
    ] + P["includes"] + [str(ROOT / "thirdparty" / "SDL2" / "include")]

    if name == "windows":
        cc, cxx, ar = find_mingw_toolchain()
    else:
        if HOST_WINDOWS:
            sys.exit("--platform linux can only be built on Linux")
        cc, cxx, ar = P["cc"], P["cxx"], P["ar"]
    CC = os.environ.get("CC", cc)
    CXX = os.environ.get("CXX", cxx)
    AR = os.environ.get("AR", ar)
    is_clang = "clang" in CXX

    optflags = ["-O2", "-g1"] if opt else ["-O1", "-g"]
    COMMON_CFLAGS = P["arch_flags"] + optflags + P["pic"] + ["-fvisibility=hidden"] + WARN_FLAGS
    if is_clang:
        COMMON_CFLAGS += CLANG_WARN_FLAGS
    COMMON_CXXFLAGS = ["-std=gnu++11"] + (CLANG_CXX_FLAGS if is_clang else GCC_CXX_FLAGS)
    if is_clang:
        COMMON_CXXFLAGS.append("-fpermissive")


def find_mingw_toolchain():
    """Locate a 64-bit MinGW-w64 gcc/g++/ar.

    Cross builds on Linux use the prefixed tools (prefer the posix thread model,
    which provides std::thread). On a Windows host (MSYS2 MINGW64/UCRT64 shell,
    or a standalone toolchain such as WinLibs/w64devkit on PATH) the tools are
    usually unprefixed: gcc/g++/ar.
    """
    candidates = [
        ("x86_64-w64-mingw32-gcc-posix", "x86_64-w64-mingw32-g++-posix", "x86_64-w64-mingw32-ar"),
        ("x86_64-w64-mingw32-gcc", "x86_64-w64-mingw32-g++", "x86_64-w64-mingw32-ar"),
    ]
    if HOST_WINDOWS:
        candidates.append(("gcc", "g++", "ar"))
    for cc, cxx, ar in candidates:
        if shutil.which(cxx) and shutil.which(cc):
            if not HOST_WINDOWS or _is_mingw64(cxx):
                return cc, cxx, (ar if shutil.which(ar) else "ar")
    hint = ("install MSYS2 and run from a MINGW64/UCRT64 shell:\n"
            "  pacman -S mingw-w64-x86_64-toolchain git python\n"
            "(or put a standalone MinGW-w64 x86_64 toolchain on PATH)" if HOST_WINDOWS else
            "install g++-mingw-w64-x86-64-posix and libz-mingw-w64-dev")
    sys.exit("No 64-bit MinGW-w64 toolchain found; " + hint)


def _is_mingw64(cxx: str) -> bool:
    try:
        out = subprocess.run([cxx, "-dumpmachine"], stdout=subprocess.PIPE, stderr=subprocess.DEVNULL,
                             text=True).stdout.strip()
    except OSError:
        return False
    return out.startswith("x86_64") and "mingw" in out


def find_mingw_runtime_dll(name: str):
    """Find a MinGW runtime DLL (e.g. libwinpthread-1.dll) for the active toolchain."""
    try:
        out = subprocess.run([CXX, f"-print-file-name={name}"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, text=True).stdout.strip()
        if out and os.path.isabs(out) and os.path.exists(out):
            return Path(out)
    except OSError:
        pass
    cxx_path = shutil.which(CXX)
    dirs = [Path(cxx_path).parent] if cxx_path else []          # MSYS2: <prefix>/bin next to g++.exe
    dirs += [Path("/usr/x86_64-w64-mingw32/lib"), Path("/usr/x86_64-w64-mingw32/bin")]  # Debian/Ubuntu cross
    dirs += [Path(d) for d in os.environ.get("PATH", "").split(os.pathsep) if d]
    for d in dirs:
        if (d / name).exists():
            return d / name
    return None


def fwd(path_or_arg) -> str:
    """Forward slashes on Windows hosts: GCC response files treat '\\' as an escape."""
    s = str(path_or_arg)
    return s.replace("\\", "/") if HOST_WINDOWS else s


def dll_name(base: str, tier_lib: bool = False) -> str:
    prefix = P["tier_prefix"] if tier_lib else ""
    return f"{prefix}{base}{P['dll_ext']}"


def git_apply(repo: Path, patch: Path, *flags, check=True) -> int:
    """`git apply` a committed patch, fed through stdin with LF line endings.

    Git for Windows' default core.autocrlf=true checks the patch out with CRLF,
    which then matches none of the (LF) lines in the fetched sources.
    """
    data = patch.read_bytes().replace(b"\r\n", b"\n")
    rc = subprocess.run(["git", "-C", str(repo), "apply", *flags, "-"], input=data,
                        stdout=subprocess.DEVNULL if not check else None,
                        stderr=subprocess.DEVNULL if not check else None).returncode
    if check and rc != 0:
        sys.exit(f"error: {patch.name} does not apply to {repo}")
    return rc


def ensure_responserules():
    """Sparse-clone the Mapbase ResponseRules runtime at a pinned commit and patch it."""
    if not (RR_DIR / RR_SUBDIR).is_dir():
        print(f"Fetching ResponseRules runtime from {RR_REPO} ...")
        subprocess.check_call(["git", "-c", "core.autocrlf=false", "clone", "--filter=blob:none", "--no-checkout", RR_REPO, str(RR_DIR)])
        subprocess.check_call(["git", "-C", str(RR_DIR), "sparse-checkout", "set", "--no-cone", RR_SUBDIR])
        subprocess.check_call(["git", "-C", str(RR_DIR), "checkout", RR_COMMIT])
    if RR_PATCH.exists() and RR_PATCH.stat().st_size:
        rc = git_apply(RR_DIR, RR_PATCH, "--reverse", "--check", check=False)
        if rc != 0:
            subprocess.check_call(["git", "-C", str(RR_DIR), "checkout", "-q", "--", "."])
            print("Applying thirdparty/patches/responserules-runtime-portal2.patch ...")
            git_apply(RR_DIR, RR_PATCH)


def rr_sources():
    d = RR_DIR / RR_SUBDIR
    return sorted(str(p.relative_to(ROOT)) for p in d.glob("*.cpp") if p.name != "stdafx.cpp") if d.is_dir() else []


def ensure_jolt():
    """Clone VPhysics-Jolt at the pinned commit and apply the Portal 2 fixes."""
    if not (JOLT_DIR / "vphysics_jolt").is_dir():
        print(f"Cloning VPhysics-Jolt into {JOLT_DIR} ...")
        subprocess.check_call(["git", "-c", "core.autocrlf=false", "clone", "--recursive", JOLT_REPO, str(JOLT_DIR)])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "checkout", JOLT_COMMIT])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "submodule", "update", "--init", "--recursive"])
    head = subprocess.run(["git", "-C", str(JOLT_DIR), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    if head != JOLT_COMMIT:
        # JOLT_REPO/JOLT_COMMIT changed (e.g. the switch to RaphaelIT7's fork): re-pin the clone.
        print(f"Re-pinning {JOLT_DIR} to {JOLT_REPO} @ {JOLT_COMMIT[:12]} ...")
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "checkout", "-q", "--", "."])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "remote", "set-url", "origin", JOLT_REPO])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "fetch", "origin", JOLT_COMMIT])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "checkout", "-q", JOLT_COMMIT])
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "submodule", "update", "--init", "--recursive"])
    # Apply patch if not already applied.
    rc = git_apply(JOLT_DIR, JOLT_PATCH, "--reverse", "--check", check=False)
    if rc != 0:
        # Patch changed since the clone was patched: start from the pinned commit again.
        subprocess.check_call(["git", "-C", str(JOLT_DIR), "checkout", "-q", "--", "."])
        print("Applying thirdparty/patches/vphysics-jolt-portal2.patch ...")
        git_apply(JOLT_DIR, JOLT_PATCH)


def ensure_dxvk_source():
    """Shallow-clone DXVK at the pinned tag (with submodules): its native d3d9 headers are
    needed to compile togl's DXVK bridge, and its sources to build libdxvk_d3d9.so."""
    if PLATFORM != "linux":
        return
    if not (DXVK_SRC_DIR / "include" / "native" / "directx" / "d3d9.h").exists():
        print(f"Cloning DXVK {DXVK_TAG} into {DXVK_SRC_DIR} ...")
        if DXVK_SRC_DIR.exists():
            shutil.rmtree(DXVK_SRC_DIR)
        subprocess.check_call(["git", "-c", "core.autocrlf=false", "clone", "--depth", "1", "--branch", DXVK_TAG,
                               "--recurse-submodules", "--shallow-submodules", DXVK_REPO, str(DXVK_SRC_DIR)])


def dxvk_tools_missing():
    return [t for t in ("meson", "ninja") if not shutil.which(t)] + \
           ([] if (shutil.which("glslang") or shutil.which("glslangValidator")) else ["glslang (glslang-tools)"])


def build_dxvk(name: str, cfg: dict, force: bool = False):
    """Build DXVK-native's d3d9 with meson/ninja and install it as bin/libdxvk_d3d9.so."""
    print(f"\nBuilding target: {name} (meson) [{PLATFORM}]")
    missing = dxvk_tools_missing()
    if missing:
        print(f"  [ERROR] {name} needs: {', '.join(missing)} (apt install meson ninja-build glslang-tools)")
        return False
    bdir = BUILD_DIR / "dxvk"
    if force and bdir.exists():
        shutil.rmtree(bdir)
    if not (bdir / "build.ninja").exists():
        subprocess.check_call(["meson", "setup", str(bdir), str(DXVK_SRC_DIR)] + DXVK_MESON_OPTS)
    if subprocess.run(["ninja", "-C", str(bdir)]).returncode != 0:
        return False
    libs = sorted(p for p in (bdir / "src" / "d3d9").glob("libdxvk_d3d9.so*") if not p.is_symlink())
    if not libs:
        print(f"  [ERROR] libdxvk_d3d9.so not found under {bdir / 'src' / 'd3d9'}")
        return False
    out = Path(cfg["output"])
    shutil.copy2(libs[0], out)
    print(f"  [OK] {libs[0].name} -> {out}")
    return True


_dir_listing_cache = {}


def resolve_case(path: Path) -> Path:
    """Return the on-disk spelling of path, matching each component case-insensitively."""
    if path.exists():
        return path
    parts = path.parts
    cur = Path(parts[0])
    for comp in parts[1:]:
        cand = cur / comp
        if not cand.exists():
            key = str(cur)
            if key not in _dir_listing_cache:
                try:
                    _dir_listing_cache[key] = {n.lower(): n for n in os.listdir(cur)}
                except OSError:
                    return path
            real = _dir_listing_cache[key].get(comp.lower())
            if real is None:
                return path
            cand = cur / real
        cur = cand
    return cur


def toolchain_has_zlib() -> bool:
    try:
        out = subprocess.run([CXX, "-print-file-name=libz.a"], stdout=subprocess.PIPE,
                             stderr=subprocess.DEVNULL, text=True).stdout.strip()
    except OSError:
        return False
    return bool(out) and os.path.isabs(out) and os.path.exists(out)


def ensure_zlib():
    """Windows: fetch zlib source (pinned tag) if the MinGW toolchain has no libz.a.

    The 'zlib' target then builds build_windows/lib/libz.a, which -lz picks up
    because the build's lib dir comes first on the link line.
    """
    global BUNDLED_ZLIB
    if PLATFORM != "windows" or (toolchain_has_zlib() and not os.environ.get("P2_BUNDLED_ZLIB")):
        return
    if not (ZLIB_DIR / "zlib.h").exists():
        print(f"Toolchain has no zlib; fetching zlib {ZLIB_TAG} into {ZLIB_DIR} ...")
        ZLIB_DIR.parent.mkdir(parents=True, exist_ok=True)
        subprocess.check_call(["git", "-c", "core.autocrlf=false", "-c", "advice.detachedHead=false", "clone",
                               "--depth", "1", "--branch", ZLIB_TAG, ZLIB_REPO, str(ZLIB_DIR)])
    BUNDLED_ZLIB = True
    BASE_INCLUDES.append(str(ZLIB_DIR))


def ensure_dxvk():
    """Windows: fetch DXVK's release tarball (pinned version and hash) and keep its x64/d3d9.dll."""
    if PLATFORM != "windows" or os.environ.get("P2_NO_DXVK"):
        return None
    dll = DXVK_DIR / "x64" / "d3d9.dll"
    if not dll.exists():
        import io, tarfile, urllib.request
        print(f"Fetching DXVK {DXVK_VERSION} (Vulkan renderer, -vulkan) from {DXVK_URL} ...")
        try:
            data = urllib.request.urlopen(DXVK_URL, timeout=120).read()
        except OSError as e:
            print(f"  [WARN] DXVK download failed ({e}); the -vulkan renderer won't be available")
            return None
        with tarfile.open(fileobj=io.BytesIO(data), mode="r:gz") as tf:
            member = next((m for m in tf.getmembers() if m.name.endswith("/x64/d3d9.dll")), None)
            if member is None:
                print("  [WARN] DXVK tarball has no x64/d3d9.dll")
                return None
            dll_bytes = tf.extractfile(member).read()
        digest = hashlib.sha256(dll_bytes).hexdigest()
        if digest != DXVK_SHA256:
            print(f"  [WARN] DXVK x64/d3d9.dll hash mismatch ({digest}); not using it")
            return None
        dll.parent.mkdir(parents=True, exist_ok=True)
        dll.write_bytes(dll_bytes)
    return dll


def short_path(p: Path) -> str:
    """Windows: 8.3 path without spaces (FFmpeg's configure rejects paths with spaces)."""
    if not HOST_WINDOWS:
        return str(p)
    import ctypes
    buf = ctypes.create_unicode_buffer(1024)
    n = ctypes.windll.kernel32.GetShortPathNameW(str(p), buf, len(buf))
    return (buf.value if n else str(p)).replace("\\", "/")


def ensure_ffmpeg():
    """Windows: fetch FFmpeg (pinned tag) and build a static Bink-only FFmpeg into build_support/deps/ffmpeg."""
    if PLATFORM != "windows":
        return
    if (FFMPEG_PREFIX / "lib" / "libavcodec.a").exists():
        return
    if not (FFMPEG_SRC / "configure").exists():
        print(f"Fetching FFmpeg {FFMPEG_TAG} (Bink video playback) into {FFMPEG_SRC} ...")
        FFMPEG_SRC.parent.mkdir(parents=True, exist_ok=True)
        subprocess.check_call(["git", "-c", "core.autocrlf=false", "-c", "advice.detachedHead=false", "clone",
                               "--depth", "1", "--branch", FFMPEG_TAG, FFMPEG_REPO, str(FFMPEG_SRC)])
    FFMPEG_BUILD.mkdir(parents=True, exist_ok=True)
    FFMPEG_PREFIX.mkdir(parents=True, exist_ok=True)
    if HOST_WINDOWS:
        toolchain = ["--target-os=mingw32", "--arch=x86_64", "--cc=gcc"]
    else:
        toolchain = ["--target-os=mingw32", "--arch=x86_64", "--enable-cross-compile",
                     "--cross-prefix=x86_64-w64-mingw32-"]
    print("Building a static Bink-only FFmpeg (one-time, a few minutes) ...")
    build_dir = short_path(FFMPEG_BUILD)
    env = os.environ.copy()
    if HOST_WINDOWS:
        # configure makes its scratch dir with `mktemp -d "$TMPDIR/ffconf.XXX"`. w64devkit's
        # busybox mktemp returns it with a backslash, which configure's `eval` then strips
        # ("...\Tempffconf.XXX"), so nothing it compiles can be found ("Sanity test failed").
        # --tempprefix skips mktemp: a fixed forward-slash, space-free dir of our own.
        tmp = FFMPEG_BUILD / "tmp"
        shutil.rmtree(tmp, ignore_errors=True)
        tmp.mkdir(parents=True, exist_ok=True)
        env["TMPDIR"] = short_path(tmp)
        toolchain = toolchain + ["--tempprefix=" + short_path(tmp) + "/ffconf"]
    subprocess.check_call(["sh", short_path(FFMPEG_SRC) + "/configure", "--prefix=" + short_path(FFMPEG_PREFIX)]
                          + toolchain + FFMPEG_CONFIGURE, cwd=build_dir, env=env)
    subprocess.check_call(["make", f"-j{os.cpu_count() or 4}"], cwd=build_dir, env=env)
    subprocess.check_call(["make", "install"], cwd=build_dir, env=env)


def eval_vpc_cond(expr: str, conds: dict) -> bool:
    if not expr or not expr.strip():
        return True
    s = expr.strip()
    if s.startswith("[") and s.endswith("]"):
        s = s[1:-1].strip()
    if not s:
        return True

    def repl(m):
        name = m.group(1)
        return "True" if conds.get(name, False) else "False"

    s = re.sub(r"\$([A-Za-z0-9_]+)", repl, s)
    s = s.replace("&&", " and ").replace("||", " or ").replace("!", " not ")
    try:
        return bool(eval(s, {"__builtins__": {}}, {}))
    except Exception:
        return False


def strip_comments(text: str) -> str:
    # Remove /* ... */ and // ... comments while preserving strings
    out = []
    i = 0
    n = len(text)
    in_str = False
    while i < n:
        c = text[i]
        if in_str:
            out.append(c)
            if c == "\\" and i + 1 < n:
                out.append(text[i + 1])
                i += 2
                continue
            if c == '"':
                in_str = False
            i += 1
        else:
            if c == '"':
                in_str = True
                out.append(c)
                i += 1
            elif c == "/" and i + 1 < n and text[i + 1] == "/":
                while i < n and text[i] != "\n":
                    i += 1
            elif c == "/" and i + 1 < n and text[i + 1] == "*":
                i += 2
                while i + 1 < n and not (text[i] == "*" and text[i + 1] == "/"):
                    i += 1
                i += 2
            else:
                out.append(c)
                i += 1
    return "".join(out)


def parse_vpc(vpc_path: Path, extra_conds=None):
    """Parse a .vpc file and return dict of files, defines, includes, libs, frameworks."""
    conds = dict(VPC_CONDS)
    if extra_conds:
        conds.update(extra_conds)

    macros = {
        "SRCDIR": str(ROOT),
        "OUTBINDIR": str(BIN_DIR),
        "LIBPUBLIC": str(LIB_DIR),
        "LIBCOMMON": str(LIB_DIR),
        "_DLL_EXT": P["dll_ext"],
        "_IMPLIB_EXT": P["dll_ext"],
        "_IMPLIB_PREFIX": "lib",
        "_STATICLIB_EXT": ".a",
        "_STATICLIB_PREFIX": "lib",
    }

    files = []
    excluded = set()
    defines = []
    includes = []
    libs = []
    sys_libs = []
    frameworks = []

    def expand_macros(val: str) -> str:
        for _ in range(5):
            def repl(m):
                k = m.group(1)
                return macros.get(k, m.group(0))
            new_val = re.sub(r"\$([A-Za-z0-9_]+)", repl, val)
            if new_val == val:
                break
            val = new_val
        return val

    def resolve_path(p: str, cur_dir: Path) -> Path:
        p = expand_macros(p).replace("\\", "/")
        if os.path.isabs(p):
            return Path(os.path.normpath(p))
        return Path(os.path.normpath(str(cur_dir / p)))

    visited = set()

    def process_file(fpath: Path):
        fpath = fpath.resolve()
        if fpath in visited or not fpath.exists():
            return
        visited.add(fpath)
        cur_dir = fpath.parent
        raw = strip_comments(fpath.read_text(encoding="utf-8", errors="ignore"))
        # Join backslash-continued lines
        raw = re.sub(r"\\\s*\r?\n", " ", raw)

        lines = raw.splitlines()
        # Stack of (active_bool, block_type, file_ref)
        active_stack = [(True, "root", None)]
        pending_cond = None
        pending_type = None
        pending_file = None

        for line in lines:
            s = line.strip()
            if not s:
                continue

            # Extract trailing condition [...] if present
            cond_expr = None
            m_cond = re.search(r"(\[[^\]]+\])\s*$", s)
            if m_cond:
                cond_expr = m_cond.group(1)
                s_no_cond = s[:m_cond.start()].strip()
            else:
                s_no_cond = s

            if s_no_cond == "{":
                parent_active = active_stack[-1][0]
                this_active = parent_active and (pending_cond if pending_cond is not None else True)
                active_stack.append((this_active, pending_type or "block", pending_file))
                pending_cond = None
                pending_type = None
                pending_file = None
                continue
            elif s_no_cond == "}":
                if len(active_stack) > 1:
                    active_stack.pop()
                pending_cond = None
                pending_type = None
                pending_file = None
                continue

            cur_active = active_stack[-1][0]
            cond_ok = eval_vpc_cond(cond_expr, conds) if cond_expr else True

            # Block headers
            if re.match(r"^\$(Configuration|Project|Folder|Compiler|Linker|General|PreBuildEvent|PreLinkEvent|PostBuildEvent|SNCCompiler|Librarian)\b", s_no_cond, re.I):
                m_cfg = re.match(r'^\$Configuration\s+"([^"]+)"', s_no_cond, re.I)
                if m_cfg:
                    cfg_name = m_cfg.group(1).lower()
                    if cfg_name == "debug":
                        cond_ok = False
                pending_cond = cond_ok
                pending_type = "cfg"
                pending_file = None
                continue

            if not (cur_active and cond_ok):
                pending_cond = False
                pending_type = None
                pending_file = None
                continue

            # $ExcludedFromBuild "Yes"
            m = re.match(r'^\$ExcludedFromBuild\s+"([^"]+)"', s_no_cond, re.I)
            if m and m.group(1).lower() == "yes":
                for _, _, fref in reversed(active_stack):
                    if fref is not None:
                        for fp in (fref if isinstance(fref, list) else [fref]):
                            excluded.add(fp)
                        break
                continue

            # $Macro
            # (values may be unquoted: particles.vpc has `$Macro EXTRADEFINES USE_BLOBULATOR`)
            m = re.match(r'^\$Macro\s+([A-Za-z0-9_]+)\s+(?:"([^"]*)"|([^\s"]+))', s_no_cond, re.I)
            if m:
                k, v = m.group(1), m.group(2) if m.group(2) is not None else m.group(3)
                if k == "SRCDIR":
                    macros[k] = str((cur_dir / v.replace("\\", "/")).resolve())
                else:
                    macros[k] = expand_macros(v)
                continue

            # $Include
            m = re.match(r'^\$Include\s+"([^"]+)"', s_no_cond, re.I)
            if m:
                inc_path = resolve_path(m.group(1), cur_dir)
                # Skip base vpc boilerplate that just sets up MSVC/GCC defaults
                if inc_path.parent.name == "vpc_scripts" and inc_path.name.startswith("source_"):
                    continue
                process_file(inc_path)
                continue

            # -$File (exclude)
            if re.match(r'^-\$File\b', s_no_cond, re.I):
                for q in re.findall(r'"([^"]+)"', s_no_cond):
                    p = resolve_path(q, cur_dir)
                    excluded.add(p)
                continue

            # $File (supports multiple quoted paths on one logical line)
            if re.match(r'^\$File\b', s_no_cond, re.I):
                fpaths = []
                for q in re.findall(r'"([^"]+)"', s_no_cond):
                    p = resolve_path(q, cur_dir)
                    fpaths.append(p)
                    ext = p.suffix.lower()
                    if ext in (".cpp", ".c", ".cc", ".cxx", ".mm", ".m"):
                        files.append(p)
                pending_cond = True
                pending_type = "file"
                pending_file = fpaths
                continue

            # $PreprocessorDefinitions
            m = re.match(r'^\$PreprocessorDefinitions\s+"([^"]+)"', s_no_cond, re.I)
            if m:
                val = expand_macros(m.group(1))
                for tok in val.split(";"):
                    tok = tok.strip()
                    if tok and tok != "$BASE" and not tok.startswith("$"):
                        defines.append(tok)
                continue

            # $AdditionalIncludeDirectories
            m = re.match(r'^\$AdditionalIncludeDirectories\s+"([^"]+)"', s_no_cond, re.I)
            if m:
                val = expand_macros(m.group(1))
                for tok in val.split(";"):
                    tok = tok.strip().strip('"')
                    if tok and tok != "$BASE" and not tok.startswith("$"):
                        includes.append(str(resolve_path(tok, cur_dir)))
                continue

            # $Lib / $ImpLib
            m = re.match(r'^\$(Lib|ImpLib)\s+"?([^"\s]+)"?', s_no_cond, re.I)
            if m:
                lib_name = expand_macros(m.group(2)).replace("\\", "/")
                lib_name = os.path.basename(lib_name)
                if lib_name.startswith("lib"):
                    lib_name = lib_name[3:]
                for suf in (".lib", ".a", ".dylib", ".so"):
                    if lib_name.endswith(suf):
                        lib_name = lib_name[:-len(suf)]
                libs.append(lib_name)
                continue

            # $SystemLibraries
            m = re.match(r'^\$SystemLibraries\s+"([^"]+)"', s_no_cond, re.I)
            if m:
                for tok in re.split(r"[;\s]+", m.group(1)):
                    tok = tok.strip()
                    if tok:
                        sys_libs.append(tok)
                continue

            # $SystemFrameworks
            m = re.match(r'^\$SystemFrameworks\s+"([^"]+)"', s_no_cond, re.I)
            if m:
                for tok in re.split(r"[;\s]+", m.group(1)):
                    tok = tok.strip()
                    if tok:
                        frameworks.append(tok)
                continue

    process_file(vpc_path)

    # Deduplicate preserving order and removing excluded
    final_files = []
    seen_f = set()
    for f in files:
        rf = f.resolve() if f.exists() else f
        if f in excluded or rf in excluded:
            continue
        if rf not in seen_f:
            seen_f.add(rf)
            final_files.append(f)

    return {
        "files": final_files,
        "defines": list(dict.fromkeys(defines)),
        "includes": list(dict.fromkeys(includes)),
        "libs": list(dict.fromkeys(libs)),
        "sys_libs": list(dict.fromkeys(sys_libs)),
        "frameworks": list(dict.fromkeys(frameworks)),
    }


_dep_mtimes = {}


def _dep_mtime(path: str) -> float:
    """mtime of a header, cached for the run: hundreds of objects list the same ones."""
    t = _dep_mtimes.get(path)
    if t is None:
        try:
            t = os.stat(path).st_mtime
        except OSError:
            t = 0.0   # a header that is gone is not, by itself, a reason to recompile
        _dep_mtimes[path] = t
    return t


def needs_rebuild(src: Path, obj: Path, dep: Path) -> bool:
    try:
        obj_mtime = obj.stat().st_mtime
    except OSError:
        return True
    if src.stat().st_mtime > obj_mtime:
        return True
    if dep.exists():
        try:
            text = dep.read_text(encoding="utf-8", errors="ignore")
            text = text.replace("\\\r\n", " ").replace("\\\n", " ")
            # "target: dep dep ..." -- split on ": " so Windows drive letters (C:/...) survive
            parts = re.split(r":\s", text, maxsplit=1)
            if len(parts) == 2:
                # Make's escapes ("\ " is a space inside a path, "$$" a "$", "\#" a "#"),
                # undone by hand: shlex.split took most of a no-change build's time.
                deps = parts[1].replace("\\ ", "\0").replace("$$", "$").replace("\\#", "#")
                if HOST_WINDOWS:   # path backslashes become '/'
                    deps = deps.replace("\\", "/")
                for tok in deps.split():
                    if _dep_mtime(tok.replace("\0", " ")) > obj_mtime:
                        return True
        except Exception:
            return True
    return False


def _link_stamp_file(name: str) -> Path:
    # Kept per target, not per obj folder: the output is shared by normal and --opt builds.
    return BUILD_DIR / "link_stamps" / f"{name}.sha1"


def link_up_to_date(name: str, out_path: Path, inputs, stamp: str) -> bool:
    """The output is newer than every input file and was made by this exact command."""
    try:
        out_mtime = out_path.stat().st_mtime
        if _link_stamp_file(name).read_text().strip() != stamp:
            return False
        return all(Path(i).stat().st_mtime <= out_mtime for i in inputs)
    except OSError:
        return False


def write_link_stamp(name: str, stamp):
    f = _link_stamp_file(name)
    if stamp is None:
        if f.exists():
            f.unlink()
        return
    f.parent.mkdir(parents=True, exist_ok=True)
    f.write_text(stamp)


def compile_one(args):
    src, obj, dep, cmd = args
    obj.parent.mkdir(parents=True, exist_ok=True)
    if HOST_WINDOWS:
        # Windows caps command lines at ~32K chars; client/server include lines get close.
        rsp = Path(str(obj) + ".rsp")
        rsp.write_text("\n".join(shlex.quote(fwd(a)) for a in cmd[1:]))
        cmd = [cmd[0], f"@{fwd(rsp)}"]
    h = cmd_hash(args[3])
    cmd_file = Path(str(obj) + ".cmd")
    if cmd_file.exists():
        cmd_file.unlink()
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
    if proc.returncode == 0:
        cmd_file.write_text(h)
    return src, obj, proc.returncode, proc.stdout, proc.stderr


def cmd_hash(cmd) -> str:
    return hashlib.sha1("\0".join(str(a) for a in cmd).encode("utf-8", "replace")).hexdigest()


def read_cmd_hash(obj: Path) -> str:
    try:
        return Path(str(obj) + ".cmd").read_text().strip()
    except OSError:
        return ""



def _lib_candidates(lib: str):
    yield LIB_DIR / f"lib{lib}.a"
    for d in (BIN_DIR, PORTAL2_BIN_DIR):
        yield d / f"lib{lib}{P['dll_ext']}"
        yield d / f"{lib}{P['dll_ext']}"


def build_target(name: str, cfg: dict, jobs: int, force: bool = False):
    cfg = merge_platform_cfg(cfg)
    if cfg["type"] == "meson":
        return build_dxvk(name, cfg, force)
    print(f"\nBuilding target: {name} ({cfg['type']}) [{PLATFORM}]")
    vpc_data = {"files": [], "defines": [], "includes": [], "libs": [], "sys_libs": [], "frameworks": []}
    if cfg.get("vpc"):
        extra_conds = dict(cfg.get("vpc_conds", {}))
        if cfg["type"] == "static":
            extra_conds["IS_LIB_PROJECT"] = True
        vpc_data = parse_vpc(ROOT / cfg["vpc"], extra_conds)

    files = list(vpc_data["files"])
    for f in cfg.get("extra_files", []):
        p = (ROOT / f).resolve()
        if p not in files:
            files.append(p)

    excl = set((ROOT / f).resolve() for f in cfg.get("exclude_files", []))
    excl_names = set(cfg.get("exclude_basenames", []))
    files = [f for f in files if f.resolve() not in excl and f.name not in excl_names
             and f.suffix.lower() not in (".mm", ".m")]

    # memoverride.cpp hooks MSVC debug-CRT internals; on MinGW every DLL shares
    # the CRT heap, so the global allocator is simply not interposed there.
    if cfg["type"] in ("dylib", "exe") and not cfg.get("no_memoverride", False) and PLATFORM != "windows":
        mo = (ROOT / "public" / "tier0" / "memoverride.cpp").resolve()
        if mo not in [f.resolve() for f in files]:
            files.append(mo)

    # VPC file names are often mis-cased; Windows resolves them anyway, so do the
    # same everywhere to keep cross builds compiling exactly what native ones do.
    files = list(dict.fromkeys(resolve_case(f) for f in files))
    missing = [f for f in files if not f.exists()]
    if missing:
        print(f"  [WARN] Missing {len(missing)} source files:")
        for m in missing[:10]:
            print(f"    - {m}")
        files = [f for f in files if f.exists()]

    defines = list(BASE_DEFINES) + [f"MEMOVERRIDE_MODULE={name}"] + vpc_data["defines"] + cfg.get("defines", [])
    # Never let a VPC-supplied define re-enable the puzzlemaker / platform mismatch.
    undefs = set(cfg.get("undefines", []))
    defines = [d for d in defines if d.split("=")[0] not in undefs and d.split("=")[0] not in P["strip_defines"]]
    includes = list(BASE_INCLUDES) + vpc_data["includes"] + [str(ROOT / i) for i in cfg.get("includes", [])]
    if cfg.get("vpc"):
        includes.insert(0, str((ROOT / cfg["vpc"]).parent))
    strip_dirs = [str(ROOT / d) for d in P["strip_include_dirs"]]
    includes = [i for i in includes if not any(os.path.normpath(i).startswith(sd) for sd in strip_dirs)]

    target_obj_dir = OBJ_DIR / name
    tasks = []
    objs = []

    for src in files:
        try:
            rel = src.resolve().relative_to(ROOT)
        except ValueError:
            rel = Path(src.name)
        obj = target_obj_dir / (str(rel) + ".o")
        dep = target_obj_dir / (str(rel) + ".d")
        objs.append(obj)

        ext = src.suffix.lower()
        as_c_prefixes = cfg.get("c_as_c_prefixes", [])
        force_c = ext == ".c" and any(str(src).startswith(str(ROOT / pfx)) for pfx in as_c_prefixes)
        is_c = ext == ".c" and (force_c or not cfg.get("compile_c_as_cpp", False))
        compiler = CC if is_c else CXX

        cmd = [compiler] + COMMON_CFLAGS
        if not is_c:
            cmd += COMMON_CXXFLAGS
        if ext == ".c" and cfg.get("compile_c_as_cpp", False) and not force_c:
            cmd += ["-x", "c++"]
        for d in defines:
            cmd.append(f"-D{d}")
        for u in undefs:
            cmd.append(f"-U{u}")
        for inc in includes:
            cmd.append(f"-I{inc}")
        cmd += cfg.get("cflags", [])
        if not is_c:
            cmd += cfg.get("cxxflags", [])
        cmd += ["-MMD", "-MF", str(dep), "-c", str(src), "-o", str(obj)]
        # Changed flags/defines/include dirs must recompile even when no file changed.
        if not force and not needs_rebuild(src, obj, dep) and read_cmd_hash(obj) == cmd_hash(cmd):
            continue
        tasks.append((src, obj, dep, cmd))

    if tasks:
        print(f"  Compiling {len(tasks)}/{len(files)} files with {jobs} jobs...")
        errors = []
        with concurrent.futures.ThreadPoolExecutor(max_workers=jobs) as ex:
            for src, obj, rc, out, err in ex.map(compile_one, tasks):
                if rc != 0:
                    errors.append((src, out, err))
                    if len(errors) <= 5:
                        print(f"\n  [FAIL] {src}")
                        if err:
                            lines = err.splitlines()
                            errs = [l for l in lines if "error" in l]
                            print("\n".join(l[:400] for l in (errs or lines)[:40]))
        if errors:
            print(f"\n  [ERROR] {len(errors)} file(s) failed to compile in target '{name}':")
            for src, out, err in errors[5:]:
                first_err = next((l for l in err.splitlines() if "error" in l), err.splitlines()[0] if err else "")
                print(f"    - {src.relative_to(ROOT) if str(src).startswith(str(ROOT)) else src}: {first_err[:300]}")
            return False
    else:
        print(f"  All {len(files)} object files up to date.")

    out_path = Path(cfg["output"])
    out_path.parent.mkdir(parents=True, exist_ok=True)

    if cfg["type"] == "static":
        stamp = cmd_hash([AR, "rcs", out_path] + objs)
        if not force and link_up_to_date(name, out_path, objs, stamp):
            print(f"  [OK] Static lib up to date -> {out_path}")
            return True
        write_link_stamp(name, None)
        if out_path.exists():
            out_path.unlink()
        rsp = target_obj_dir / "objs.rsp"
        rsp.write_text("\n".join(shlex.quote(fwd(o)) for o in objs))
        proc = subprocess.run([AR, "rcs", fwd(out_path), f"@{fwd(rsp)}"], stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
        if proc.returncode != 0:
            print(proc.stderr)
            return False
        write_link_stamp(name, stamp)
        print(f"  [OK] Static lib -> {out_path}")
        return True

    link_cmd = [CXX] + P["arch_flags"] + ["-L" + str(LIB_DIR), "-L" + str(BIN_DIR)] + ["-L" + d for d in P["libdirs"]]
    implib = None
    if PLATFORM == "linux":
        if cfg["type"] == "dylib":
            link_cmd += ["-shared", f"-Wl,-soname,{out_path.name}",
                         "-Wl,-rpath,$ORIGIN", "-Wl,-rpath,$ORIGIN/../../bin"]
        else:
            link_cmd += ["-Wl,-rpath,$ORIGIN/bin", "-Wl,-rpath,$ORIGIN"]
        link_cmd += ["-Wl,--no-undefined", "-Wl,--build-id"]
        # tier1/pathmatch.cpp: case-insensitive file access for retail assets.
        link_cmd += [f"-Wl,--wrap={fn}" for fn in LINUX_PATHMATCH_WRAPS]
    else:
        if cfg["type"] == "dylib":
            implib = LIB_DIR / ('lib' + out_path.stem + '.dll.a')
            link_cmd += ["-shared", f"-Wl,--out-implib,{implib}"]
        link_cmd += ["-static-libgcc", "-static-libstdc++", "-Wl,--enable-stdcall-fixup"]
        if cfg.get("subsystem") == "windows":
            link_cmd.append("-mwindows")

    rsp = target_obj_dir / "link.rsp"
    rsp.parent.mkdir(parents=True, exist_ok=True)
    rsp.write_text("\n".join(shlex.quote(fwd(o)) for o in objs))
    link_cmd.append(f"@{fwd(rsp)}")

    # Static archives go in a group so ordering between our libs doesn't matter.
    static_libs, dyn_libs = [], []
    for lib in cfg.get("libs", []):
        if lib in P["drop_libs"]:
            continue
        for cand in _lib_candidates(lib):
            if cand.exists():
                (static_libs if cand.suffix == ".a" else dyn_libs).append(str(cand))
                break
        else:
            dyn_libs.append(f"-l{lib}")
    if static_libs:
        link_cmd += ["-Wl,--start-group"] + static_libs + ["-Wl,--end-group"]
    link_cmd += dyn_libs

    for sl in list(dict.fromkeys(cfg.get("sys_libs", []) + P["base_sys_libs"])):
        link_cmd.append(f"-l{sl}")
    link_cmd += cfg.get("ldflags", [])
    link_cmd += ["-o", str(out_path)]

    # Relink only when an object, one of our libraries or the command changed.
    # (System and prebuilt libraries found through -l are not checked: -f relinks.)
    link_inputs = objs + static_libs + [l for l in dyn_libs if not l.startswith("-l")]
    stamp = cmd_hash(link_cmd + objs)
    if not force and (implib is None or implib.exists()) and link_up_to_date(name, out_path, link_inputs, stamp):
        print(f"  [OK] Up to date -> {out_path}")
        return True
    write_link_stamp(name, None)

    proc = subprocess.run(link_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, errors="replace")
    if proc.returncode != 0:
        print(f"  [LINK FAIL] {name}:")
        lines = proc.stderr.splitlines()
        errs = [l for l in lines if "undefined reference" in l or "error" in l or "multiple definition" in l]
        print("\n".join(l[:400] for l in (errs[:60] + ["  ... raw tail:"] + lines[-15:])))
        return False

    write_link_stamp(name, stamp)
    print(f"  [OK] Built -> {out_path}")
    return True


LINUX_PATHMATCH_WRAPS = [
    "freopen", "fopen", "fopen64", "open", "open64", "stat", "lstat", "scandir", "opendir",
    "chmod", "chown", "lchown", "symlink", "link", "mknod", "mount", "unlink", "mkfifo",
    "rename", "utime", "utimes", "realpath", "mkdir", "rmdir", "access",
]


def merge_platform_cfg(cfg: dict) -> dict:
    """Merge cfg[PLATFORM] overrides (lists are appended, scalars replaced)."""
    out = {k: v for k, v in cfg.items() if k not in PLATFORMS}
    for k, v in cfg.get(PLATFORM, {}).items():
        if isinstance(v, list) and isinstance(out.get(k), list):
            out[k] = out[k] + v
        elif isinstance(v, dict) and isinstance(out.get(k), dict):
            out[k] = {**out[k], **v}
        else:
            out[k] = v
    return out


def jolt_sources():
    src = JOLT_DIR / "joltphysics" / "src" / "Jolt"
    if not src.is_dir():
        return []
    return sorted(str(p.relative_to(ROOT)) for p in src.rglob("*.cpp"))


def make_targets():
    """Target table. 'output' is filled in from 'out' at configure time."""
    PUZZLEMAKER_FIX = ["PORTAL2_PUZZLEMAKER"]  # AGENTS.md invariant #2
    S = lambda f: str((STUB_DIR / f).relative_to(ROOT))
    T = {
        "tier0": {
            "type": "dylib", "vpc": "tier0/tier0.vpc", "out": ("bin", "tier0", True),
            "no_memoverride": True,
            "defines": ["TIER0_DLL_EXPORT", "CROSS_PLATFORM_VERSION=1"],
            "exclude_basenames": ["memoverride.cpp"],
            "linux": {"sys_libs": ["pthread"]},
            # P4/K8 ring-0 perf counters: MSVC inline asm only, unused outside tier0.
            "windows": {"exclude_basenames": ["pme.cpp", "pmelib.cpp"], "defines": ["SOURCE_NO_MINMAX_MACROS"],
                        "extra_files": [S("tier0_mingw.cpp")]},
        },
        "tier1": {
            "type": "static", "vpc": "tier1/tier1.vpc", "out": ("lib", "tier1"), "defines": ["TIER1_STATIC_LIB"],
            # processor_detect.cpp relies on MSVC SEH; the cpuid version works for MinGW.
            "windows": {"exclude_basenames": ["processor_detect.cpp"], "extra_files": ["tier1/processor_detect_linux.cpp"]},
        },
        "interfaces": {"type": "static", "vpc": "interfaces/interfaces.vpc", "out": ("lib", "interfaces")},
        "vstdlib": {
            "type": "dylib", "vpc": "vstdlib/vstdlib.vpc", "out": ("bin", "vstdlib", True),
            "defines": ["VSTDLIB_DLL_EXPORT"], "libs": ["tier0", "tier1", "interfaces"],
            # coroutine.cpp needs a MASM stack helper on Win64 (not built on POSIX either)
            "windows": {"exclude_basenames": ["coroutine.cpp"]},
        },
        "tier2": {"type": "static", "vpc": "tier2/tier2.vpc", "out": ("lib", "tier2")},
        "tier3": {"type": "static", "vpc": "tier3/tier3.vpc", "out": ("lib", "tier3")},
        "mathlib": {
            "type": "static", "vpc": "mathlib/mathlib.vpc", "out": ("lib", "mathlib"),
            "defines": ["MATHLIB_LIB"], "exclude_basenames": ["3dnow.cpp"],
        },
        "appframework": {
            "type": "static", "vpc": "appframework/appframework.vpc", "out": ("lib", "appframework"),
            "linux": {"extra_files": ["appframework/sdlmgr.cpp"]},
        },
        # Windows-only third-party static libs built from in-tree sources
        # (Linux uses the distro's libjpeg / libbz2).
        "jpeg": {"type": "static", "vpc": "utils/jpeglib/jpeglib.vpc", "out": ("lib", "jpeg"), "platforms": ["windows"],
                 "compile_c_as_cpp": True},  # public/jpeglib headers declare extern "C" (Valve built it as C++)
        "bz2": {"type": "static", "vpc": "utils/bzip2/bzip2.vpc", "out": ("lib", "bz2"), "platforms": ["windows"],
                "exclude_basenames": ["bzip2.c"]},
        "zlib": {"type": "static", "out": ("lib", "z"), "platforms": ["windows"] if BUNDLED_ZLIB else [],
                 "no_memoverride": True, "defines": ["SOURCE_NO_MINMAX_MACROS"], "cflags": ["-w"],
                 "extra_files": [str(ZLIB_DIR / f"{n}.c") for n in ZLIB_SOURCES]},
        # Windows engine requires IAvi (sys_dll2.cpp CEngineAPI::Connect); AVI via Video for Windows.
        # IAvi (Video for Windows) + IBik backed by FFmpeg (avi/bik_ffmpeg.cpp); bink.cpp needs the Bink SDK.
        "valve_avi": {"type": "dylib", "vpc": "avi/valve_avi.vpc", "out": ("bin", "valve_avi"),
                      "exclude_basenames": ["bink.cpp", "quicktime.cpp"],
                      "extra_files": ["avi/bik_ffmpeg.cpp"], "cxxflags": ["-std=gnu++17"],
                      "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib"],
                      "sys_libs": FFMPEG_LIBS,
                      "windows": {"defines": ["SOURCE_NO_MINMAX_MACROS"], "includes": [str(FFMPEG_PREFIX / "include")],
                                  "ldflags": ["-L" + str(FFMPEG_PREFIX / "lib")],
                                  "sys_libs": ["vfw32", "msacm32", "winmm", "bcrypt"]},
                      # Linux: Bink only (avi.cpp is Video for Windows), system FFmpeg
                      "linux": {"vpc": None}},
        "steam_api": {
            "type": "dylib", "out": ("bin", "steam_api", True), "no_memoverride": True,
            "cflags": ["-fvisibility=default"], "extra_files": [S("steam_api_stub.cpp")],
        },
        "bitmap": {"type": "static", "vpc": "bitmap/bitmap.vpc", "out": ("lib", "bitmap")},
        "vtf": {"type": "static", "vpc": "vtf/vtf.vpc", "out": ("lib", "vtf")},
        "vpklib": {"type": "static", "vpc": "vpklib/vpklib.vpc", "out": ("lib", "vpklib")},
        "dmxloader": {"type": "static", "vpc": "dmxloader/dmxloader.vpc", "out": ("lib", "dmxloader")},
        "bonesetup": {"type": "static", "vpc": "bonesetup/bonesetup.vpc", "out": ("lib", "bonesetup")},
        "choreoobjects": {"type": "static", "vpc": "choreoobjects/choreoobjects.vpc", "out": ("lib", "choreoobjects")},
        "particles": {"type": "static", "vpc": "particles/particles.vpc", "out": ("lib", "particles")},
        "shaderlib": {"type": "static", "vpc": "materialsystem/shaderlib/shaderlib.vpc", "out": ("lib", "shaderlib")},
        "videocfg": {"type": "static", "vpc": "videocfg/videocfg.vpc", "out": ("lib", "videocfg")},
        "resourcefile": {"type": "static", "vpc": "resourcefile/resourcefile.vpc", "out": ("lib", "resourcefile")},
        "vgui_controls": {"type": "static", "vpc": "vgui2/vgui_controls/vgui_controls.vpc", "out": ("lib", "vgui_controls")},
        "vgui_surfacelib": {
            "type": "static", "vpc": "vgui2/vgui_surfacelib/vgui_surfacelib.vpc", "out": ("lib", "vgui_surfacelib"),
            "exclude_basenames": ["osxfont.cpp", "win32font_x360.cpp"],
            "linux": {"extra_files": ["vgui2/vgui_surfacelib/linuxfont.cpp"], "exclude_basenames": ["win32font.cpp"]},
        },
        "matsys_controls": {"type": "static", "vpc": "vgui2/matsys_controls/matsys_controls.vpc", "out": ("lib", "matsys_controls")},
        "meshutils": {"type": "static", "vpc": "meshutils/meshutils.vpc", "out": ("lib", "meshutils")},
        "raytrace": {"type": "static", "vpc": "raytrace/raytrace.vpc", "out": ("lib", "raytrace"), "includes": ["utils/common"]},
        "blobulator": {
            "type": "static", "vpc": "blobulator/blobulator.vpc", "out": ("lib", "blobulator"),
            "includes": ["common", "common/blobulator", "blobulator"],
            "cflags": ["-include", str(ROOT / "public/tier0/platform.h")],  # sources assume a PCH
        },
        # togl -> DXVK-native forwarding (-vulkan). Own translation unit: it includes DXVK's
        # d3d9.h, which must never meet togl's dxabstract.h. Linked statically into togl.
        "dxvk_bridge": {
            "type": "static", "out": ("lib", "dxvk_bridge"), "platforms": ["linux"],
            "includes": ["togl/linuxwin", "thirdparty/dxvk/include/native/directx",
                         "thirdparty/dxvk/include/native/windows", "thirdparty/dxvk/include/native"],
            "extra_files": ["togl/linuxwin/dxvk_bridge.cpp"],
            "cxxflags": ["-std=gnu++17"],
        },
        # DXVK-native's d3d9 (meson/ninja), loaded by the bridge at run time. Part of "all"
        # only when meson, ninja and glslang are installed.
        "dxvk": {"type": "meson", "out": ("bin", "dxvk_d3d9", True), "platforms": ["linux"]},
        "togl": {
            "type": "dylib", "out": ("bin", "togl", True),
            "platforms": ["linux"],  # Windows renders through native Direct3D 9
            "defines": ["TOGL_DLL_EXPORT"],
            "includes": ["togl/linuxwin", "public/togl/linuxwin"],
            "extra_files": [
                "togl/linuxwin/dx9asmtogl2.cpp", "togl/linuxwin/dxabstract.cpp",
                "togl/linuxwin/glentrypoints.cpp", "togl/linuxwin/glmgr.cpp",
                "togl/linuxwin/glmgrbasics.cpp", "togl/linuxwin/cglmtex.cpp",
                "togl/linuxwin/cglmfbo.cpp", "togl/linuxwin/cglmprogram.cpp",
                "togl/linuxwin/cglmbuffer.cpp", "togl/linuxwin/cglmquery.cpp",
            ],  # intelglmallocworkaround.cpp is OSX-only (mach_override)
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib", "SDL2"],
            "linux": {"libs": ["dxvk_bridge"]},
            "windows": {"sys_libs": ["opengl32"]},
        },
        "filesystem_stdio": {
            "type": "dylib", "vpc": "filesystem/filesystem_stdio.vpc", "out": ("bin", "filesystem_stdio"),
            "defines": ["FILESYSTEM_STDIO_EXPORTS", "DONT_PROTECT_FILEIO_FUNCTIONS"],
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "vpklib"],
            "sys_libs": ["z"],
        },
        "inputsystem": {
            "type": "dylib", "vpc": "inputsystem/inputsystem.vpc", "out": ("bin", "inputsystem"),
            "libs": ["tier0", "vstdlib", "steam_api", "tier1", "tier2", "interfaces", "SDL2"],
        },
        "soundemittersystem": {
            "type": "dylib", "vpc": "soundemittersystem/soundemittersystem.vpc", "out": ("bin", "soundemittersystem"),
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces"],
        },
        # No Miles: dr_mp3-backed replacement (AGENTS.md invariant #5)
        "vaudio_miles": {
            "type": "dylib", "out": ("bin", "vaudio_miles"),
            "extra_files": ["vaudio_drmp3/vaudio_drmp3.cpp"], "includes": ["thirdparty/dr_mp3"],
            "libs": ["tier0", "vstdlib", "tier1"],
        },
        "scenefilecache": {
            "type": "dylib", "vpc": "scenefilecache/scenefilecache.vpc", "out": ("bin", "scenefilecache"),
            "libs": ["tier0", "vstdlib", "tier1", "interfaces"],
        },
        "vscript": {
            "type": "dylib", "vpc": "vscript/vscript.vpc", "out": ("bin", "vscript"),
            "compile_c_as_cpp": True, "libs": ["tier0", "vstdlib", "tier1", "interfaces", "mathlib"],
            # vlua.cpp includes the Lua headers as extern "C" on Windows
            "windows": {"c_as_c_prefixes": ["vscript/languages/lua"]},
        },
        "launcher": {
            "type": "dylib", "vpc": "launcher/launcher.vpc", "out": ("bin", "launcher"),
            # valve_avi provides IBik (FFmpeg) everywhere and IAvi on Windows, which the Windows engine requires
            "defines": ["LAUNCHERONLY", "BINK_VIDEO"],
            "windows": {"defines": ["AVI_VIDEO"]},
            "libs": ["tier0", "vstdlib", "togl", "steam_api", "appframework", "tier1", "tier2", "tier3", "interfaces", "mathlib", "SDL2"],
        },
        "launcher_main": {
            "type": "exe", "vpc": "launcher_main/launcher_main.vpc", "out": ("exe",),
            "no_memoverride": True,
            "exclude_basenames": ["errorrenderloop.cpp", "ps3_pathinfo.cpp"],
            "libs": ["tier0", "vstdlib", "launcher"],
            "windows": {"subsystem": "windows"},
        },
        "joltphysics": {
            "windows": {"defines": ["SOURCE_NO_MINMAX_MACROS"]},
            "type": "static", "out": ("lib", "joltphysics"), "extra_files": jolt_sources(),
            "includes": ["thirdparty/vphysics-jolt/joltphysics/src"],
            "defines": ["JPH_DISABLE_CUSTOM_ALLOCATOR", "JPH_DEBUG_RENDERER"],
            "cxxflags": ["-std=gnu++17"],
        },
        # VPhysics-Jolt replaces the 32-bit-only Havok vphysics (AGENTS.md invariant #3)
        "vphysics": {
            "windows": {"defines": ["SOURCE_NO_MINMAX_MACROS"]},
            "type": "dylib", "out": ("bin", "vphysics"),
            "extra_files": ["public/collisionutils.cpp", "public/filesystem_helpers.cpp"] + [
                f"thirdparty/vphysics-jolt/vphysics_jolt/vjolt_{n}.cpp" for n in (
                    "collide", "collide_trace", "constraints", "controller_drag", "controller_fluid", "controller_motion",
                    "controller_player", "controller_vehicle", "controller_shadow", "debugrender",
                    "environment", "friction", "interface", "keyvalues_schema", "listener_contact", "object",
                    "objectpairhash", "parse", "querymodel", "surfaceprops")
            ],
            "includes": ["thirdparty/vphysics-jolt/vphysics_jolt", "thirdparty/vphysics-jolt/joltphysics/src"],
            "defines": ["GAME_PORTAL2", "JPH_DISABLE_CUSTOM_ALLOCATOR", "JPH_DEBUG_RENDERER"],
            "cxxflags": ["-std=gnu++17", "-include", str(SUPPORT_DIR / "compat_inc" / "vjolt_portal2_compat.h")],
            "libs": ["joltphysics", "tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
        },
        "localize": {
            "type": "dylib", "out": ("bin", "localize"), "extra_files": [S("localize_impl.cpp")],
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
        },
        "materialsystem": {
            "type": "dylib", "vpc": "materialsystem/materialsystem.vpc", "out": ("bin", "materialsystem"),
            "defines": ["MATERIALSYSTEM_EXPORTS", "DEFINE_MATERIALSYSTEM_INTERFACE"],
            "libs": ["tier0", "vstdlib", "togl", "tier1", "tier2", "interfaces", "mathlib", "bitmap", "vtf", "shaderlib"],
        },
        "shaderapidx9": {
            "type": "dylib", "vpc": "materialsystem/shaderapidx9/shaderapidx9.vpc", "out": ("bin", "shaderapidx9"),
            "defines": ["SHADERAPIDX9", "SHADER_DLL_EXPORT"],
            # wmi.cpp needs ATL; MinGW gets a DXGI-based GetVidMemBytes instead.
            "windows": {"exclude_basenames": ["wmi.cpp"], "extra_files": [S("wmi_dxgi.cpp")],
                        "libs": ["bz2"], "sys_libs": ["d3d9", "d3dx9_43", "dxgi", "dxguid"]},
            "libs": ["tier0", "vstdlib", "togl", "tier1", "tier2", "interfaces", "mathlib", "bitmap", "vtf", "videocfg", "SDL2"],
        },
        "shaderapiempty": {
            "type": "dylib", "vpc": "materialsystem/shaderapiempty/shaderapiempty.vpc", "out": ("bin", "shaderapiempty"),
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
        },
        "stdshader_dx9": {
            "type": "dylib", "vpc": "materialsystem/stdshaders/stdshader_dx9.vpc", "out": ("bin", "stdshader_dx9"),
            "defines": ["STDSHADER_DX9_DLL_EXPORT", "FAST_MATERIALVAR_ACCESS"],
            "includes": ["materialsystem/stdshaders", "materialsystem/stdshaders/fxctmp9", "materialsystem/stdshaders/vshtmp9"],
            "libs": ["tier0", "vstdlib", "tier1", "interfaces", "mathlib", "shaderlib"],
        },
        # Debug shaders (DebugLuxels, DebugNormalMap, Fillrate, ...): mat_luxels & co.
        "stdshader_dbg": {
            "type": "dylib", "vpc": "materialsystem/stdshaders/stdshader_dbg.vpc", "out": ("bin", "stdshader_dbg"),
            "defines": ["FAST_MATERIALVAR_ACCESS"],
            "includes": ["materialsystem/stdshaders", "materialsystem/stdshaders/fxctmp9", "materialsystem/stdshaders/vshtmp9"],
            "libs": ["tier0", "vstdlib", "tier1", "interfaces", "mathlib", "shaderlib"],
        },
        "studiorender": {
            "type": "dylib", "vpc": "studiorender/studiorender.vpc", "out": ("bin", "studiorender"),
            "defines": ["STUDIORENDER_EXPORTS"],
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap"],
        },
        "datacache": {
            "type": "dylib", "vpc": "datacache/datacache.vpc", "out": ("bin", "datacache"),
            "defines": ["DATACACHE_EXPORTS"],
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "vpklib"],
        },
        "vgui2": {
            "type": "dylib", "vpc": "vgui2/src/vgui_dll.vpc", "out": ("bin", "vgui2"),
            # IE-based embedded browser (COM/ATL): disabled in the port like the Chrome one
            "windows": {"exclude_basenames": ["htmlwindow.cpp"],
                        "libs": ["vgui_surfacelib"],  # Win32 surface.cpp uses its font manager
                        "sys_libs": ["shlwapi", "winmm"]},
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "SDL2"],
        },
        "vguimatsurface": {
            "type": "dylib", "vpc": "vguimatsurface/vguimatsurface.vpc", "out": ("bin", "vguimatsurface"),
            "defines": ["VGUIMATSURFACE_DLL_EXPORT", "GAMEUI_EXPORTS"],
            "undefines": ["ENABLE_CHROMEHTMLWINDOW", "ENABLE_HTMLWINDOW"],  # no embedded browser in the port
            "exclude_basenames": ["chromehtmlwindow.cpp"],
            "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap", "dmxloader", "vgui_controls", "vgui_surfacelib", "SDL2"],
            "linux": {"sys_libs": ["freetype", "fontconfig", "uuid"]},  # Windows uses GDI fonts (win32font.cpp)
            "windows": {"exclude_basenames": ["htmlwindow.cpp"], "sys_libs": ["rpcrt4"]},
        },
        "engine": {
            "type": "dylib", "vpc": "engine/engine.vpc", "out": ("bin", "engine"),
            "defines": ["ENGINE_DLL", "USE_BREAKPAD_HANDLER=0", "BINK_VIDEO"],
            "undefines": PUZZLEMAKER_FIX,
            "includes": ["engine", "engine/audio", "engine/audio/private", "engine/audio/public", "thirdparty/bzip2"],
            # bink.cpp needs the Bink SDK; IBik comes from valve_avi (FFmpeg, avi/bik_ffmpeg.cpp)
            "exclude_basenames": ["snd_dev_openal.cpp", "bink.cpp"],
            "libs": ["tier0", "vstdlib", "togl", "steam_api", "appframework", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap", "vtf", "vpklib", "dmxloader", "vgui_controls", "matsys_controls", "videocfg", "SDL2", "jpeg"],
            "sys_libs": ["z", "bz2"],
            # DirectSound / waveOut / mixer-control / DSound voice capture are Windows-only
            "linux": {"sys_libs": ["curl", "uuid"],
                      "exclude_basenames": ["snd_dev_direct.cpp", "snd_dev_wave.cpp", "voice_mixer_controls.cpp", "voice_record_dsound.cpp"]},
            # downloadthread.cpp uses WinINet on Windows; audio is DirectSound/WASAPI
            "windows": {"libs": ["bz2"], "extra_files": ["public/crtmemdebug.cpp"],
                        "sys_libs": ["iphlpapi", "ksuser", "wininet", "dsound", "dxguid", "d3d9", "d3dx9_43", "xinput", "dinput8", "rpcrt4", "shlwapi", "mpr"]},
        },
        "responserules": {
            "type": "static", "out": ("lib", "responserules"), "extra_files": rr_sources(),
            "includes": ["common/responserules", "game/shared", "public/responserules"],
            "defines": ["RR_RUNTIME"],
        },
        "matchmakingbase": {
            "type": "static", "vpc": "matchmaking/matchmaking_base.vpc", "out": ("lib", "matchmakingbase"),
            "defines": ["NO_STEAM"], "includes": ["matchmaking"],
        },
        "matchmaking": {
            "type": "dylib", "vpc": "matchmaking/matchmaking_portal2.vpc", "out": ("game", "matchmaking"),
            "defines": ["MATCHMAKING_DLL", "NO_STEAM"],
            "windows": {"defines": ["SOURCE_NO_MINMAX_MACROS"]},
            "includes": ["matchmaking", "matchmaking/portal2", "common/xlast_portal2"],
            "libs": ["tier0", "vstdlib", "steam_api", "matchmakingbase", "tier1", "tier2", "tier3", "interfaces", "mathlib", "vgui_controls"],
        },
        "client": {
            "type": "dylib", "vpc": "game/client/client_portal2.vpc", "vpc_conds": {"NO_STEAM": True},
            "out": ("game", "client"),
            "defines": ["CLIENT_DLL", "PORTAL2", "PORTAL", "GAMEUI_EMBEDDED", "GAMEUI_EXPORTS", "NO_STEAM", "BINK_VIDEO"],
            "undefines": PUZZLEMAKER_FIX,
            "cflags": ["-include", str(ROOT / "public/tier0/platform.h")],
            "exclude_basenames": ["vratemapdialog.cpp", "vquickplay.cpp"],
            "includes": [
                "game/client", "game/shared", "game/client/portal", "game/client/portal2",
                "game/client/portal2/gameui", "game/shared/portal", "game/shared/portal2",
                "game/shared/hl2", "game/shared/episodic", "game/shared/multiplayer",
                "game/client/hl2", "game/client/hl2/elements", "public/meshutils", "common/xlast_portal2",
            ],
            "libs": [
                "tier0", "vstdlib", "steam_api", "tier1", "tier2", "tier3", "interfaces",
                "mathlib", "bitmap", "vtf", "vpklib", "videocfg", "dmxloader", "bonesetup",
                "choreoobjects", "particles", "meshutils", "raytrace", "blobulator",
                "vgui_controls", "matsys_controls", "SDL2", "jpeg",
            ],
            "sys_libs": ["z"],
            "linux": {"sys_libs": ["uuid"]},
            # MinGW/PE: identical .weak.* aliases from weak template definitions collide
            "windows": {"sys_libs": ["rpcrt4", "winmm"], "ldflags": ["-Wl,--allow-multiple-definition"]},
        },
        "server": {
            "type": "dylib", "vpc": "game/server/server_portal2.vpc", "vpc_conds": {"NO_STEAM": True},
            "out": ("game", "server"),
            "defines": ["GAME_DLL", "PORTAL2", "PORTAL", "NO_STEAM"],
            "undefines": PUZZLEMAKER_FIX,
            "cflags": ["-include", str(ROOT / "public/tier0/platform.h")],
            "includes": [
                "game/server", "game/shared", "game/server/portal", "game/server/portal2",
                "game/shared/portal", "game/shared/portal2",
                "game/shared/hl2", "game/shared/episodic", "game/shared/multiplayer",
                "game/server/hl2", "game/server/episodic", "common/xlast_portal2",
            ],
            "libs": [
                "tier0", "vstdlib", "steam_api", "tier1", "tier2", "tier3", "interfaces",
                "mathlib", "bitmap", "vpklib", "videocfg", "dmxloader", "bonesetup",
                "choreoobjects", "particles", "meshutils", "raytrace", "vgui_controls",
                "responserules",
            ],
            "sys_libs": ["z"],
            "linux": {"sys_libs": ["uuid"]},
            "windows": {"sys_libs": ["rpcrt4", "winmm"], "ldflags": ["-Wl,--allow-multiple-definition"]},
        },
    }
    for name, cfg in T.items():
        kind = cfg.pop("out")
        if kind[0] == "lib":
            cfg["output"] = LIB_DIR / f"lib{kind[1]}.a"
        elif kind[0] == "bin":
            cfg["output"] = BIN_DIR / dll_name(kind[1], len(kind) > 2 and kind[2])
        elif kind[0] == "game":
            cfg["output"] = PORTAL2_BIN_DIR / dll_name(kind[1])
        else:
            cfg["output"] = GAME_DIR / (P["exe_name"] + P["exe_ext"])
    return T


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("targets", nargs="*", default=["all"])
    parser.add_argument("--platform", choices=sorted(PLATFORMS),
                        default="windows" if (HOST_WINDOWS or sys.platform in ("win32", "cygwin", "msys")) else "linux")
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 8)
    parser.add_argument("-f", "--force", action="store_true")
    parser.add_argument("-k", "--keep-going", action="store_true", help="Continue with other targets after a failure")
    parser.add_argument("--opt", action="store_true", help="Build with -O2")
    args = parser.parse_args()

    configure_platform(args.platform, args.opt)
    ensure_dxvk_source()
    ensure_jolt()
    ensure_responserules()
    ensure_zlib()
    ensure_ffmpeg()

    targets = make_targets()

    for d in (BUILD_DIR, LIB_DIR, BIN_DIR, PORTAL2_BIN_DIR):
        d.mkdir(parents=True, exist_ok=True)


    if PLATFORM == "windows":
        # MinGW's posix thread model needs this runtime DLL next to the game DLLs
        # (portal2.exe loads bin\\launcher.dll with LOAD_WITH_ALTERED_SEARCH_PATH).
        src = find_mingw_runtime_dll("libwinpthread-1.dll")
        if src is None:
            print("  [WARN] libwinpthread-1.dll not found; copy it next to the game DLLs yourself")
        else:
            for d in (BIN_DIR, PORTAL2_BIN_DIR):
                shutil.copy2(src, d / src.name)
        dxvk = ensure_dxvk()
        if dxvk is not None:
            (BIN_DIR / "dxvk").mkdir(exist_ok=True)
            shutil.copy2(dxvk, BIN_DIR / "dxvk" / "d3d9.dll")

    target_list = ([t for t, c in targets.items() if PLATFORM in c.get("platforms", [PLATFORM])]
                   if "all" in args.targets else args.targets)
    if "all" in args.targets and "dxvk" in target_list and dxvk_tools_missing():
        target_list.remove("dxvk")
        print(f"[NOTE] Skipping dxvk (Vulkan renderer): install {', '.join(dxvk_tools_missing())} "
              "and run `build.py --platform linux dxvk` to use -vulkan.")
    failed = []
    for t in target_list:
        if t not in targets:
            print(f"Unknown target: {t}")
            sys.exit(1)
        if not build_target(t, targets[t], args.jobs, args.force):
            failed.append(t)
            if not args.keep_going:
                sys.exit(1)
    if failed:
        print(f"\nFAILED targets: {' '.join(failed)}")
        sys.exit(1)
    print(f"\nAll {len(target_list)} target(s) built for {PLATFORM}.")


if __name__ == "__main__":
    main()
