#!/usr/bin/env python3
"""Inspect and diff IronMonkey IM-M3G / JSR-184 TexturePack (.m3g) sprite atlases.

Reads .m3g texture packs from disk or directly inside an .ipa/.zip archive
(using 'archive.ipa:path/to/pack.m3g' or shorthand 'archive.ipa:ui_frontend.m3g'),
extracting both Image2D texture page headers (dimensions, pixel format, size)
and embedded SBIN v2 sprite tables (Image / Rectangle records).

usage:
  m3g_pack.py list PACK [--grep REGEX] [--textures] [--rects]
  m3g_pack.py diff PACK_A PACK_B [--grep REGEX]

Examples:
  m3g_pack.py list build-windows/gamedata/ios_assets/published/texturepacks_ui/checkpoints.m3g
  m3g_pack.py diff android/ui_frontend.m3g ipad/ui_frontend.m3g
  m3g_pack.py diff android/ui_ingame.m3g DeadSpace_iPad.ipa:ui_ingame.m3g --grep survival
"""
import argparse
from dataclasses import dataclass
import os
import re
import struct
import sys
import zipfile
import zlib

_TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import sbin  # noqa: E402

MAGIC_IM_M3G = b"\xabIM-M3G\xbb\r\n\x1a\n"
MAGIC_JSR184 = b"\xabJSR184\xbb\r\n\x1a\n"

IMAGE2D_FORMATS = {
    96: "ALPHA",
    97: "LUMINANCE",
    98: "LUMINANCE_ALPHA",
    99: "RGB888",
    100: "RGBA8888",
    124: "PVRTC4_RGB",
    125: "PVRTC4_RGBA",
    126: "PVRTC2_RGB",
    127: "PVRTC2_RGBA",
}


class M3gError(Exception):
    pass


@dataclass
class TexturePage:
    index: int
    format_id: int
    format_name: str
    width: int
    height: int
    is_mutable: bool
    pixel_bytes: int
    user_id: int = 0


@dataclass
class SpriteRect:
    x: int
    y: int
    width: int
    height: int

    def as_tuple(self):
        return (self.x, self.y, self.width, self.height)

    def __str__(self):
        return f"({self.x},{self.y},{self.width}x{self.height})"


@dataclass
class SpriteInfo:
    name: str
    texture: int
    content_scale: int
    source_width: int
    source_height: int
    source_rect: SpriteRect
    dest_rect: SpriteRect


@dataclass
class M3gPack:
    source: str
    magic: bytes
    textures: list
    sprites: list


def read_pack_bytes(spec):
    """Read raw .m3g bytes from a file path or 'archive.ipa:member' (supports basename shorthand)."""
    arch_path, member = sbin.split_archive_spec(spec)
    if member is not None:
        try:
            with zipfile.ZipFile(arch_path, "r") as z:
                names = z.namelist()
                if member in names:
                    return z.read(member)
                low = member.lower()
                cands = [n for n in names if n.lower().endswith("/" + low) or n.lower() == low]
                if not cands:
                    raise M3gError(f"{arch_path}: member {member!r} not found")
                cands.sort(key=len)
                return z.read(cands[0])
        except (OSError, zipfile.BadZipFile) as e:
            raise M3gError(f"cannot read {spec}: {e}")
    try:
        with open(spec, "rb") as f:
            return f.read()
    except OSError as e:
        raise M3gError(f"cannot read {spec}: {e.strerror or e}")


def _read_sbin_field(db, ftype, pos):
    d = db.d
    if ftype == 1:
        return struct.unpack_from("<b", d, pos)[0]
    if ftype == 2:
        return d[pos]
    if ftype == 3:
        return struct.unpack_from("<h", d, pos)[0]
    if ftype == 4:
        return struct.unpack_from("<H", d, pos)[0]
    if ftype == 5:
        return struct.unpack_from("<i", d, pos)[0]
    if ftype == 6:
        return struct.unpack_from("<I", d, pos)[0]
    if ftype == 9:
        return d[pos]
    if ftype == 10:
        return struct.unpack_from("<f", d, pos)[0]
    if ftype == 13:
        return db.s(struct.unpack_from("<H", d, pos)[0])
    if ftype == 15:
        return struct.unpack_from("<I", d, pos)[0]
    if ftype == 17:
        return struct.unpack_from("<i", d, pos)[0]
    return None


