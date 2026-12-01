#!/usr/bin/env python3
"""
Parallel macOS ARM64 build system for Portal 2 Source Engine.
Parses Valve .vpc project files and compiles static libs, dylibs, and executables
using Apple Clang with incremental dependency tracking.
"""

import argparse
import concurrent.futures
import os
import re
import shlex
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
BUILD_DIR = ROOT / "build_macos"
OBJ_DIR = BUILD_DIR / "obj"
LIB_DIR = BUILD_DIR / "lib"
GAME_DIR = BUILD_DIR / "game"
BIN_DIR = GAME_DIR / "bin"
PORTAL2_BIN_DIR = GAME_DIR / "portal2" / "bin"

SDK_PATH = "/Applications/Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk"
if not os.path.isdir(SDK_PATH):
    if os.path.isdir("/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk"):
        os.environ["DEVELOPER_DIR"] = "/Library/Developer/CommandLineTools"
        SDK_PATH = "/Library/Developer/CommandLineTools/SDKs/MacOSX.sdk"
    else:
        SDK_PATH = subprocess.check_output(["xcrun", "--show-sdk-path"], text=True).strip()

CC = "/usr/bin/clang"
CXX = "/usr/bin/clang++"
AR = "/usr/bin/ar"
RANLIB = "/usr/bin/ranlib"

# Default VPC condition variables for macOS ARM64
VPC_CONDS = {
    "OSX64": True,
    "OSXALL": True,
    "OSX": True,
    "POSIX": True,
    "GL": True,
    "PORTAL2": True,
    "USE_SDL": True,
    "SDL": True,
    "NO_STEAM": False,
    "NO_CEG": True,
    "OSX32": False,
    "LINUX": False,
    "LINUX32": False,
    "LINUX64": False,
    "LINUXALL": False,
    "WIN32": False,
    "WIN64": False,
    "WINDOWS": False,
    "X360": False,
    "PS3": False,
    "DEDICATED": False,
    "CYGWIN": False,
    "QT": False,
    "SOB": False,
    "INFESTED": False,
    "SWARM": False,
    "DOTA": False,
    "CSTRIKE": False,
    "CSTRIKE15": False,
    "TF": False,
    "HL2": False,
    "EPISODIC": False,
    "L4D": False,
    "TERROR": False,
    "NOFPO": False,
    "IS_LIB_PROJECT": False,
    "STATIC_TIER0": False,
    "BINK_VIDEO": False,
    "QUICKTIME_VIDEO": False,
    "AVI_VIDEO": False,
    "THEORA_VIDEO": False,
    "WEBM_VIDEO": False,
    "NO_X360": True,
    "GAMECONSOLE": False,
    "STAGING_ONLY": False,
    "CERT": False,
    "RETAIL": False,
    "DEBUG": False,
    "RELEASE": True,
}

BASE_DEFINES = [
    "GNUC",
    "POSIX",
    "_POSIX",
    "COMPILER_GCC",
    "_OSX",
    "OSX",
    "PLATFORM_OSX",
    "PLATFORM_64BITS",
    "X64BITS",
    "PLATFORM_POSIX",
    "_DARWIN_UNLIMITED_SELECT",
    "FD_SETSIZE=10240",
    "USE_SDL",
    "DX_TO_GL_ABSTRACTION",
    "GL_GLEXT_PROTOTYPES",
    "NDEBUG",
    "_DLL_EXT=.dylib",
    "NO_CEG",
    "PORTAL2",
    "USE_POSIX_MMAP",
]

BASE_INCLUDES = [
    str(BUILD_DIR / "compat_inc"),
    str(ROOT / "common"),
    str(ROOT / "public"),
    str(ROOT / "public" / "tier0"),
    str(ROOT / "public" / "tier1"),
    str(ROOT / "thirdparty" / "SDL2" / "include"),
    "/opt/homebrew/opt/sdl2/include",
    "/opt/homebrew/opt/sdl2/include/SDL2",
    "/opt/homebrew/opt/freetype/include/freetype2",
    "/opt/homebrew/opt/fontconfig/include",
    "/opt/homebrew/opt/jpeg-turbo/include",
    "/opt/homebrew/opt/libpng/include",
]

