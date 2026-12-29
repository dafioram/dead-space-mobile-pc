#!/usr/bin/env python3
"""Synthetic unit tests for developer & iOS investigation tools:
  - tools/disas.py (ELF/Mach-O/IPA, fallback demangler, inline annotations, --calls, --vtable, --xref)
  - tools/ios_diff.py (--class and --calls diffs across Android ELF and iOS Mach-O/.ipa)
  - tools/sbin.py (layout --tree, --anchors, --grep, archive reading, layouts-diff)
  - tools/m3g_pack.py (IM-M3G/JSR-184 TexturePack parsing, zlib sections, list/diff, .ipa shorthand)
  - tools/dev.py (DevSession button parsing, atomic send/sync handshake, wait_for_button, tap_button)

All test fixtures are constructed synthetically in memory / temp directories (zero game assets).
"""
import contextlib
import io
import os
import plistlib
import struct
import subprocess
import sys
import tempfile
import threading
import time
import unittest
import zipfile
import zlib
from unittest import mock

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TOOLS = os.path.join(ROOT, "tools")
TESTS = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, TOOLS)
sys.path.insert(0, TESTS)

import dev  # noqa: E402
import disas  # noqa: E402
import ios_diff  # noqa: E402
import m3g_pack  # noqa: E402
import sbin  # noqa: E402
from test_sbin import Db  # noqa: E402

try:
    import capstone  # noqa: F401
    HAS_CAPSTONE = True
except ImportError:
    HAS_CAPSTONE = False


def _run_tool(script, *args):
    return subprocess.run(
        [sys.executable, os.path.join(TOOLS, script), *args],
        capture_output=True,
        text=True,
    )


# ---------------------------------------------------------------------------
# Synthetic ARM32 ELF builder
# ---------------------------------------------------------------------------
def _arm_bl(src_va, dst_va):
    delta = (dst_va - (src_va + 8)) >> 2
    return 0xEB000000 | (delta & 0x00FFFFFF)


def _arm_ldr_pc(rd, src_va, pool_va):
    diff = pool_va - (src_va + 8)
    u = 1 if diff >= 0 else 0
    return 0xE51F0000 | (u << 23) | (rd << 12) | (abs(diff) & 0xFFF)


def _arm_vldr_s0_pc(src_va, pool_va):
    diff = pool_va - (src_va + 8)
    u = 1 if diff >= 0 else 0
    imm8 = (abs(diff) >> 2) & 0xFF
    return 0xED1F0A00 | (u << 23) | imm8


def _arm_add_pc(rd, rm):
    # add rd, pc, rm  (cond=AL 0xE, op=000 0100 0, Rn=15, Rd=rd, shift=0, Rm=rm)
    return 0xE08F0000 | (rd << 12) | (rm & 0xF)


