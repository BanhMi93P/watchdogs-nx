#!/usr/bin/env python3
"""Generate Switch-specialized shader variant predictions for Watch Dogs (Wave 9).

Combines:
  1. All runtime variant misses from `output/watchdogs-nx/log/deko3d.log`,
     remapped to current shader hashes via `wave8_glsl_opt_hashes.json`.
  2. All draw states from PC capture `app/out/pc/captures/frame_01_0342s/index.txt`.
  3. All pipelines from `app/out/pc/pipeline_list.bin` upgraded with Switch
     specialization constants (Early-Z 909, 924, 926, 928, 932, 977, 1377/1378,
     1403, 1406, 1408) + Wave 9 `1410=0` A/B 450 off-halves.
"""
import argparse
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
Z = '0' * 16


def depth_writes(dc: int, srm: int | None = None) -> bool:
    if dc & 4:
        return True
    if not (dc & 1):
        return False
    ops = ((dc >> 11) & 0x1FF) != 0 or ((dc & 0x80) != 0 and ((dc >> 23) & 0x1FF) != 0)
    if srm is not None and not ((srm >> 16) & 0xFF):
        return False
    return ops


def format_line(vs_h: str, ps_h: str, spec: dict[int, int]) -> str:
    parts = [f'vs {vs_h} ps {ps_h}']
    for k in sorted(spec):
        parts.append(f'{k}={spec[k] & 0xFFFFFFFF}')
    return ' '.join(parts)


def add_variant(lines: list[str], seen: set[str], vs_h: str, ps_h: str, spec: dict[int, int], add_off: bool = True) -> None:
    on_spec = {k: v for k, v in spec.items() if k != 1410}
    l_on = format_line(vs_h, ps_h, on_spec)
    if l_on not in seen:
        seen.add(l_on)
        lines.append(l_on)
    if add_off:
        off_spec = dict(on_spec)
        off_spec[1410] = 0
        l_off = format_line(vs_h, ps_h, off_spec)
        if l_off not in seen:
            seen.add(l_off)
            lines.append(l_off)


def load_deko3d_misses(log_path: str, hash_map_path: str, lines: list[str], seen: set[str]) -> tuple[int, int]:
    if not os.path.isfile(log_path) or not os.path.isfile(hash_map_path):
        return 0, 0
    hmap = json.load(open(hash_map_path, encoding='utf-8'))
    pat = re.compile(r'run-time variant \(stage (\d+), \d+ bytes, base (\d+) bytes ([0-9a-f]{16})\):\s*(.*)$')
    matched = total = 0
    for raw in open(log_path, encoding='utf-8', errors='replace'):
        m = pat.search(raw)
        if not m:
            continue
        total += 1
        stage, base_sz, base_h, defs = int(m.group(1)), m.group(2), m.group(3), m.group(4).strip()
        fn = hmap.get(f'{base_sz}:{base_h}')
        if not fn:
            continue
        matched += 1
        sh_hash = fn[3:-5]
        vs_h = sh_hash if stage == 0 else Z
        ps_h = sh_hash if stage == 4 else Z
        spec: dict[int, int] = {-2: 1}  # prevent stage_spec from mutating logged 905/906/914
        for tok in defs.split(';'):
            tok = tok.strip()
            if not tok:
                continue
            kp = tok.split()
            if len(kp) == 2 and kp[0].isdigit():
                cid = int(kp[0])
                val = int(kp[1].rstrip('uU')) & 0xFFFFFFFF
                spec[cid] = val
        add_variant(lines, seen, vs_h, ps_h, spec, add_off=True)
    return matched, total


def parse_capture(cap_path: str, lines: list[str], seen: set[str]) -> int:
    if not os.path.isfile(cap_path):
        return 0
    cur: dict | None = None
    count = 0

    def flush() -> None:
        nonlocal count
        if not cur:
            return
        vs_h, ps_h = cur['vs'], cur['ps']
        spec: dict[int, int] = {
            928: 1,
            932: 5 if cur.get('remap', 0.0) == 0.0 else 7,
            977: 1,
            1377: 1,
            1378: 1,
            1403: 1,
            1406: 1,
            1408: 1,
        }
        if not cur.get('per_inst', False):
            spec[904] = 1
        if cur.get('gs', False):
            spec[-2] = 1
        if ps_h != Z:
            spec[924] = 1
            cc = cur.get('cc', 0)
            spec[903] = ((cc & 7) + 1) if (cc & 8) else 8
            dc = cur.get('dc', 0)
            if not depth_writes(dc):
                spec[909] = 1
            # Fetch conversion + plain fetch bits from sampled slots
            plain = 0x80000000 if (cur.get('target_scale', 0) == 0 and cur.get('all_scale0', True)) else 0
            for slot, info in cur.get('slots', {}).items():
                w0, w3, w4, exp_val = info
                # Signs in w4/w0, gamma in w4 bits; capture prints raw hex words
                # Only assert plain bit safely when capture shows no exp and default linear/unsigned bits
                if exp_val == 0 and (w0 & 0x0F000000) == 0:
                    plain |= (1 << slot)
            if plain:
                spec[926] = plain
        add_variant(lines, seen, vs_h, ps_h, spec, add_off=True)
        count += 1

    re_draw = re.compile(r'^draw \d+: vs ([0-9A-F]{16}) ps ([0-9A-F]{16}) prim (\d+) count \d+ \S+ \d+ inst (\d+)')
    re_key = re.compile(r'key depth control ([0-9A-F]{8}) ')
    re_cc = re.compile(r'colour control ([0-9A-F]{8}) ')
    re_vp = re.compile(r'remap (\S+)')
    re_tgt = re.compile(r'targets \d+x\d+ guest \d+x\d+ scale code (\d+)')
    re_slot = re.compile(r'slot (\d+) \(ps\): fetch ([0-9A-F]{8}) ([0-9A-F]{8}) ([0-9A-F]{8}) ([0-9A-F]{8}) ([0-9A-F]{8}).*scale code (\d+) exp (-?\d+)')

    for raw in open(cap_path, encoding='utf-8', errors='replace'):
        s = raw.strip()
        m = re_draw.match(s)
        if m:
            flush()
            prim = int(m.group(3))
            cur = {
                'vs': m.group(1),
                'ps': m.group(2),
                'gs': prim in (8, 9),
                'per_inst': False,
                'slots': {},
                'all_scale0': True,
            }
            continue
        if cur is None:
            continue
        mk = re_key.search(s)
        if mk:
            cur['dc'] = int(mk.group(1), 16)
        mc = re_cc.search(s)
        if mc:
            cur['cc'] = int(mc.group(1), 16)
        mvp = re_vp.search(s)
        if mvp:
            try:
                cur['remap'] = float(mvp.group(1))
            except ValueError:
                pass
        mt = re_tgt.search(s)
        if mt:
            cur['target_scale'] = int(mt.group(1))
        ms = re_slot.search(s)
        if ms:
            slot = int(ms.group(1))
            if slot < 16:
                sc = int(ms.group(7))
                if sc != 0:
                    cur['all_scale0'] = False
                cur['slots'][slot] = (int(ms.group(2), 16), int(ms.group(5), 16), int(ms.group(6), 16), int(ms.group(8)))
    flush()
    return count


