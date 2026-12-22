#!/usr/bin/env python3
"""Compare Android ARM ELF (.so) and iOS ARM Mach-O / .ipa guest binaries.

Reuses the ELF/Mach-O/IPA loader, symbol table, demangler, and call extractor
from tools/disas.py to quickly spot iOS-only features, missing methods, size
outliers, and per-function call-graph differences.

usage:
  ios_diff.py ANDROID IOS --class REGEX [--min-delta N] [--all-sizes]
  ios_diff.py ANDROID IOS --calls SYMBOL [--sequence]
  ios_diff.py [--android PATH] --ios PATH --class REGEX
  ios_diff.py [--android PATH] --ios PATH --calls SYMBOL

Examples:
  ios_diff.py libDeadSpace.so DeadSpace_iPad.ipa --class LayerMainMenu
  ios_diff.py libDeadSpace.so DeadSpace_iPad.ipa --class "Survival|Chapter|Nightmare"
  ios_diff.py libDeadSpace.so DeadSpace_iPad.ipa --calls LayerGameWorld::onFadeOutFinished
"""
import argparse
from collections import Counter
import difflib
import os
import re
import sys

# Ensure sibling tools/disas.py is importable whether run as script or imported as module.
_TOOLS_DIR = os.path.dirname(os.path.abspath(__file__))
if _TOOLS_DIR not in sys.path:
    sys.path.insert(0, _TOOLS_DIR)

import disas  # noqa: E402


def _build_func_map(binary, pattern):
    """Return {canonical_key: (va, size, raw_name, demangled)} for functions matching pattern."""
    funcs = binary.functions()
    raw_names = [s[2] for s in funcs]
    dem_names = disas.demangle(raw_names)
    rx = re.compile(pattern, re.I)

    out = {}
    for (va, sz, raw), dem in zip(funcs, dem_names):
        if rx.search(raw) or rx.search(dem):
            key = raw
            # Keep the largest entry if duplicate symbol addresses exist
            if key not in out or sz > out[key][1]:
                out[key] = (va & ~1, sz, raw, dem)
    return out


def diff_symbols(android_bin, ios_bin, pattern, min_delta=0, all_sizes=False):
    """Compare function symbols matching `pattern` across Android and iOS binaries.

    Returns dict with keys:
      ios_only: list of (va, size, raw, dem)
      android_only: list of (va, size, raw, dem)
      shared: list of (a_entry, b_entry)
      size_changed: list of (a_entry, b_entry, delta)
    """
    a_map = _build_func_map(android_bin, pattern)
    b_map = _build_func_map(ios_bin, pattern)

    # First match by exact mangled name, then reconcile remaining unique demangled signatures
    # (handles minor ABI mangling diffs such as long vs int between GCC EABI and Apple Clang/LLVM).
    shared = []
    a_rem = {}
    b_rem = dict(b_map)

    for key, a_ent in a_map.items():
        if key in b_rem:
            shared.append((a_ent, b_rem.pop(key)))
        else:
            a_rem[key] = a_ent

    # Secondary match by unique demangled name
    a_by_dem = {}
    b_by_dem = {}
    for k, ent in a_rem.items():
        a_by_dem.setdefault(ent[3], []).append(k)
    for k, ent in b_rem.items():
        b_by_dem.setdefault(ent[3], []).append(k)

    for dem, a_keys in list(a_by_dem.items()):
        b_keys = b_by_dem.get(dem)
        if b_keys and len(a_keys) == 1 and len(b_keys) == 1:
            ak, bk = a_keys[0], b_keys[0]
            shared.append((a_rem.pop(ak), b_rem.pop(bk)))

    ios_only = sorted(b_rem.values(), key=lambda e: (e[3].lower(), e[2]))
    android_only = sorted(a_rem.values(), key=lambda e: (e[3].lower(), e[2]))

    size_changed = []
    for a_ent, b_ent in shared:
        delta = b_ent[1] - a_ent[1]
        if all_sizes:
            if delta != 0:
                size_changed.append((a_ent, b_ent, delta))
        elif abs(delta) >= min_delta and delta != 0:
            size_changed.append((a_ent, b_ent, delta))

    size_changed.sort(key=lambda item: (-abs(item[2]), item[0][3].lower()))
    shared.sort(key=lambda pair: pair[0][3].lower())

    return {
        "ios_only": ios_only,
        "android_only": android_only,
        "shared": shared,
        "size_changed": size_changed,
    }