def build_synthetic_arm_elf():
    """Build a minimal valid 32-bit ARM ELF with .text, .rodata, .symtab, .strtab."""
    text_va = 0x1000
    rodata_va = 0x2000

    # Layout in .rodata:
    # +0x00: UTF-16LE L"BTN_TEST\0"
    # +0x20: ASCII "hello_world\0"
    # +0x40: vtable for MyClass (_ZTV7MyClass): [0, rtti=0, init_va, helper_va]
    wstr_va = rodata_va + 0x00
    astr_va = rodata_va + 0x20
    vtable_va = rodata_va + 0x40

    # Layout in .text:
    # 0x1000: _ZN7MyClass4initEv (size 0x30):
    #   0x1000: ldr r1, [pc, #pool0]       ; pic offset to wstr_va relative to 0x1004+8
    #   0x1004: add r1, pc, r1             ; -> L"BTN_TEST"
    #   0x1008: ldr r2, [pc, #pool1]       ; pic offset to astr_va relative to 0x100c+8
    #   0x100c: add r2, pc, r2             ; -> "hello_world"
    #   0x1010: vldr s0, [pc, #pool2]      ; -> 2.5f
    #   0x1014: bl helper_va               ; -> MyClass::helper()
    #   0x1018: bl android_only_va         ; -> MyClass::androidOnly()
    #   0x101c: bx lr
    #   0x1020: pool0 (wstr_va - (0x1004 + 8))
    #   0x1024: pool1 (astr_va - (0x100c + 8))
    #   0x1028: pool2 (2.5f)
    #   0x102c: nop
    # 0x1030: _ZN7MyClass6helperEv (size 0x08)
    # 0x1038: _ZN7MyClass11androidOnlyEv (size 0x08)
    init_va = text_va
    helper_va = text_va + 0x30
    android_only_va = text_va + 0x38

    text = bytearray()
    words = [
        _arm_ldr_pc(1, init_va + 0x00, init_va + 0x20),
        _arm_add_pc(1, 1),
        _arm_ldr_pc(2, init_va + 0x08, init_va + 0x24),
        _arm_add_pc(2, 2),
        _arm_vldr_s0_pc(init_va + 0x10, init_va + 0x28),
        _arm_bl(init_va + 0x14, helper_va),
        _arm_bl(init_va + 0x18, android_only_va),
        0xE12FFF1E,  # bx lr
        (wstr_va - (init_va + 0x04 + 8)) & 0xFFFFFFFF,
        (astr_va - (init_va + 0x0C + 8)) & 0xFFFFFFFF,
        struct.unpack("<I", struct.pack("<f", 2.5))[0],
        0xE1A00000,  # mov r0, r0
        # helper (0x1030, 8 bytes)
        0xE3A00001,  # mov r0, #1
        0xE12FFF1E,  # bx lr
        # androidOnly (0x1038, 8 bytes)
        0xE3A00002,  # mov r0, #2
        0xE12FFF1E,  # bx lr
    ]
    for w in words:
        text += struct.pack("<I", w)

    rodata = bytearray(0x80)
    w_bytes = "BTN_TEST\0".encode("utf-16le")
    rodata[0x00:0x00 + len(w_bytes)] = w_bytes
    a_bytes = b"hello_world\0"
    rodata[0x20:0x20 + len(a_bytes)] = a_bytes
    struct.pack_into("<IIII", rodata, 0x40, 0, 0, init_va, helper_va)

    # Build .strtab and .symtab
    strtab = bytearray(b"\0")

    def add_str(s):
        off = len(strtab)
        strtab.extend(s.encode("ascii") + b"\0")
        return off

    syms = [
        (0, 0, 0, 0, 0, 0),  # STN_UNDEF
        (add_str("_ZN7MyClass4initEv"), init_va, 0x30, (1 << 4) | 2, 0, 1),
        (add_str("_ZN7MyClass6helperEv"), helper_va, 0x08, (1 << 4) | 2, 0, 1),
        (add_str("_ZN7MyClass11androidOnlyEv"), android_only_va, 0x08, (1 << 4) | 2, 0, 1),
        (add_str("_ZTV7MyClass"), vtable_va, 16, (1 << 4) | 1, 0, 2),
    ]
    symtab = b"".join(struct.pack("<IIIBBH", *s) for s in syms)

    # File layout:
    # 0x0000: ELF header (52) + 2 PHDRs (64)
    # 0x0100: .text (maps VA 0x1000)
    # 0x0200: .rodata (maps VA 0x2000)
    # 0x0300: .symtab
    # 0x0400: .strtab
    # 0x0500: SHDRs (5 sections: NULL, .text, .rodata, .symtab, .strtab)
    text_off = 0x100
    rodata_off = 0x200
    symtab_off = 0x300
    strtab_off = 0x400
    shoff = 0x500

    buf = bytearray(shoff + 5 * 40)
    # ELF32 header
    struct.pack_into(
        "<16sHHIIIIIHHHHHH",
        buf,
        0,
        b"\x7fELF\x01\x01\x01" + b"\0" * 9,
        3,     # ET_DYN
        40,    # EM_ARM
        1,     # EV_CURRENT
        0,     # e_entry
        52,    # e_phoff
        shoff, # e_shoff
        0,     # e_flags
        52,    # e_ehsize
        32,    # e_phentsize
        2,     # e_phnum
        40,    # e_shentsize
        5,     # e_shnum
        0,     # e_shstrndx
    )
    # PT_LOAD .text (PF_R|PF_X=5) & .rodata (PF_R=4)
    struct.pack_into("<IIIIIIII", buf, 52, 1, text_off, text_va, text_va, len(text), len(text), 5, 0x1000)
    struct.pack_into("<IIIIIIII", buf, 84, 1, rodata_off, rodata_va, rodata_va, len(rodata), len(rodata), 4, 0x1000)

    buf[text_off:text_off + len(text)] = text
    buf[rodata_off:rodata_off + len(rodata)] = rodata
    buf[symtab_off:symtab_off + len(symtab)] = symtab
    buf[strtab_off:strtab_off + len(strtab)] = strtab

    # Section headers: 0=NULL, 1=.text, 2=.rodata, 3=.symtab, 4=.strtab
    struct.pack_into("<IIIIIIIIII", buf, shoff + 1 * 40, 0, 1, 0x6, text_va, text_off, len(text), 0, 0, 4, 0)
    struct.pack_into("<IIIIIIIIII", buf, shoff + 2 * 40, 0, 1, 0x2, rodata_va, rodata_off, len(rodata), 0, 0, 4, 0)
    struct.pack_into("<IIIIIIIIII", buf, shoff + 3 * 40, 0, 2, 0x0, 0, symtab_off, len(symtab), 4, 1, 4, 16)
    struct.pack_into("<IIIIIIIIII", buf, shoff + 4 * 40, 0, 3, 0x0, 0, strtab_off, len(strtab), 0, 0, 1, 0)
    return bytes(buf)


# ---------------------------------------------------------------------------
# Synthetic ARMv7 Thumb-2 Mach-O builder
# ---------------------------------------------------------------------------
def _t2_movw(rd, imm16):
    imm4 = (imm16 >> 12) & 0xF
    i = (imm16 >> 11) & 1
    imm3 = (imm16 >> 8) & 0x7
    imm8 = imm16 & 0xFF
    hw1 = 0xF240 | (i << 10) | imm4
    hw2 = (imm3 << 12) | (rd << 8) | imm8
    return struct.pack("<HH", hw1, hw2)


