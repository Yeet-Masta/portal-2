#!/usr/bin/env python3
"""Turn a Portal 2 crash into function names, source lines and, from a
minidump, the objects near the bad address.

  python build_support/crash_report.py build_windows/game/crash_<time>.txt
  python build_support/crash_report.py build_windows/game/crash_<time>.dmp
  python3 build_support/crash_report.py p2run.log --game build_linux/game

Inputs (detected from the contents):
  crash_*.txt  Windows report written by launcher_main: the unwound stack as
               module+offset. Printed with function, file:line and inlined frames.
  crash_*.dmp  Windows minidump: the exception with its source line, the
               registers (pointers into modules or to objects are named, a
               non-canonical value is flagged as a corrupted pointer), memory
               around the bad address, and code addresses found on the
               crashing thread's stack.
  a log        stderr of the Linux build containing "=== CRASH SIGNAL"
               (backtrace_symbols output).

Modules are looked up in the game directory (default: next to the crash file
for Windows reports, build_linux/game for logs). A module rebuilt after the
crash gives wrong names; that is reported.

Needs binutils for the modules' format: addr2line and nm on PATH (MinGW's on
Windows; x86_64-w64-mingw32-* is tried for Windows modules on Linux). Set
CRASH_TOOL_PREFIX (e.g. "x86_64-w64-mingw32-") to force a prefix.
"""
import argparse
import bisect
import os
import re
import shutil
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MODULE_DIRS = ("", "bin", "portal2/bin", "bin/dxvk", "bin/linux64", "portal2/bin/linux64")


# ----------------------------------------------------------------------------- tools

_tool_cache = {}


def tool(name, pe):
    key = (name, pe)
    if key in _tool_cache:
        return _tool_cache[key]
    cands = []
    prefix = os.environ.get("CRASH_TOOL_PREFIX")
    if prefix is not None:
        cands.append(prefix + name)
    if pe and os.name != "nt":
        cands.append("x86_64-w64-mingw32-" + name)
    cands.append(name)
    found = None
    for c in cands:
        found = shutil.which(c)
        if found:
            break
    if not found:
        # next to the compiler build.py would use
        for cc in (os.environ.get("CXX"), os.environ.get("CC"), shutil.which("g++"), shutil.which("gcc")):
            if cc and shutil.which(cc):
                d = Path(shutil.which(cc)).parent
                for c in cands:
                    for ext in ("", ".exe"):
                        if (d / (c + ext)).exists():
                            found = str(d / (c + ext))
                            break
                    if found:
                        break
            if found:
                break
    if not found:
        sys.exit(f"crash_report: '{name}' not found. Put binutils on PATH (MinGW's on Windows) "
                 "or set CRASH_TOOL_PREFIX.")
    _tool_cache[key] = found
    return found


def run(args):
    r = subprocess.run(args, stdout=subprocess.PIPE, stderr=subprocess.DEVNULL)
    return r.stdout.decode("utf-8", "replace")


# ----------------------------------------------------------------------------- modules

