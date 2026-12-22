#!/usr/bin/env python3
"""Disassemble and inspect Android ARM ELF (.so) and iOS ARM Mach-O / .ipa guest binaries.

Supports Android ARM32/64 ELF binaries (libDeadSpace.so), iOS 32-bit ARM Mach-O
binaries (single-arch or FAT/universal), and direct .ipa archives (reads the app
executable from Info.plist in memory without extracting to disk).

usage:
  disas.py [--lib PATH] [-s] [--no-annot] <symbol|substring|0xADDR|0xSTART..0xEND> [count]
  disas.py [--lib PATH] --grep REGEX
  disas.py [--lib PATH] --calls <symbol|substring|0xADDR> [--unique]
  disas.py [--lib PATH] --vtable <ClassName|0xADDR> [slots]
  disas.py [--lib PATH] --xref <string|symbol|0xADDR>

  <symbol|substring>  exact symbol name, else the shortest symbol containing it
  0xADDR              disassemble from an address (odd address = Thumb)
  0xSTART..0xEND      disassemble an exact hex address range
  count               maximum number of instructions (default: whole function, or 80 for 0xADDR)
  -s, --symbolize     symbolize branch targets and data references (on by default for --calls/--vtable/--xref)
  --no-annot          disable inline PC-relative string, float, and symbol annotations
  --grep REGEX        list function symbols whose (mangled or demangled) name matches REGEX
  --calls TARGET      list bl/blx call targets of a function (works on both Android ELF and iOS Mach-O/.ipa)
  --vtable TARGET     dump vtable slots (+0x00, +0x04, ...) with demangled method names
  --xref TARGET       find functions referencing a UTF-16LE/ASCII string, symbol, or hex address
  --lib PATH          guest library (.so, Mach-O, or .ipa; default: $DS_LIB or auto-detected libDeadSpace.so)

The library may also be given as the first positional argument.
Disassembly requires `pip install capstone`; --grep, --vtable, and --xref work without capstone."""
import bisect
import math
import os
import plistlib
import re
import shutil
import struct
import subprocess
import sys
import zipfile

DEFAULT_LIB_CANDIDATES = (
    "apk/assets/guest_libs/libDeadSpace.so",
    "build-windows/gamedata/libDeadSpace.so",
    "build/gamedata/libDeadSpace.so",
    "dist/gamedata/libDeadSpace.so",
)


def resolve_default_lib():
    env = os.environ.get("DS_LIB")
    if env:
        return env
    repo_root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    for rel in DEFAULT_LIB_CANDIDATES:
        if os.path.isfile(rel):
            return rel
        full = os.path.join(repo_root, rel)
        if os.path.isfile(full):
            return full
    return DEFAULT_LIB_CANDIDATES[0]


LIB = resolve_default_lib()


def parse_args(argv):
    opts = {
        "lib": None,
        "symbolize": False,
        "annotate": True,
        "grep": None,
        "calls": None,
        "unique": False,
        "vtable": None,
        "xref": None,
    }
    rest = []
    it = iter(argv)
    for a in it:
        if a == "--lib":
            opts["lib"] = next(it, None) or sys.exit(__doc__)
        elif a in ("-s", "--symbolize"):
            opts["symbolize"] = True
        elif a == "--no-annot":
            opts["annotate"] = False
        elif a == "--grep":
            opts["grep"] = next(it, None) or sys.exit(__doc__)
        elif a == "--calls":
            opts["calls"] = next(it, None) or sys.exit(__doc__)
            opts["symbolize"] = True
        elif a == "--unique":
            opts["unique"] = True
        elif a == "--vtable":
            opts["vtable"] = next(it, None) or sys.exit(__doc__)
            opts["symbolize"] = True
        elif a == "--xref":
            opts["xref"] = next(it, None) or sys.exit(__doc__)
            opts["symbolize"] = True
        elif a in ("-h", "--help"):
            print(__doc__)
            sys.exit(0)
        else:
            rest.append(a)
    return opts, rest


def load_binary_bytes(path):
    """Read raw binary bytes from an ELF/Mach-O file, or directly from an .ipa ZIP archive."""
    try:
        with open(path, "rb") as f:
            head = f.read(4)
    except OSError as e:
        sys.exit(f"cannot read the library {path!r}: {e.strerror} (use --lib PATH or set DS_LIB)")

    if head == b"PK\x03\x04" or path.lower().endswith(".ipa"):
        try:
            with zipfile.ZipFile(path, "r") as z:
                names = z.namelist()
                plists = [n for n in names if n.startswith("Payload/") and n.endswith(".app/Info.plist")]
                if not plists:
                    sys.exit(f"{path!r} is a ZIP/IPA archive with no Payload/*.app/Info.plist")
                app_dir = plists[0][:-len("Info.plist")]
                pl = plistlib.loads(z.read(plists[0]))
                exe = pl.get("CFBundleExecutable")
                if not exe or (app_dir + exe) not in names:
                    sys.exit(f"cannot find CFBundleExecutable {exe!r} inside {path!r}")
                return z.read(app_dir + exe)
        except (OSError, zipfile.BadZipFile, plistlib.InvalidFileException) as e:
            sys.exit(f"cannot read IPA {path!r}: {e}")

    try:
        with open(path, "rb") as f:
            return f.read()
    except OSError as e:
        sys.exit(f"cannot read the library {path!r}: {e.strerror} (use --lib PATH or set DS_LIB)")