def _read_sbin_struct(db, si, pos):
    out = {}
    for fname, ftype, foff in db.struct_fields(si):
        out[fname] = _read_sbin_field(db, ftype, pos + foff)
    return out


def _read_rect_object(db, obj_idx):
    if obj_idx is None or not (0 <= obj_idx < len(db.ohdr)):
        return SpriteRect(0, 0, 0, 0)
    kind, p = db.obj(obj_idx)
    if kind != 0:
        return SpriteRect(0, 0, 0, 0)
    si = struct.unpack_from("<H", db.d, p)[0]
    fields = _read_sbin_struct(db, si, p + 2)
    return SpriteRect(
        int(fields.get("x", 0) or 0),
        int(fields.get("y", 0) or 0),
        int(fields.get("width", 0) or 0),
        int(fields.get("height", 0) or 0),
    )


def _extract_sprites_from_sbin(blob):
    """Parse embedded SBIN v2 TexturePack Image/Rectangle objects."""
    db = sbin.SBin(blob)
    sprites = []
    for idx in range(len(db.ohdr)):
        kind, p = db.obj(idx)
        if kind != 0:
            continue
        si = struct.unpack_from("<H", db.d, p)[0]
        if db.struct_name(si) != "Image":
            continue
        fields = _read_sbin_struct(db, si, p + 2)
        name = fields.get("name")
        if not name:
            continue
        sprites.append(
            SpriteInfo(
                name=name,
                texture=int(fields.get("texture", 0) or 0),
                content_scale=int(fields.get("content_scale", 1) or 0),
                source_width=int(fields.get("source_width", 0) or 0),
                source_height=int(fields.get("source_height", 0) or 0),
                source_rect=_read_rect_object(db, fields.get("source_rect")),
                dest_rect=_read_rect_object(db, fields.get("dest_rect")),
            )
        )
    return sprites


def parse_m3g_pack(data, source="<memory>"):
    """Parse an IM-M3G or JSR-184 TexturePack binary buffer."""
    if len(data) < 12 or data[:12] not in (MAGIC_IM_M3G, MAGIC_JSR184):
        raise M3gError(f"{source}: unrecognized M3G header ({data[:12]!r})")

    textures = []
    sprites = []
    seen_sbins = set()

    def scan_for_sbin(buf):
        pos = buf.find(b"SBIN")
        while pos >= 0:
            if pos + 8 <= len(buf) and struct.unpack_from("<I", buf, pos + 4)[0] == 2:
                key = (len(buf), pos)
                if key not in seen_sbins:
                    seen_sbins.add(key)
                    try:
                        extracted = _extract_sprites_from_sbin(buf[pos:])
                        if extracted:
                            sprites.extend(extracted)
                            return
                    except Exception:
                        pass
            pos = buf.find(b"SBIN", pos + 4)

    sec_pos = 12
    while sec_pos + 13 <= len(data):
        comp, total_size, _uncomp_size = struct.unpack_from("<BII", data, sec_pos)
        if total_size < 13 or sec_pos + total_size > len(data):
            raise M3gError(f"{source}: invalid M3G section size {total_size} at offset {sec_pos}")
        payload = data[sec_pos + 9:sec_pos + total_size - 4]  # exclude trailing Adler-32
        if comp == 1:
            try:
                payload = zlib.decompress(payload)
            except zlib.error as e:
                raise M3gError(f"{source}: zlib decompress failed at section offset {sec_pos}: {e}")
        elif comp != 0:
            raise M3gError(f"{source}: unsupported M3G compression scheme {comp}")

        obj_pos = 0
        while obj_pos + 5 <= len(payload):
            obj_type, obj_len = struct.unpack_from("<BI", payload, obj_pos)
            obj_start = obj_pos + 5
            obj_end = obj_start + obj_len
            if obj_end > len(payload):
                raise M3gError(f"{source}: truncated M3G object type {obj_type} (len {obj_len})")
            ob = payload[obj_start:obj_end]
            if obj_type == 10:  # Image2D
                ip = 0
                if len(ob) < 12:
                    raise M3gError(f"{source}: truncated Image2D Object3D header")
                user_id, anim_tracks = struct.unpack_from("<II", ob, ip)
                ip += 8 + anim_tracks * 4
                if ip + 4 > len(ob):
                    raise M3gError(f"{source}: truncated Image2D userParamCount")
                user_params = struct.unpack_from("<I", ob, ip)[0]
                ip += 4
                for _ in range(user_params):
                    if ip + 8 > len(ob):
                        raise M3gError(f"{source}: truncated Image2D user parameter header")
                    _pkey, plen = struct.unpack_from("<II", ob, ip)
                    ip += 8
                    if ip + plen > len(ob):
                        raise M3gError(f"{source}: truncated Image2D user parameter payload")
                    pblob = ob[ip:ip + plen]
                    if b"SBIN" in pblob:
                        scan_for_sbin(pblob)
                    ip += plen
                if ip + 10 > len(ob):
                    raise M3gError(f"{source}: truncated Image2D fields")
                fmt_id, is_mut, width, height = struct.unpack_from("<BBII", ob, ip)
                ip += 10
                pix_bytes = 0
                if not is_mut and ip + 4 <= len(ob):
                    pal_size = struct.unpack_from("<I", ob, ip)[0]
                    ip += 4 + pal_size
                    if ip + 4 <= len(ob):
                        pix_bytes = struct.unpack_from("<I", ob, ip)[0]
                fmt_name = IMAGE2D_FORMATS.get(fmt_id, f"fmt_0x{fmt_id:02x}")
                textures.append(
                    TexturePage(
                        index=len(textures),
                        format_id=fmt_id,
                        format_name=fmt_name,
                        width=width,
                        height=height,
                        is_mutable=bool(is_mut),
                        pixel_bytes=pix_bytes,
                        user_id=user_id,
                    )
                )
            elif b"SBIN" in ob:
                scan_for_sbin(ob)
            obj_pos = obj_end
        sec_pos += total_size

    return M3gPack(source=source, magic=data[:12], textures=textures, sprites=sprites)