class Module:
    """A module file on disk, with lazily loaded symbols."""

    def __init__(self, path):
        self.path = Path(path)
        head = self.path.open("rb").read(4096)
        self.pe = head[:2] == b"MZ"
        self.image_base = 0
        self.timestamp = None
        self.image_size = None
        if self.pe:
            e = struct.unpack_from("<I", head, 0x3C)[0]
            self.timestamp = struct.unpack_from("<I", head, e + 8)[0]
            magic = struct.unpack_from("<H", head, e + 24)[0]
            self.image_base = struct.unpack_from("<Q", head, e + 24 + 24)[0] if magic == 0x20B \
                else struct.unpack_from("<I", head, e + 24 + 28)[0]
            self.image_size = struct.unpack_from("<I", head, e + 24 + 56)[0]
        self._syms = None
        self._mangled = None

    def _load_syms(self):
        addrs, names, kinds = [], [], []
        for line in run([tool("nm", self.pe), "-C", "--defined-only", str(self.path)]).splitlines():
            parts = line.split(None, 2)
            # section symbols (.text, .rdata, .pdata$...) are not names anyone wants
            if len(parts) == 3 and re.fullmatch(r"[0-9a-fA-F]+", parts[0]) and not parts[2].startswith(".") \
                    and parts[1] not in "AaUuwWvV" and not parts[2].startswith("__"):
                addrs.append(int(parts[0], 16))
                kinds.append(parts[1])
                names.append(parts[2])
        if not addrs and self.pe:
            for rva, name in self._exports():
                addrs.append(self.image_base + rva)
                kinds.append("T")
                names.append(name)
        order = sorted(range(len(addrs)), key=addrs.__getitem__)
        self._syms = ([addrs[i] for i in order], [kinds[i] for i in order], [names[i] for i in order])

    def symbol(self, va):
        """(name, offset, kind) of the nearest symbol at or below va, from nm."""
        if self._syms is None:
            self._load_syms()
        addrs, kinds, names = self._syms
        i = bisect.bisect_right(addrs, va) - 1
        if i < 0:
            return None
        off = va - addrs[i]
        # past the end of anything plausible: the symbol is not this one
        if off > (0x100000 if kinds[i] in "Tt" else 0x10000):
            return None
        return names[i], off, kinds[i]

    def _exports(self):
        """(rva, name) of a PE's exported functions, for system DLLs without symbols."""
        try:
            data = self.path.read_bytes()
            e = struct.unpack_from("<I", data, 0x3C)[0]
            nsec, opt_size = struct.unpack_from("<H", data, e + 6)[0], struct.unpack_from("<H", data, e + 20)[0]
            opt = e + 24
            dirs = opt + (112 if struct.unpack_from("<H", data, opt)[0] == 0x20B else 96)
            exp_rva, exp_size = struct.unpack_from("<II", data, dirs)
            secs = [struct.unpack_from("<IIII", data, opt + opt_size + 40 * i + 8) for i in range(nsec)]

            def off(rva):
                for vsize, va, rsize, raw in secs:
                    if va <= rva < va + max(vsize, rsize):
                        return raw + rva - va
                raise ValueError(rva)
            if not exp_rva:
                return []
            d = off(exp_rva)
            nfuncs, nnames, funcs, names, ords = struct.unpack_from("<IIIII", data, d + 20)
            out = []
            for i in range(nnames):
                ordinal = struct.unpack_from("<H", data, off(ords) + 2 * i)[0]
                if ordinal >= nfuncs:
                    continue
                rva = struct.unpack_from("<I", data, off(funcs) + 4 * ordinal)[0]
                if exp_rva <= rva < exp_rva + exp_size:
                    continue  # forwarder
                n = off(struct.unpack_from("<I", data, off(names) + 4 * i)[0])
                out.append((rva, data[n:data.index(b"\0", n)].decode("ascii", "replace")))
            return out
        except (ValueError, struct.error, OSError):
            return []

    def mangled_address(self, name):
        """Address of a mangled symbol (for Linux backtraces that print sym+off)."""
        if self._mangled is None:
            self._mangled = {}
            for args in (["--defined-only"], ["-D", "--defined-only"]):
                for line in run([tool("nm", self.pe)] + args + [str(self.path)]).splitlines():
                    parts = line.split(None, 2)
                    if len(parts) == 3 and re.fullmatch(r"[0-9a-fA-F]+", parts[0]):
                        self._mangled.setdefault(parts[2], int(parts[0], 16))
        return self._mangled.get(name)

    def lines(self, vas):
        """{va: [(function, location), ...]} innermost inlined frame first."""
        if not vas:
            return {}
        out = run([tool("addr2line", self.pe), "-f", "-C", "-i", "-a", "-e", str(self.path)] + [hex(v) for v in vas])
        result, cur, pending = {}, None, None
        for line in out.splitlines():
            if re.fullmatch(r"0x[0-9a-fA-F]+", line.strip()):
                cur = int(line, 16)
                result[cur] = []
                pending = None
            elif cur is not None:
                if pending is None:
                    pending = line.strip()
                else:
                    if pending != "??":
                        result[cur].append((pending, short_path(line.strip())))
                    pending = None
        return result