class Elf:
    """ELF (32 or 64 bit) reader for functions, data/vtable symbols, and VA-to-file-offset mapping."""

    kind = "elf"

    def __init__(self, path, data=None):
        if data is None:
            try:
                with open(path, "rb") as f:
                    data = f.read()
            except OSError as e:
                sys.exit(f"cannot read the library {path!r}: {e.strerror} (use --lib PATH or set DS_LIB)")
        self.path = path
        self.data = d = data
        if d[:4] != b"\x7fELF":
            sys.exit(f"{path!r} is not an ELF file")
        self.is64 = d[4] == 2
        self.ptr_size = 8 if self.is64 else 4
        e = self.e = "<" if d[5] == 1 else ">"
        if self.is64:
            phoff, shoff = struct.unpack_from(e + "QQ", d, 0x20)
            phentsize, phnum, shentsize, shnum = struct.unpack_from(e + "HHHH", d, 0x36)
        else:
            phoff, shoff = struct.unpack_from(e + "II", d, 0x1C)
            phentsize, phnum, shentsize, shnum = struct.unpack_from(e + "HHHH", d, 0x2A)
        self.segments = []      # PT_LOAD: (vaddr, offset, filesz, flags)
        for i in range(phnum):
            o = phoff + i * phentsize
            if self.is64:
                t, fl, off, va, _pa, filesz, _ms, _al = struct.unpack_from(e + "IIQQQQQQ", d, o)
            else:
                t, off, va, _pa, filesz, _ms, fl, _al = struct.unpack_from(e + "IIIIIIII", d, o)
            if t == 1:
                self.segments.append((va, off, filesz, fl))
        self.sections = []      # (type, offset, size, link, entsize, vaddr, flags)
        self.code_ranges = []   # (vaddr, size) of SHF_EXECINSTR sections
        for i in range(shnum):
            o = shoff + i * shentsize
            if self.is64:
                _n, t, fl, addr, off, size, link, _inf, _al, ent = struct.unpack_from(e + "IIQQQQIIQQ", d, o)
            else:
                _n, t, fl, addr, off, size, link, _inf, _al, ent = struct.unpack_from(e + "IIIIIIIIII", d, o)
            self.sections.append((t, off, size, link, ent, addr, fl))
            if (fl & 0x4) and t == 1 and size > 0:  # SHF_EXECINSTR & SHT_PROGBITS
                self.code_ranges.append((addr, size))
        if not self.code_ranges:
            for va, _off, filesz, fl in self.segments:
                if (fl & 1) and filesz > 0:
                    self.code_ranges.append((va, filesz))
        self._funcs_cache = None
        self._all_syms_cache = None

    def _scan_symbols(self, only_func=True):
        d, e, out = self.data, self.e, set()
        for t, off, size, link, ent, _addr, _fl in self.sections:
            if t not in (2, 11) or not ent or link >= len(self.sections):  # SHT_SYMTAB, SHT_DYNSYM
                continue
            str_off = self.sections[link][1]
            for o in range(off, off + size - ent + 1, ent):
                if self.is64:
                    name, info, _oth, shndx, value, sz = struct.unpack_from(e + "IBBHQQ", d, o)
                else:
                    name, value, sz, info, _oth, shndx = struct.unpack_from(e + "IIIBBH", d, o)
                sym_type = info & 0xF
                if shndx == 0:
                    continue
                if only_func and sym_type != 2:
                    continue
                if not only_func and sym_type not in (0, 1, 2):
                    continue
                end = d.index(b"\0", str_off + name)
                if end == str_off + name:
                    continue
                sym_name = d[str_off + name:end].decode("ascii", "replace")
                if sym_name in ("$a", "$t", "$d"):
                    continue
                out.add((value, sz, sym_name))
        return sorted(out)

    def functions(self):
        """(address|thumb, size, name) of every defined FUNC symbol, from .symtab and .dynsym."""
        if self._funcs_cache is None:
            self._funcs_cache = self._scan_symbols(only_func=True)
        return self._funcs_cache

    def all_symbols(self):
        """(address, size, name) of all defined FUNC/OBJECT/NOTYPE symbols (includes _ZTV* vtables)."""
        if self._all_syms_cache is None:
            self._all_syms_cache = self._scan_symbols(only_func=False)
        return self._all_syms_cache

    def va_to_offset(self, va):
        for seg_va, off, filesz, _fl in self.segments:
            if seg_va <= va < seg_va + filesz:
                return off + va - seg_va
        return va if 0 <= va < len(self.data) else None

    def offset_to_va(self, file_off):
        for seg_va, off, filesz, _fl in self.segments:
            if off <= file_off < off + filesz:
                return seg_va + (file_off - off)
        return file_off

    def read(self, va, size):
        for seg_va, off, filesz, _fl in self.segments:
            if seg_va <= va < seg_va + filesz:
                start = off + va - seg_va
                return self.data[start:start + min(size, seg_va + filesz - va)]
        return self.data[va:va + size] if 0 <= va < len(self.data) else b""