def _normalize_callee(name):
    """Strip '+0x...' tail offsets if present and trim whitespace."""
    return name.strip()


def diff_calls(android_bin, ios_bin, query):
    """Compare bl/blx call targets of a function across Android and iOS binaries."""
    a_syms = android_bin.functions()
    b_syms = ios_bin.functions()

    a_va, a_sz, a_thumb, a_name, _ = disas.resolve_symbol_target(android_bin, a_syms, query)
    b_va, b_sz, b_thumb, b_name, _ = disas.resolve_symbol_target(ios_bin, b_syms, query)

    a_idx = disas.SymbolIndex(android_bin, include_data=False, do_demangle=True)
    b_idx = disas.SymbolIndex(ios_bin, include_data=False, do_demangle=True)

    a_calls = disas.extract_calls(android_bin, a_va, a_sz, a_thumb, a_idx)
    b_calls = disas.extract_calls(ios_bin, b_va, b_sz, b_thumb, b_idx)

    a_seq = [_normalize_callee(tname) for _, _, _, tname in a_calls]
    b_seq = [_normalize_callee(tname) for _, _, _, tname in b_calls]

    a_counts = Counter(a_seq)
    b_counts = Counter(b_seq)

    a_set = set(a_counts)
    b_set = set(b_counts)

    return {
        "android": (a_va, a_sz, a_thumb, a_name, disas.demangle_one(a_name)),
        "ios": (b_va, b_sz, b_thumb, b_name, disas.demangle_one(b_name)),
        "android_seq": a_seq,
        "ios_seq": b_seq,
        "android_counts": a_counts,
        "ios_counts": b_counts,
        "ios_only": sorted(b_set - a_set),
        "android_only": sorted(a_set - b_set),
        "shared": sorted(a_set & b_set),
    }


def print_symbol_diff(result, android_label="Android", ios_label="iOS"):
    ios_only = result["ios_only"]
    android_only = result["android_only"]
    size_changed = result["size_changed"]
    shared = result["shared"]

    if ios_only:
        print(f"=== Only in {ios_label} ({len(ios_only)}) ===")
        for va, sz, raw, dem in ios_only:
            print(f"  + {dem}  ({sz} B @ {va:#x})")
        print()

    if android_only:
        print(f"=== Only in {android_label} ({len(android_only)}) ===")
        for va, sz, raw, dem in android_only:
            print(f"  - {dem}  ({sz} B @ {va:#x})")
        print()

    if size_changed:
        print(f"=== Size changed ({len(size_changed)} of {len(shared)} shared) ===")
        for a_ent, b_ent, delta in size_changed:
            ratio = (b_ent[1] / a_ent[1]) if a_ent[1] > 0 else 0.0
            sign = "+" if delta > 0 else ""
            print(f"  ~ {a_ent[3]}  ({a_ent[1]} -> {b_ent[1]}, {sign}{delta} B, {ratio:.2f}x)")
        print()

    print(
        f"Summary: {len(shared)} shared ({len(size_changed)} size-changed), "
        f"{len(android_only)} {android_label}-only, {len(ios_only)} {ios_label}-only"
    )