class ModuleFinder:
    def __init__(self, game):
        self.game = Path(game) if game else None
        self.cache = {}
        self.listing = {}

    def find(self, name_or_path):
        key = name_or_path.lower()
        if key in self.cache:
            return self.cache[key]
        mod = None
        p = Path(name_or_path.replace("\\", "/"))
        cands = []
        if p.is_absolute():
            cands.append(p)  # the module that crashed, if it is still there
        if self.game:
            if not p.is_absolute():
                cands.append(self.game / p)
            base = p.name.lower()
            for sub in MODULE_DIRS:
                d = self.game / sub
                if d not in self.listing:
                    self.listing[d] = {f.name.lower(): f for f in d.iterdir()} if d.is_dir() else {}
                if base in self.listing[d]:
                    cands.append(self.listing[d][base])
        for c in cands:
            if c.is_file():
                try:
                    mod = Module(c)
                except (OSError, struct.error):
                    mod = None
                if mod:
                    break
        self.cache[key] = mod
        return mod


def short_path(loc):
    s = loc.replace("\\", "/")
    root = str(ROOT).replace("\\", "/")
    if s.lower().startswith(root.lower() + "/"):
        return s[len(root) + 1:]
    return s


def print_frame(idx, modname, entries, fallback=""):
    """entries: addr2line records, innermost first. gdb-like: one line per (inlined) function."""
    label = f"#{idx:<3}{modname}"
    if not entries or all(fn == "??" for fn, _ in entries):
        print(f"{label}  {fallback or '??'}")
        return
    for n, (fn, loc) in enumerate(entries):
        inlined = n < len(entries) - 1
        head = label if n == 0 else " " * len(label)
        print(f"{head}  {fn}{'  [inlined]' if inlined else ''}")
        if loc and not loc.startswith("??"):
            print(f"{' ' * len(label)}      {loc}")


def warn_if_newer(mod, crash_time, what):
    if mod and crash_time and mod.path.stat().st_mtime > crash_time + 2:
        print(f"warning: {mod.path.name} was rebuilt after the {what}; its names and lines may be wrong")


# ----------------------------------------------------------------------------- crash_*.txt

FRAME_TXT = re.compile(r"^\s*#(\d+)\s+(\S+?)\+0x([0-9a-fA-F]+)\s+\(addr2line: 0x([0-9a-fA-F]+)\)")
FRAME_SYM = re.compile(r"^\s*#(\d+)\s+(\S+?)!(.+)$")


def report_txt(path, finder):
    text = path.read_text("utf-8", "replace")
    frames, named = [], {}
    in_named = False
    for line in text.splitlines():
        if line.startswith("Portal 2 crash") or line.startswith("Access violation"):
            print(line)
        if line.startswith("Stack with function names"):
            in_named = True
        m = FRAME_TXT.match(line)
        if m and not in_named:
            frames.append((int(m.group(1)), m.group(2), int(m.group(3), 16)))
            continue
        m = FRAME_SYM.match(line)
        if m and in_named:
            named[int(m.group(1))] = m.group(3).strip()
    if not frames:
        sys.exit("crash_report: no stack frames found in " + str(path))

    crash_time = path.stat().st_mtime
    by_mod = {}
    for idx, modname, rva in frames:
        by_mod.setdefault(modname, []).append((idx, rva))
    resolved = {}
    for modname, items in by_mod.items():
        mod = finder.find(modname)
        if not mod:
            continue
        warn_if_newer(mod, crash_time, "crash")
        # return addresses point after the call; look up the call itself
        vas = {idx: mod.image_base + rva - (1 if idx else 0) for idx, rva in items}
        lines = mod.lines(sorted(set(vas.values())))
        for idx, va in vas.items():
            resolved[idx] = lines.get(va)
    print()
    for idx, modname, rva in frames:
        print_frame(idx, modname, resolved.get(idx), named.get(idx, f"+0x{rva:x}"))


# ----------------------------------------------------------------------------- Linux log

FRAME_ELF = re.compile(r"^(?P<path>[^\s(]+)\((?P<sym>[^)+]*)(?:\+(?P<off>0x[0-9a-fA-F]+))?\)\s*\[(?P<addr>0x[0-9a-fA-F]+)\]")