COMMON_CFLAGS = [
    "-arch", "arm64",
    "-isysroot", SDK_PATH,
    "-O1",
    "-g",
    "-fPIC",
    "-fvisibility=hidden",
    "-fno-strict-aliasing",
    "-Wno-deprecated-declarations",
    "-Wno-writable-strings",
    "-Wno-switch",
    "-Wno-unused-value",
    "-Wno-tautological-compare",
    "-Wno-format-security",
    "-Wno-format",
    "-Wno-strncat-size",
    "-Wno-nonportable-include-path",
    "-Wno-bitfield-constant-conversion",
    "-Wno-return-type-c-linkage",
    "-Wno-parentheses",
    "-Wno-logical-op-parentheses",
    "-Wno-bitwise-op-parentheses",
    "-Wno-dangling-else",
    "-Wno-macro-redefined",
    "-Wno-unknown-pragmas",
    "-Wno-pragma-pack",
    "-Wno-ignored-attributes",
    "-Wno-null-dereference",
    "-Wno-char-subscripts",
    "-Wno-sign-compare",
    "-Wno-missing-braces",
    "-Wno-reorder",
    "-Wno-unused-variable",
    "-Wno-unused-function",
    "-Wno-unused-private-field",
    "-Wno-undefined-bool-conversion",
    "-Wno-null-conversion",
    "-Wno-pointer-bool-conversion",
    "-Wno-tautological-undefined-compare",
    "-Wno-constant-logical-operand",
    "-Wno-int-to-void-pointer-cast",
    "-Wno-void-pointer-to-int-cast",
    "-Wno-pointer-to-int-cast",
    "-Wno-int-to-pointer-cast",
]

COMMON_CXXFLAGS = [
    "-std=gnu++11",
    "-fpermissive",
    "-Wno-expansion-to-defined",
    "-Wno-nontrivial-memcall",
    "-Wno-c++11-narrowing",
    "-Wno-register",
    "-Wno-invalid-offsetof",
    "-Wno-non-pod-varargs",
    "-Wno-overloaded-virtual",
    "-Wno-delete-non-virtual-dtor",
    "-Wno-inconsistent-missing-override",
    "-Wno-return-type",
    "-Wno-vexing-parse",
    "-Wno-enum-compare",
    "-Wno-dynamic-class-memaccess",
    "-Wno-reinterpret-base-class",
    "-Wno-invalid-source-encoding",
    "-Wno-unsequenced",
    "-Wno-varargs",
    "-Wno-for-loop-analysis",
    "-Wno-shift-negative-value",
    "-Wno-absolute-value",
]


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
        "_DLL_EXT": ".dylib",
        "_IMPLIB_EXT": ".dylib",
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
            m = re.match(r'^\$Macro\s+([A-Za-z0-9_]+)\s+"([^"]*)"', s_no_cond, re.I)
            if m:
                k, v = m.group(1), m.group(2)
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


def needs_rebuild(src: Path, obj: Path, dep: Path) -> bool:
    if not obj.exists():
        return True
    obj_mtime = obj.stat().st_mtime
    if src.stat().st_mtime > obj_mtime:
        return True
    if dep.exists():
        try:
            text = dep.read_text(encoding="utf-8", errors="ignore")
            text = text.replace("\\\n", " ")
            parts = text.split(":", 1)
            if len(parts) == 2:
                for tok in shlex.split(parts[1]):
                    p = Path(tok)
                    if p.exists() and p.stat().st_mtime > obj_mtime:
                        return True
        except Exception:
            return True
    return False


def compile_one(args):
    src, obj, dep, cmd = args
    obj.parent.mkdir(parents=True, exist_ok=True)
    proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    return src, obj, proc.returncode, proc.stdout, proc.stderr