def _t2_movt(rd, imm16):
    imm4 = (imm16 >> 12) & 0xF
    i = (imm16 >> 11) & 1
    imm3 = (imm16 >> 8) & 0x7
    imm8 = imm16 & 0xFF
    hw1 = 0xF2C0 | (i << 10) | imm4
    hw2 = (imm3 << 12) | (rd << 8) | imm8
    return struct.pack("<HH", hw1, hw2)


def _t2_bl(src_va, dst_va):
    delta = dst_va - (src_va + 4)
    s = 1 if delta < 0 else 0
    u = delta & 0x01FFFFFF
    i1 = (u >> 23) & 1
    i2 = (u >> 22) & 1
    j1 = (~(i1 ^ s)) & 1
    j2 = (~(i2 ^ s)) & 1
    imm10 = (u >> 12) & 0x3FF
    imm11 = (u >> 1) & 0x7FF
    hw1 = 0xF000 | (s << 10) | imm10
    hw2 = 0xD000 | (j1 << 13) | (j2 << 11) | imm11
    return struct.pack("<HH", hw1, hw2)


def _thumb_add_pc(rd):
    # 16-bit Thumb ADD Rdn, PC: 01000100 D 1111 Rdn -> 0x4478 | ((rd>>3)<<7) | (rd&7)
    return struct.pack("<H", 0x4478 | ((rd >> 3) << 7) | (rd & 7))


def build_synthetic_thumb_macho():
    """Build a minimal valid 32-bit ARMv7 Thumb-2 Mach-O binary."""
    seg_vm = 0x1000
    text_off = 0x200
    text_va = seg_vm + text_off  # 0x1200
    rodata_off = 0x300
    rodata_va = seg_vm + rodata_off  # 0x1300
    symoff = 0x400
    stroff = 0x500

    wstr_va = rodata_va + 0x00
    vtable_va = rodata_va + 0x40

    init_va = text_va            # 0x1200
    helper_va = text_va + 0x20   # 0x1220
    ios_only_va = text_va + 0x28 # 0x1228

    # _ZN7MyClass4initEv (Thumb-2, 0x20 bytes):
    #   0x1200: movw r1, lo16(delta)
    #   0x1204: movt r1, hi16(delta)
    #   0x1208: add r1, pc         ; -> wstr_va (delta = wstr_va - (0x1208 + 4))
    #   0x120a: bl helper_va
    #   0x120e: bl ios_only_va
    #   0x1212: bx lr (0x4770)
    #   padding to 0x20 bytes
    delta = (wstr_va - (init_va + 0x08 + 4)) & 0xFFFFFFFF
    code = bytearray()
    code += _t2_movw(1, delta & 0xFFFF)
    code += _t2_movt(1, (delta >> 16) & 0xFFFF)
    code += _thumb_add_pc(1)
    code += _t2_bl(init_va + 0x0A, helper_va)
    code += _t2_bl(init_va + 0x0E, ios_only_va)
    code += struct.pack("<H", 0x4770)  # bx lr
    while len(code) < 0x20:
        code += struct.pack("<H", 0xBF00)  # nop
    # helper (0x1220, 8 bytes)
    code += struct.pack("<HHHH", 0x2001, 0x4770, 0xBF00, 0xBF00)
    # iosSurvival (0x1228, 8 bytes)
    code += struct.pack("<HHHH", 0x2003, 0x4770, 0xBF00, 0xBF00)

    rodata = bytearray(0x80)
    w_bytes = "BTN_TEST\0".encode("utf-16le")
    rodata[0x00:0x00 + len(w_bytes)] = w_bytes
    struct.pack_into("<IIII", rodata, 0x40, 0, 0, init_va | 1, helper_va | 1)

    strtab = bytearray(b"\0")

    def add_str(s):
        off = len(strtab)
        strtab.extend(s.encode("ascii") + b"\0")
        return off

    # Mach-O symbols (leading '_' on C++ symbols -> __Z...)
    # nlist: (strx, n_type=0x0F (N_SECT|N_EXT), n_sect, n_desc, n_value)
    nlists = [
        (add_str("__ZN7MyClass4initEv"), 0x0F, 1, 0x0008, init_va),
        (add_str("__ZN7MyClass6helperEv"), 0x0F, 1, 0x0008, helper_va),
        (add_str("__ZN7MyClass11iosSurvivalEv"), 0x0F, 1, 0x0008, ios_only_va),
        (add_str("__ZTV7MyClass"), 0x0F, 2, 0x0000, vtable_va),
    ]
    sym_bytes = b"".join(struct.pack("<IBBHI", *n) for n in nlists)

    # Load commands: LC_SEGMENT (56 + 2*68 = 192 bytes) + LC_SYMTAB (24 bytes) = 216 bytes
    lc_seg_size = 56 + 2 * 68
    lc_sym_size = 24
    sizeofcmds = lc_seg_size + lc_sym_size

    buf = bytearray(stroff + len(strtab) + 16)
    # mach_header (28 bytes)
    struct.pack_into("<IIIIIII", buf, 0, 0xFEEDFACE, 12, 9, 2, 2, sizeofcmds, 0)
    # LC_SEGMENT __TEXT covering 0..0x400
    struct.pack_into(
        "<II16sIIIIIIII",
        buf,
        28,
        0x1, lc_seg_size,
        b"__TEXT".ljust(16, b"\0"),
        seg_vm, 0x400, 0, 0x400,
        7, 5, 2, 0,
    )
    # Section 1: __text (S_ATTR_PURE_INSTRUCTIONS=0x80000000)
    struct.pack_into(
        "<16s16sIIIIIII",
        buf,
        28 + 56,
        b"__text".ljust(16, b"\0"),
        b"__TEXT".ljust(16, b"\0"),
        text_va, len(code), text_off, 2, 0, 0, 0x80000400,
    )
    # Section 2: __const
    struct.pack_into(
        "<16s16sIIIIIII",
        buf,
        28 + 56 + 68,
        b"__const".ljust(16, b"\0"),
        b"__TEXT".ljust(16, b"\0"),
        rodata_va, len(rodata), rodata_off, 2, 0, 0, 0x0,
    )
    # LC_SYMTAB
    struct.pack_into("<IIIIII", buf, 28 + lc_seg_size, 0x2, lc_sym_size, symoff, len(nlists), stroff, len(strtab))

    buf[text_off:text_off + len(code)] = code
    buf[rodata_off:rodata_off + len(rodata)] = rodata
    buf[symoff:symoff + len(sym_bytes)] = sym_bytes
    buf[stroff:stroff + len(strtab)] = strtab
    return bytes(buf)