def load_pipeline_list(list_path: str, lines: list[str], seen: set[str]) -> int:
    if not os.path.isfile(list_path):
        return 0
    data = open(list_path, 'rb').read()
    magic, version, key_size, _ = struct.unpack_from('<4sIII', data, 0)
    if magic != b'RNPL' or key_size < 472:
        return 0
    at = 16
    added = 0
    while at + 4 <= len(data):
        (size,) = struct.unpack_from('<I', data, at)
        at += 4
        if at + size > len(data) or size < key_size:
            break
        rec = data[at:at + key_size]
        at += size
        vs, ps = struct.unpack_from('<QQ', rec, 0)
        dc, srm = struct.unpack_from('<II', rec, 76)
        per_inst, rect_list, point_sprite = struct.unpack_from('<III', rec, 96)
        mask = struct.unpack_from('<8I', rec, 108)
        values = struct.unpack_from('<8I', rec, 140)
        output_trim, alpha_func, reserved = struct.unpack_from('<III', rec, 176)
        fetch_types = struct.unpack_from('<4I', rec, 188)
        tess_kind = struct.unpack_from('<I', rec, 204)[0]
        vs_h, ps_h = f'{vs:016X}', f'{ps:016X}'
        spec: dict[int, int] = {
            932: 5,
            977: 1,
            1377: 1,
            1403: 1,
        }
        if tess_kind:
            spec[-1] = 1
            spec[904] = tess_kind
        else:
            spec[904] = 1
        if rect_list or point_sprite:
            spec[-2] = 1
        if not (reserved & 8):
            spec[929] = 0
        for k in range(4):
            if fetch_types[k]:
                spec[920 + k] = fetch_types[k]
        for w in range(8):
            for b in range(32):
                if (mask[w] >> b) & 1:
                    spec[1000 + w * 32 + b] = (values[w] >> b) & 1
        if ps:
            spec[924] = 1
            spec[928] = 1
            spec[1378] = 1
            spec[1406] = 1
            spec[1408] = 1
            if output_trim:
                spec[901] = output_trim
            if alpha_func:
                spec[903] = alpha_func
            if not depth_writes(dc, srm):
                spec[909] = 1
            add_variant(lines, seen, vs_h, ps_h, spec, add_off=True)
            if not alpha_func:
                for af in (8, 7):
                    g = dict(spec)
                    g[903] = af
                    add_variant(lines, seen, vs_h, ps_h, g, add_off=False)
        else:
            add_variant(lines, seen, vs_h, ps_h, spec, add_off=True)
        added += 1
    return added


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--log', default=r'G:\!Project\!port\Watch Dogs\output\watchdogs-nx\log\deko3d.log')
    ap.add_argument('--hash-map', default=os.path.join(ROOT, 'out', 'deko3d_shaders', 'wave8_glsl_opt_hashes.json'))
    ap.add_argument('--capture', default=os.path.join(ROOT, 'app', 'out', 'pc', 'captures', 'frame_01_0342s', 'index.txt'))
    ap.add_argument('--list', default=os.path.join(ROOT, 'app', 'out', 'pc', 'pipeline_list.bin'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'out', 'deko3d_shaders', 'watchdogs_switch_predicted.txt'))
    a = ap.parse_args()

    lines: list[str] = []
    seen: set[str] = set()
    m_log, t_log = load_deko3d_misses(a.log, a.hash_map, lines, seen)
    n_cap = parse_capture(a.capture, lines, seen)
    n_list = load_pipeline_list(a.list, lines, seen)

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8') as f:
        for line in lines:
            f.write(line + '\n')
    print(f'watchdogs_spec_predict: log={m_log}/{t_log}, capture_draws={n_cap}, list_records={n_list} -> {len(lines)} unique lines -> {a.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
