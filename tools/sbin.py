#!/usr/bin/env python3
"""Reader, checker and small editor for EA IronMonkey "SBIN" binary databases: layouts.xml.sb, stringdata and the
game's own save files (settings.sb, AchievementsSave.sb, NN_CheckpointSave.sb, NN_LevelSave.sb, NN_SurvivalSave.sb).

usage:
  sbin.py FILE [LAYOUT_ID] [--tree] [--anchors] [--grep REGEX]   inspect layouts.xml.sb (file or .ipa)
  sbin.py layouts-diff A B [LAYOUT_ID] [--grep REGEX]            diff two layouts.xml.sb files (or .ipa)
  sbin.py dump FILE [PATH] [--types] [--ids]   print the decoded tree (or one subtree)
  sbin.py diff A [B] [--types]            semantic diff of files or dirs (default: .bak against current)
  sbin.py verify FILE... [--coverage] [--strict]   check hashes, lengths, references, types and unexplained bytes
  sbin.py census FILE_OR_DIR... [--by-leaf]    every schema path (or leaf name) with its types and value ranges
  sbin.py set FILE [PATH=VALUE | PATH+=VALUE]... [--remove PATH]... (-o OUT | --in-place | --dry-run)
                                          change, add and remove values

dump, diff and census add what a number in a save stands for, such as  state = 0  (active); --plain leaves that out.

PATH looks like  player.weapons.ripper.clip  or  inventory.items[2].count ; a key with odd characters is written
["like.this"].

`set` changes any value. A value that is not in a save yet is added, if it is one the game uses. A list is written with
spaces: bench_purchases[4]="BTN_BLANK1 BTN_BLANK2 BTN_DUR1" replaces it, += adds to it, and so do
player.inventory.items+="AMMO_RIPPER 7" and triggers+="SENDER TRIGGER MILLISECONDS". An empty value empties a list or a group
(actors= forgets everything that happened in the level). It does not judge the result: save.py --check does.

Format (from im::serialization::Database in the game; the type names are noted as sure or inferred below):
  "SBIN" u32 version (2), then chunks: tag(4) size(4) hash(4) data, 4-byte aligned. The hash is FNV-1 (32 bit:
  multiply by 0x01000193, then xor the byte) over the `size` data bytes only. There is no whole-file checksum.
  STRU  6-byte struct defs  (u16 name+1, u16 first field, u16 field count)
  FIEL  8-byte field defs   (u16 name+1, u16 type, u16 offset, u16 extra)
  OHDR  u32 per object: low 3 bits kind (0 struct, 1 root/unstructured, 2 array), >>3 = DATA offset
  DATA  object bodies, after 4 bytes (00 00 04 00) that are the same in every file seen so far.
        kind 0: u16 struct index, data.  kind 2: u16 elem type, u16 struct, u32 count, data.
        kind 1 (the save data): u16 entry count, u16 byte length of the whole object, then per entry a field definition
        stored inline - u16 key+1, u16 type, u16 offset of its value from the object start, u16 extra (the same four
        fields as FIEL) - followed by the value, padded to an even size.
  STRS  u32 count, then (u32 len, bytes) strings; string fields store index+1 (0 = none)
  ENUM, SYMB  present but empty in everything seen so far
Value types, from the game's TypeConversion::convertNumeric and Database::getFieldSize: 1 int8, 2 uint8, 3 int16, 4 uint16,
5 int32, 6 uint32, 7 int64, 8 uint64, 9 bool, 10 float, 11 double, 12 a 16-bit number (probably a character; not used by
any file), 13 string (u16 index+1), 14 raw bytes, 15 object reference (u32 object index), 16 a struct in place, 17 array
reference, 18 a value of an enum, 19 a bit field of an enum, 20 symbol (u16). `extra` is the size for 14, the struct for 16
and the enum for 18 and 19. Saves only have 5, 6, 9, 10, 13, 15 (arrays too) and 16 (as
array elements), with 0 as `extra`.
"""
import argparse
import math
import os
import re
import struct
import sys
import zipfile

TYPE_SIZE = {1: 1, 2: 1, 3: 2, 4: 2, 5: 4, 6: 4, 7: 8, 8: 8, 9: 1, 10: 4, 11: 8, 12: 2, 13: 2, 15: 4, 17: 4,
             18: 4, 19: 4, 20: 2}
HDR_SIZE = {0: 2, 1: 4, 2: 8}

# Value types this tool decodes (see the module docstring). Anything else is shown as raw hex with a "?" mark.
TYPE_NAME = {1: "int8", 2: "uint8", 3: "int16", 4: "uint16", 5: "int32", 6: "uint32", 7: "int64", 8: "uint64", 9: "bool",
             10: "float", 11: "double", 12: "char16", 13: "string", 14: "bytes", 15: "object", 16: "struct", 17: "array",
             18: "enum", 19: "flags", 20: "symbol"}
NUMBER_FORMAT = {1: "<b", 2: "<B", 3: "<h", 4: "<H", 5: "<i", 6: "<I", 7: "<q", 8: "<Q", 9: "<B", 10: "<f", 11: "<d",
                 12: "<H", 18: "<i", 19: "<i", 20: "<H"}
NO_OBJECT = 0xFFFFFFFF  # a reference to nothing
ARRAY_ELEM_SIZE = {5: 4, 6: 4, 9: 1, 10: 4, 13: 2, 15: 4, 17: 4}
KIND_NAME = {0: "struct", 1: "unstructured", 2: "array"}
REQUIRED_CHUNKS = ("STRU", "FIEL", "OHDR", "DATA", "STRS")
KNOWN_CHUNKS = REQUIRED_CHUNKS + ("ENUM", "SYMB")
FNV_BASIS, FNV_PRIME = 0x811C9DC5, 0x01000193


def fnv1(data):
    """The 32-bit FNV-1 hash the game stores for every chunk (multiply, then xor)."""
    h = FNV_BASIS
    for b in data:
        h = ((h * FNV_PRIME) & 0xFFFFFFFF) ^ b
    return h