def report_log(path, finder):
    lines = path.read_text("utf-8", "replace").splitlines()
    start = max((i for i, l in enumerate(lines) if "=== CRASH SIGNAL" in l), default=None)
    if start is None:
        sys.exit("crash_report: no '=== CRASH SIGNAL' in " + str(path))
    print(lines[start].strip())
    crash_time = path.stat().st_mtime
    idx = 0
    for line in lines[start + 1:]:
        m = FRAME_ELF.match(line.strip())
        if not m:
            if idx:
                break
            continue
        mod = finder.find(m.group("path"))
        modname = Path(m.group("path")).name
        entries = None
        if mod:
            warn_if_newer(mod, crash_time, "crash")
            off = int(m.group("off") or "0", 16)
            va = None
            if m.group("sym"):
                base = mod.mangled_address(m.group("sym"))
                if base is not None:
                    va = base + off
            elif m.group("off"):
                va = off
            if va is not None:
                va -= 1 if idx else 0
                entries = mod.lines([va]).get(va)
        print_frame(idx, modname, entries, (m.group("sym") or "") + (f"+{m.group('off')}" if m.group("off") else ""))
        idx += 1


# ----------------------------------------------------------------------------- minidump

EXCEPTIONS = {
    0xC0000005: "access violation", 0xC000001D: "illegal instruction", 0xC0000094: "integer divide by zero",
    0xC00000FD: "stack overflow", 0x80000003: "breakpoint", 0xC0000409: "stack buffer overrun (fast fail)",
    0xC0000374: "heap corruption", 0xC0000096: "privileged instruction", 0xE06D7363: "C++ exception (MSVC)",
    0x20474343: "C++ exception (GCC)",
}
REGS = [("rax", 0x78), ("rcx", 0x80), ("rdx", 0x88), ("rbx", 0x90), ("rsp", 0x98), ("rbp", 0xA0),
        ("rsi", 0xA8), ("rdi", 0xB0), ("r8", 0xB8), ("r9", 0xC0), ("r10", 0xC8), ("r11", 0xD0),
        ("r12", 0xD8), ("r13", 0xE0), ("r14", 0xE8), ("r15", 0xF0), ("rip", 0xF8)]


class Minidump:
    def __init__(self, path):
        d = self.d = path.read_bytes()
        sig, _ver, nstreams, dir_rva, _cs, self.time = struct.unpack_from("<4sIIIII", d, 0)
        if sig != b"MDMP":
            raise ValueError("not a minidump")
        self.streams = {}
        for i in range(nstreams):
            t, size, rva = struct.unpack_from("<III", d, dir_rva + 12 * i)
            self.streams.setdefault(t, []).append((size, rva))
        ranges = []
        for _size, rva in self.streams.get(5, []):
            n, = struct.unpack_from("<I", d, rva)
            for i in range(n):
                start, dsize, drva = struct.unpack_from("<QII", d, rva + 4 + 16 * i)
                ranges.append((start, drva, dsize))
        for _size, rva in self.streams.get(9, []):
            n, base = struct.unpack_from("<QQ", d, rva)
            off = base
            for i in range(n):
                start, dsize = struct.unpack_from("<QQ", d, rva + 16 + 16 * i)
                ranges.append((start, off, dsize))
                off += dsize
        ranges.sort()
        self.ranges = ranges
        self.range_starts = [r[0] for r in ranges]
        self.modules = []
        for _size, rva in self.streams.get(4, []):
            n, = struct.unpack_from("<I", d, rva)
            for i in range(n):
                o = rva + 4 + 108 * i
                base, isize, _cs, stamp, name_rva = struct.unpack_from("<QIIII", d, o)
                ln, = struct.unpack_from("<I", d, name_rva)
                name = d[name_rva + 4:name_rva + 4 + ln].decode("utf-16-le", "replace")
                self.modules.append((base, isize, stamp, name))
        self.modules.sort()
        self.threads = {}
        for _size, rva in self.streams.get(3, []):
            n, = struct.unpack_from("<I", d, rva)
            for i in range(n):
                o = rva + 4 + 48 * i
                tid, = struct.unpack_from("<I", d, o)
                stack_start, = struct.unpack_from("<Q", d, o + 24)
                stack_size, _stack_rva = struct.unpack_from("<II", d, o + 32)
                self.threads[tid] = (stack_start, stack_size)
        self.exception = None
        for _size, rva in self.streams.get(6, [])[:1]:
            tid, = struct.unpack_from("<I", d, rva)
            code, flags, _rec, addr, nparams = struct.unpack_from("<IIQQI", d, rva + 8)
            info = struct.unpack_from("<15Q", d, rva + 8 + 32)
            _ctx_size, ctx_rva = struct.unpack_from("<II", d, rva + 8 + 152)
            regs = {name: struct.unpack_from("<Q", d, ctx_rva + off)[0] for name, off in REGS}
            self.exception = (tid, code, addr, list(info[:nparams]), regs)

    def read(self, addr, n):
        i = bisect.bisect_right(self.range_starts, addr) - 1
        if i < 0:
            return None
        start, rva, size = self.ranges[i]
        if addr + n > start + size:
            return None
        return self.d[rva + addr - start:rva + addr - start + n]

    def qword(self, addr):
        b = self.read(addr, 8)
        return struct.unpack("<Q", b)[0] if b else None

    def module_of(self, addr):
        i = bisect.bisect_right(self.modules, (addr, 1 << 64)) - 1
        if i >= 0:
            base, isize, stamp, name = self.modules[i]
            if base <= addr < base + isize:
                return self.modules[i]
        return None