def print_calls_diff(result, show_sequence=False):
    a_va, a_sz, a_thumb, a_raw, a_dem = result["android"]
    b_va, b_sz, b_thumb, b_raw, b_dem = result["ios"]
    print(f"Android: {a_dem} ({a_raw}) @ {a_va:#x} ({a_sz} B, {'thumb' if a_thumb else 'arm'})")
    print(f"iOS:     {b_dem} ({b_raw}) @ {b_va:#x} ({b_sz} B, {'thumb' if b_thumb else 'arm'})")
    print()

    ios_only = result["ios_only"]
    android_only = result["android_only"]
    shared = result["shared"]
    a_counts = result["android_counts"]
    b_counts = result["ios_counts"]

    if ios_only:
        print(f"=== Only called in iOS ({len(ios_only)}) ===")
        for name in ios_only:
            c = b_counts[name]
            suffix = f"  (x{c})" if c > 1 else ""
            print(f"  + {name}{suffix}")
        print()

    if android_only:
        print(f"=== Only called in Android ({len(android_only)}) ===")
        for name in android_only:
            c = a_counts[name]
            suffix = f"  (x{c})" if c > 1 else ""
            print(f"  - {name}{suffix}")
        print()

    count_diff = [n for n in shared if a_counts[n] != b_counts[n]]
    if count_diff:
        print(f"=== Shared callees with different call counts ({len(count_diff)}) ===")
        for name in count_diff:
            print(f"  ~ {name}  (android x{a_counts[name]} -> ios x{b_counts[name]})")
        print()

    if show_sequence:
        print("=== Call sequence diff ===")
        diff_lines = list(
            difflib.unified_diff(
                result["android_seq"],
                result["ios_seq"],
                fromfile="android",
                tofile="ios",
                lineterm="",
                n=2,
            )
        )
        if diff_lines:
            for line in diff_lines:
                print("  " + line)
        else:
            print("  (identical call sequence)")
        print()

    print(
        f"Summary: {len(shared)} shared callee(s), "
        f"{len(android_only)} Android-only, {len(ios_only)} iOS-only "
        f"(total calls: Android {len(result['android_seq'])}, iOS {len(result['ios_seq'])})"
    )


def build_parser():
    ap = argparse.ArgumentParser(
        prog="ios_diff.py",
        description="Compare Android ELF (.so) and iOS Mach-O / .ipa guest binaries.",
    )
    ap.add_argument("paths", nargs="*", help="[ANDROID IOS] positional binary paths")
    ap.add_argument("--android", help="Android ELF (.so) path (default: auto-detected libDeadSpace.so)")
    ap.add_argument("--ios", help="iOS Mach-O or .ipa path")
    mode = ap.add_mutually_exclusive_group(required=True)
    mode.add_argument("--class", "--grep", dest="pattern", metavar="REGEX",
                      help="compare function symbols matching REGEX (mangled or demangled)")
    mode.add_argument("--calls", metavar="SYMBOL",
                      help="compare bl/blx call targets of SYMBOL across Android and iOS")
    ap.add_argument("--min-delta", type=int, default=16,
                      help="minimum byte delta to list in Size changed (default: 16)")
    ap.add_argument("--all-sizes", action="store_true",
                      help="show every shared function whose byte size differs (even by 2-4 B)")
    ap.add_argument("--sequence", action="store_true",
                      help="with --calls, also print a unified diff of the ordered call sequence")
    return ap


def main(argv=None):
    ap = build_parser()
    args = ap.parse_args(argv)

    android_path = args.android
    ios_path = args.ios
    if len(args.paths) == 2:
        android_path, ios_path = args.paths[0], args.paths[1]
    elif len(args.paths) == 1:
        if not ios_path:
            ios_path = args.paths[0]
        elif not android_path:
            android_path = args.paths[0]
    elif len(args.paths) > 2:
        ap.error("expected at most two positional binary paths (ANDROID IOS)")

    android_path = android_path or disas.resolve_default_lib()
    if not ios_path:
        ap.error("specify the iOS binary/IPA path (as second positional arg or --ios PATH)")

    a_bin = disas.open_binary(android_path)
    b_bin = disas.open_binary(ios_path)

    if args.pattern:
        res = diff_symbols(a_bin, b_bin, args.pattern, min_delta=args.min_delta, all_sizes=args.all_sizes)
        print_symbol_diff(res)
        return 1 if (res["ios_only"] or res["android_only"] or res["size_changed"]) else 0

    res = diff_calls(a_bin, b_bin, args.calls)
    print_calls_diff(res, show_sequence=args.sequence)
    return 1 if (res["ios_only"] or res["android_only"] or res["android_seq"] != res["ios_seq"]) else 0


if __name__ == "__main__":
    sys.exit(main())