def load_pack(spec):
    return parse_m3g_pack(read_pack_bytes(spec), source=spec)


def cmd_list(args):
    pack = load_pack(args.pack)
    rx = re.compile(args.grep, re.I) if args.grep else None

    print(f"== {pack.source} ({len(pack.textures)} texture page(s), {len(pack.sprites)} sprite(s))")
    for t in pack.textures:
        mut = " mutable" if t.is_mutable else ""
        print(f"  tex[{t.index}]: {t.width}x{t.height} {t.format_name} (fmt={t.format_id}{mut}, {t.pixel_bytes:,} B)")

    if args.textures:
        return 0

    sprites = [s for s in pack.sprites if not rx or rx.search(s.name)]
    if rx:
        print(f"-- Sprites matching /{args.grep}/i ({len(sprites)} of {len(pack.sprites)}) --")
    elif sprites:
        print(f"-- Sprites ({len(sprites)}) --")

    for s in sorted(sprites, key=lambda x: x.name.lower()):
        scale_s = f" @{s.content_scale}x" if s.content_scale and s.content_scale != 1 else ""
        rect_s = f"  src={s.source_rect} dst={s.dest_rect}" if args.rects else ""
        print(f"  {s.name:<48s}  tex={s.texture}  {s.source_width:4d}x{s.source_height:<4d}{scale_s}{rect_s}")
    return 0


def diff_packs(pack_a, pack_b, pattern=None, include_packing=False):
    rx = re.compile(pattern, re.I) if pattern else None
    sa = {s.name: s for s in pack_a.sprites if not rx or rx.search(s.name)}
    sb = {s.name: s for s in pack_b.sprites if not rx or rx.search(s.name)}

    only_b = [sb[n] for n in sorted(set(sb) - set(sa), key=str.lower)]
    only_a = [sa[n] for n in sorted(set(sa) - set(sb), key=str.lower)]
    changed = []
    for n in sorted(set(sa) & set(sb), key=str.lower):
        a, b = sa[n], sb[n]
        diffs = []
        if (a.source_width, a.source_height) != (b.source_width, b.source_height):
            diffs.append(f"size {a.source_width}x{a.source_height} -> {b.source_width}x{b.source_height}")
        if a.content_scale != b.content_scale:
            diffs.append(f"scale {a.content_scale} -> {b.content_scale}")
        if a.source_rect.as_tuple() != b.source_rect.as_tuple():
            diffs.append(f"src {a.source_rect} -> {b.source_rect}")
        if include_packing:
            if a.texture != b.texture:
                diffs.append(f"tex {a.texture} -> {b.texture}")
            if a.dest_rect.as_tuple() != b.dest_rect.as_tuple():
                diffs.append(f"dst {a.dest_rect} -> {b.dest_rect}")
        if diffs:
            changed.append((n, a, b, diffs))

    tex_diffs = []
    max_t = max(len(pack_a.textures), len(pack_b.textures))
    for i in range(max_t):
        ta = pack_a.textures[i] if i < len(pack_a.textures) else None
        tb = pack_b.textures[i] if i < len(pack_b.textures) else None
        if ta is None:
            tex_diffs.append(f"  + tex[{i}]: {tb.width}x{tb.height} {tb.format_name}")
        elif tb is None:
            tex_diffs.append(f"  - tex[{i}]: {ta.width}x{ta.height} {ta.format_name}")
        elif (ta.width, ta.height, ta.format_id) != (tb.width, tb.height, tb.format_id):
            tex_diffs.append(
                f"  ~ tex[{i}]: {ta.width}x{ta.height} {ta.format_name} -> {tb.width}x{tb.height} {tb.format_name}"
            )

    return {
        "tex_diffs": tex_diffs,
        "only_a": only_a,
        "only_b": only_b,
        "changed": changed,
        "shared_count": len(set(sa) & set(sb)),
    }