class MachO:
    """32-bit ARM Mach-O (single or FAT) reader for code/data symbols and VA-to-file-offset mapping."""

    kind = "macho"
    ptr_size = 4
    CPU_TYPE_ARM = 12
    CPU_SUBTYPE_ARM_V7 = 9
    LC_SEGMENT = 0x1
    LC_SYMTAB = 0x2
    LC_ENCRYPTION_INFO = 0x21
    S_ATTR_PURE_INSTRUCTIONS = 0x80000000
    S_ATTR_SOME_INSTRUCTIONS = 0x00000400
    N_ARM_THUMB_DEF = 0x0008

    def __init__(self, path, data):
        self.path = path
        self.is64 = False
        magic = struct.unpack_from("<I", data, 0)[0]
        if magic == 0xBEBAFECA:  # FAT_CIGAM (big-endian universal binary)
            nfat = struct.unpack_from(">I", data, 4)[0]
            arm_slices = []
            for i in range(nfat):
                cputype, cpusub, off, size, _align = struct.unpack_from(">IIIII", data, 8 + i * 20)
                if cputype == self.CPU_TYPE_ARM:
                    arm_slices.append((cpusub, off, size))
            if not arm_slices:
                sys.exit(f"{path!r} is a FAT Mach-O with no 32-bit ARM slice")
            arm_slices.sort(key=lambda s: (s[0] == self.CPU_SUBTYPE_ARM_V7, s[0]), reverse=True)
            _, off, size = arm_slices[0]
            data = data[off:off + size]
            magic = struct.unpack_from("<I", data, 0)[0]

        if magic != 0xFEEDFACE:
            sys.exit(f"{path!r}: unsupported Mach-O magic {magic:#x} (only 32-bit little-endian ARM supported)")

        self.data = d = data
        cputype, _cpusub, _ft, ncmds, _sizeofcmds, _flags = struct.unpack_from("<IIIIII", d, 4)
        if cputype != self.CPU_TYPE_ARM:
            sys.exit(f"{path!r}: unsupported Mach-O cputype {cputype:#x} (expected ARM32)")

        self.segments = []      # (vmaddr, fileoff, filesz)
        self.code_sections = {} # 1-based n_sect -> (addr, end_addr)
        self.all_sections = {}  # 1-based n_sect -> (addr, end_addr)
        self.code_ranges = []   # (addr, size)
        self.symtab = None      # (symoff, nsyms, stroff, strsize)
        self.encrypted = None   # (cryptoff, cryptsize, cryptid) if cryptid != 0

        pos = 28
        sect_idx = 0
        for _ in range(ncmds):
            if pos + 8 > len(d):
                break
            cmd, cmdsize = struct.unpack_from("<II", d, pos)
            if cmd == self.LC_SEGMENT and cmdsize >= 56:
                _segname, vmaddr, _vmsz, fileoff, filesz, _mp, _ip, nsects, _fl = struct.unpack_from(
                    "<16sIIIIIIII", d, pos + 8
                )
                if filesz > 0:
                    self.segments.append((vmaddr, fileoff, filesz))
                spos = pos + 56
                for _ in range(nsects):
                    sect_idx += 1
                    if spos + 68 > pos + cmdsize:
                        break
                    _sname, _gname, saddr, ssize, _soff, _sal, _sr, _snr, sflags = struct.unpack_from(
                        "<16s16sIIIIIII", d, spos
                    )
                    self.all_sections[sect_idx] = (saddr, saddr + ssize)
                    if sflags & (self.S_ATTR_PURE_INSTRUCTIONS | self.S_ATTR_SOME_INSTRUCTIONS):
                        self.code_sections[sect_idx] = (saddr, saddr + ssize)
                        if ssize > 0:
                            self.code_ranges.append((saddr, ssize))
                    spos += 68
            elif cmd == self.LC_SYMTAB and cmdsize >= 24:
                self.symtab = struct.unpack_from("<IIII", d, pos + 8)
            elif cmd == self.LC_ENCRYPTION_INFO and cmdsize >= 20:
                coff, csize, cryptid = struct.unpack_from("<III", d, pos + 8)
                if cryptid != 0:
                    self.encrypted = (coff, csize, cryptid)
            pos += cmdsize
        self._funcs_cache = None
        self._all_syms_cache = None

    def _scan_symbols(self, code_only=True):
        if not self.symtab:
            return []
        d = self.data
        symoff, nsyms, stroff, strsize = self.symtab
        strend = stroff + strsize
        valid_sects = self.code_sections if code_only else self.all_sections
        by_sect = {}
        for i in range(nsyms):
            o = symoff + i * 12
            if o + 12 > len(d):
                break
            strx, n_type, n_sect, n_desc, n_value = struct.unpack_from("<IBBHI", d, o)
            if n_type & 0xE0:  # N_STAB debug entry
                continue
            if (n_type & 0x0E) != 0x0E or n_sect not in valid_sects:
                continue
            s0 = stroff + strx
            if s0 >= strend:
                continue
            s1 = d.find(b"\0", s0, strend)
            if s1 < 0 or s1 == s0:
                continue
            name = d[s0:s1].decode("ascii", "replace")
            if name.startswith("__Z"):  # normalize Mach-O leading '_' on C++ mangled symbols
                name = name[1:]
            thumb = 1 if (n_sect in self.code_sections and (n_desc & self.N_ARM_THUMB_DEF)) else 0
            by_sect.setdefault(n_sect, []).append((n_value, thumb, name))

        out = []
        for n_sect, entries in by_sect.items():
            _, sect_end = valid_sects[n_sect]
            entries.sort(key=lambda e: (e[0], e[2]))
            unique_addrs = sorted({e[0] for e in entries})
            next_addr = {}
            for idx, a in enumerate(unique_addrs):
                next_addr[a] = unique_addrs[idx + 1] if idx + 1 < len(unique_addrs) else sect_end
            seen = set()
            for addr, thumb, name in entries:
                key = (addr | thumb, name)
                if key in seen:
                    continue
                seen.add(key)
                sz = max(0, min(next_addr[addr] - addr, 0x4000))
                out.append((addr | thumb, sz, name))
        return sorted(out)

    def functions(self):
        """(address|thumb, inferred_size, name) of defined code symbols in executable sections."""
        if self._funcs_cache is None:
            self._funcs_cache = self._scan_symbols(code_only=True)
        return self._funcs_cache

    def all_symbols(self):
        """(address|thumb, inferred_size, name) of all defined section symbols (including vtables/data)."""
        if self._all_syms_cache is None:
            self._all_syms_cache = self._scan_symbols(code_only=False)
        return self._all_syms_cache

    def va_to_offset(self, va):
        for seg_va, off, filesz in self.segments:
            if seg_va <= va < seg_va + filesz:
                return off + va - seg_va
        return None

    def offset_to_va(self, file_off):
        for seg_va, off, filesz in self.segments:
            if off <= file_off < off + filesz:
                return seg_va + (file_off - off)
        return None

    def read(self, va, size):
        for seg_va, off, filesz in self.segments:
            if seg_va <= va < seg_va + filesz:
                start = off + va - seg_va
                length = min(size, seg_va + filesz - va)
                if self.encrypted:
                    coff, csize, cryptid = self.encrypted
                    if start < coff + csize and start + length > coff:
                        sys.exit(
                            f"{self.path!r}: code at {va:#x} (file {start:#x}) is FairPlay-encrypted "
                            f"(LC_ENCRYPTION_INFO cryptid={cryptid}); use a decrypted binary for disassembly "
                            f"(--grep still works on symbol names)"
                        )
                return self.data[start:start + length]
        return b""


def open_binary(path):
    data = load_binary_bytes(path)
    if len(data) < 4:
        sys.exit(f"{path!r} is too small to be an ELF or Mach-O binary")
    if data[:4] == b"\x7fELF":
        return Elf(path, data)
    magic = struct.unpack_from("<I", data, 0)[0]
    if magic in (0xFEEDFACE, 0xBEBAFECA):
        return MachO(path, data)
    sys.exit(f"{path!r} is not a supported ELF or 32-bit ARM Mach-O binary (magic={data[:4].hex()})")


# ---------------------------------------------------------------------------
# Pure-Python fallback Itanium C++ demangler (used when c++filt is unavailable)
# ---------------------------------------------------------------------------
_BUILTIN_TYPES = {
    "v": "void", "w": "wchar_t", "b": "bool", "c": "char", "a": "signed char",
    "h": "unsigned char", "s": "short", "t": "unsigned short", "i": "int",
    "j": "unsigned int", "l": "long", "m": "unsigned long", "x": "long long",
    "y": "unsigned long long", "f": "float", "d": "double", "e": "long double",
}