class SBin:
    def __init__(self, data):
        self.d = data
        self.c = {}
        o = 8
        while o + 12 <= len(data):
            tag = data[o:o + 4].decode()
            size, h = struct.unpack_from("<II", data, o + 4)
            self.c[tag] = (o + 12, size, h)
            o = (o + 12 + size + 3) & ~3
        off, size, _ = self.c["STRS"]
        n = struct.unpack_from("<I", data, off)[0]
        p = off + 4
        self.strs = []
        for _ in range(n):
            ln = struct.unpack_from("<I", data, p)[0]
            self.strs.append(data[p + 4:p + 4 + ln].decode("utf-8", "replace"))
            p += 4 + ln
        off, size, _ = self.c["STRU"]
        self.structs = [struct.unpack_from("<3H", data, off + 6 * i) for i in range(size // 6)]
        off, size, _ = self.c["FIEL"]
        self.fields = [struct.unpack_from("<4H", data, off + 8 * i) for i in range(size // 8)]
        off, size, _ = self.c["OHDR"]
        self.ohdr = list(struct.unpack_from("<%dI" % (size // 4), data, off))
        self.doff = self.c["DATA"][0]

    def s(self, idx1):
        return self.strs[idx1 - 1] if 0 < idx1 <= len(self.strs) else None

    def struct_name(self, i):
        return self.s(self.structs[i][0])

    def struct_fields(self, i):
        _, first, count = self.structs[i]
        return [(self.s(self.fields[f][0]), self.fields[f][1], self.fields[f][2]) for f in range(first, first + count)]

    def struct_extras(self, i):
        """The `extra` of each of struct_fields(i)."""
        _, first, count = self.structs[i]
        return [self.fields[f][3] for f in range(first, first + count)]

    def field_size(self, typ, extra=0, depth=0):
        """Bytes a value takes in place, or None if that is unknown."""
        if typ == 14:
            return extra
        if typ == 16:
            return self.struct_size(extra, depth + 1) if extra < len(self.structs) and depth < 8 else None
        return TYPE_SIZE.get(typ)

    def obj(self, idx):
        h = self.ohdr[idx]
        return h & 7, self.doff + (h >> 3)

    def read_struct(self, si, p):
        out = {}
        for name, t, off in self.struct_fields(si):
            q = p + off
            if t == 13:
                out[name] = self.s(struct.unpack_from("<H", self.d, q)[0])
            elif t == 10:
                out[name] = struct.unpack_from("<f", self.d, q)[0]
            elif t == 5:
                out[name] = struct.unpack_from("<i", self.d, q)[0]
            elif t == 9:
                out[name] = self.d[q]
            elif t == 17:
                out[name] = ("array", struct.unpack_from("<i", self.d, q)[0])
            else:
                out[name] = ("t%d" % t, self.d[q:q + TYPE_SIZE.get(t, 4)].hex())
        return out

    def struct_size(self, si, depth=0):
        return max((off + (self.field_size(t, extra, depth) or 4)
                    for (_, t, off), extra in zip(self.struct_fields(si), self.struct_extras(si))), default=0)

    def read_array(self, idx):
        kind, p = self.obj(idx)
        assert kind == 2, kind
        et, si, n = struct.unpack_from("<HHI", self.d, p)
        p += 8
        if et == 16:
            sz = (self.struct_size(si) + 3) & ~3
            return [self.read_struct(si, p + i * sz) for i in range(n)]
        if et == 13:
            return [self.s(v) for v in struct.unpack_from("<%dH" % n, self.d, p)]
        return ("elem type %d" % et, n)

    def read_object(self, idx):
        kind, p = self.obj(idx)
        if kind == 0:
            si = struct.unpack_from("<H", self.d, p)[0]
            return self.struct_name(si), self.read_struct(si, p + 2)
        if kind == 2:
            return "array", self.read_array(idx)
        return "kind%d" % kind, None


def split_archive_spec(spec):
    """Split 'path/to/app.ipa:internal/member' safely (preserving Windows drive letters like C:\\)."""
    m = re.search(r"\.(ipa|zip):", spec, re.I)
    if m:
        split_at = m.end() - 1
        return spec[:split_at], spec[split_at + 1:]
    return spec, None


def read_sbin_bytes(spec, default_member=None):
    """Read raw SBIN bytes from a file path, 'archive.ipa:member', or a bare .ipa/.zip archive."""
    arch_path, member = split_archive_spec(spec)
    if member is not None or (default_member and arch_path.lower().endswith((".ipa", ".zip"))):
        try:
            with zipfile.ZipFile(arch_path, "r") as z:
                names = z.namelist()
                target = member
                if target is None:
                    cands = [n for n in names if n.lower().endswith("/" + default_member.lower()) or n.lower() == default_member.lower()]
                    if not cands:
                        raise Problem("%s: no member matching %r" % (arch_path, default_member))
                    cands.sort(key=lambda n: ("layoutdata" not in n.lower(), len(n)))
                    target = cands[0]
                elif target not in names:
                    # Allow shorthand basename match inside archive
                    cands = [n for n in names if n.lower().endswith("/" + target.lower()) or n.lower() == target.lower()]
                    if not cands:
                        raise Problem("%s: member %r not found" % (arch_path, target))
                    cands.sort(key=len)
                    target = cands[0]
                return z.read(target)
        except (OSError, zipfile.BadZipFile) as e:
            raise Problem("cannot read %s: %s" % (spec, e))
    try:
        with open(spec, "rb") as f:
            return f.read()
    except OSError as e:
        raise Problem("cannot read %s: %s" % (spec, e.strerror or e))


def _format_vertices(verts, show_anchors=False):
    parts = []
    for v in verts:
        ax = v.get("anchorx", 0.0)
        ay = v.get("anchory", 0.0)
        if show_anchors or ax != 0.0 or ay != 0.0:
            parts.append("(%g,%g a=%g,%g)" % (v["x"], v["y"], ax, ay))
        else:
            parts.append("(%g,%g)" % (v["x"], v["y"]))
    return " ".join(parts)


def _load_layouts_map(db):
    """Return ordered list of (obj_idx, layout_id, layout_dict) and lookup dict layout_id -> (obj_idx, layout_dict)."""
    ordered = []
    by_id = {}
    for i in range(len(db.ohdr)):
        kind, _ = db.obj(i)
        if kind != 0:
            continue
        name, o = db.read_object(i)
        if name != "Layout":
            continue
        lid = o["layoutId"]
        ordered.append((i, lid, o))
        by_id[lid] = (i, o)
    return ordered, by_id


def _layout_entities(db, layout_obj):
    arr_ref = layout_obj["entities"][1]
    if arr_ref < 0:
        return []
    out = []
    for e in db.read_array(arr_ref):
        v_ref = e["vertices"][1]
        verts = db.read_array(v_ref) if v_ref >= 0 else []
        out.append((e, verts))
    return out


def _print_layout_entities(db, layout_id, by_id, indent=1, tree=False, show_anchors=False, stack=None):
    if layout_id not in by_id:
        print("%s(missing layout %s)" % ("  " * indent, layout_id))
        return
    stack = set() if stack is None else set(stack)
    stack.add(layout_id)
    _, lo = by_id[layout_id]
    pad = "  " * indent
    for e, verts in _layout_entities(db, lo):
        vs = _format_vertices(verts, show_anchors=show_anchors)
        print("%s%-28s type=%-14s str=%-22s layout=%-22s img=%s w=%g h=%g flags=%d vis=%d %s" % (
            pad, e["entityName"], e["type"], e["stringId"], e["layout"], e["image"], e["width"], e["height"],
            e["flags"], e["isVisible"], vs))
        if tree and e["layout"] and e["layout"] != layout_id and (e["type"] == "SUBLAYOUT" or e["layout"] in by_id):
            sub_id = e["layout"]
            if sub_id in stack:
                print("%s  (cycle -> %s)" % (pad, sub_id))
            else:
                print("%s  [SUBLAYOUT %s]" % (pad, sub_id))
                _print_layout_entities(db, sub_id, by_id, indent=indent + 2, tree=True,
                                       show_anchors=show_anchors, stack=stack)


def layouts_main(argv):
    """sbin.py FILE [LAYOUT_ID] [--tree] [--anchors] [--grep REGEX]: inspect layouts.xml.sb."""
    tree = False
    show_anchors = False
    grep_pat = None
    pos = []
    it = iter(argv)
    for a in it:
        if a == "--tree":
            tree = True
        elif a == "--anchors":
            show_anchors = True
        elif a == "--grep":
            grep_pat = next(it, None)
            if not grep_pat:
                raise Problem("--grep requires a pattern")
        else:
            pos.append(a)
    if not pos:
        print(__doc__)
        return 0
    raw = read_sbin_bytes(pos[0], default_member="layouts.xml.sb")
    db = SBin(raw)
    want = pos[1] if len(pos) > 1 else None
    rx = re.compile(grep_pat, re.I) if grep_pat else None
    ordered, by_id = _load_layouts_map(db)
    for i, lid, _o in ordered:
        if want and lid != want:
            continue
        if rx and not rx.search(lid or ""):
            continue
        print("Layout #%d %s" % (i, lid))
        if want or tree:
            _print_layout_entities(db, lid, by_id, indent=1, tree=tree, show_anchors=show_anchors)
    return 0


def _entity_key(e, counts):
    base = (e["entityName"], e["type"])
    n = counts.get(base, 0)
    counts[base] = n + 1
    return base if n == 0 else (base[0], base[1], n)


def _diff_entity_fields(ea, va, eb, vb):
    diffs = []
    for k in ("stringId", "layout", "image", "font", "align", "width", "height", "flags", "isVisible"):
        if k in ea or k in eb:
            xa, xb = ea.get(k), eb.get(k)
            if xa != xb:
                diffs.append("%s: %r -> %r" % (k, xa, xb))
    fa = [(v["x"], v["y"], v.get("anchorx", 0.0), v.get("anchory", 0.0)) for v in va]
    fb = [(v["x"], v["y"], v.get("anchorx", 0.0), v.get("anchory", 0.0)) for v in vb]
    if fa != fb:
        diffs.append("verts: %s -> %s" % (_format_vertices(va, show_anchors=True), _format_vertices(vb, show_anchors=True)))
    return diffs


def cmd_layouts_diff(args):
    dba = SBin(read_sbin_bytes(args.a, default_member="layouts.xml.sb"))
    dbb = SBin(read_sbin_bytes(args.b, default_member="layouts.xml.sb"))
    ord_a, map_a = _load_layouts_map(dba)
    ord_b, map_b = _load_layouts_map(dbb)
    rx = re.compile(args.grep, re.I) if args.grep else None

    def keep(lid):
        if args.layout_id and lid != args.layout_id:
            return False
        if rx and not rx.search(lid or ""):
            return False
        return True

    ids_a = [lid for _, lid, _ in ord_a if keep(lid)]
    ids_b = [lid for _, lid, _ in ord_b if keep(lid)]
    set_a, set_b = set(ids_a), set(ids_b)

    only_b = [lid for lid in ids_b if lid not in set_a]
    only_a = [lid for lid in ids_a if lid not in set_b]
    shared = [lid for lid in ids_b if lid in set_a]

    if only_b:
        print("=== Layouts only in B (%d) ===" % len(only_b))
        for lid in only_b:
            ents = _layout_entities(dbb, map_b[lid][1])
            print("  + %s (%d entities)" % (lid, len(ents)))
        print()

    if only_a:
        print("=== Layouts only in A (%d) ===" % len(only_a))
        for lid in only_a:
            ents = _layout_entities(dba, map_a[lid][1])
            print("  - %s (%d entities)" % (lid, len(ents)))
        print()

    changed = []
    for lid in shared:
        ca, cb = {}, {}
        ea_map = {_entity_key(e, ca): (e, v) for e, v in _layout_entities(dba, map_a[lid][1])}
        eb_map = {_entity_key(e, cb): (e, v) for e, v in _layout_entities(dbb, map_b[lid][1])}
        lines = []
        for k, (eb, vb) in eb_map.items():
            if k not in ea_map:
                lines.append("    + %-26s type=%-12s str=%s img=%s layout=%s %s" % (
                    eb["entityName"], eb["type"], eb["stringId"], eb["image"], eb["layout"],
                    _format_vertices(vb)))
            else:
                ea, va = ea_map[k]
                fdiffs = _diff_entity_fields(ea, va, eb, vb)
                if fdiffs:
                    lines.append("    ~ %-26s %s" % (eb["entityName"], "; ".join(fdiffs)))
        for k, (ea, va) in ea_map.items():
            if k not in eb_map:
                lines.append("    - %-26s type=%-12s str=%s img=%s layout=%s" % (
                    ea["entityName"], ea["type"], ea["stringId"], ea["image"], ea["layout"]))
        if lines:
            changed.append((lid, lines))

    if changed:
        print("=== Changed layouts (%d of %d shared) ===" % (len(changed), len(shared)))
        for lid, lines in changed:
            print("  %s:" % lid)
            for l in lines:
                print(l)
        print()

    print("Summary: %d shared (%d changed), %d only in A, %d only in B" % (
        len(shared), len(changed), len(only_a), len(only_b)))
    return 1 if (only_a or only_b or changed) else 0


# ---------------------------------------------------------------------------------------------------------------
# Decoding of the unstructured (kind 1) objects and of whole files into a tree
# ---------------------------------------------------------------------------------------------------------------

class Problem(Exception):
    pass


class Node:
    """One decoded value. kind: 'dict' (items = [(key, Node)]), 'array' (items = [(index, Node)]) or 'leaf'."""
    __slots__ = ("kind", "items", "typ", "value", "pos", "size", "obj", "elem_type", "known")

    def __init__(self, kind, **kw):
        self.kind = kind
        self.items = []
        self.typ = None
        self.value = None
        self.pos = None
        self.size = 0
        self.obj = None
        self.elem_type = None
        self.known = True
        for k, v in kw.items():
            setattr(self, k, v)


def read_scalar(db, typ, pos, size=0):
    """(value, known) of one scalar at an absolute position."""
    d = db.d
    if typ == 13:
        return db.s(struct.unpack_from("<H", d, pos)[0]), True
    if typ in NUMBER_FORMAT:
        return struct.unpack_from(NUMBER_FORMAT[typ], d, pos)[0], True
    if typ == 14:
        return d[pos:pos + size].hex(), True
    return d[pos:pos + TYPE_SIZE.get(typ, 4)].hex(), False


def unstructured_at(db, p, label="object"):
    """Decode a kind-1 object at absolute position `p`: (length_field, [entry dicts], [problems]). Never raises."""
    d, end = db.d, db.c["DATA"][0] + db.c["DATA"][1]
    problems, entries = [], []
    if p + 4 > end:
        return 0, entries, ["%s: header outside DATA" % label]
    count, length = struct.unpack_from("<HH", d, p)
    q = p + 4
    for i in range(count):
        if q + 8 > end:
            problems.append("%s entry %d: header outside DATA" % (label, i))
            break
        key, typ, off, extra = struct.unpack_from("<4H", d, q)
        vp = p + off
        size = db.field_size(typ, extra)
        e = {"key_idx": key, "key": db.s(key), "type": typ, "offset": off, "extra": extra, "pos": vp, "size": size,
             "entry_pos": q}
        entries.append(e)
        if size is None:
            problems.append("%s entry %d (%s): unknown type %d, so its size is unknown" % (label, i, e["key"], typ))
            break
        if vp + size > end:
            problems.append("%s entry %d (%s): value outside DATA" % (label, i, e["key"]))
            break
        q = vp + ((size + 1) & ~1)
    return length, entries, problems


def unstructured(db, idx):
    """Decode kind-1 object `idx`: (length_field, [entry dicts], [problems])."""
    return unstructured_at(db, db.obj(idx)[1], "object %d" % idx)


def array_info(db, idx):
    """(elem_type, struct_index, count, data_pos, stride) of array object `idx`."""
    kind, p = db.obj(idx)
    et, si, n = struct.unpack_from("<HHI", db.d, p)
    if et == 16:
        stride = (db.struct_size(si) + 3) & ~3 if si < len(db.structs) else None
    else:
        stride = ARRAY_ELEM_SIZE.get(et, TYPE_SIZE.get(et))
    return et, si, n, p + 8, stride


def build_tree(db, idx=0, _stack=None):
    """Decode object `idx` (and everything it references) into a Node tree."""
    stack = _stack or []
    if idx in stack:
        return Node("leaf", typ=15, value="<cycle to object %d>" % idx, obj=idx, known=False)
    if not 0 <= idx < len(db.ohdr):
        return Node("leaf", typ=15, value="<bad object %d>" % idx, obj=idx, known=False)
    stack = stack + [idx]
    kind, p = db.obj(idx)
    if kind == 1:
        node = Node("dict", obj=idx)
        _, entries, _ = unstructured(db, idx)
        for e in entries:
            if e["size"] is None:
                break
            key = "(no name)" if e["key"] is None else e["key"]  # only in a damaged file
            node.items.append((key, leaf_or_ref(db, e["type"], e["pos"], e["size"], stack, e["extra"])))
        return node
    if kind == 0:
        si = struct.unpack_from("<H", db.d, p)[0]
        return struct_node(db, si, p + 2, stack, obj=idx)
    if kind == 2:
        et, si, n, dp, stride = array_info(db, idx)
        node = Node("array", obj=idx, elem_type=et)
        if stride is None:
            node.known = False
            node.items.append((0, Node("leaf", typ=et, value="<%d elements of unknown type %d>" % (n, et), known=False)))
            return node
        for i in range(n):
            ep = dp + i * stride
            if et == 16:
                node.items.append((i, struct_node(db, si, ep, stack)))
            else:
                node.items.append((i, leaf_or_ref(db, et, ep, stride, stack)))
        return node
    return Node("leaf", typ=None, value="<kind %d>" % kind, known=False)


def struct_node(db, si, pos, stack, obj=None, depth=0):
    """The fields of struct `si` at absolute position `pos`."""
    node = Node("dict", obj=obj)
    for (name, t, off), extra in zip(db.struct_fields(si), db.struct_extras(si)):
        node.items.append((name, leaf_or_ref(db, t, pos + off, db.field_size(t, extra) or 4, stack, extra, depth)))
    return node


def leaf_or_ref(db, typ, pos, size, stack, extra=0, depth=0):
    if typ == 16 and extra < len(db.structs) and depth < 8:
        return struct_node(db, extra, pos, stack, depth=depth + 1)
    if typ == 15 or typ == 17:  # a reference to another object
        ref = struct.unpack_from("<i" if typ == 17 else "<I", db.d, pos)[0]
        if ref < 0 or ref == NO_OBJECT:
            return Node("leaf", typ=typ, value=None, pos=pos, size=size)
        child = build_tree(db, ref, stack)
        child.pos, child.size = pos, size
        return child
    value, known = read_scalar(db, typ, pos, size)
    return Node("leaf", typ=typ, value=value, pos=pos, size=size, known=known)


# ---- paths ----------------------------------------------------------------------------------------------------

_BARE_KEY = re.compile(r'[^.\[\]"]+')
_INDEX_TOK = re.compile(r'\[(\d+)\]')
_QUOTED_TOK = re.compile(r'\["([^"]*)"\]')


def parse_path(text):
    if not text:
        raise Problem("empty path")
    out, i = [], 0
    while i < len(text):
        if i > 0:
            if text[i] == ".":
                i += 1
                if i >= len(text) or text[i] in ".[":
                    raise Problem("cannot parse path %r at %r" % (text, text[i - 1:]))
            elif text[i] != "[":
                raise Problem("cannot parse path %r at %r" % (text, text[i:]))
        elif text[i] == ".":
            raise Problem("cannot parse path %r at %r" % (text, text[i:]))
        if text[i] == "[":
            m = _INDEX_TOK.match(text, i)
            if m:
                out.append(int(m.group(1)))
                i = m.end()
                continue
            m = _QUOTED_TOK.match(text, i)
            if m:
                out.append(m.group(1))
                i = m.end()
                continue
            raise Problem("cannot parse path %r at %r" % (text, text[i:]))
        m = _BARE_KEY.match(text, i)
        if not m:
            raise Problem("cannot parse path %r at %r" % (text, text[i:]))
        out.append(m.group(0))
        i = m.end()
    return out


def format_path(parts):
    s = ""
    for p in parts:
        if isinstance(p, int):
            s += "[%d]" % p
        elif re.fullmatch(r"[\w\-:@/+ ]+", p):
            s += ("." if s else "") + p
        else:
            s += '["%s"]' % p
    return s


def find(node, parts):
    for want in parts:
        if node.kind == "array":
            if not isinstance(want, int) or not 0 <= want < len(node.items):
                raise Problem("no element %r" % (want,))
            node = node.items[want][1]
        elif node.kind == "dict":
            for k, v in node.items:
                if k == want:
                    node = v
                    break
            else:
                raise Problem("no key %r (have: %s)" % (want, ", ".join(str(k) for k, _ in node.items[:12])))
        else:
            raise Problem("%r is a value, not a container" % format_path(parts))
    return node


def leaves(node, parts=()):
    """Yield (path tuple, Node) for every scalar leaf, in file order."""
    if node.kind == "leaf":
        yield parts, node
    else:
        for k, child in node.items:
            yield from leaves(child, parts + (k,))


# What the numbers in a save stand for, by schema path (docs/SAVE_FORMAT.md). All of it is read from the game's code.
TUTORIAL_FLAGS = {0x1: "look", 0x4: "Kinesis", 0x8: "zero-g jump", 0x10: "fire mode", 0x20: "Stasis", 0x40: "aim",
                  0x80: "shoot switch", 0x100: "melee", 0x200: "stomp box", 0x400: "locator", 0x800: "RIG",
                  0x1000: "quick turn", 0x2000: "Store", 0x4000: "Bench", 0x8000: "Power Node"}
OBJECTIVE_STATES = {0: "active", 1: "not started", 2: "done"}
PICKUP_STATES = {0: "dropping", 1: "ready to take", 3: "locked"}  # 2, taken, is never saved: the actor is `destroyed`
DIFFICULTIES = {0: "NORMAL", 1: "HARD", 2: "SOFT", 3: "DIFF_NIGHT"}
MILLISECONDS = object()
MEANINGS = {
    "objectives.*.state": OBJECTIVE_STATES,
    "actors.*.state": PICKUP_STATES,
    "player.tutorial_flags": TUTORIAL_FLAGS,
    "levelCompletes[].difficulty": DIFFICULTIES,
    "misc.time": MILLISECONDS,
    "misc.level_time": MILLISECONDS,
    "triggers[].timeout": MILLISECONDS,
}
UNUSED = "never used by the game"
KEY_NOTES = {"upgrades": UNUSED, "tutorials_seen": UNUSED}


def duration(ms):
    seconds = ms / 1000.0
    if seconds < 60:
        return "%g s" % seconds
    return "%dh %02dm %02ds" % (seconds // 3600, seconds // 60 % 60, seconds % 60)


def flag_names(value):
    names = [name for bit, name in TUTORIAL_FLAGS.items() if value & bit]
    rest = value & ~sum(TUTORIAL_FLAGS)
    return names + (["unknown 0x%x" % rest] if rest else [])


def meaning(parts, node):
    """What the value at this path stands for, or None."""
    path = schema_path(parts)
    if node.kind != "leaf":
        return KEY_NOTES.get(path)
    if not node.known or not isinstance(node.value, int):
        return None
    table = MEANINGS.get(path)
    if table is None and re.fullmatch(r"survival_\w+\.endless_best_time", path):
        table = MILLISECONDS
    if table is None:
        return None
    if table is MILLISECONDS:
        return duration(node.value) if node.value >= 0 else None
    if table is TUTORIAL_FLAGS:
        return ", ".join(flag_names(node.value)) or "none"
    return table.get(node.value, "unknown")


def show_value(node, types=False):
    v = node.value
    if node.kind != "leaf":
        return ""
    if node.typ == 13:
        s = "None" if v is None else repr(v)
    elif node.typ in (10, 11):
        s = "%g" % v
    elif v is None:
        s = "None"
    elif not node.known:
        s = "raw " + str(v) + " ?t%s" % node.typ
    else:
        s = str(v)
    if types and node.known and node.typ in TYPE_NAME and node.typ not in (13, 15, 17):
        s += "  [%s]" % TYPE_NAME[node.typ]
    return s


# ---- dump -----------------------------------------------------------------------------------------------------

def print_tree(node, out, indent=0, name=None, types=False, ids=False, parts=(), plain=False):
    pad = "  " * indent
    tag = (" #%d" % node.obj) if ids and node.obj is not None else ""
    note = None if plain else meaning(parts, node)
    note = "  (%s)" % note if note else ""
    if node.kind == "leaf":
        out.append(pad + ("%s = " % name if name is not None else "") + show_value(node, types) + note)
        return
    inline = (node.kind == "array" and name is not None and len(node.items) <= 16 and
              all(c.kind == "leaf" for _, c in node.items))
    if inline:
        body = " ".join(show_value(c, False) for _, c in node.items) if node.items else ""
        suffix = "  [%s]" % TYPE_NAME.get(node.elem_type, "t%s" % node.elem_type) if types else ""
        out.append(("%s%s[%d]%s = %s%s%s" % (pad, name, len(node.items), tag, body, suffix, note)))
        return
    if name is not None:
        extra = "[%d]" % len(node.items) if node.kind == "array" else ""
        out.append("%s%s%s%s:%s" % (pad, name, extra, tag, note))
        indent += 1
    for k, child in node.items:
        if node.kind == "array":
            print_tree(child, out, indent, "[%d]" % k, types, ids, parts + (k,), plain)
        else:
            print_tree(child, out, indent, k, types, ids, parts + (k,), plain)


def cmd_dump(args):
    db = load(args.file)
    root, parts = build_tree(db, 0), ()
    if args.path:
        parts = tuple(parse_path(args.path))
        root = find(root, parts)
    out = []
    print_tree(root, out, 0, None if root.kind != "leaf" else args.path, args.types, args.ids, parts, args.plain)
    print("\n".join(out))
    return 0


# ---- diff -----------------------------------------------------------------------------------------------------

def flat(db):
    d = {}
    for parts, node in leaves(build_tree(db, 0)):
        d[format_path(parts)] = node
    return d


def leaves_and_empties(node, parts=()):
    """Yield (path tuple, Node) for scalar leaves and empty containers, in file order."""
    if node.kind == "leaf" or not node.items:
        yield parts, node
    else:
        for k, child in node.items:
            yield from leaves_and_empties(child, parts + (k,))


def flat_for_diff(db):
    d = {}
    for parts, node in leaves_and_empties(build_tree(db, 0)):
        d[format_path(parts)] = node
    return d


def show_diff_node(node, types=False, float_fmt="%g"):
    if node.kind == "dict":
        return "{}"
    if node.kind == "array":
        suffix = "  [%s]" % TYPE_NAME.get(node.elem_type, "t%s" % node.elem_type) if types and node.elem_type is not None else ""
        return "[]" + suffix
    if node.typ == 10 and node.known:
        s = float_fmt % node.value
        if types:
            s += "  [float]"
        return s
    return show_value(node, types)


def nodes_equal(na, nb):
    if na.kind != nb.kind or na.typ != nb.typ or na.known != nb.known:
        return False
    if na.kind != "leaf":
        return na.elem_type == nb.elem_type
    if na.typ == 10 and na.known:
        return struct.pack("<f", na.value) == struct.pack("<f", nb.value)
    return na.value == nb.value


def changed_flags(old, new):
    """What changed between two values of tutorial_flags."""
    before, after = flag_names(old), flag_names(new)
    return ", ".join(["+" + n for n in after if n not in before] + ["-" + n for n in before if n not in after])


def diff_pair(a_path, b_path, types=False, quiet_same=False, plain=False):
    fa, fb = flat_for_diff(load(a_path)), flat_for_diff(load(b_path))
    lines = []

    def noted(path, node, text):
        note = None if plain else meaning(parse_path(path), node)
        return "%s (%s)" % (text, note) if note else text

    for path, nb in fb.items():
        na = fa.get(path)
        if na is None:
            lines.append("+ %s = %s" % (path, noted(path, nb, show_diff_node(nb, types))))
        elif not nodes_equal(na, nb):
            float_fmt = "%g"
            if na.kind == "leaf" and nb.kind == "leaf" and na.typ == 10 and nb.typ == 10 and na.known and nb.known:
                if ("%g" % na.value) == ("%g" % nb.value):
                    float_fmt = "%.9g"
            suffix = "" if (na.kind == nb.kind and na.typ == nb.typ) else "   (type %s -> %s)" % (
                na.typ if na.kind == "leaf" else na.kind, nb.typ if nb.kind == "leaf" else nb.kind)
            old, new = show_diff_node(na, types, float_fmt), show_diff_node(nb, types, float_fmt)
            if path == "player.tutorial_flags" and not suffix and not plain:
                new += " (%s)" % changed_flags(na.value, nb.value)
            else:
                old, new = noted(path, na, old), noted(path, nb, new)
            lines.append("~ %s: %s -> %s%s" % (path, old, new, suffix))
    for path, na in fa.items():
        if path not in fb:
            lines.append("- %s = %s" % (path, noted(path, na, show_diff_node(na, types))))
    if lines or not quiet_same:
        print("--- %s\n+++ %s" % (a_path, b_path))
        for line in lines:
            print(line)
        print("%d difference%s" % (len(lines), "" if len(lines) == 1 else "s"))
    return len(lines)


def list_sb_files(directory):
    found = {}
    for root, _, names in os.walk(directory):
        for n in sorted(names):
            if n.endswith(".sb"):
                full = os.path.join(root, n)
                rel = os.path.relpath(full, directory).replace("\\", "/")
                found[rel] = full
    return found


def cmd_diff(args):
    a_is_dir = os.path.isdir(args.a)
    if args.b is None:
        if a_is_dir:
            files = list_sb_files(args.a)
            pairs = [(full + ".bak", full) for _, full in sorted(files.items()) if os.path.exists(full + ".bak")]
            if not pairs:
                raise Problem("no *.sb files with a .bak sibling in %s" % args.a)
            total, changed = 0, 0
            for a_path, b_path in pairs:
                n = diff_pair(a_path, b_path, args.types, quiet_same=True, plain=args.plain)
                if n:
                    changed += 1
                    total += n
            print("%d file(s) checked, %d changed, %d total difference%s" % (
                len(pairs), changed, total, "" if total == 1 else "s"))
            return 1 if total else 0
        a_path = args.a + ".bak"
        if not os.path.exists(a_path):
            print("%s does not exist; give two files to compare" % a_path, file=sys.stderr)
            return 2
        return 1 if diff_pair(a_path, args.a, args.types, plain=args.plain) else 0

    b_is_dir = os.path.isdir(args.b)
    if a_is_dir != b_is_dir:
        raise Problem("cannot diff a directory against a file")
    if a_is_dir:
        fa_map, fb_map = list_sb_files(args.a), list_sb_files(args.b)
        all_rels = sorted(set(fa_map) | set(fb_map))
        total, changed = 0, 0
        for rel in all_rels:
            if rel not in fb_map:
                print("- only in %s: %s" % (args.a, rel))
                changed += 1
                total += 1
            elif rel not in fa_map:
                print("+ only in %s: %s" % (args.b, rel))
                changed += 1
                total += 1
            else:
                n = diff_pair(fa_map[rel], fb_map[rel], args.types, quiet_same=True, plain=args.plain)
                if n:
                    changed += 1
                    total += n
        print("%d file(s) compared, %d changed, %d total difference%s" % (
            len(all_rels), changed, total, "" if total == 1 else "s"))
        return 1 if total else 0

    return 1 if diff_pair(args.a, args.b, args.types, plain=args.plain) else 0


# ---------------------------------------------------------------------------------------------------------------
# verify
# ---------------------------------------------------------------------------------------------------------------

def walk_chunks(data, report):
    """Chunk table of a raw file: {tag: (body_offset, size, stored_hash)}; problems go to report."""
    chunks = {}
    if len(data) < 8 or data[:4] != b"SBIN":
        report.error("not an SBIN file (magic %r)" % data[:4])
        return chunks
    version = struct.unpack_from("<I", data, 4)[0]
    if version != 2:
        report.warn("SBIN version %d (only 2 has been checked)" % version)
    o = 8
    while o < len(data):
        if o + 12 > len(data):
            report.warn("%d stray byte(s) after the last chunk" % (len(data) - o))
            break
        tag = data[o:o + 4]
        size, stored = struct.unpack_from("<II", data, o + 4)
        name = tag.decode("latin-1")
        if o + 12 + size > len(data):
            report.error("chunk %s: size %d runs past the end of the file" % (name, size))
            break
        body = data[o + 12:o + 12 + size]
        if name in chunks:
            report.error("chunk %s appears twice" % name)
        chunks[name] = (o + 12, size, stored)
        if fnv1(body) != stored:
            report.error("chunk %s: stored hash %08x but the data hashes to %08x" % (name, stored, fnv1(body)))
        if name not in KNOWN_CHUNKS:
            report.warn("unknown chunk %s (%d bytes)" % (name, size))
        nxt = (o + 12 + size + 3) & ~3
        if any(data[o + 12 + size:nxt]):
            report.warn("chunk %s: non-zero padding after the data" % name)
        o = nxt
    for tag in REQUIRED_CHUNKS:
        if tag not in chunks:
            report.error("missing chunk %s" % tag)
    return chunks


class Report:
    def __init__(self):
        self.errors, self.warnings, self.notes = [], [], []

    def error(self, m):
        self.errors.append(m)

    def warn(self, m):
        self.warnings.append(m)

    def note(self, m):
        self.notes.append(m)


def object_extent(db, idx, report):
    """(start, end) absolute byte range of object `idx`, or None when it cannot be worked out."""
    kind, p = db.obj(idx)
    d_end = db.c["DATA"][0] + db.c["DATA"][1]
    if kind == 0:
        si = struct.unpack_from("<H", db.d, p)[0] if p + 2 <= d_end else None
        if si is None or si >= len(db.structs):
            report.error("object %d: bad struct index" % idx)
            return None
        return p, p + 2 + db.struct_size(si)
    if kind == 1:
        length, entries, problems = unstructured(db, idx)
        for m in problems:
            report.error(m)
        if problems:
            return None
        end = max([4] + [e["pos"] - p + e["size"] for e in entries])
        if length != end:
            report.error("object %d: length field %d but its entries end at %d" % (idx, length, end))
        return p, p + max(length, end)
    if kind == 2:
        if p + 8 > d_end:
            report.error("object %d: array header outside DATA" % idx)
            return None
        et, si, n, dp, stride = array_info(db, idx)
        if stride is None:
            report.error("object %d: array of unknown element type %d" % (idx, et))
            return None
        if et == 16 and si >= len(db.structs):
            report.error("object %d: array of bad struct index %d" % (idx, si))
            return None
        return p, dp + n * stride
    report.error("object %d: unsupported kind %d" % (idx, kind))
    return None


def verify_data(data, coverage=False):
    report = Report()
    chunks = walk_chunks(data, report)
    if report.errors and any(t not in chunks for t in REQUIRED_CHUNKS):
        return report
    try:
        db = SBin(data)
    except Exception as e:  # a damaged file may fail in many ways; say which
        report.error("cannot parse the chunks: %r" % (e,))
        return report
    d_off, d_size, _ = db.c["DATA"]
    d_end = d_off + d_size
    for tag, unit in (("STRU", 6), ("FIEL", 8), ("OHDR", 4)):
        if db.c[tag][1] % unit:
            report.error("chunk %s: size %d is not a multiple of %d" % (tag, db.c[tag][1], unit))
    s_off, s_size, _ = db.c["STRS"]
    p = s_off + 4
    for i in range(len(db.strs)):
        p += 4 + struct.unpack_from("<I", data, p)[0]
    if p != s_off + s_size:
        report.warn("STRS: %d unexplained byte(s) after the %d strings" % (s_off + s_size - p, len(db.strs)))
    for fi, (name, typ, off, extra) in enumerate(db.fields):
        if typ not in TYPE_NAME:
            report.warn("field definition %d: unknown type %d" % (fi, typ))
    extents, referenced, extras, types_seen = {}, set(), 0, {}

    def check_ref(typ, pos, label):
        if typ == 17:
            ref = struct.unpack_from("<i", data, pos)[0]
            if ref < 0:
                return
        else:
            ref = struct.unpack_from("<I", data, pos)[0]
            if ref == NO_OBJECT:
                return
        if ref >= len(db.ohdr):
            report.error("%s: reference to missing object %d" % (label, ref))
        else:
            referenced.add(ref)

    def check_str_idx(pos, label):
        sidx = struct.unpack_from("<H", data, pos)[0]
        if sidx > len(db.strs):
            report.error("%s: string index %d out of range" % (label, sidx))

    def check_struct_fields(si, base_pos, label):
        for (fname, ftype, foff), extra in zip(db.struct_fields(si), db.struct_extras(si)):
            fpos = base_pos + foff
            fsize = db.field_size(ftype, extra)
            if fsize is None:
                continue
            if fpos + fsize > d_end:
                report.error("%s.%s: value outside DATA" % (label, fname))
                continue
            if ftype in (15, 17):
                check_ref(ftype, fpos, "%s.%s" % (label, fname))
            elif ftype == 13:
                check_str_idx(fpos, "%s.%s" % (label, fname))

    for idx in range(len(db.ohdr)):
        kind, p = db.obj(idx)
        if not d_off <= p < d_end:
            report.error("object %d: offset outside DATA" % idx)
            continue
        ext = object_extent(db, idx, report)
        if ext is None:
            continue
        if ext[1] > d_end:
            report.error("object %d: runs %d byte(s) past DATA" % (idx, ext[1] - d_end))
            continue
        extents[idx] = ext
        if kind == 0:
            si = struct.unpack_from("<H", data, p)[0]
            check_struct_fields(si, p + 2, "object %d" % idx)
        elif kind == 1:
            _, entries, _ = unstructured(db, idx)
            for e in entries:
                types_seen[e["type"]] = types_seen.get(e["type"], 0) + 1
                if e["key"] is None:
                    report.error("object %d: entry with bad key index %d" % (idx, e["key_idx"]))
                if e["type"] not in TYPE_NAME:
                    report.note("object %d key %s: type %d is not decoded (shown raw)" % (idx, e["key"], e["type"]))
                if e["extra"]:
                    extras += 1
                    report.note("object %d key %s: extra field is %d (0 in every save seen)" % (idx, e["key"], e["extra"]))
                if e["type"] in (15, 17):
                    check_ref(e["type"], e["pos"], "object %d key %s" % (idx, e["key"]))
                elif e["type"] == 13:
                    check_str_idx(e["pos"], "object %d key %s" % (idx, e["key"]))
        elif kind == 2:
            et, si, n, dp, stride = array_info(db, idx)
            if et in (15, 17):
                for i in range(n):
                    check_ref(et, dp + i * stride, "object %d element %d" % (idx, i))
            elif et == 13:
                for i in range(n):
                    check_str_idx(dp + 2 * i, "object %d element %d" % (idx, i))
            elif et == 16:
                for i in range(n):
                    check_struct_fields(si, dp + i * stride, "object %d element %d" % (idx, i))
    if len(db.ohdr) and 0 not in extents:
        report.error("the root object (0) could not be decoded")
    unreached = [i for i in extents if i != 0 and i not in referenced]
    if unreached and not any(db.obj(i)[0] == 0 for i in range(len(db.ohdr))):
        report.note("%d object(s) are not referenced by any key or array (the game leaves some behind, for example 3 per "
                    "level entry in AchievementsSave): %s" % (len(unreached), unreached[:10]))
    # DATA coverage: which bytes does the layout explain? Gaps between the objects are classified, not just listed.
    spans = sorted(extents.values())
    gaps, cur = [], d_off
    for s0, e0 in spans:
        if s0 > cur:
            gaps.append((cur, s0))
        cur = max(cur, e0)
    if cur < d_end:
        gaps.append((cur, d_end))
    pads, dead, dead_bytes, placeholder = 0, 0, 0, False
    for s0, e0 in gaps:
        p = s0
        while p < e0:
            # an object first (so the DATA-start placeholder 00 00 04 00 is not mistaken for padding), then padding
            length, entries, problems = unstructured_at(db, p, "gap object")
            end = max([4] + [e["pos"] - p + e["size"] for e in entries if e["size"]])
            if not problems and length == end and p + length <= e0:
                if p == d_off and not entries:
                    placeholder = True
                else:
                    dead += 1
                    dead_bytes += length
                    report.note("DATA byte %d: abandoned copy of an object (%d entries, newest key %s); the game left it "
                                "behind when the object grew" % (p - d_off, len(entries), entries[-1]["key"] if entries else None))
                p += length
                continue
            if data[p] in (0x00, 0xCD):
                q = p
                while q < e0 and q - p < 8 and data[q] in (0x00, 0xCD):
                    q += 1
                pads += 1
                p = q
                continue
            blob = data[p:e0]
            report.warn("DATA bytes %d..%d (%d byte(s)) are not explained by any object: %s" % (
                p - d_off, e0 - d_off, e0 - p, blob[:16].hex()))
            break
    if placeholder:
        report.note("DATA starts with an empty unstructured object (count 0, length 4): a placeholder for object offset 0")
    if pads:
        report.note("%d run(s) of alignment padding (0xCD or zero bytes)" % pads)
    if dead:
        report.note("%d abandoned object copie(s), %d bytes in all (the file was not compacted)" % (dead, dead_bytes))
    overlaps = sum(1 for (s1, e1), (s2, e2) in zip(spans, spans[1:]) if s2 < e1)
    if overlaps:
        report.note("%d object(s) overlap another (shared or aliased data)" % overlaps)
    report.note("%d object(s), %d string(s), value types seen in kind-1 objects: %s" % (
        len(db.ohdr), len(db.strs), ", ".join("%d x%d" % (t, n) for t, n in sorted(types_seen.items())) or "none"))
    return report


def cmd_verify(args):
    status = 0
    for path in args.files:
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError as e:
            print("%s: cannot read (%s)" % (path, e.strerror))
            status = 1
            continue
        rep = verify_data(data, args.coverage)
        for m in rep.errors:
            print("%s: ERROR %s" % (path, m))
        for m in rep.warnings:
            print("%s: warning %s" % (path, m))
        if args.notes or args.coverage:
            for m in rep.notes:
                print("%s: note %s" % (path, m))
        bad = rep.errors or (args.strict and rep.warnings)
        print("%s: %s (%d error(s), %d warning(s))" % (path, "FAILED" if bad else "ok", len(rep.errors), len(rep.warnings)))
        status = status or (1 if bad else 0)
    return status


# ---------------------------------------------------------------------------------------------------------------
# census
# ---------------------------------------------------------------------------------------------------------------

def iter_files(paths):
    for p in paths:
        if os.path.isdir(p):
            for root, _, names in os.walk(p):
                for n in sorted(names):
                    if n.endswith(".sb"):
                        yield os.path.join(root, n)
        else:
            yield p


_DYNAMIC_MAP_PARENTS = {"actors", "objectives"}


def schema_path(parts):
    """Normalize a concrete leaf path into a schema path: indices -> [], dynamic map keys -> *."""
    out = ""
    prev = None
    for p in parts:
        if isinstance(p, int):
            out += "[]"
            prev = None
        else:
            seg = "*" if prev in _DYNAMIC_MAP_PARENTS else p
            out += ("." if out else "") + seg
            prev = p
    return out or "(root)"


def cmd_census(args):
    stats, files, bad = {}, 0, 0
    for path in iter_files(args.paths):
        try:
            db = load(path)
        except Exception as e:
            print("%s: cannot read (%s)" % (path, e), file=sys.stderr)
            bad += 1
            continue
        files += 1
        for parts, node in leaves(build_tree(db, 0)):
            if args.by_leaf:
                names = [p for p in parts if isinstance(p, str)]
                key = names[-1] if names else "(root)"
            else:
                key = schema_path(parts)
            st = stats.setdefault(key, {"types": set(), "n": 0, "values": set(), "lo": None, "hi": None})
            st["n"] += 1
            st["types"].add(TYPE_NAME.get(node.typ, "t%s" % node.typ))
            v = node.value
            note = None if args.plain or args.by_leaf else meaning(parts, node)
            if note and isinstance(MEANINGS.get(key), dict) and MEANINGS[key] is not TUTORIAL_FLAGS:
                st.setdefault("names", {})[node.value] = note
            if isinstance(v, (int, float)) and not isinstance(v, bool):
                st["lo"] = v if st["lo"] is None else min(st["lo"], v)
                st["hi"] = v if st["hi"] is None else max(st["hi"], v)
            if len(st["values"]) < 8:
                st["values"].add(show_value(node))
    print("%d file(s)%s" % (files, ", %d unreadable" % bad if bad else ""))
    width = max((len(k) for k in stats), default=34)
    width = max(34, min(width, 60))
    for key in sorted(stats):
        st = stats[key]
        rng = "" if st["lo"] is None else "  range %g..%g" % (st["lo"], st["hi"])
        vals = "" if st["lo"] is not None else "  e.g. " + ", ".join(sorted(st["values"])[:4])
        if st.get("names"):
            vals = "  (%s)" % ", ".join("%d %s" % x for x in sorted(st["names"].items()))
        print("%-*s %6d  %-18s%s%s" % (width, key, st["n"], "/".join(sorted(st["types"])), rng, vals))
    return 0 if not bad else 1


# ---------------------------------------------------------------------------------------------------------------
# set
# ---------------------------------------------------------------------------------------------------------------

# Every key of the game's own save files, by type (docs/SAVE_FORMAT.md): what `set` may add. The files are told apart by a
# root key they always have. `*` stands for any name, `[]` after a type for a list.
_WEAPON = "clip:uint32 available:bool altmode:bool current:bool"
_ARENA = " ".join(k + ":int32" for k in ("endless_best_time", "endless_best_score", "endless_best_combo", "endless_best_kills",
                                         "timed_best_score", "timed_best_combo", "timed_best_kills"))
SAVE_KEYS = {
    "player": dict({
        "": "dlc_modules:string[]",
        "player": "transform:float[] hp:float upgrade_level_health:uint32 upgrade_level_o2:uint32 upgrade_level_rig:uint32 "
                  "telekinesis_available:bool plasmasaw_available:bool tutorial_flags:int32",
        "player.inventory": "credits:int32 nodes:int32 items:item[]",
        "current_level": "level_id:string savetype:string next_actor_id:int32 cheat_game:bool demo_game:bool",
        "misc": "difficulty:string time:int32 level_time:int32 gameCompleted:bool nonPlasmaCutterUsed:bool plus:bool",
        "actors.*": "destroyed:bool transform:float[] item_type:string item_count:uint32 state:int32 recreate_type:string "
                    "owner:string locked:bool stop_index:int32 moving:bool doors_open:bool open:bool unlocked:bool switched:bool "
                    "docked:bool powercell:string phase:int32 activated:bool arms:bool anim:string",
        "objectives.*": "state:int32",
        "triggers[]": "sender_name:string trigger_name:string timeout:int32",
    }, **{"player.weapons." + w: _WEAPON for w in ("plasmacutter", "ripper", "linegun", "corer", "stasis", "burst_rifle")}),
    "profile_index": {
        "": "brightness:float sfx_volume:float music_volume:float sensitivity:float language:string profile_active:bool "
            "profile00_active:bool profile01_active:bool profile02_active:bool launched_with_active_profile:bool "
            "subtitles_enabled:bool tutorials_enabled:bool auto_reload:bool y_flipped:bool aim_toggle_insted_hold:bool "
            "alt_fire_toggle_mode:int32 accel_alt_facing:bool suppress_registration_notification:bool hard_unlocked:bool "
            "notified_hard_unlocked:bool plus_unlocked:bool",
        "dlc_modules.*": "unlocked:bool",
    },
    "levelCompletes": {
        "": "kinesisHits:int32 limbDismemberments:int32 powerNodesFound:int32 meleeKills:int32 creditsSpent:int32 "
            "grabBreaks:int32 enemyKills:int32[] enemyHits:int32[] enemyStomps:int32[] enemyDecapitations:int32[] "
            "weaponHits:int32[] weaponKills:int32[]",
    },
    "": dict({"": "credits:int32 nodes:int32 valid:int32 type:int32"},  # NN_SurvivalSave.sb, which may be empty
             **{"survival_survival_0%d" % n: _ARENA for n in (1, 2, 3, 4)}),
}
TYPE_NUMBER = {"bool": 9, "int32": 5, "uint32": 6, "float": 10, "string": 13, "item": 16}


def save_keys(root):
    """{path as a tuple, with "*" and 0 for any name and index: type} for the save file with this root, else {}."""
    names = [k for k, _ in root.items] if root.kind == "dict" else []
    survival = all(k in ("credits", "nodes", "valid", "type") or str(k).startswith("survival_") for k in names)
    table = next((v for k, v in SAVE_KEYS.items() if k in names), SAVE_KEYS[""] if survival and root.kind == "dict" else {})
    out = {}
    for parent, keys in table.items():
        parts = tuple(parse_path(parent.replace("[]", "[0]"))) if parent else ()
        for entry in keys.split():
            key, typ = entry.split(":")
            out[parts + (key,)] = typ
    return out


def known_type(keys, parts):
    """What the game keeps at this path: a type name, "{}" for named values, "{}[]" for a list of those, or None."""
    def fits(pattern):
        return all(isinstance(b, int) if a == 0 else a == b or a == "*" and isinstance(b, str) for a, b in zip(pattern, parts))
    for pattern, typ in keys.items():
        if fits(pattern) and len(pattern) == len(parts):
            return typ
        if fits(pattern) and len(pattern) > len(parts):
            return "{}[]" if pattern[len(parts)] == 0 else "{}"
    return None


def encode_value(t, text, string_index):
    """The bytes of the value `text` as type `t`; string_index(text) gives the place of a string, adding it if needed."""
    try:
        if t == 5:
            v = int(text, 0)
            if not -2 ** 31 <= v < 2 ** 31:
                raise Problem("%s does not fit int32" % text)
            return struct.pack("<i", v)
        if t == 6:
            v = int(text, 0)
            if not 0 <= v < 2 ** 32:
                raise Problem("%s does not fit uint32" % text)
            return struct.pack("<I", v)
        if t == 9:
            low = text.lower()
            v = {"true": 1, "false": 0}[low] if low in ("true", "false") else int(text, 0)
            if v not in (0, 1):
                raise Problem("%r is not a valid bool (expected true, false, 0 or 1)" % text)
            return bytes([v])
        if t == 10:
            v = float(text)
            if not math.isfinite(v):
                raise Problem("%r is not a finite float" % text)
            return struct.pack("<f", v)
        if t == 13:
            return struct.pack("<H", string_index(text))
    except (ValueError, OverflowError):
        raise Problem("%r is not a valid value for a %s" % (text, TYPE_NAME.get(t)))
    raise Problem("type %s cannot be changed by this tool" % TYPE_NAME.get(t, t))


def rebuild(db, objects, strings=()):
    """The file with other objects, {index: (kind, bytes)}, and added strings. An index after the last one is a new object."""
    d_off, report = db.doff, Report()
    first = min((h >> 3 for h in db.ohdr), default=4)
    out, headers = bytearray(db.d[d_off:d_off + first]), list(db.ohdr)
    for i in sorted(range(len(db.ohdr)), key=lambda i: db.ohdr[i] >> 3) + sorted(k for k in objects if k >= len(db.ohdr)):
        place = 0  # of the object within 4 bytes: the game keeps numbers of 4 bytes at multiples of 4
        if i in objects:
            kind, body = objects[i]
        else:
            extent = object_extent(db, i, report)
            if extent is None:
                raise Problem("the file is damaged: %s" % report.errors[0])
            kind, body, place = db.obj(i)[0], db.d[extent[0]:extent[1]], (extent[0] - d_off) % 4
        out += b"\xcd" * ((place - len(out)) % 4)
        headers[i:i + 1] = [len(out) << 3 | kind]
        out += body
    out += bytes(-len(out) % 4)
    chunks = {"OHDR": struct.pack("<%dI" % len(headers), *headers), "DATA": bytes(out)}
    if strings:
        off, size, _ = db.c["STRS"]
        chunks["STRS"] = struct.pack("<I", len(db.strs) + len(strings)) + db.d[off + 4:off + size] + b"".join(
            struct.pack("<I", len(s.encode())) + s.encode() for s in strings)
        if len(db.strs) + len(strings) > 0xFFFF:
            raise Problem("too many strings")
    data = bytearray(db.d[:8])
    for tag, (off, size, _) in db.c.items():
        body = chunks.get(tag, db.d[off:off + size])
        data += tag.encode() + struct.pack("<II", len(body), fnv1(body)) + body + bytes(-len(body) % 4)
    return bytes(data)


class Edit:
    """One change of a file: Edit(data).run(...) returns the new data and a line which says what was done."""

    def __init__(self, data):
        self.db = SBin(data)
        self.root = build_tree(self.db, 0)
        self.keys = save_keys(self.root)
        self.strings, self.objects = [], {}

    def string_index(self, text):
        for known, base in ((self.db.strs, 1), (self.strings, 1 + len(self.db.strs))):
            if text in known:
                return known.index(text) + base
        self.strings.append(text)
        return len(self.db.strs) + len(self.strings)

    def new_object(self, kind, body):
        index = len(self.db.ohdr) + sum(i >= len(self.db.ohdr) for i in self.objects)
        self.objects[index] = (kind, body)
        return struct.pack("<I", index)

    # -- a dictionary is a list of (key index, type, extra, bytes) here
    def entries(self, index):
        return [(e["key_idx"], e["type"], e["extra"], self.db.d[e["pos"]:e["pos"] + e["size"]])
                for e in unstructured(self.db, index)[1]]

    @staticmethod
    def dictionary(entries):
        """The bytes of an object which starts at a multiple of 4."""
        out = bytearray(4)
        for key, typ, extra, value in entries:
            out += bytes(len(out) & 1)
            start = len(out) + 8
            start += -start % 4 if len(value) >= 4 else 0
            out += struct.pack("<4H", key, typ, min(start, 0xFFFF), extra)
            out += bytes(start - len(out)) + value
        if len(out) > 0xFFFF:
            raise Problem("too many values in one place")
        struct.pack_into("<HH", out, 0, len(entries), len(out))
        return bytes(out)

    def new_value(self, parts, text):
        """(type, bytes) for a value which is not there yet."""
        typ = known_type(self.keys, parts)
        if typ is None:
            raise Problem("%s is not in the file, and the game has no such value" % format_path(parts))
        if typ.endswith("[]"):
            number = 15 if typ == "{}[]" else TYPE_NUMBER[typ[:-2]]
            return 15, self.new_object(2, self.list_body(parts, number, self.item_struct() if number == 16 else 0, text))
        if typ == "{}":
            if text:
                raise Problem("%s holds other values; name one of them" % format_path(parts))
            return 15, self.new_object(1, self.dictionary([]))
        return TYPE_NUMBER[typ], encode_value(TYPE_NUMBER[typ], text, self.string_index)

    # -- lists
    def item_struct(self):
        for i in range(len(self.db.structs)):
            if [f[0] for f in self.db.struct_fields(i)] == ["type", "count"]:
                return i
        raise Problem("this save has no inventory yet, so it does not say how one is laid out")

    def elements(self, parts, typ, si, text):
        """The elements written as `text`: values, or the fields of a single struct or group in their order."""
        words = text.split()
        if not words:
            return []
        if typ not in (15, 16):
            return [encode_value(typ, w, self.string_index) for w in words]
        if typ == 16:
            fields = [(name, t, off) for name, t, off in self.db.struct_fields(si)]
        else:
            prefix = tuple(parts) + (0,)
            fields = [(p[-1], TYPE_NUMBER[t], None) for p, t in self.keys.items() if p[:-1] == prefix]
        if len(words) != len(fields) or not fields:
            raise Problem("%s needs %s" % (format_path(parts), " ".join(f[0].upper() for f in fields) or "values this tool cannot write"))
        values = [encode_value(t, w, self.string_index) for w, (_, t, _) in zip(words, fields)]
        if typ == 15:
            return [self.new_object(1, self.dictionary(
                [(self.string_index(name), t, 0, v) for (name, t, _), v in zip(fields, values)]))]
        out = bytearray((self.db.struct_size(si) + 3) & ~3)
        for (_, _, off), v in zip(fields, values):
            out[off:off + len(v)] = v
        return [bytes(out)]

    def list_body(self, parts, typ, si, text, old=()):
        elements = list(old) + self.elements(parts, typ, si, text)
        if parts[-1] == "transform" and len(elements) != 12:
            raise Problem("%s takes 12 numbers: 9 for the rotation, then x y z" % format_path(parts))
        return struct.pack("<HHI", typ, si, len(elements)) + b"".join(elements)

    def change_list(self, node, parts, text, keep):
        if node.obj is None:
            raise Problem("%s cannot be changed as a whole" % format_path(parts))
        typ, si, n, pos, stride = array_info(self.db, node.obj)
        known = known_type(self.keys, parts)
        if n == 0 and known and known.endswith("[]"):  # an empty list may have any type
            typ = 15 if known == "{}[]" else TYPE_NUMBER[known[:-2]]
            si = self.item_struct() if typ == 16 else 0
        old = [self.db.d[pos + i * stride:pos + (i + 1) * stride] for i in keep] if n else []
        self.objects[node.obj] = (2, self.list_body(parts, typ, si, text, old))

    # -- the changes
    def finish(self, message, data=None):
        db = SBin(bytes(data)) if data else self.db
        return rebuild(db, self.objects, self.strings), message + "  (file rebuilt)"

    def assign(self, parts, text):
        node, depth = self.root, 0
        while depth < len(parts):
            child = dict(node.items).get(parts[depth]) if node.kind != "leaf" else None
            if child is None:
                break
            node, depth = child, depth + 1
        path = format_path(parts)
        if depth < len(parts):
            return self.add(node, parts, depth, text)
        if node.kind == "array":
            self.change_list(node, parts, text, ())
            return self.finish("%s: %d element(s) -> %s" % (path, len(node.items), text or "empty"))
        if node.kind == "dict":
            if text or node.obj is None:
                raise Problem("%s holds other values; name one of them, or leave the value empty to remove them all" % path)
            self.objects[node.obj] = (1, self.dictionary([]))
            return self.finish("%s: %d value(s) removed" % (path, len(node.items)))
        if node.pos is None or not node.known:
            raise Problem("%s is not a scalar value" % path)
        value = encode_value(node.typ, text, self.string_index)
        data = bytearray(self.db.d)
        data[node.pos:node.pos + len(value)] = value
        message = "%s: %s -> %s" % (path, show_value(node), text)
        if self.strings:
            return self.finish(message, data)
        off, size, _ = self.db.c["DATA"]
        struct.pack_into("<I", data, off - 4, fnv1(bytes(data[off:off + size])))
        return bytes(data), "%s  (%s at file offset %d)" % (message, TYPE_NAME.get(node.typ), node.pos)

    def add(self, node, parts, depth, text):
        missing = parts[depth]
        if node.kind == "array" or isinstance(missing, int):
            raise Problem("no element %r in %s; += adds one" % (missing, format_path(parts[:depth]) or "the file"))
        if node.kind != "dict" or node.obj is None or self.db.obj(node.obj)[0] != 1:
            raise Problem("nothing can be added to %s" % (format_path(parts[:depth]) or "this file"))
        typ, value = self.new_value(parts, text)
        for i in range(len(parts) - 1, depth, -1):  # what it is in may be missing too
            typ, value = 15, self.new_object(1, self.dictionary([(self.string_index(parts[i]), typ, 0, value)]))
        self.objects[node.obj] = (1, self.dictionary(self.entries(node.obj) + [(self.string_index(missing), typ, 0, value)]))
        return self.finish("%s: added = %s" % (format_path(parts), text or "empty"))

    def append(self, parts, text):
        try:
            node = find(self.root, parts)
        except Problem:
            if not (known_type(self.keys, parts) or "").endswith("[]"):
                raise
            return self.assign(parts, text)
        if node.kind != "array":
            raise Problem("%s is not a list" % format_path(parts))
        if not text.split():
            raise Problem("nothing to add to %s" % format_path(parts))
        self.change_list(node, parts, text, range(len(node.items)))
        return self.finish("%s: added %s" % (format_path(parts), text))

    def remove(self, parts):
        parent, node = find(self.root, parts[:-1]), find(self.root, parts)
        path = format_path(parts)
        if parent.kind == "array":
            self.change_list(parent, parts[:-1], "", [i for i in range(len(parent.items)) if i != parts[-1]])
        elif parent.obj is None or self.db.obj(parent.obj)[0] != 1:
            raise Problem("%s cannot be removed" % path)
        else:
            self.objects[parent.obj] = (1, self.dictionary(
                [e for e in self.entries(parent.obj) if self.db.s(e[0]) != parts[-1]]))
        return self.finish("%s: removed%s" % (path, " (was %s)" % show_value(node) if node.kind == "leaf" else ""))


def cmd_set(args):
    try:
        with open(args.file, "rb") as f:
            original = f.read()
    except OSError as e:
        raise Problem("cannot read %s: %s" % (args.file, e.strerror or e))
    data, changes = original, []
    if not args.assignments and not args.remove:
        raise Problem("nothing to do: give PATH=VALUE, PATH+=VALUE or --remove PATH")
    try:
        SBin(original)
    except Exception as e:
        raise Problem("cannot parse %s as SBIN (%s)" % (args.file, e))
    for path in args.remove:
        data, message = Edit(data).remove(parse_path(path))
        changes.append(message)
    for item in args.assignments:
        if "=" not in item:
            raise Problem("expected PATH=VALUE or PATH+=VALUE, got %r" % item)
        path, text = item.split("=", 1)
        edit = Edit(data)
        data, message = edit.append(parse_path(path[:-1]), text) if path.endswith("+") else edit.assign(parse_path(path), text)
        changes.append(message)
    report = verify_data(data)
    for message in changes:
        print(message)
    if report.errors:
        for m in report.errors:
            print("ERROR after the change: " + m)
        print("refusing to write")
        return 1
    if args.dry_run:
        print("dry run: nothing written")
        return 0
    if args.output:
        target = args.output
    elif args.in_place:
        target = args.file
        backup, n = args.file + ".preedit", 0
        while os.path.exists(backup):
            n += 1
            backup = "%s.preedit%d" % (args.file, n)
        with open(backup, "wb") as f:
            f.write(original)
        print("original kept as " + backup)
    else:
        print("give -o OUT or --in-place (or --dry-run to only look)")
        return 2
    with open(target, "wb") as f:
        f.write(data)
    print("wrote " + target)
    return 0


def load(path):
    try:
        with open(path, "rb") as f:
            raw = f.read()
    except OSError as e:
        raise Problem("cannot read %s: %s" % (path, e.strerror or e))
    if len(raw) < 8 or raw[:4] != b"SBIN":
        raise Problem("%s is not an SBIN file" % path)
    try:
        return SBin(raw)
    except Exception as e:
        raise Problem("cannot parse %s as SBIN (%s)" % (path, e))


COMMANDS = {"dump", "diff", "verify", "census", "set", "layouts-diff"}


def build_parser():
    ap = argparse.ArgumentParser(prog="sbin.py", description=__doc__.split("\n\n")[0])
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("layouts-diff", help="diff layouts, entities, and anchored vertices between two layouts.xml.sb files")
    p.add_argument("a", help="first layouts.xml.sb (file, archive.ipa:member, or .ipa)")
    p.add_argument("b", help="second layouts.xml.sb (file, archive.ipa:member, or .ipa)")
    p.add_argument("layout_id", nargs="?", help="optional single Layout ID to compare")
    p.add_argument("--grep", help="compare only Layout IDs matching REGEX")
    p = sub.add_parser("dump", help="print the decoded tree")
    p.add_argument("file")
    p.add_argument("path", nargs="?")
    p.add_argument("--types", action="store_true", help="show value types")
    p.add_argument("--ids", action="store_true", help="show object indexes")
    p.add_argument("--plain", action="store_true", help="do not say what the numbers stand for")
    p = sub.add_parser("diff", help="semantic diff of two files or directories (default: .bak against current)")
    p.add_argument("a")
    p.add_argument("b", nargs="?")
    p.add_argument("--types", action="store_true")
    p.add_argument("--plain", action="store_true", help="do not say what the numbers stand for")
    p = sub.add_parser("verify", help="check hashes, lengths, references and unexplained bytes")
    p.add_argument("files", nargs="+")
    p.add_argument("--coverage", action="store_true", help="also print how every DATA gap was explained")
    p.add_argument("--strict", action="store_true", help="warnings fail too")
    p.add_argument("--notes", action="store_true", help="also print informational notes")
    p = sub.add_parser("census", help="schema paths (or leaf names), types and value ranges over many files")
    p.add_argument("paths", nargs="+")
    p.add_argument("--by-leaf", action="store_true", help="group by leaf key name instead of normalized schema path")
    p.add_argument("--plain", action="store_true", help="do not say what the numbers stand for")
    p = sub.add_parser("set", help="change, add and remove values")
    p.add_argument("file")
    p.add_argument("assignments", nargs="*", metavar="PATH=VALUE", help="change or add a value; PATH+=VALUE adds to a list")
    p.add_argument("--remove", action="append", default=[], metavar="PATH", help="remove a value or everything under it (first)")
    dest = p.add_mutually_exclusive_group()
    dest.add_argument("-o", "--output")
    dest.add_argument("--in-place", action="store_true")
    p.add_argument("--dry-run", action="store_true")
    return ap


def main(argv=None):
    argv = sys.argv[1:] if argv is None else argv
    if not argv or argv[0] in ("-h", "--help") and len(argv) == 1:
        print(__doc__)
        return 0
    if argv[0] not in COMMANDS:
        try:
            return layouts_main(argv)
        except Problem as e:
            print("error: %s" % e, file=sys.stderr)
            return 2
    args = build_parser().parse_args(argv)
    try:
        return {
            "dump": cmd_dump,
            "diff": cmd_diff,
            "verify": cmd_verify,
            "census": cmd_census,
            "set": cmd_set,
            "layouts-diff": cmd_layouts_diff,
        }[args.cmd](args)
    except Problem as e:
        print("error: %s" % e, file=sys.stderr)
        return 2
    except BrokenPipeError:
        return 0


if __name__ == "__main__":
    try:
        code = main()
        sys.stdout.flush()
    except BrokenPipeError:  # `sbin.py ... | head`
        os.dup2(os.open(os.devnull, os.O_WRONLY), sys.stdout.fileno())
        code = 0
    sys.exit(code)