def build_target(name: str, cfg: dict, jobs: int, force: bool = False):
    print(f"\n=== Building target: {name} ({cfg['type']}) ===")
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
    files = [
        f for f in files
        if f.resolve() not in excl and f.name not in excl_names
    ]

    # Add memoverride.cpp for non-tier0 dylib/exe targets unless opted out
    if cfg["type"] in ("dylib", "exe") and not cfg.get("no_memoverride", False):
        mo = (ROOT / "public" / "tier0" / "memoverride.cpp").resolve()
        if mo not in [f.resolve() for f in files]:
            files.append(mo)

    missing = [f for f in files if not f.exists()]
    if missing:
        print(f"  [WARN] Missing {len(missing)} source files:")
        for m in missing[:10]:
            print(f"    - {m}")
        files = [f for f in files if f.exists()]

    defines = list(BASE_DEFINES) + [f"MEMOVERRIDE_MODULE={name}"] + vpc_data["defines"] + cfg.get("defines", [])
    includes = list(BASE_INCLUDES) + vpc_data["includes"] + [str(ROOT / i) for i in cfg.get("includes", [])]
    if cfg.get("vpc"):
        includes.insert(0, str((ROOT / cfg["vpc"]).parent))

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

        if not force and not needs_rebuild(src, obj, dep):
            continue

        ext = src.suffix.lower()
        is_c = (ext in (".c", ".m")) and not (ext == ".c" and cfg.get("compile_c_as_cpp", False))
        is_objcpp = ext == ".mm"
        is_objc = ext == ".m"
        compiler = CC if is_c else CXX

        cmd = [compiler] + COMMON_CFLAGS
        if not is_c:
            cmd += COMMON_CXXFLAGS
        if ext == ".c" and cfg.get("compile_c_as_cpp", False):
            cmd += ["-x", "c++"]
        if is_objcpp:
            cmd += ["-x", "objective-c++"]
        elif is_objc:
            cmd += ["-x", "objective-c"]

        for d in defines:
            cmd.append(f"-D{d}")
        for inc in includes:
            cmd.append(f"-I{inc}")
        cmd += cfg.get("cflags", [])
        cmd += ["-MMD", "-MF", str(dep), "-c", str(src), "-o", str(obj)]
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
                            print("\n".join(err.splitlines()[:40]))
        if errors:
            print(f"\n  [ERROR] {len(errors)} file(s) failed to compile in target '{name}':")
            for src, out, err in errors[5:]:
                first_err = next((l for l in err.splitlines() if "error:" in l), err.splitlines()[0] if err else "")
                print(f"    - {src.relative_to(ROOT)}: {first_err}")
            return False
    else:
        print(f"  All {len(files)} object files up to date.")

    # Link / archive
    out_path = Path(cfg["output"])
    out_path.parent.mkdir(parents=True, exist_ok=True)

    if cfg["type"] == "static":
        if out_path.exists():
            out_path.unlink()
        cmd = [AR, "rcs", str(out_path)] + [str(o) for o in objs]
        proc = subprocess.run(cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
        if proc.returncode != 0:
            print(proc.stderr)
            return False
        print(f"  [OK] Static lib -> {out_path}")
        return True

    link_cmd = [
        CXX, "-arch", "arm64", "-isysroot", SDK_PATH,
        "-L" + str(LIB_DIR),
        "-L" + str(BIN_DIR),
        "-L/opt/homebrew/opt/sdl2/lib",
        "-L/opt/homebrew/opt/freetype/lib",
        "-L/opt/homebrew/opt/jpeg-turbo/lib",
        "-L/opt/homebrew/opt/libpng/lib",
    ]

    if cfg["type"] == "dylib":
        install_name = f"@rpath/{out_path.name}"
        link_cmd += [
            "-dynamiclib",
            "-install_name", install_name,
            "-Wl,-rpath,@loader_path",
            "-Wl,-rpath,@loader_path/../../bin",
            "-Wl,-rpath,/opt/homebrew/opt/sdl2/lib",
            "-Wl,-rpath,/opt/homebrew/opt/freetype/lib",
            "-Wl,-rpath,/opt/homebrew/opt/jpeg-turbo/lib",
            "-Wl,-rpath,/opt/homebrew/opt/libpng/lib",
        ]
    else:
        link_cmd += [
            "-Wl,-rpath,@executable_path/bin",
            "-Wl,-rpath,@executable_path",
            "-Wl,-rpath,/opt/homebrew/opt/sdl2/lib",
        ]

    link_cmd += [str(o) for o in objs]

    # Static + dynamic libs
    all_libs = cfg.get("libs", [])
    for lib in all_libs:
        static_cand = LIB_DIR / f"lib{lib}.a"
        dylib_cand = BIN_DIR / f"lib{lib}.dylib"
        dylib_cand2 = BIN_DIR / f"{lib}.dylib"
        if static_cand.exists():
            link_cmd.append(str(static_cand))
        elif dylib_cand.exists():
            link_cmd.append(str(dylib_cand))
        elif dylib_cand2.exists():
            link_cmd.append(str(dylib_cand2))
        else:
            link_cmd.append(f"-l{lib}")

    for sl in cfg.get("sys_libs", []):
        link_cmd.append(f"-l{sl}")
    link_cmd.append("-liconv")

    for fw in dict.fromkeys(vpc_data["frameworks"] + cfg.get("frameworks", [])):
        if fw.lower() in ("quicktime", "qtkit"):
            continue
        link_cmd += ["-framework", fw]

    link_cmd += cfg.get("ldflags", [])
    link_cmd += ["-o", str(out_path)]

    proc = subprocess.run(link_cmd, stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True)
    if proc.returncode != 0:
        print(f"  [LINK FAIL] {name}:")
        print("\n".join(proc.stderr.splitlines()[:80]))
        return False

    print(f"  [OK] Built -> {out_path}")
    return True


TARGETS = {
    "tier0": {
        "type": "dylib",
        "vpc": "tier0/tier0.vpc",
        "output": BIN_DIR / "libtier0.dylib",
        "no_memoverride": True,
        "defines": ["TIER0_DLL_EXPORT", "CROSS_PLATFORM_VERSION=1"],
        "exclude_basenames": ["memoverride.cpp"],
        "sys_libs": ["pthread", "iconv"],
        "frameworks": ["CoreFoundation", "Carbon", "AppKit"],
    },
    "vstdlib": {
        "type": "dylib",
        "vpc": "vstdlib/vstdlib.vpc",
        "output": BIN_DIR / "libvstdlib.dylib",
        "defines": ["VSTDLIB_DLL_EXPORT"],
        "libs": ["tier0", "tier1", "interfaces"],
        "sys_libs": ["pthread", "iconv"],
    },
    "tier1": {
        "type": "static",
        "vpc": "tier1/tier1.vpc",
        "output": LIB_DIR / "libtier1.a",
        "defines": ["TIER1_STATIC_LIB"],
    },
    "interfaces": {
        "type": "static",
        "vpc": "interfaces/interfaces.vpc",
        "output": LIB_DIR / "libinterfaces.a",
    },
    "tier2": {
        "type": "static",
        "vpc": "tier2/tier2.vpc",
        "output": LIB_DIR / "libtier2.a",
    },
    "tier3": {
        "type": "static",
        "vpc": "tier3/tier3.vpc",
        "output": LIB_DIR / "libtier3.a",
    },
    "mathlib": {
        "type": "static",
        "vpc": "mathlib/mathlib.vpc",
        "output": LIB_DIR / "libmathlib.a",
        "defines": ["MATHLIB_LIB"],
        "exclude_basenames": ["sse.cpp", "3dnow.cpp"],
    },
    "appframework": {
        "type": "static",
        "vpc": "appframework/appframework.vpc",
        "output": LIB_DIR / "libappframework.a",
        "extra_files": ["appframework/sdlmgr.cpp"],
        "exclude_basenames": ["cocoamgr.mm"],
    },
    "steam_api": {
        "type": "dylib",
        "output": BIN_DIR / "libsteam_api.dylib",
        "no_memoverride": True,
        "cflags": ["-fvisibility=default"],
        "extra_files": ["build_macos/stubs/steam_api_stub.cpp"],
    },
    "bitmap": {
        "type": "static",
        "vpc": "bitmap/bitmap.vpc",
        "output": LIB_DIR / "libbitmap.a",
    },
    "vtf": {
        "type": "static",
        "vpc": "vtf/vtf.vpc",
        "output": LIB_DIR / "libvtf.a",
    },
    "vpklib": {
        "type": "static",
        "vpc": "vpklib/vpklib.vpc",
        "output": LIB_DIR / "libvpklib.a",
    },
    "dmxloader": {
        "type": "static",
        "vpc": "dmxloader/dmxloader.vpc",
        "output": LIB_DIR / "libdmxloader.a",
    },
    "bonesetup": {
        "type": "static",
        "vpc": "bonesetup/bonesetup.vpc",
        "output": LIB_DIR / "libbonesetup.a",
    },
    "choreoobjects": {
        "type": "static",
        "vpc": "choreoobjects/choreoobjects.vpc",
        "output": LIB_DIR / "libchoreoobjects.a",
    },
    "particles": {
        "type": "static",
        "vpc": "particles/particles.vpc",
        "output": LIB_DIR / "libparticles.a",
    },
    "shaderlib": {
        "type": "static",
        "vpc": "materialsystem/shaderlib/shaderlib.vpc",
        "output": LIB_DIR / "libshaderlib.a",
    },
    "videocfg": {
        "type": "static",
        "vpc": "videocfg/videocfg.vpc",
        "output": LIB_DIR / "libvideocfg.a",
    },
    "resourcefile": {
        "type": "static",
        "vpc": "resourcefile/resourcefile.vpc",
        "output": LIB_DIR / "libresourcefile.a",
    },
    "vgui_controls": {
        "type": "static",
        "vpc": "vgui2/vgui_controls/vgui_controls.vpc",
        "output": LIB_DIR / "libvgui_controls.a",
    },
    "vgui_surfacelib": {
        "type": "static",
        "vpc": "vgui2/vgui_surfacelib/vgui_surfacelib.vpc",
        "output": LIB_DIR / "libvgui_surfacelib.a",
        "extra_files": ["vgui2/vgui_surfacelib/linuxfont.cpp"],
        "exclude_basenames": ["osxfont.cpp"],
    },
    "matsys_controls": {
        "type": "static",
        "vpc": "vgui2/matsys_controls/matsys_controls.vpc",
        "output": LIB_DIR / "libmatsys_controls.a",
    },
    "meshutils": {
        "type": "static",
        "vpc": "meshutils/meshutils.vpc",
        "output": LIB_DIR / "libmeshutils.a",
    },
    "raytrace": {
        "type": "static",
        "vpc": "raytrace/raytrace.vpc",
        "output": LIB_DIR / "libraytrace.a",
        "includes": ["utils/common"],
    },
    "blobulator": {
        "type": "static",
        "output": LIB_DIR / "libblobulator.a",
        "extra_files": ["build_macos/stubs/blobulator_stub.cpp"],
    },
    "togl": {
        "type": "dylib",
        "output": BIN_DIR / "libtogl.dylib",
        "defines": ["TOGL_DLL_EXPORT"],
        "includes": ["togl/linuxwin", "public/togl/linuxwin"],
        "extra_files": [
            "togl/linuxwin/dx9asmtogl2.cpp",
            "togl/linuxwin/dxabstract.cpp",
            "togl/linuxwin/glentrypoints.cpp",
            "togl/linuxwin/glmgr.cpp",
            "togl/linuxwin/glmgrbasics.cpp",
            "togl/linuxwin/glmgrcocoa.mm",
            "togl/linuxwin/cglmtex.cpp",
            "togl/linuxwin/cglmfbo.cpp",
            "togl/linuxwin/cglmprogram.cpp",
            "togl/linuxwin/cglmbuffer.cpp",
            "togl/linuxwin/cglmquery.cpp",
            "togl/linuxwin/intelglmallocworkaround.cpp",
        ],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib", "SDL2"],
        "frameworks": ["OpenGL", "Cocoa", "Carbon", "IOKit", "CoreFoundation", "QuartzCore"],
    },
    "filesystem_stdio": {
        "type": "dylib",
        "vpc": "filesystem/filesystem_stdio.vpc",
        "output": BIN_DIR / "filesystem_stdio.dylib",
        "defines": ["FILESYSTEM_STDIO_EXPORTS", "DONT_PROTECT_FILEIO_FUNCTIONS"],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "vpklib"],
        "sys_libs": ["pthread", "z"],
    },
    "inputsystem": {
        "type": "dylib",
        "vpc": "inputsystem/inputsystem.vpc",
        "output": BIN_DIR / "inputsystem.dylib",
        "libs": ["tier0", "vstdlib", "steam_api", "tier1", "tier2", "interfaces", "SDL2"],
        "frameworks": ["Carbon", "IOKit", "CoreFoundation"],
    },
    "soundemittersystem": {
        "type": "dylib",
        "vpc": "soundemittersystem/soundemittersystem.vpc",
        "output": BIN_DIR / "soundemittersystem.dylib",
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces"],
    },
    "vaudio_miles": {
        "type": "dylib",
        "output": BIN_DIR / "vaudio_miles.dylib",
        "extra_files": ["vaudio_drmp3/vaudio_drmp3.cpp"],
        "includes": ["thirdparty/dr_mp3"],
        "libs": ["tier0", "vstdlib", "tier1"],
    },
    "scenefilecache": {
        "type": "dylib",
        "vpc": "scenefilecache/scenefilecache.vpc",
        "output": BIN_DIR / "scenefilecache.dylib",
        "libs": ["tier0", "vstdlib", "tier1", "interfaces"],
    },
    "vscript": {
        "type": "dylib",
        "vpc": "vscript/vscript.vpc",
        "output": BIN_DIR / "vscript.dylib",
        "compile_c_as_cpp": True,
        "libs": ["tier0", "vstdlib", "tier1", "interfaces", "mathlib"],
    },
    "launcher": {
        "type": "dylib",
        "vpc": "launcher/launcher.vpc",
        "output": BIN_DIR / "launcher.dylib",
        "defines": ["LAUNCHERONLY"],
        "libs": ["tier0", "vstdlib", "togl", "steam_api", "appframework", "tier1", "tier2", "tier3", "interfaces", "mathlib", "SDL2"],
        "sys_libs": ["iconv"],
        "frameworks": ["Carbon", "AppKit", "OpenGL", "IOKit", "Cocoa", "QuartzCore"],
    },
    "portal2_osx": {
        "type": "exe",
        "vpc": "launcher_main/launcher_main.vpc",
        "output": GAME_DIR / "portal2_osx",
        "no_memoverride": True,
        "exclude_basenames": ["errorrenderloop.cpp", "ps3_pathinfo.cpp"],
        "libs": ["tier0", "vstdlib", "launcher"],
        "frameworks": ["CoreFoundation", "Cocoa"],
    },
    "joltphysics": {
        "type": "static",
        "output": LIB_DIR / "libjoltphysics.a",
        "extra_files": sorted(
            str(p.relative_to(ROOT))
            for p in (ROOT / "thirdparty/vphysics-jolt/joltphysics/src/Jolt").rglob("*.cpp")
        ),
        "includes": ["thirdparty/vphysics-jolt/joltphysics/src"],
        "defines": ["JPH_DISABLE_CUSTOM_ALLOCATOR", "JPH_DEBUG_RENDERER"],
        "cflags": ["-std=c++17"],
    },
    "vphysics": {
        "type": "dylib",
        "output": BIN_DIR / "vphysics.dylib",
        "extra_files": [
            "public/collisionutils.cpp",
            "public/filesystem_helpers.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_collide.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_collide_trace.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_constraints.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_controller_fluid.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_controller_motion.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_controller_player.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_controller_vehicle.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_controller_shadow.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_debugrender.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_environment.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_friction.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_interface.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_keyvalues_schema.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_object.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_objectpairhash.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_parse.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_querymodel.cpp",
            "thirdparty/vphysics-jolt/vphysics_jolt/vjolt_surfaceprops.cpp",
        ],
        "includes": [
            "thirdparty/vphysics-jolt/vphysics_jolt",
            "thirdparty/vphysics-jolt/joltphysics/src",
        ],
        "defines": ["GAME_PORTAL2", "JPH_DISABLE_CUSTOM_ALLOCATOR", "JPH_DEBUG_RENDERER"],
        "cflags": ["-std=gnu++17"],
        "libs": ["joltphysics", "tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
    },
    "localize": {
        "type": "dylib",
        "output": BIN_DIR / "localize.dylib",
        "extra_files": ["build_macos/stubs/localize_impl.cpp"],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
    },
    "materialsystem": {
        "type": "dylib",
        "vpc": "materialsystem/materialsystem.vpc",
        "output": BIN_DIR / "materialsystem.dylib",
        "defines": ["MATERIALSYSTEM_EXPORTS", "DEFINE_MATERIALSYSTEM_INTERFACE"],
        "libs": ["tier0", "vstdlib", "togl", "tier1", "tier2", "interfaces", "mathlib", "bitmap", "vtf", "shaderlib"],
        "frameworks": ["OpenGL", "Cocoa"],
    },
    "shaderapidx9": {
        "type": "dylib",
        "vpc": "materialsystem/shaderapidx9/shaderapidx9.vpc",
        "output": BIN_DIR / "shaderapidx9.dylib",
        "defines": ["SHADERAPIDX9", "SHADER_DLL_EXPORT"],
        "libs": ["tier0", "vstdlib", "togl", "tier1", "tier2", "interfaces", "mathlib", "bitmap", "vtf", "videocfg"],
        "frameworks": ["OpenGL", "Cocoa", "Carbon", "IOKit"],
    },
    "shaderapiempty": {
        "type": "dylib",
        "vpc": "materialsystem/shaderapiempty/shaderapiempty.vpc",
        "output": BIN_DIR / "shaderapiempty.dylib",
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "interfaces", "mathlib"],
    },
    "stdshader_dx9": {
        "type": "dylib",
        "vpc": "materialsystem/stdshaders/stdshader_dx9.vpc",
        "output": BIN_DIR / "stdshader_dx9.dylib",
        "defines": ["STDSHADER_DX9_DLL_EXPORT", "FAST_MATERIALVAR_ACCESS"],
        "includes": ["materialsystem/stdshaders", "materialsystem/stdshaders/fxctmp9", "materialsystem/stdshaders/vshtmp9"],
        "libs": ["tier0", "vstdlib", "tier1", "interfaces", "mathlib", "shaderlib"],
    },
    "studiorender": {
        "type": "dylib",
        "vpc": "studiorender/studiorender.vpc",
        "output": BIN_DIR / "studiorender.dylib",
        "defines": ["STUDIORENDER_EXPORTS"],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap"],
    },
    "datacache": {
        "type": "dylib",
        "vpc": "datacache/datacache.vpc",
        "output": BIN_DIR / "datacache.dylib",
        "defines": ["DATACACHE_EXPORTS"],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "vpklib"],
    },
    "vgui2": {
        "type": "dylib",
        "vpc": "vgui2/src/vgui_dll.vpc",
        "output": BIN_DIR / "vgui2.dylib",
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "SDL2"],
        "frameworks": ["Carbon", "Cocoa", "CoreFoundation"],
    },
    "vguimatsurface": {
        "type": "dylib",
        "vpc": "vguimatsurface/vguimatsurface.vpc",
        "output": BIN_DIR / "vguimatsurface.dylib",
        "defines": ["VGUIMATSURFACE_DLL_EXPORT", "GAMEUI_EXPORTS"],
        "cflags": ["-UENABLE_CHROMEHTMLWINDOW"],
        "exclude_basenames": ["chromehtmlwindow.cpp"],
        "libs": ["tier0", "vstdlib", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap", "dmxloader", "vgui_controls", "vgui_surfacelib", "SDL2"],
        "ldflags": ["-L/opt/homebrew/opt/fontconfig/lib", "-lfreetype", "-lfontconfig"],
        "frameworks": ["Carbon", "Cocoa", "CoreFoundation", "ApplicationServices"],
    },
    "engine": {
        "type": "dylib",
        "vpc": "engine/engine.vpc",
        "output": BIN_DIR / "engine.dylib",
        "defines": ["ENGINE_DLL", "USE_BREAKPAD_HANDLER=0"],
        "cflags": ["-UPORTAL2_PUZZLEMAKER"],
        "includes": ["engine", "engine/audio", "engine/audio/private", "engine/audio/public", "thirdparty/bzip2"],
        "exclude_basenames": ["snd_dev_direct.cpp", "snd_dev_wave.cpp", "voice_mixer_controls.cpp", "voice_record_dsound.cpp"],
        "libs": ["tier0", "vstdlib", "togl", "steam_api", "appframework", "tier1", "tier2", "tier3", "interfaces", "mathlib", "bitmap", "vtf", "vpklib", "dmxloader", "vgui_controls", "matsys_controls", "videocfg", "SDL2", "jpeg"],
        "sys_libs": ["z", "bz2", "pthread", "curl"],
        "frameworks": ["Carbon", "Cocoa", "OpenGL", "IOKit", "CoreAudio", "AudioToolbox", "AudioUnit", "CoreFoundation", "OpenAL"],
    },
    "matchmakingbase": {
        "type": "static",
        "vpc": "matchmaking/matchmaking_base.vpc",
        "output": LIB_DIR / "libmatchmakingbase.a",
        "defines": ["NO_STEAM"],
        "includes": ["matchmaking"],
    },
    "matchmaking": {
        "type": "dylib",
        "vpc": "matchmaking/matchmaking_portal2.vpc",
        "output": PORTAL2_BIN_DIR / "matchmaking.dylib",
        "defines": ["MATCHMAKING_DLL", "NO_STEAM"],
        "includes": ["matchmaking", "matchmaking/portal2", "common/xlast_portal2"],
        "libs": ["tier0", "vstdlib", "steam_api", "matchmakingbase", "tier1", "tier2", "tier3", "interfaces", "mathlib", "vgui_controls"],
    },
    "client": {
        "type": "dylib",
        "vpc": "game/client/client_portal2.vpc",
        "vpc_conds": {"NO_STEAM": True},
        "output": PORTAL2_BIN_DIR / "client.dylib",
        "defines": ["CLIENT_DLL", "PORTAL2", "PORTAL", "GAMEUI_EMBEDDED", "GAMEUI_EXPORTS", "NO_STEAM"],
        "cflags": ["-UPORTAL2_PUZZLEMAKER", "-include", str(ROOT / "public/tier0/platform.h")],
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
        "frameworks": ["Carbon", "Cocoa", "CoreFoundation"],
    },
    "server": {
        "type": "dylib",
        "vpc": "game/server/server_portal2.vpc",
        "vpc_conds": {"NO_STEAM": True},
        "output": PORTAL2_BIN_DIR / "server.dylib",
        "defines": ["GAME_DLL", "PORTAL2", "PORTAL", "NO_STEAM"],
        "cflags": ["-UPORTAL2_PUZZLEMAKER", "-include", str(ROOT / "public/tier0/platform.h")],
        "extra_files": ["build_macos/stubs/responserules_stub.cpp"],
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
        ],
        "sys_libs": ["z"],
    },
}


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("targets", nargs="*", default=["tier0"])
    parser.add_argument("-j", "--jobs", type=int, default=os.cpu_count() or 8)
    parser.add_argument("-f", "--force", action="store_true")
    parser.add_argument("--opt", action="store_true", help="Build with -O3 -mcpu=native -gline-tables-only")
    args = parser.parse_args()

    if args.opt:
        COMMON_CFLAGS[:] = [c for c in COMMON_CFLAGS if c not in ("-O1", "-g")]
        COMMON_CFLAGS[2:2] = ["-mcpu=native", "-O3", "-gline-tables-only"]

    BUILD_DIR.mkdir(parents=True, exist_ok=True)
    LIB_DIR.mkdir(parents=True, exist_ok=True)
    BIN_DIR.mkdir(parents=True, exist_ok=True)
    PORTAL2_BIN_DIR.mkdir(parents=True, exist_ok=True)

    target_list = list(TARGETS.keys()) if "all" in args.targets else args.targets
    for t in target_list:
        if t not in TARGETS:
            print(f"Unknown target: {t}")
            sys.exit(1)
        if not build_target(t, TARGETS[t], args.jobs, args.force):
            sys.exit(1)


if __name__ == "__main__":
    main()