def _demangle_fallback_one(name):
    """Lightweight Itanium C++ demangler for readable offline names when c++filt is absent."""
    s = name
    if s.startswith("__Z"):
        s = s[1:]
    if not s.startswith("_Z"):
        return name
    prefix = ""
    pos = 2
    if s.startswith("_ZTV"):
        prefix = "vtable for "
        pos = 4
    elif s.startswith("_ZTI"):
        prefix = "typeinfo for "
        pos = 4
    elif s.startswith("_ZTS"):
        prefix = "typeinfo name for "
        pos = 4
    elif s.startswith("_ZThn"):
        m = re.match(r"_ZThn\d+_", s)
        if m:
            prefix = "non-virtual thunk to "
            pos = m.end()

    def read_len_name(i):
        j = i
        while j < len(s) and s[j].isdigit():
            j += 1
        if j == i:
            return None, i
        n = int(s[i:j])
        if n <= 0 or j + n > len(s):
            return None, i
        return s[j:j + n], j + n

    parts = []
    const_qual = False
    if pos < len(s) and s[pos] == "N":
        pos += 1
        while pos < len(s) and s[pos] in "KVR":
            if s[pos] == "K":
                const_qual = True
            pos += 1
        while pos < len(s) and s[pos] != "E":
            ch = s[pos]
            if ch.isdigit():
                part, pos = read_len_name(pos)
                if part is None:
                    return name
                parts.append(part)
            elif ch in ("C", "D") and pos + 1 < len(s) and s[pos + 1] in "012":
                base = parts[-1] if parts else ""
                parts.append(("~" + base) if ch == "D" else base)
                pos += 2
            elif ch == "I":
                # Skip template argument list cleanly by tracking I..E depth
                depth = 1
                pos += 1
                while pos < len(s) and depth > 0:
                    if s[pos] == "L":
                        # Itanium literal <expr-primary>: L <type> <value> E (digits are literal value, not length)
                        end_e = s.find("E", pos + 2)
                        pos = (end_e + 1) if end_e != -1 else len(s)
                    elif s[pos] in ("I", "N", "X"):
                        depth += 1
                        pos += 1
                    elif s[pos] == "E":
                        depth -= 1
                        pos += 1
                    elif s[pos].isdigit():
                        nm, nxt = read_len_name(pos)
                        if nm is not None and (nm[0].isalpha() or nm[0] == "_"):
                            pos = nxt
                        else:
                            pos += 1
                    else:
                        pos += 1
                if parts:
                    parts[-1] += "<...>"
            elif ch == "S":
                pos += 1
                if pos < len(s) and s[pos] == "t":
                    parts.append("std")
                    pos += 1
                else:
                    while pos < len(s) and s[pos] != "_":
                        pos += 1
                    pos += 1
            else:
                return name
        if pos < len(s) and s[pos] == "E":
            pos += 1
    elif pos < len(s) and s[pos].isdigit():
        part, pos = read_len_name(pos)
        if part is None:
            return name
        parts.append(part)
    else:
        return name

    if not parts:
        return name
    qual = "::".join(parts)
    if prefix:
        return prefix + qual
    # Minimal parameter hint for functions
    args = []
    if pos < len(s):
        p = pos
        while p < len(s) and len(args) < 8:
            c = s[p]
            if c in _BUILTIN_TYPES:
                args.append(_BUILTIN_TYPES[c])
                p += 1
            elif c == "P":
                p += 1
                if p < len(s) and s[p] == "K":
                    p += 1
                if p < len(s) and s[p] in _BUILTIN_TYPES:
                    args.append(_BUILTIN_TYPES[s[p]] + "*")
                    p += 1
                elif p < len(s) and s[p].isdigit():
                    nm, p = read_len_name(p)
                    args.append((nm or "?") + "*")
                else:
                    args.append("...")
                    break
            elif c == "R":
                p += 1
                if p < len(s) and s[p] == "K":
                    p += 1
                if p < len(s) and s[p].isdigit():
                    nm, p = read_len_name(p)
                    args.append((nm or "?") + "&")
                else:
                    args.append("...")
                    break
            elif c.isdigit():
                nm, p = read_len_name(p)
                if nm:
                    args.append(nm)
                else:
                    break
            else:
                args.append("...")
                break
    if args == ["void"]:
        args = []
    sig = f"{qual}({', '.join(args)})" if pos < len(s) else qual
    if const_qual:
        sig += " const"
    return sig


_CPPFILT_OK = None


def demangle(names):
    global _CPPFILT_OK
    if not names:
        return []
    if _CPPFILT_OK is None:
        _CPPFILT_OK = bool(shutil.which("c++filt"))
    if _CPPFILT_OK:
        try:
            # -n: LLVM's c++filt (macOS) otherwise drops a leading underscore and then leaves _Z names as they are
            r = subprocess.run(["c++filt", "-n"], input="\n".join(names), capture_output=True, text=True, timeout=3)
            if r.returncode == 0:
                out = r.stdout.splitlines()
                if len(out) >= len(names):
                    return [_demangle_fallback_one(n) if o == n else o for n, o in zip(names, out)]
        except (OSError, subprocess.SubprocessError):
            _CPPFILT_OK = False
    return [_demangle_fallback_one(n) for n in names]


def demangle_one(name):
    return demangle([name])[0]


