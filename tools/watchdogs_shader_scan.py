#!/usr/bin/env python3
"""Scan all Watch Dogs Xbox 360 assets (Disc 1, Disc 2, TU1 image, and 5 DLC STFS packages)
for Xbox 360 shader containers (0x102A0E/10/11xx) and dump unique {vs,ps}_<xxh3_64>.bin
into out/renut_shader_dump without unpacking multi-GB archives to disk.
"""
import argparse
import os
import re
import struct
import sys
import zlib

import xxhash

SCRIPT_DIR = os.path.dirname(os.path.abspath(__file__))
REPO_ROOT = os.path.dirname(SCRIPT_DIR)
sys.path.insert(0, SCRIPT_DIR)

from renut_shader_dump import find_shader_headers
from stfs_extract import Stfs

CHUNK_SIZE = 16 * 1024 * 1024  # 16 MB
OVERLAP = 1024 * 1024          # 1 MB (max container < 64KB + 1MB)
SHADER_MAGIC = re.compile(rb"\x10\x2a[\x0e\x10\x11]", re.S)


def inspect_fat3(fat_path):
    """Inspect Disrupt FAT3 ('3TAF') header for entry count and structure."""
    if not os.path.isfile(fat_path):
        return None
    with open(fat_path, "rb") as f:
        hdr = f.read(32)
    if len(hdr) < 16 or hdr[:4] != b"3TAF":
        return None
    ver, flags, unk, count = struct.unpack("<4I", hdr[:16])
    return {"ver": ver, "flags": flags, "unk": unk, "count": count, "size": os.path.getsize(fat_path)}


def extract_from_buffer(buf, out_dir, seen_names, stats, max_start=None):
    """Validate and dump shader containers in buf up to max_start offset."""
    limit = len(buf) if max_start is None else max_start
    for h in find_shader_headers(buf, aligned=False):
        if h >= limit:
            continue
        virt, phys = struct.unpack_from(">II", buf, h + 4)
        blob = buf[h : h + virt + phys]
        if len(blob) != virt + phys:
            continue
        kind = "vs" if (struct.unpack_from(">I", buf, h)[0] & 1) else "ps"
        name = f"{kind}_{xxhash.xxh3_64_hexdigest(blob)}.bin"
        if name not in seen_names:
            seen_names.add(name)
            dst = os.path.join(out_dir, name)
            if not os.path.exists(dst):
                with open(dst, "wb") as wf:
                    wf.write(blob)
            stats["new_" + kind] += 1
        stats["hits_" + kind] += 1


def scan_stream(read_fn, total_size, out_dir, seen_names):
    """Stream any seekless sequential reader in 16 MB chunks with 1 MB overlap."""
    stats = {"hits_vs": 0, "hits_ps": 0, "new_vs": 0, "new_ps": 0}
    buf = bytearray()
    while True:
        chunk = read_fn(CHUNK_SIZE)
        if not chunk:
            if buf:
                extract_from_buffer(bytes(buf), out_dir, seen_names, stats, max_start=len(buf))
            break
        buf.extend(chunk)
        if len(buf) > OVERLAP:
            safe_limit = len(buf) - OVERLAP
            extract_from_buffer(bytes(buf), out_dir, seen_names, stats, max_start=safe_limit)
            del buf[:safe_limit]
    return stats


def scan_file(path, out_dir, seen_names):
    sz = os.path.getsize(path)
    with open(path, "rb") as f:
        return scan_stream(f.read, sz, out_dir, seen_names)


def scan_stfs_entry(stfs_obj, entry, out_dir, seen_names):
    """Stream an STFS file entry in 4096-byte blocks without loading whole file into RAM."""
    remaining = entry["size"]
    blk = entry["start"]
    consec = entry["consecutive"]
    pos_in_blk = 0
    cur_blk_data = b""

    def read_fn(n):
        nonlocal remaining, blk, pos_in_blk, cur_blk_data
        if remaining <= 0:
            return b""
        out = bytearray()
        want = min(n, remaining)
        while len(out) < want and remaining > 0:
            if pos_in_blk >= len(cur_blk_data):
                cur_blk_data = stfs_obj.read_block(blk)
                pos_in_blk = 0
                blk = (blk + 1) if consec else stfs_obj.next_block(blk)
            take = min(want - len(out), len(cur_blk_data) - pos_in_blk, remaining)
            out.extend(cur_blk_data[pos_in_blk : pos_in_blk + take])
            pos_in_blk += take
            remaining -= take
        return bytes(out)

    return scan_stream(read_fn, entry["size"], out_dir, seen_names)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--work-dir", default=os.path.dirname(REPO_ROOT))
    ap.add_argument("--out", default=os.path.join(REPO_ROOT, "out", "renut_shader_dump"))
    args = ap.parse_args()

    os.makedirs(args.out, exist_ok=True)
    seen = set(n for n in os.listdir(args.out) if n.endswith(".bin"))

    # Inspect FAT3 metadata
    for rel in [
        r"disc1\installation2\shadersobj.fat",
        r"disc1\installation2\common.fat",
        r"disc1\installation1\worlds\windy_city\windy_city.fat",
    ]:
        fp = os.path.join(args.work_dir, rel)
        info = inspect_fat3(fp)
        print(f"FAT3 {rel}: {info}")

    # Scan disc1 & disc2 files (skip huge .bik / sound .dat unless needed, or scan all non-bik)
    scan_targets = [
        r"disc1\installation2\shadersobj.dat",
        r"disc1\installation2\common.dat",
        r"disc1\installation1\worlds\windy_city\windy_city.dat",
        r"disc1\installation1\worlds\windy_city\windy_city.dup",
        r"disc1\media\simplescene.xzp",
        r"disc1\UplayBrowser.dat",
        r"disc1\UplayMedia.dat",
        r"disc2\media\simplescene.xzp",
        r"disc2\UplayBrowser.dat",
        r"disc2\UplayMedia.dat",
    ]
    for rel in scan_targets:
        p = os.path.join(args.work_dir, rel)
        if not os.path.isfile(p):
            continue
        st = scan_file(p, args.out, seen)
        print(f"{rel:55s}: hits(vs={st['hits_vs']}, ps={st['hits_ps']}) new(vs={st['new_vs']}, ps={st['new_ps']})")

    # Scan DLC STFS packages directly
    dlc_root = os.path.join(args.work_dir, "dlc")
    if os.path.isdir(dlc_root):
        for fn in sorted(os.listdir(dlc_root)):
            p = os.path.join(dlc_root, fn)
            if not os.path.isfile(p):
                continue
            s = Stfs(p)
            for e in s.entries():
                if not e["dir"] and e["size"] > 0x24 and e["name"].lower().endswith((".dat", ".dup")):
                    st = scan_stfs_entry(s, e, args.out, seen)
                    print(
                        f"DLC/{fn[:12]}/{e['name']:32s}: hits(vs={st['hits_vs']}, ps={st['hits_ps']}) new(vs={st['new_vs']}, ps={st['new_ps']})"
                    )
            s.f.close()

    vs_total = sum(1 for n in seen if n.startswith("vs_"))
    ps_total = sum(1 for n in seen if n.startswith("ps_"))
    print(f"TOTAL unique shaders in {args.out}: {len(seen)} (VS={vs_total}, PS={ps_total})")


if __name__ == "__main__":
    sys.exit(main())