def canonical(v):
    return v <= 0x00007FFFFFFFFFFF or v >= 0xFFFF800000000000


class DumpNamer:
    def __init__(self, dump, finder):
        self.dump, self.finder = dump, finder
        self.stale, self.checked = set(), set()

    def module(self, m, report=True):
        base, isize, stamp, name = m
        mod = self.finder.find(name)
        if mod and name not in self.stale and name not in self.checked:
            self.checked.add(name)
            # MinGW links with a zero timestamp, so also compare size and file time.
            stale = (stamp and mod.timestamp and stamp != mod.timestamp) or \
                (mod.image_size and mod.image_size != isize) or \
                (self.dump.time and mod.path.stat().st_mtime > self.dump.time + 2)
            if stale:
                self.stale.add(name)
        return mod

    def describe(self, v, depth=0, in_memory=False):
        """Short description of a value: module symbol, object with a vtable, text."""
        raw = struct.pack("<Q", v)
        if v >= 0x10000 and all(32 <= b < 127 or b == 0 for b in raw) and sum(b != 0 for b in raw) >= 4:
            return "text " + repr(raw.strip(b"\0").decode("ascii"))
        if not canonical(v):
            return "non-canonical" if in_memory else "non-canonical: a corrupted pointer"
        if v < 0x10000:
            return "NULL + 0x%x" % v if v else "NULL"
        m = self.dump.module_of(v)
        if m:
            base, _isize, _stamp, name = m
            short = Path(name.replace("\\", "/")).name
            mod = self.module(m)
            if mod:
                s = mod.symbol(mod.image_base + v - base)
                if s:
                    sname, off, _kind = s
                    return f"{short}!{sname}" + (f"+0x{off:x}" if off else "")
            return f"{short}+0x{v - base:x}"
        if depth == 0:
            first = self.dump.qword(v)
            if first is not None and self.dump.module_of(first):
                desc = self.describe(first, 1)
                if "vtable for " in desc:
                    return "object: " + desc[desc.index("vtable for "):].split("+")[0]
        return ""

    def code_line(self, v, adjust=0):
        m = self.dump.module_of(v)
        if not m:
            return None
        mod = self.module(m)
        if not mod:
            return None
        va = mod.image_base + v - m[0] - adjust
        return mod.lines([va]).get(va)