# ---------------------------------------------------------------------------
# Symbol index + inline literal (UTF-16LE / ASCII / float / symbol) helpers
# ---------------------------------------------------------------------------
class SymbolIndex:
    def __init__(self, binary, include_data=True, do_demangle=True):
        raw = binary.all_symbols() if include_data else binary.functions()
        by_addr = {}
        for va, sz, name in raw:
            a = va & ~1
            # Prefer non-empty / more specific symbol names at identical addresses
            if a not in by_addr or (len(name) > len(by_addr[a][1]) and not name.startswith("$")):
                by_addr[a] = (sz, name)
        ordered = sorted((a, sz, nm) for a, (sz, nm) in by_addr.items())
        self.addrs = [a for a, _, _ in ordered]
        self.sizes = [sz for _, sz, _ in ordered]
        self.raw_names = [nm for _, _, nm in ordered]
        self.do_demangle = do_demangle
        self._dem_cache = {}

    def _name_at(self, i):
        raw = self.raw_names[i]
        if not self.do_demangle:
            return raw
        cached = self._dem_cache.get(i)
        if cached is None:
            cached = demangle_one(raw)
            self._dem_cache[i] = cached
        return cached

    def lookup(self, va, exact_only=False):
        va &= ~1
        i = bisect.bisect_right(self.addrs, va) - 1
        if i < 0:
            return None
        delta = va - self.addrs[i]
        if exact_only:
            return self._name_at(i) if delta == 0 else None
        sz = self.sizes[i]
        if sz and delta >= sz and delta > 0x4000:
            return None
        nm = self._name_at(i)
        return nm if delta == 0 else f"{nm}+{delta:#x}"


def try_read_utf16le(binary, va, max_chars=72):
    raw = binary.read(va, max_chars * 2 + 2)
    if len(raw) < 6:
        return None
    chars = []
    for off in range(0, len(raw) - 1, 2):
        code = raw[off] | (raw[off + 1] << 8)
        if code == 0:
            if len(chars) >= 2:
                return "".join(chars)
            return None
        if 0x20 <= code <= 0x7E or code in (0x09, 0x0A):
            chars.append(chr(code))
        else:
            return None
    return None


def try_read_ascii(binary, va, max_chars=72):
    raw = binary.read(va, max_chars + 1)
    if len(raw) < 4:
        return None
    chars = []
    for b in raw:
        if b == 0:
            if len(chars) >= 3:
                return "".join(chars)
            return None
        if 0x20 <= b <= 0x7E or b in (0x09, 0x0A):
            chars.append(chr(b))
        else:
            return None
    return None


def describe_address(binary, va, sym_index=None, allow_approx_sym=True):
    """Describe a resolved VA as a symbol, UTF-16LE string, or ASCII string."""
    if va <= 0x1000:
        return None
    if sym_index is not None:
        sym = sym_index.lookup(va, exact_only=True)
        if sym:
            return f"&{sym} @ {va:#x}"
    # Check UTF-16LE first (Dead Space uses UTF-16LE for UI/layout/entity/sound IDs)
    if (va & 1) == 0:
        w = try_read_utf16le(binary, va)
        if w is not None:
            return f"L{w!r} @ {va:#x}"
    a = try_read_ascii(binary, va)
    if a is not None:
        return f"{a!r} @ {va:#x}"
    if allow_approx_sym and sym_index is not None:
        sym = sym_index.lookup(va, exact_only=False)
        if sym:
            return f"&{sym} @ {va:#x}"
    return None


_RE_PC_MEM = re.compile(r"^([a-z0-9]+),\s*\[pc(?:,\s*#(-?(?:0x[0-9a-f]+|\d+)))?\]$", re.I)
_RE_MOVW = re.compile(r"^(r\d+|sb|sl|fp|ip|lr),\s*#(0x[0-9a-f]+|\d+)$", re.I)
_RE_ADD_PC_3 = re.compile(r"^(r\d+|sb|sl|fp|ip|lr),\s*pc,\s*(r\d+|sb|sl|fp|ip|lr)$", re.I)
_RE_ADD_PC_2 = re.compile(r"^(r\d+|sb|sl|fp|ip|lr),\s*pc$", re.I)


def _norm_reg(reg):
    r = reg.lower()
    return {"sb": "r9", "sl": "r10", "fp": "r11", "ip": "r12"}.get(r, r)


def resolve_symbol_target(binary, syms, query, explicit_count=None):
    """Resolve <symbol|substring|0xADDR|0xSTART..0xEND> -> (va, size, thumb, display_name, candidates)."""
    if ".." in query and query.lower().startswith("0x"):
        lo_s, hi_s = query.split("..", 1)
        lo = int(lo_s, 16)
        hi = int(hi_s, 16)
        thumb = lo & 1
        lo &= ~1
        if hi <= lo:
            sys.exit(f"invalid address range {query!r}")
        return lo, hi - lo, thumb, f"{lo:#x}..{hi:#x}", []

    if query.lower().startswith("0x"):
        va = int(query, 16)
        thumb = va & 1
        va &= ~1
        size = (explicit_count or 80) * (2 if thumb else 4)
        return va, size, thumb, query, []

    exact = [s for s in syms if s[2] == query]
    cands = exact or sorted((s for s in syms if query in s[2]), key=lambda s: len(s[2]))
    if not cands:
        # Also try matching demangled names
        dem = demangle([s[2] for s in syms])
        q_low = query.lower()
        cands = sorted(
            (s for s, dn in zip(syms, dem) if q_low in dn.lower()),
            key=lambda s: len(s[2]),
        )
    if not cands:
        sys.exit(f"no symbol containing {query!r} (try --grep)")
    va, size, name = cands[0]
    thumb = va & 1
    va &= ~1
    if explicit_count:
        size = min(size or explicit_count * 4, explicit_count * 4)
    elif not size:
        size = 80 * 4
    return va, size, thumb, name, ([] if exact else cands[:8])


def extract_calls(binary, va, size, thumb, sym_index=None):
    """Return list of (insn_addr, mnemonic, target_va, target_name) for bl/blx in [va, va+size)."""
    try:
        from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
    except ImportError:
        sys.exit("capstone is required for --calls (pip install capstone)")

    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if thumb else CS_MODE_ARM)
    calls = []
    for ins in md.disasm(binary.read(va, size), va):
        if ins.mnemonic in ("bl", "blx") and ins.op_str.startswith("#"):
            target = int(ins.op_str[1:], 16)
            tname = sym_index.lookup(target) if sym_index else None
            calls.append((ins.address, ins.mnemonic, target, tname or f"{target:#x}"))
    return calls