# ---------------------------------------------------------------------------
# Synthetic layouts.xml.sb & M3G TexturePack builders
# ---------------------------------------------------------------------------
def build_synthetic_layouts(extra_survival=False, shift_anchor=False):
    db = Db()
    vert_sd = db.struct_def("Vertex", [("x", 10, 0), ("y", 10, 4), ("anchorx", 10, 8), ("anchory", 10, 12)])
    ent_sd = db.struct_def(
        "Entity",
        [
            ("entityName", 13, 0), ("type", 13, 2), ("stringId", 13, 4), ("layout", 13, 6),
            ("image", 13, 8), ("width", 10, 12), ("height", 10, 16), ("flags", 5, 20),
            ("isVisible", 9, 24), ("vertices", 17, 28),
        ],
    )
    lay_sd = db.struct_def("Layout", [("layoutId", 13, 0), ("entities", 17, 4)])

    def pack_vert(x, y, ax=0.0, ay=0.0):
        return struct.pack("<4f", x, y, ax, ay)

    def pack_ent(name, etype, sid, lay, img, w, h, flags, vis, v_arr):
        return (
            struct.pack("<5H", db.s(name), db.s(etype), db.s(sid), db.s(lay), db.s(img))
            + b"\0\0"
            + struct.pack("<2fiBxxx", w, h, flags, vis)
            + struct.pack("<i", v_arr)
        )

    # Child layout: SUB_PANEL (also has a cyclic reference back to MAIN_MENU to test cycle guard)
    v_child = db.reserve()
    db.put(v_child, 2, db.array_body(16, 1, pack_vert(10.0, 20.0, 0.5 if shift_anchor else 0.0, -0.5), vert_sd))
    e_child = db.reserve()
    db.put(
        e_child,
        2,
        db.array_body(
            16,
            2,
            pack_ent("BTN_GO", "BUTTON", "STR_GO", "", "go.tif", 80.0, 30.0, 1, 1, v_child)
            + pack_ent("LOOP_BACK", "SUBLAYOUT", "", "MAIN_MENU", "", 0.0, 0.0, 0, 1, -1),
            ent_sd,
        ),
    )
    db.add(0, struct.pack("<H", lay_sd) + struct.pack("<Hxxi", db.s("SUB_PANEL"), e_child))

    # Root layout: MAIN_MENU referencing SUB_PANEL
    v_main = db.reserve()
    db.put(v_main, 2, db.array_body(16, 1, pack_vert(100.0, 50.0, 1.0, 0.0), vert_sd))
    e_main = db.reserve()
    db.put(
        e_main,
        2,
        db.array_body(
            16,
            1,
            pack_ent("PANEL_HOLDER", "SUBLAYOUT", "", "SUB_PANEL", "", 200.0, 100.0, 0, 1, v_main),
            ent_sd,
        ),
    )
    db.add(0, struct.pack("<H", lay_sd) + struct.pack("<Hxxi", db.s("MAIN_MENU"), e_main))

    if extra_survival:
        e_surv = db.reserve()
        db.put(
            e_surv,
            2,
            db.array_body(
                16,
                1,
                pack_ent("BTN_SURV", "BUTTON", "STR_SURV", "", "surv.tif", 120.0, 40.0, 0, 1, -1),
                ent_sd,
            ),
        )
        db.add(0, struct.pack("<H", lay_sd) + struct.pack("<Hxxi", db.s("SURVIVAL_SELECT"), e_surv))

    return db.build()