def report_dmp(path, finder):
    dump = Minidump(path)
    namer = DumpNamer(dump, finder)
    if not dump.exception:
        sys.exit("crash_report: the minidump has no exception record")
    tid, code, addr, info, regs = dump.exception
    for m in dump.modules:
        namer.module(m)
    if namer.stale:
        names = sorted(Path(n.replace("\\", "/")).name for n in namer.stale)
        print("warning: rebuilt after this crash, so names from them may be wrong: " + ", ".join(names) + "\n")
    print(f"Exception 0x{code:08x} ({EXCEPTIONS.get(code, 'unknown')}) in thread {tid}")
    m = dump.module_of(addr)
    where = namer.describe(addr) if m else f"0x{addr:016x} (not in any module)"
    print(f"  at {where}")
    entries = namer.code_line(addr)
    if entries:
        for n, (fn, loc) in enumerate(entries):
            print(f"     {'inlined ' if n < len(entries) - 1 else ''}{fn}  {loc}")
    if code == 0xC0000005 and len(info) >= 2:
        kind = {0: "reading", 1: "writing", 8: "executing"}.get(info[0], f"access {info[0]}")
        target = info[1]
        print(f"  {kind} 0x{target:016x}")
        if target == 0xFFFFFFFFFFFFFFFF:
            print("  (Windows reports -1 for a non-canonical address: look for a corrupted pointer in the registers)")
        elif target < 0x10000:
            print(f"  -> a NULL pointer{f' plus 0x{target:x} (a member of a NULL object)' if target else ''}")
        else:
            desc = namer.describe(target)
            if desc:
                print(f"  -> {desc}")

    print("\nRegisters:")
    for name, _off in REGS:
        v = regs[name]
        desc = namer.describe(v) if v >= 0x10000 or not canonical(v) else ""
        print(f"  {name:<3} 0x{v:016x}  {desc}")

    # Memory around the bad address and around registers that point at objects.
    targets = []
    if code == 0xC0000005 and len(info) >= 2 and info[1] >= 0x10000 and canonical(info[1]):
        targets.append(("bad address", info[1]))
    stack_lo, stack_size = dump.threads.get(tid, (0, 0))
    for name, _off in REGS:
        v = regs[name]
        if name not in ("rip", "rsp", "rbp") and v >= 0x10000 and canonical(v) and dump.read(v, 8) \
                and not dump.module_of(v) and not stack_lo <= v < stack_lo + stack_size:
            targets.append((name, v))
    shown = []
    for label, v in targets:
        if len(shown) >= 4 or any(abs(v - s) < 0x40 for s in shown):
            continue
        lo = (v & ~7) - 0x40
        rows, notable = [], label == "bad address"
        for a in range(lo, lo + 0x80, 8):
            q = dump.qword(a)
            if q is None:
                continue
            desc = namer.describe(q, 1, True) if (dump.module_of(q) or not canonical(q) or q >= 0x10000) else ""
            mark = "  <--" if a <= v < a + 8 else ""
            # worth showing: pointers into modules nearby, or a bad value right where the register points
            notable |= bool(dump.module_of(q)) or (bool(mark) and not canonical(q) and not desc.startswith("text"))
            rows.append(f"    0x{a:016x} ({a - v:+#06x}): 0x{q:016x}  {desc}{mark}")
        if rows and notable:
            shown.append(v)
            print(f"\nMemory around {label} 0x{v:016x}:")
            print("\n".join(rows))

    # Code addresses on the crashing thread's stack: a heuristic call stack.
    if tid in dump.threads:
        rsp = regs["rsp"]
        stack_start, stack_size = dump.threads[tid]
        end = stack_start + stack_size
        rows = []
        a = rsp & ~7
        while a + 8 <= end and len(rows) < 24:
            q = dump.qword(a)
            if q is None:
                break
            m = dump.module_of(q)
            if m:
                mod = namer.module(m)
                s = mod.symbol(mod.image_base + q - m[0]) if mod else None
                # only code that resolves to a source line (skips system DLLs and stale data)
                entries = namer.code_line(q, 1) if s and s[2] in "Tt" else None
                if entries:
                    short = Path(m[3].replace("\\", "/")).name
                    rows.append(f"  rsp+0x{a - rsp:<5x} {short}  {entries[-1][0]}  {entries[0][1]}")
            a += 8
        if rows:
            print(f"\nCode addresses on thread {tid}'s stack (heuristic, may include stale values; "
                  "the .txt has the unwound stack):")
            print("\n".join(rows))


# ----------------------------------------------------------------------------- main

def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("crash", help="crash_*.txt, crash_*.dmp, or a log with '=== CRASH SIGNAL'")
    ap.add_argument("--game", help="game directory with bin/ and portal2/bin/ (default: guessed)")
    args = ap.parse_args()
    path = Path(args.crash)
    head = path.open("rb").read(4)
    if head == b"MDMP":
        kind = "dmp"
    elif "=== CRASH SIGNAL" in path.read_text("utf-8", "replace"):
        kind = "log"
    else:
        kind = "txt"
    game = args.game
    if not game:
        if kind == "log":
            game = ROOT / "build_linux" / "game"
        else:
            game = path.resolve().parent
    finder = ModuleFinder(game)
    {"dmp": report_dmp, "txt": report_txt, "log": report_log}[kind](path, finder)


if __name__ == "__main__":
    main()