def format_disassembly(binary, va, size, thumb, sym_index=None, annotate=True):
    """Yield formatted disassembly lines with optional symbol and PC-relative literal annotations."""
    try:
        from capstone import CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, Cs
    except ImportError:
        sys.exit("capstone is required for disassembly (pip install capstone); --grep/--vtable/--xref work without it")

    md = Cs(CS_ARCH_ARM, CS_MODE_THUMB if thumb else CS_MODE_ARM)
    # Track pending register values for PIC resolution: reg -> (value_u32, is_movw)
    reg_vals = {}
    for ins in md.disasm(binary.read(va, size), va):
        notes = []
        mnem = ins.mnemonic.lower()
        ops = ins.op_str

        if sym_index is not None and mnem in ("bl", "blx") and ops.startswith("#"):
            target = int(ops[1:], 16)
            tname = sym_index.lookup(target)
            notes.append((tname or f"{target:#x}")[:110])

        if annotate:
            pc_base = ((ins.address + 4) & ~3) if thumb else (ins.address + 8)
            m_pc = _RE_PC_MEM.match(ops)
            if m_pc and mnem in ("vldr", "vldr.32", "vldr.64"):
                reg = m_pc.group(1).lower()
                imm = int(m_pc.group(2), 0) if m_pc.group(2) else 0
                pool = pc_base + imm
                if reg.startswith("d"):
                    raw = binary.read(pool, 8)
                    if len(raw) == 8:
                        val = struct.unpack("<d", raw)[0]
                        if math.isfinite(val):
                            notes.append(f"={val:g}")
                else:
                    raw = binary.read(pool, 4)
                    if len(raw) == 4:
                        bits = struct.unpack("<I", raw)[0]
                        val = struct.unpack("<f", raw)[0]
                        if math.isfinite(val):
                            notes.append(f"={val:g}f ({bits:#x})")
            elif m_pc and mnem in ("ldr", "ldr.w"):
                reg = _norm_reg(m_pc.group(1))
                imm = int(m_pc.group(2), 0) if m_pc.group(2) else 0
                pool = pc_base + imm
                raw = binary.read(pool, 4)
                if len(raw) == 4:
                    uval = struct.unpack("<I", raw)[0]
                    reg_vals[reg] = uval
                    desc = describe_address(binary, uval, sym_index, allow_approx_sym=False)
                    if desc:
                        notes.append(desc)
                    else:
                        notes.append(f"pool={uval:#x}")
            elif mnem in ("movw", "mov.w") and _RE_MOVW.match(ops):
                m = _RE_MOVW.match(ops)
                reg = _norm_reg(m.group(1))
                reg_vals[reg] = int(m.group(2), 0) & 0xFFFF
            elif mnem == "movt" and _RE_MOVW.match(ops):
                m = _RE_MOVW.match(ops)
                reg = _norm_reg(m.group(1))
                hi = int(m.group(2), 0) & 0xFFFF
                lo = reg_vals.get(reg, 0) & 0xFFFF
                uval = (hi << 16) | lo
                reg_vals[reg] = uval
                desc = describe_address(binary, uval, sym_index)
                if desc:
                    notes.append(desc)
            elif mnem in ("add", "add.w"):
                m3 = _RE_ADD_PC_3.match(ops)
                m2 = _RE_ADD_PC_2.match(ops)
                if m3:
                    dst, src = _norm_reg(m3.group(1)), _norm_reg(m3.group(2))
                    if src in reg_vals:
                        sval = struct.unpack("<i", struct.pack("<I", reg_vals[src]))[0]
                        target = ((ins.address + (4 if thumb else 8)) + sval) & 0xFFFFFFFF
                        reg_vals[dst] = target
                        desc = describe_address(binary, target, sym_index)
                        notes.append(desc if desc else f"={target:#x}")
                elif m2:
                    dst = _norm_reg(m2.group(1))
                    if dst in reg_vals:
                        sval = struct.unpack("<i", struct.pack("<I", reg_vals[dst]))[0]
                        target = ((ins.address + (4 if thumb else 8)) + sval) & 0xFFFFFFFF
                        reg_vals[dst] = target
                        desc = describe_address(binary, target, sym_index)
                        notes.append(desc if desc else f"={target:#x}")
            else:
                # Invalidate overwritten destination register when instruction writes a reg
                comma = ops.find(",")
                if comma > 0 and mnem not in ("cmp", "cmn", "tst", "teq", "str", "strb", "strh", "stm", "push"):
                    dst = _norm_reg(ops[:comma].strip())
                    reg_vals.pop(dst, None)

        extra = ("  ; " + " | ".join(notes)) if notes else ""
        yield f"{ins.address:08x}: {ins.mnemonic:8s} {ops}{extra}"


# ---------------------------------------------------------------------------
# --vtable helper
# ---------------------------------------------------------------------------
def dump_vtable(binary, query, max_slots=None):
    all_syms = binary.all_symbols()
    sym_index = SymbolIndex(binary, include_data=True, do_demangle=True)
    if query.lower().startswith("0x"):
        va = int(query, 16)
        size = (max_slots or 32) * binary.ptr_size
        title = f"vtable @ {va:#x}"
    else:
        ztvs = [s for s in all_syms if s[2].startswith("_ZTV")]
        q_low = query.lower()
        exact = [s for s in ztvs if s[2] == query or s[2].lower() == f"_ztv{len(query)}{q_low}"]
        cands = exact or sorted((s for s in ztvs if q_low in s[2].lower()), key=lambda s: len(s[2]))
        if not cands:
            sys.exit(f"no vtable symbol matching {query!r}")
        if not exact and len(cands) > 1:
            for c in cands[:8]:
                print("cand:", hex(c[0]), c[1], demangle_one(c[2]))
        va, size, raw_name = cands[0]
        if max_slots:
            size = (max_slots + 2) * binary.ptr_size
        elif not size or size > 512 * binary.ptr_size:
            size = 40 * binary.ptr_size
        title = f"{demangle_one(raw_name)} ({raw_name}) @ {va:#x} (vptr = {va + 2 * binary.ptr_size:#x}, size {size})"

    ps = binary.ptr_size
    fmt = "<Q" if ps == 8 else "<I"
    raw = binary.read(va, size)
    n = len(raw) // ps
    print(f"== {title}")
    for i in range(n):
        val = struct.unpack_from(fmt, raw, i * ps)[0]
        if i == 0:
            print(f"  raw[{i:2d}]          {val:08x}  (offset-to-top)")
        elif i == 1:
            nm = sym_index.lookup(val, exact_only=True) or f"{val:#x}"
            print(f"  raw[{i:2d}]          {val:08x}  (rtti: {nm})")
        else:
            slot = i - 2
            off = slot * ps
            nm = sym_index.lookup(val) if val else "nullptr"
            print(f"  slot[{slot:2d}] +{off:#04x}  {val:08x}  {nm or hex(val)}")