def cmd_diff(args):
    pa = load_pack(args.a)
    pb = load_pack(args.b)
    res = diff_packs(pa, pb, pattern=args.grep, include_packing=args.packing)

    print(f"--- A: {pa.source} ({len(pa.textures)} tex, {len(pa.sprites)} sprites)")
    print(f"+++ B: {pb.source} ({len(pb.textures)} tex, {len(pb.sprites)} sprites)")
    print()

    if res["tex_diffs"]:
        print(f"=== Texture page differences ({len(res['tex_diffs'])}) ===")
        for line in res["tex_diffs"]:
            print(line)
        print()

    if res["only_b"]:
        print(f"=== Sprites only in B ({len(res['only_b'])}) ===")
        for s in res["only_b"]:
            print(f"  + {s.name:<48s}  tex={s.texture}  {s.source_width}x{s.source_height}  src={s.source_rect}")
        print()

    if res["only_a"]:
        print(f"=== Sprites only in A ({len(res['only_a'])}) ===")
        for s in res["only_a"]:
            print(f"  - {s.name:<48s}  tex={s.texture}  {s.source_width}x{s.source_height}  src={s.source_rect}")
        print()

    if res["changed"]:
        print(f"=== Changed sprites ({len(res['changed'])} of {res['shared_count']} shared) ===")
        for name, _a, _b, diffs in res["changed"]:
            print(f"  ~ {name:<48s}  {'; '.join(diffs)}")
        print()

    print(
        f"Summary: {res['shared_count']} shared ({len(res['changed'])} changed), "
        f"{len(res['only_a'])} only in A, {len(res['only_b'])} only in B, "
        f"{len(res['tex_diffs'])} texture page diff(s)"
    )
    has_diff = bool(res["tex_diffs"] or res["only_a"] or res["only_b"] or res["changed"])
    return 1 if has_diff else 0


def build_parser():
    ap = argparse.ArgumentParser(
        prog="m3g_pack.py",
        description="Inspect and diff IM-M3G / JSR-184 TexturePack (.m3g) sprite atlases.",
    )
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("list", help="list texture pages and sprites in a TexturePack .m3g")
    p.add_argument("pack", help=".m3g file path or archive.ipa:pack.m3g")
    p.add_argument("--grep", help="filter sprite names by regex")
    p.add_argument("--textures", action="store_true", help="only print texture page summary")
    p.add_argument("--rects", action="store_true", help="include source_rect and dest_rect coordinates")

    p = sub.add_parser("diff", help="compare texture pages and sprites between two .m3g packs")
    p.add_argument("a", help="first .m3g pack (file or archive.ipa:pack.m3g)")
    p.add_argument("b", help="second .m3g pack (file or archive.ipa:pack.m3g)")
    p.add_argument("--grep", help="compare only sprite names matching regex")
    p.add_argument("--packing", action="store_true",
                   help="also report atlas texture-page and dest_rect repacking differences")
    return ap


def main(argv=None):
    args = build_parser().parse_args(argv)
    try:
        return {"list": cmd_list, "diff": cmd_diff}[args.cmd](args)
    except M3gError as e:
        print(f"error: {e}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