def build_synthetic_m3g(sprites, textures=None, compressed=False, jsr184=False):
    """Build a synthetic IM-M3G or JSR-184 TexturePack with Image2D pages and embedded SBIN sprites.

    sprites: list of (name, tex_idx, scale, sw, sh, (sx,sy,sw2,sh2), (dx,dy,dw,dh))
    textures: list of (fmt_id, width, height)
    """
    textures = textures or [(100, 512, 256)]
    db = Db()
    img_sd = db.struct_def(
        "Image",
        [
            ("name", 13, 0),
            ("texture", 1, 2),
            ("content_scale", 1, 3),
            ("source_width", 4, 4),
            ("source_height", 4, 6),
            ("source_rect", 15, 8),
            ("dest_rect", 15, 12),
        ],
    )
    rect_sd = db.struct_def("Rectangle", [("x", 4, 0), ("y", 4, 2), ("width", 4, 4), ("height", 4, 6)])

    for name, tex_idx, scale, sw, sh, sr, dr in sprites:
        sr_obj = db.add(0, struct.pack("<H", rect_sd) + struct.pack("<4H", *sr))
        dr_obj = db.add(0, struct.pack("<H", rect_sd) + struct.pack("<4H", *dr))
        db.add(
            0,
            struct.pack("<H", img_sd)
            + struct.pack("<HbbHHII", db.s(name), tex_idx, scale, sw, sh, sr_obj, dr_obj),
        )
    sbin_bytes = db.build()

    sec_body = bytearray()
    # Header object (type 0)
    hdr_payload = b"\x02\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00\x00"
    sec_body += struct.pack("<BI", 0, len(hdr_payload)) + hdr_payload

    for idx, (fmt_id, w, h) in enumerate(textures):
        ob = bytearray()
        ob += struct.pack("<II", idx, 0)  # user_id, anim_tracks=0
        if idx == 0:
            # Attach embedded SBIN as Image2D user parameter
            ob += struct.pack("<I", 1)  # user_param_count=1
            ob += struct.pack("<II", 0x1001, len(sbin_bytes)) + sbin_bytes
        else:
            ob += struct.pack("<I", 0)
        ob += struct.pack("<BBII", fmt_id, 0, w, h)
        ob += struct.pack("<II", 0, 16) + (b"\xAA" * 16)  # palette=0, 16 dummy pixel bytes
        sec_body += struct.pack("<BI", 10, len(ob)) + ob

    uncomp_len = len(sec_body)
    payload = zlib.compress(bytes(sec_body)) if compressed else bytes(sec_body)
    comp = 1 if compressed else 0
    total_len = 9 + len(payload) + 4
    adler = zlib.adler32(payload) & 0xFFFFFFFF
    magic = m3g_pack.MAGIC_JSR184 if jsr184 else m3g_pack.MAGIC_IM_M3G
    return magic + struct.pack("<BII", comp, total_len, uncomp_len) + payload + struct.pack("<I", adler)


# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
class TestDisasAndIosDiff(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.elf_path = os.path.join(self.tmp.name, "libTest.so")
        with open(self.elf_path, "wb") as f:
            f.write(build_synthetic_arm_elf())

        self.macho_bytes = build_synthetic_thumb_macho()
        self.macho_path = os.path.join(self.tmp.name, "DeadSpace_iOS")
        with open(self.macho_path, "wb") as f:
            f.write(self.macho_bytes)

        self.ipa_path = os.path.join(self.tmp.name, "DeadSpace.ipa")
        with zipfile.ZipFile(self.ipa_path, "w") as z:
            z.writestr(
                "Payload/DeadSpace.app/Info.plist",
                plistlib.dumps({"CFBundleExecutable": "DeadSpace"}),
            )
            z.writestr("Payload/DeadSpace.app/DeadSpace", self.macho_bytes)
            z.writestr("Payload/DeadSpace.app/published/layoutdata/layouts.xml.sb", build_synthetic_layouts(extra_survival=True))
            z.writestr(
                "Payload/DeadSpace.app/published/texturepacks_ui/ui_test.m3g",
                build_synthetic_m3g(
                    [("buttons/btn_go.tif", 0, 1, 64, 32, (0, 0, 64, 32), (10, 20, 64, 32))],
                    textures=[(125, 256, 256)],
                    compressed=True,
                ),
            )

    def tearDown(self):
        self.tmp.cleanup()

    def test_fallback_demangler_handles_templates_and_vtables(self):
        self.assertEqual(disas._demangle_fallback_one("_ZN7MyClass4initEv"), "MyClass::init()")
        self.assertEqual(disas._demangle_fallback_one("_ZNK11ArrowButton20canCastToClassWithIDEi"), "ArrowButton::canCastToClassWithID(int) const")
        self.assertEqual(disas._demangle_fallback_one("_ZTV11ArrowButton"), "vtable for ArrowButton")
        # Regression: numeric template parameter Li16E must terminate cleanly without hanging
        dem = disas._demangle_fallback_one("_ZN5eastl12fixed_vectorIiLi16ELb1EE9push_backERKi")
        self.assertIn("eastl::fixed_vector<...>::push_back", dem)
        self.assertEqual(disas._demangle_fallback_one("plain_c_func"), "plain_c_func")

    def test_demangler_works_with_a_cxxfilt_that_strips_underscores(self):
        """macOS ships LLVM's c++filt, which drops a leading underscore unless told not to."""
        names = ["_ZN7MyClass4initEv", "plain_c_func", "_ZTV7MyClass"]
        decoded = ["MyClass::init()", "plain_c_func", "vtable for MyClass"]
        commands = []

        def llvm_cxxfilt(command, **kwargs):
            commands.append(command)
            keeps = "-n" in command
            lines = [d if keeps else n for n, d in zip(names, decoded)]
            return subprocess.CompletedProcess(command, 0, "\n".join(lines) + "\n", "")

        def undecoding_cxxfilt(command, **kwargs):
            return subprocess.CompletedProcess(command, 0, kwargs["input"] + "\n", "")

        with mock.patch.object(disas, "_CPPFILT_OK", True):
            with mock.patch.object(disas.subprocess, "run", llvm_cxxfilt):
                self.assertEqual(disas.demangle(names), decoded)
            self.assertIn("-n", commands[0])
            with mock.patch.object(disas.subprocess, "run", undecoding_cxxfilt):
                self.assertEqual(disas.demangle(names), decoded)

    def test_disas_vtable_and_xref_on_elf_and_ipa(self):
        r_vt = _run_tool("disas.py", "--lib", self.elf_path, "--vtable", "MyClass")
        self.assertEqual(r_vt.returncode, 0, r_vt.stderr)
        self.assertIn("slot[ 0] +0x00", r_vt.stdout)
        self.assertIn("MyClass::init()", r_vt.stdout)
        self.assertIn("MyClass::helper()", r_vt.stdout)

        r_vt_ios = _run_tool("disas.py", "--lib", self.ipa_path, "--vtable", "MyClass")
        self.assertEqual(r_vt_ios.returncode, 0, r_vt_ios.stderr)
        self.assertIn("MyClass::init()", r_vt_ios.stdout)

        # ARM32 ELF UTF-16LE and ASCII xrefs
        r_xr = _run_tool("disas.py", "--lib", self.elf_path, "--xref", "BTN_TEST")
        self.assertEqual(r_xr.returncode, 0, r_xr.stderr)
        self.assertIn("L'BTN_TEST'", r_xr.stdout)
        self.assertIn("MyClass::init()", r_xr.stdout)
        self.assertIn("1 reference(s)", r_xr.stdout)

        r_xr_a = _run_tool("disas.py", "--lib", self.elf_path, "--xref", "hello_world")
        self.assertEqual(r_xr_a.returncode, 0, r_xr_a.stderr)
        self.assertIn("'hello_world'", r_xr_a.stdout)
        self.assertIn("1 reference(s)", r_xr_a.stdout)

        # ARM32 ELF bl symbol xref
        r_xr_fn = _run_tool("disas.py", "--lib", self.elf_path, "--xref", "_ZN7MyClass6helperEv")
        self.assertEqual(r_xr_fn.returncode, 0, r_xr_fn.stderr)
        self.assertIn("[bl     ]", r_xr_fn.stdout)
        self.assertIn("MyClass::init()", r_xr_fn.stdout)

        # Thumb-2 Mach-O inside .ipa UTF-16LE xref + bl xref
        r_xr_ios = _run_tool("disas.py", "--lib", self.ipa_path, "--xref", "BTN_TEST")
        self.assertEqual(r_xr_ios.returncode, 0, r_xr_ios.stderr)
        self.assertIn("L'BTN_TEST'", r_xr_ios.stdout)
        self.assertIn("[pic-ref]", r_xr_ios.stdout)
        self.assertIn("MyClass::init()", r_xr_ios.stdout)

        r_xr_ios_bl = _run_tool("disas.py", "--lib", self.ipa_path, "--xref", "_ZN7MyClass11iosSurvivalEv")
        self.assertEqual(r_xr_ios_bl.returncode, 0, r_xr_ios_bl.stderr)
        self.assertIn("[bl     ]", r_xr_ios_bl.stdout)
        self.assertIn("MyClass::init()", r_xr_ios_bl.stdout)

    @unittest.skipUnless(HAS_CAPSTONE, "capstone not installed")
    def test_disas_annotations_range_and_calls(self):
        r = _run_tool("disas.py", "--lib", self.elf_path, "-s", "0x1000..0x1020")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("L'BTN_TEST'", r.stdout)
        self.assertIn("'hello_world'", r.stdout)
        self.assertIn("=2.5f", r.stdout)
        self.assertIn("MyClass::helper()", r.stdout)

        r_no = _run_tool("disas.py", "--lib", self.elf_path, "--no-annot", "0x1000..0x1020")
        self.assertEqual(r_no.returncode, 0, r_no.stderr)
        self.assertNotIn("L'BTN_TEST'", r_no.stdout)
        self.assertNotIn("=2.5f", r_no.stdout)

        r_calls = _run_tool("disas.py", "--lib", self.ipa_path, "--calls", "_ZN7MyClass4initEv", "--unique")
        self.assertEqual(r_calls.returncode, 0, r_calls.stderr)
        self.assertIn("MyClass::helper()", r_calls.stdout)
        self.assertIn("MyClass::iosSurvival()", r_calls.stdout)

    def test_ios_diff_class_and_calls(self):
        r = _run_tool("ios_diff.py", self.elf_path, self.ipa_path, "--class", "MyClass", "--all-sizes")
        self.assertEqual(r.returncode, 1, r.stderr)
        self.assertIn("Only in iOS (1)", r.stdout)
        self.assertIn("MyClass::iosSurvival()", r.stdout)
        self.assertIn("Only in Android (1)", r.stdout)
        self.assertIn("MyClass::androidOnly()", r.stdout)
        self.assertIn("MyClass::init()", r.stdout)

        # Identical binary returns 0
        r_same = _run_tool("ios_diff.py", self.elf_path, self.elf_path, "--class", "MyClass")
        self.assertEqual(r_same.returncode, 0, r_same.stderr)

        if HAS_CAPSTONE:
            r_c = _run_tool("ios_diff.py", self.elf_path, self.ipa_path, "--calls", "_ZN7MyClass4initEv", "--sequence")
            self.assertEqual(r_c.returncode, 1, r_c.stderr)
            self.assertIn("Only called in iOS (1)", r_c.stdout)
            self.assertIn("MyClass::iosSurvival()", r_c.stdout)
            self.assertIn("Only called in Android (1)", r_c.stdout)
            self.assertIn("MyClass::androidOnly()", r_c.stdout)
            self.assertIn("Call sequence diff", r_c.stdout)


class TestSbinLayoutsAndM3gPack(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.lay_a = os.path.join(self.tmp.name, "android_layouts.xml.sb")
        self.lay_b = os.path.join(self.tmp.name, "ios_layouts.xml.sb")
        with open(self.lay_a, "wb") as f:
            f.write(build_synthetic_layouts(extra_survival=False, shift_anchor=False))
        with open(self.lay_b, "wb") as f:
            f.write(build_synthetic_layouts(extra_survival=True, shift_anchor=True))

        self.ipa_path = os.path.join(self.tmp.name, "Pack.ipa")
        with open(self.lay_b, "rb") as f:
            lay_b_bytes = f.read()
        with zipfile.ZipFile(self.ipa_path, "w") as z:
            z.writestr("Payload/DS.app/published/layoutdata/layouts.xml.sb", lay_b_bytes)
            z.writestr(
                "Payload/DS.app/published/texturepacks_ui/ui_test.m3g",
                build_synthetic_m3g(
                    [
                        ("buttons/btn_ok.tif", 0, 1, 64, 32, (0, 0, 64, 32), (8, 8, 64, 32)),
                        ("buttons/btn_surv.tif", 1, 2, 128, 64, (0, 0, 128, 64), (0, 0, 128, 64)),
                    ],
                    textures=[(100, 512, 256), (125, 256, 256)],
                    compressed=True,
                ),
            )

    def tearDown(self):
        self.tmp.cleanup()

    def test_sbin_tree_anchors_grep_and_layouts_diff(self):
        r = _run_tool("sbin.py", self.lay_a, "MAIN_MENU", "--tree", "--anchors")
        self.assertEqual(r.returncode, 0, r.stderr)
        self.assertIn("[SUBLAYOUT SUB_PANEL]", r.stdout)
        self.assertIn("BTN_GO", r.stdout)
        self.assertIn("(cycle -> MAIN_MENU)", r.stdout)
        self.assertIn("a=1,0", r.stdout)
        self.assertIn("a=0,-0.5", r.stdout)

        r_grep = _run_tool("sbin.py", self.ipa_path, "--grep", "SURVIVAL")
        self.assertEqual(r_grep.returncode, 0, r_grep.stderr)
        self.assertIn("SURVIVAL_SELECT", r_grep.stdout)
        self.assertNotIn("MAIN_MENU", r_grep.stdout)

        r_diff = _run_tool("sbin.py", "layouts-diff", self.lay_a, self.ipa_path)
        self.assertEqual(r_diff.returncode, 1, r_diff.stderr)
        self.assertIn("Layouts only in B (1)", r_diff.stdout)
        self.assertIn("+ SURVIVAL_SELECT", r_diff.stdout)
        self.assertIn("BTN_GO", r_diff.stdout)
        self.assertIn("a=0.5,-0.5", r_diff.stdout)

        r_same = _run_tool("sbin.py", "layouts-diff", self.lay_a, self.lay_a)
        self.assertEqual(r_same.returncode, 0, r_same.stderr)

    def test_m3g_pack_list_and_diff(self):
        pack_a = os.path.join(self.tmp.name, "a.m3g")
        pack_b = os.path.join(self.tmp.name, "b.m3g")
        with open(pack_a, "wb") as f:
            f.write(
                build_synthetic_m3g(
                    [
                        ("buttons/btn_ok.tif", 0, 1, 64, 32, (0, 0, 64, 32), (0, 0, 64, 32)),
                        ("buttons/btn_old.tif", 0, 1, 32, 32, (0, 0, 32, 32), (64, 0, 32, 32)),
                    ],
                    textures=[(100, 512, 256)],
                    compressed=False,
                )
            )
        with open(pack_b, "wb") as f:
            f.write(
                build_synthetic_m3g(
                    [
                        # Same logical sprite, repacked to different dst_rect
                        ("buttons/btn_ok.tif", 0, 1, 64, 32, (0, 0, 64, 32), (100, 100, 64, 32)),
                        ("buttons/btn_new.tif", 0, 1, 96, 48, (0, 0, 96, 48), (0, 64, 96, 48)),
                    ],
                    textures=[(100, 512, 256)],
                    compressed=True,
                    jsr184=True,
                )
            )

        r_list = _run_tool("m3g_pack.py", "list", self.ipa_path + ":ui_test.m3g", "--rects")
        self.assertEqual(r_list.returncode, 0, r_list.stderr)
        self.assertIn("PVRTC4_RGBA", r_list.stdout)
        self.assertIn("buttons/btn_surv.tif", r_list.stdout)
        self.assertIn("@2x", r_list.stdout)
        self.assertIn("src=(0,0,128x64)", r_list.stdout)

        # Default diff ignores repacked dst_rect on btn_ok.tif
        r_diff = _run_tool("m3g_pack.py", "diff", pack_a, pack_b)
        self.assertEqual(r_diff.returncode, 1, r_diff.stderr)
        self.assertIn("Sprites only in B (1)", r_diff.stdout)
        self.assertIn("buttons/btn_new.tif", r_diff.stdout)
        self.assertIn("Sprites only in A (1)", r_diff.stdout)
        self.assertIn("buttons/btn_old.tif", r_diff.stdout)
        self.assertNotIn("Changed sprites", r_diff.stdout)

        # With --packing, repacked dst_rect on btn_ok.tif is reported
        r_pack = _run_tool("m3g_pack.py", "diff", pack_a, pack_b, "--packing")
        self.assertEqual(r_pack.returncode, 1, r_pack.stderr)
        self.assertIn("Changed sprites (1 of 1 shared)", r_pack.stdout)
        self.assertIn("dst (0,0,64x32) -> (100,100,64x32)", r_pack.stdout)

        r_same = _run_tool("m3g_pack.py", "diff", pack_a, pack_a)
        self.assertEqual(r_same.returncode, 0, r_same.stderr)


class TestDevSession(unittest.TestCase):
    def test_parse_buttons_and_prefer_usable(self):
        sample = "\n".join([
            "0630a000 BTN_PLAY                     100,200 160x40 en=0 sub=06300000 vis=0 st=0 a=00000000",
            "0630b000 BTN_PLAY                     120,240 160x40 en=1 sub=06300000 vis=1 st=0 a=00000000",
            "0630c000 BTN_SURVIVAL                 300,240 180x44 en=1 sub=06300000 vis=1 st=1 a=00000000",
        ])
        btns = dev.parse_buttons(sample)
        self.assertEqual(set(btns.keys()), {"BTN_PLAY", "BTN_SURVIVAL"})
        self.assertEqual(btns["BTN_PLAY"].addr, 0x0630B000)
        self.assertTrue(btns["BTN_PLAY"].usable)
        self.assertEqual((btns["BTN_PLAY"].cx, btns["BTN_PLAY"].cy), (200.0, 260.0))
        self.assertEqual((btns["BTN_SURVIVAL"].cx, btns["BTN_SURVIVAL"].cy), (390.0, 262.0))

    def test_dev_session_attach_protocol_roundtrip(self):
        with tempfile.TemporaryDirectory() as td:
            cmd_path = os.path.join(td, "cmd.txt")
            out_path = os.path.join(td, "out.txt")
            stop_evt = threading.Event()
            received = []
            state = {"ticks": 0}

            def mock_game():
                with open(out_path, "w", encoding="utf-8") as f:
                    f.write("ready\n")
                while not stop_evt.is_set():
                    if os.path.exists(cmd_path):
                        try:
                            with open(cmd_path, "r", encoding="utf-8") as f:
                                lines = [l.strip() for l in f if l.strip()]
                            os.remove(cmd_path)
                        except PermissionError:  # Windows can keep a new file locked for a moment: try again
                            time.sleep(0.01)
                            continue
                        out_lines = []
                        for line in lines:
                            received.append(line)
                            if line == "buttons":
                                if state["ticks"] >= 1:
                                    out_lines.append(
                                        "0630b000 BTN_SURVIVAL                 100,200 160x40 en=1 sub=06300000 vis=1 st=0 a=00000000"
                                    )
                            elif line.startswith("wait "):
                                state["ticks"] += 1
                            elif line == "report":
                                out_lines.append("state: menu / dialog; highlighted: BTN_SURVIVAL")
                            elif line.startswith("sync "):
                                out_lines.append("done " + line.split()[1])
                        with open(out_path, "a", encoding="utf-8") as f:
                            for l in out_lines:
                                f.write(l + "\n")
                    time.sleep(0.01)

            t = threading.Thread(target=mock_game, daemon=True)
            t.start()
            try:
                with dev.DevSession(dev_dir=td, attach=True) as s:
                    btn = s.wait_for_button("BTN_SURVIVAL", max_tries=5, step_frames=5, usable_only=True, timeout=5.0)
                    self.assertEqual((btn.cx, btn.cy), (180.0, 220.0))
                    s.tap_button("BTN_SURVIVAL", wait_frames=10, timeout=5.0)
                    s.press("escape", hold_frames=2, wait_frames=5, timeout=5.0)
                    s.type_text("TEST", timeout=5.0)
                    rep = s.report(timeout=5.0)
                    self.assertIn("BTN_SURVIVAL", rep)
                    shot_path = s.shot("verify_ui", timeout=5.0)
                    self.assertEqual(shot_path, os.path.join(td, "verify_ui.png"))
            finally:
                stop_evt.set()
                t.join(timeout=2.0)

            self.assertIn("tap 180 220", received)
            self.assertIn("press escape 2", received)
            self.assertIn("type TEST", received)
            self.assertIn("shot verify_ui", received)


if __name__ == "__main__":
    unittest.main()