# ---------------------------------------------------------------------------
# --xref helper (fast binary scan for string/symbol/address references)
# ---------------------------------------------------------------------------
def _find_string_vas(binary, text):
    """Return sorted list of (va, encoding_tag, full_string) for UTF-16LE and ASCII matches."""
    hits = []
    seen = set()
    d = binary.data
    for tag, enc, step in (("utf16le", "utf-16le", 2), ("ascii", "ascii", 1)):
        try:
            needle = text.encode(enc)
        except UnicodeEncodeError:
            continue
        pos = 0
        while True:
            idx = d.find(needle, pos)
            if idx < 0:
                break
            pos = idx + step
            # Walk back to string start (up to 64 chars) so exact entity strings like L"BTN_ARROW_LEFT"
            # resolve to their true start address, which is what code loads via PC-relative offset.
            start = idx
            if step == 2:
                while start >= 2 and (idx - start) < 128:
                    code = d[start - 2] | (d[start - 1] << 8)
                    if 0x20 <= code <= 0x7E:
                        start -= 2
                    else:
                        break
            else:
                while start >= 1 and (idx - start) < 128 and 0x20 <= d[start - 1] <= 0x7E:
                    start -= 1
            va = binary.offset_to_va(start)
            if va is None or (va, tag) in seen:
                continue
            full = try_read_utf16le(binary, va) if tag == "utf16le" else try_read_ascii(binary, va)
            if full is not None and text in full:
                seen.add((va, tag))
                hits.append((va, tag, full))
    return sorted(hits)


def _scan_arm_code_xrefs(binary, target_vas):
    """Fast scan of ARM32 executable code for bl/blx calls and ldr [pc] (+ add pc) references."""
    target_set = set(target_vas)
    hits = []  # (insn_va, target_va, kind)
    for seg_va, seg_sz in binary.code_ranges:
        code = binary.read(seg_va, seg_sz)
        n_words = len(code) // 4
        words = memoryview(code[:n_words * 4]).cast("I")
        for idx, w in enumerate(words):
            addr = seg_va + idx * 4

            # 1. ARM bl / blx imm24
            op_hi = (w >> 24) & 0xFF
            if (op_hi & 0x0F) == 0x0B or (op_hi & 0xFE) == 0xFA:
                imm24 = w & 0x00FFFFFF
                if imm24 & 0x00800000:
                    imm24 -= 0x01000000
                h_bit = ((w >> 23) & 2) if (op_hi & 0xFE) == 0xFA else 0
                tgt = (addr + 8 + (imm24 << 2) + h_bit) & 0xFFFFFFFF
                if tgt in target_set:
                    hits.append((addr, tgt, "bl"))
                continue

            # 2. ARM ldr rX, [pc, #+/-imm12]
            if (w & 0x0F7F0000) == 0x051F0000:
                imm = w & 0xFFF
                u = (w >> 23) & 1
                lit_va = addr + 8 + (imm if u else -imm)
                raw = binary.read(lit_va, 4)
                if len(raw) != 4:
                    continue
                uval = struct.unpack("<I", raw)[0]
                if uval in target_set:
                    hits.append((addr, uval, "ldr"))
                    continue
                sval = struct.unpack("<i", raw)[0]
                rd = (w >> 12) & 0xF
                # Look ahead up to 6 instructions for `add rY, pc, rD` or `add rY, rD, pc`
                for k in range(1, 7):
                    if idx + k >= n_words:
                        break
                    w2 = words[idx + k]
                    # add rY, pc, rM  (cond 000 0100 0 1111 rY 00000000 rM)
                    if (w2 & 0x0FFF0FFF) == (0x008F0000 | rd) or (w2 & 0x0FFF0FFF) == (0x0080000F | (rd << 16)):
                        add_va = addr + k * 4
                        tgt = (add_va + 8 + sval) & 0xFFFFFFFF
                        if tgt in target_set:
                            hits.append((add_va, tgt, "pic-ref"))
                        break
    return hits


def _scan_thumb_code_xrefs(binary, target_vas):
    """Fast scan of Thumb-2 (iOS ARMv7) executable code for bl/blx and movw/movt + add pc refs."""
    target_set = set(target_vas)
    hits = []
    for seg_va, seg_sz in binary.code_ranges:
        code = binary.read(seg_va, seg_sz)
        n_half = len(code) // 2
        halfs = memoryview(code[:n_half * 2]).cast("H")
        movw_vals = {}  # rd -> (lo16, addr)
        movt_vals = {}  # rd -> (u32, addr)
        i = 0
        while i < n_half:
            hw1 = halfs[i]
            addr = seg_va + i * 2
            is32 = (hw1 & 0xF800) in (0xE800, 0xF000, 0xF800)
            if is32 and i + 1 < n_half:
                hw2 = halfs[i + 1]
                # Thumb-2 BL / BLX(imm): hw1[15:11]=11110, hw2[15:14]=11, hw2[12]=1 (BL) or 0 (BLX)
                if (hw1 & 0xF800) == 0xF000 and (hw2 & 0xD000) in (0xD000, 0xC000):
                    s = (hw1 >> 10) & 1
                    imm10 = hw1 & 0x3FF
                    j1 = (hw2 >> 13) & 1
                    j2 = (hw2 >> 11) & 1
                    i1 = (~(j1 ^ s)) & 1
                    i2 = (~(j2 ^ s)) & 1
                    imm11 = hw2 & 0x7FF
                    is_blx = (hw2 & 0x1000) == 0
                    if is_blx:
                        imm25 = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | ((imm11 & ~1) << 1)
                        if s:
                            imm25 -= (1 << 25)
                        tgt = (((addr + 4) & ~3) + imm25) & 0xFFFFFFFF
                    else:
                        imm25 = (s << 24) | (i1 << 23) | (i2 << 22) | (imm10 << 12) | (imm11 << 1)
                        if s:
                            imm25 -= (1 << 25)
                        tgt = (addr + 4 + imm25) & 0xFFFFFFFF
                    if tgt in target_set:
                        hits.append((addr, tgt, "bl"))
                # Thumb-2 MOVW (T3): hw1 = 11110 i 100100 imm4, hw2 = 0 imm3 Rd imm8
                elif (hw1 & 0xFBF0) == 0xF240 and (hw2 & 0x8000) == 0:
                    rd = (hw2 >> 8) & 0xF
                    imm16 = ((hw1 & 0xF) << 12) | (((hw1 >> 10) & 1) << 11) | (((hw2 >> 12) & 7) << 8) | (hw2 & 0xFF)
                    movw_vals[rd] = (imm16, addr)
                # Thumb-2 MOVT (T1): hw1 = 11110 i 101100 imm4, hw2 = 0 imm3 Rd imm8
                elif (hw1 & 0xFBF0) == 0xF2C0 and (hw2 & 0x8000) == 0:
                    rd = (hw2 >> 8) & 0xF
                    imm16 = ((hw1 & 0xF) << 12) | (((hw1 >> 10) & 1) << 11) | (((hw2 >> 12) & 7) << 8) | (hw2 & 0xFF)
                    if rd in movw_vals and (addr - movw_vals[rd][1]) <= 24:
                        uval = (imm16 << 16) | movw_vals[rd][0]
                        movt_vals[rd] = (uval, addr)
                        if uval in target_set:
                            hits.append((addr, uval, "movw/t"))
                i += 2
            else:
                # 16-bit Thumb ADD Rdn, PC  (01000100 D 1111 Rdn -> 0x4478 | (D<<7) | Rdn)
                if (hw1 & 0xFF78) == 0x4478:
                    rd = ((hw1 >> 4) & 8) | (hw1 & 7)
                    if rd in movt_vals and (addr - movt_vals[rd][1]) <= 24:
                        sval = struct.unpack("<i", struct.pack("<I", movt_vals[rd][0]))[0]
                        tgt = (addr + 4 + sval) & 0xFFFFFFFF
                        if tgt in target_set:
                            hits.append((addr, tgt, "pic-ref"))
                i += 1
    return hits


def find_xrefs(binary, query):
    sym_index = SymbolIndex(binary, include_data=True, do_demangle=True)
    targets = {}  # va -> label
    if query.lower().startswith("0x"):
        va = int(query, 16) & ~1
        targets[va] = sym_index.lookup(va) or f"{va:#x}"
    else:
        # Check exact symbol match first; otherwise collect both symbol matches and string matches
        all_syms = binary.all_symbols()
        exact = [s for s in all_syms if s[2] == query]
        if exact:
            for va, _sz, nm in exact:
                targets[va & ~1] = demangle_one(nm)
        else:
            for va, tag, full in _find_string_vas(binary, query):
                prefix = "L" if tag == "utf16le" else ""
                targets[va] = f"{prefix}{full!r}"
            # If no string found, try matching a function/data symbol name
            if not targets:
                cands = sorted((s for s in all_syms if query in s[2]), key=lambda s: len(s[2]))
                for va, _sz, nm in cands[:5]:
                    targets[va & ~1] = demangle_one(nm)

    if not targets:
        sys.exit(f"no string or symbol matching {query!r}")

    for va, label in sorted(targets.items()):
        print(f"target {va:#x}: {label}")

    if binary.kind == "macho":
        hits = _scan_thumb_code_xrefs(binary, targets.keys())
        hits.extend(_scan_arm_code_xrefs(binary, targets.keys()))
    else:
        hits = _scan_arm_code_xrefs(binary, targets.keys())

    # Deduplicate and display enclosing function
    seen = set()
    func_index = SymbolIndex(binary, include_data=False, do_demangle=True)
    for ins_va, tgt_va, kind in sorted(hits):
        if (ins_va, tgt_va) in seen:
            continue
        seen.add((ins_va, tgt_va))
        loc = func_index.lookup(ins_va) or f"{ins_va:#x}"
        print(f"  {ins_va:08x} [{kind:7s}] {loc}  ->  {targets[tgt_va]}")
    print(f"{len(seen)} reference(s)")


def main(argv):
    opts, rest = parse_args(argv)
    lib_path = opts["lib"]
    if not lib_path and rest and os.path.isfile(rest[0]) and not rest[0].startswith("0x"):
        lib_path = rest.pop(0)
    lib_path = lib_path or LIB
    binary = open_binary(lib_path)

    if opts["vtable"]:
        max_slots = int(rest[0]) if rest else None
        dump_vtable(binary, opts["vtable"], max_slots=max_slots)
        return

    if opts["xref"]:
        find_xrefs(binary, opts["xref"])
        return

    syms = binary.functions()
    if opts["grep"]:
        pattern = re.compile(opts["grep"], re.I)
        raw_names = sorted({s[2] for s in syms})
        matches = [n for n in raw_names if pattern.search(n)]
        if not matches:
            dem = demangle(raw_names)
            matches = [n for n, dn in zip(raw_names, dem) if pattern.search(dn)]
        for name in matches:
            print(name)
        return

    if opts["calls"]:
        va, size, thumb, name, cands = resolve_symbol_target(binary, syms, opts["calls"])
        for c in cands:
            print("cand:", hex(c[0]), c[1], c[2])
        sym_index = SymbolIndex(binary, include_data=False, do_demangle=True)
        print(f"== {demangle_one(name)} ({name}) @ {va:#x} size {size} {'thumb' if thumb else 'arm'}")
        seen = set()
        for ins_va, mnem, tgt, tname in extract_calls(binary, va, size, thumb, sym_index):
            if opts["unique"]:
                if tname in seen:
                    continue
                seen.add(tname)
            print(f"  {ins_va:08x}: {mnem:4s} {tname}")
        return

    if not rest:
        print(__doc__)
        sys.exit(1)

    q = rest[0]
    explicit = int(rest[1]) if len(rest) > 1 else None
    va, size, thumb, name, cands = resolve_symbol_target(binary, syms, q, explicit)
    for c in cands:
        print("cand:", hex(c[0]), c[1], c[2])

    sym_index = SymbolIndex(binary, include_data=True, do_demangle=True) if opts["symbolize"] else None
    print(f"== {name} @ {va:#x} size {size} {'thumb' if thumb else 'arm'}")
    for line in format_disassembly(binary, va, size, thumb, sym_index=sym_index, annotate=opts["annotate"]):
        print(line)


if __name__ == "__main__":
    main(sys.argv[1:])
