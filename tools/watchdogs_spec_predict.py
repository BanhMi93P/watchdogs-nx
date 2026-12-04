#!/usr/bin/env python3
"""Generate Switch-specialized shader variant predictions for Watch Dogs (Wave 10).

Combines:
  1. All runtime variant misses from `output/watchdogs-nx/log/deko3d.log`,
     remapped to current shader hashes via `wave9_glsl_opt_hashes.json`
     (with `wave8_glsl_opt_hashes.json` fallback).
  2. All draw states from PC capture `app/out/pc/captures/frame_01_0342s/index.txt`,
     decoding exact Switch PipelineKey + SasrtSpecWordsOf + BoundSpecWords
     specialization constants (including 901, 903, 904, 909, 920-923, 924-929,
     932=5, 934-936, 950-973, 977, 980-984, 990, 1000-1255, 1308-1355,
     1361-1378, 1389-1395, 1401-1408).
  3. All pipelines from `app/out/pc/pipeline_list.bin` upgraded with Switch
     specialization constants (`932=5`, `977=1`, `1377=1`, `1378=1`, `1403=1`,
     `1406=1`, `1408=1`, etc.).

Emits single shipped-configuration lines only (no `1410=0` A/B duplicates).
"""
import argparse
import json
import os
import re
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
Z = '0' * 16

# Xenos vertex format byte/dword widths matching vertex_format.cpp GetFormatInfo().
FMT_DWORDS = {
    6: 1, 7: 1, 16: 1, 17: 1, 25: 1, 26: 2, 31: 1, 32: 2,
    33: 1, 34: 2, 35: 4, 36: 1, 37: 2, 38: 4, 57: 3,
}


def depth_writes(dc: int, srm: int | None = None) -> bool:
    if dc & 4:
        return True
    if not (dc & 1):
        return False
    ops = ((dc >> 11) & 0x1FF) != 0 or ((dc & 0x80) != 0 and ((dc >> 23) & 0x1FF) != 0)
    if srm is not None and not ((srm >> 16) & 0xFF):
        return False
    return ops


def bound_decl_type(t: int) -> int:
    """Exact mirror of vertex_format.cpp BoundDeclType()."""
    if ((t >> 6) & 3) != 1:
        return t
    for i in range(4):
        shift = 10 + 3 * i
        if ((t >> shift) & 7) <= 3:
            t ^= 1 << shift
    return t


def format_line(vs_h: str, ps_h: str, spec: dict[int, int]) -> str:
    parts = [f'vs {vs_h} ps {ps_h}']
    for k in sorted(spec):
        if k < 0:
            continue
        parts.append(f'{k}={spec[k] & 0xFFFFFFFF}')
    if spec.get(-1):
        parts.append('-1=1')
    if spec.get(-2):
        parts.append('-2=1')
    return ' '.join(parts)


def add_variant(lines: list[str], seen: set[str], vs_h: str, ps_h: str, spec: dict[int, int]) -> None:
    clean = {k: v for k, v in spec.items() if k != 1410}
    line = format_line(vs_h, ps_h, clean)
    if line not in seen:
        seen.add(line)
        lines.append(line)


def load_deko3d_misses(log_path: str, hash_map_paths: list[str], lines: list[str], seen: set[str]) -> tuple[int, int, list[tuple[str, str, dict[int, int]]]]:
    if not os.path.isfile(log_path):
        return 0, 0, []
    hmap: dict[str, str] = {}
    for hp in reversed(hash_map_paths):
        if os.path.isfile(hp):
            hmap.update(json.load(open(hp, encoding='utf-8')))
    if not hmap:
        return 0, 0, []
    pat = re.compile(r'run-time variant \(stage (\d+), \d+ bytes, base (\d+) bytes ([0-9a-f]{16})\):\s*(.*)$')
    matched = total = 0
    logged_items: list[tuple[str, str, dict[int, int]]] = []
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
        spec: dict[int, int] = {-2: 1}  # prevent stage_spec from mutating logged 905/906
        for tok in defs.split(';'):
            tok = tok.strip()
            if not tok:
                continue
            kp = tok.split()
            if len(kp) == 2 and kp[0].isdigit():
                cid = int(kp[0])
                val = int(kp[1].rstrip('uU')) & 0xFFFFFFFF
                spec[cid] = val
        add_variant(lines, seen, vs_h, ps_h, spec)
        logged_items.append((vs_h, ps_h, dict(spec)))
    return matched, total, logged_items


def parse_capture(cap_path: str, lines: list[str], seen: set[str]) -> tuple[int, dict[str, list[dict[int, int]]]]:
    if not os.path.isfile(cap_path):
        return 0, {}
    cur: dict | None = None
    count = 0
    vs_k9_bf9: dict[str, set[int]] = {}
    cap_specs_by_sh: dict[str, list[dict[int, int]]] = {}

    def flush() -> None:
        nonlocal count
        if not cur:
            return
        vs_h, ps_h = cur['vs'], cur['ps']
        spec: dict[int, int] = {
            932: 5,  # Switch deko3d native reversed-Z: screen_space=0, depth_remap=0
            977: 1,
            1377: 1,
            1378: 1,
            1403: 1,
            1406: 1,
            1408: 1,
        }
        key_bytes = cur.get('key_bytes')
        color_mask = cur.get('color_mask', 0xFFFF)
        dc = cur.get('dc', 0)
        srm = None
        alpha_func = 0
        reserved = 0
        tess_kind = 0
        if key_bytes and len(key_bytes) >= 212:
            dc, srm = struct.unpack_from('<II', key_bytes, 76)
            per_inst, rect_list, point_sprite = struct.unpack_from('<III', key_bytes, 96)
            mask = struct.unpack_from('<8I', key_bytes, 108)
            values = struct.unpack_from('<8I', key_bytes, 140)
            output_trim, alpha_func, reserved = struct.unpack_from('<III', key_bytes, 176)
            tess_kind = struct.unpack_from('<I', key_bytes, 204)[0]
            if per_inst:
                spec[-1] = 1
            if rect_list or point_sprite:
                spec[-2] = 1
            if output_trim:
                spec[901] = output_trim
            if not (reserved & 8):
                spec[929] = 0
            for w in range(8):
                mword = mask[w]
                if not mword:
                    continue
                vword = values[w]
                for b in range(32):
                    if (mword >> b) & 1:
                        spec[1000 + w * 32 + b] = (vword >> b) & 1
        else:
            if cur.get('gs', False):
                spec[-2] = 1
            spec[929] = 0

        spec[904] = tess_kind if tess_kind else 1

        # VS bound fetches decoded from vs inputs + declaration + vertex fetch words
        decls = cur.get('decls', {})
        stream_strides: dict[int, int] = {}
        for stream, els in decls.items():
            max_end = 0
            for off, dtype, _, _ in els:
                fmt = dtype & 0x3F
                dwords = FMT_DWORDS.get(fmt, 4)
                max_end = max(max_end, off + dwords * 4)
            if max_end > 0:
                stream_strides[stream] = (max_end + 3) // 4
        # Override stride from declaration elements index lookup
        decl_by_usage: dict[tuple[int, int], tuple[int, int, int]] = {}
        for stream, els in decls.items():
            for off, dtype, usage, uidx in els:
                decl_by_usage[(usage, uidx)] = (stream, off, dtype)

        vf_endian = cur.get('vf_endian', {})
        for k, (usage, uidx, flags) in enumerate(cur.get('vs_inputs', [])):
            if k >= 16 or not (flags & 4):
                continue
            hit = decl_by_usage.get((usage, uidx))
            if not hit:
                continue
            stream, off, dtype = hit
            if stream >= 16:
                continue
            fi = 95 - stream
            fi_off = fi - 64
            endian = vf_endian.get(fi, 2)
            stride_dw = stream_strides.get(stream, 0)
            off_dw = off // 4
            btype = bound_decl_type(dtype) & 0x3FFFFF
            ft_word = btype | (1 << 24) | ((endian & 3) << 22) | (1 << 30) | (fi_off << 25)
            ft_val = (ft_word + 1) & 0xFFFFFFFF
            if k < 4:
                spec[920 + k] = ft_val
            elif k < 9:
                spec[980 + k - 4] = ft_val
            else:
                spec[1380 + k] = ft_val
            if 0 <= off_dw < 256 and 0 <= stride_dw < 256:
                bf = 32 | fi_off | 64 | (off_dw << 8) | (stride_dw << 16) | 128 | ((endian & 3) << 24) | (1 << 27)
                spec[1361 + k] = bf
                if k == 9:
                    vs_k9_bf9.setdefault(vs_h, set()).add(bf)

        if ps_h != Z:
            spec[928] = 1
            if alpha_func:
                spec[903] = alpha_func
            else:
                cc = cur.get('cc', 0)
                spec[903] = ((cc & 7) + 1) if (cc & 8) else 8
            if not depth_writes(dc, srm):
                spec[909] = 1
            if (reserved >> 4) & 0xF:
                spec[924] = (reserved >> 4) & 0xF
            if reserved >> 8:
                spec[925] = reserved >> 8

            # 990 (clamp7e3) from target colour_info_word
            c7e3 = 0
            for idx, ci in cur.get('targets_ci', {}).items():
                if idx < 4 and ((color_mask >> (4 * idx)) & 0xF) != 0:
                    efmt = (ci >> 16) & 0xF
                    ebias = (ci >> 20) & 0x3F
                    if efmt in (3, 12) and ebias == 0:
                        c7e3 |= (1 << idx)
            if c7e3:
                spec[990] = c7e3

            # PS texture slots: 926, 934-936, 950-973, 1308-1347, 1350-1355, 1401-1405
            plain = 0
            all_scale0 = (cur.get('target_scale', 0) == 0)
            any_3d = False
            stacked_mask = linear_mask = wrap_mask = 0
            scales = [0] * 6
            step2d = step3d = 0
            any_ps_tex = False
            for r, info in cur.get('ps_slots', {}).items():
                any_ps_tex = True
                f0, f4, w0, w1, w2, dim = info
                words_or = w0 | w1 | w2
                active_w = (w0, w1, w2)[dim] if dim < 3 else w0
                # Check plain: no gamma/biased signs in active_w, no exp_adjust in any dimension
                if ((active_w & 0x000FE000) | (words_or & 0x03F00000)) == 0:
                    plain |= (1 << r)
                if (words_or & 0x1C000000) != 0:
                    all_scale0 = False

                gamma = (active_w >> 16) & 15
                biased = (active_w >> 13) & 7
                exp2d = (w0 >> 20) & 63
                exp3d = (w1 >> 20) & 63
                expcube = (w2 >> 20) & 63
                field = 0x8000 | gamma | (biased << 4) | (exp2d << 7)
                if r < 8:
                    spec[950 + r] = field
                    spec[958 + r] = 0x80 | exp3d
                    spec[966 + r] = 0x80 | expcube
                elif r < 16:
                    spec[1300 + r] = field
                    spec[1316 + r] = 0x80 | exp3d
                    spec[1332 + r] = 0x80 | expcube

                if w1 != 1:
                    any_3d = True
                    # deko3d draws 3D volume textures as stacked 2D arrays
                    stacked_mask |= (1 << r)
                    if (f4 & 3) != 0:
                        linear_mask |= (1 << r)
                    if ((f0 >> 16) & 7) == 0:
                        wrap_mask |= (1 << r)

                if r < 16:
                    for d, wd in enumerate((w0, w1, w2)):
                        code = (wd >> 26) & 7
                        if code in (0, 3, 4, 5, 6):
                            scales[2 * d + (r // 8)] |= (8 | code) << (4 * (r & 7))
                    if dim == 0 and ((w0 >> 26) & 7) == 0:
                        step2d |= (1 << r)
                    if dim == 1 and ((w1 >> 26) & 7) == 0:
                        step3d |= (1 << r)

            if any_ps_tex:
                if all_scale0:
                    plain |= 0x80000000
                if plain:
                    spec[926] = plain
                if any_3d:
                    spec[934] = 0x80000000 | stacked_mask
                    spec[935] = 0x80000000 | linear_mask
                    spec[936] = 0x80000000 | wrap_mask
                for i, sv in enumerate(scales):
                    if sv:
                        spec[1350 + i] = sv
                if step2d:
                    spec[1401] = step2d
                if step3d:
                    spec[1402] = step3d
                spec[1404] = 1
                spec[1405] = 1

        add_variant(lines, seen, vs_h, ps_h, spec)
        cap_specs_by_sh.setdefault(vs_h, []).append(dict(spec))
        if ps_h != Z:
            cap_specs_by_sh.setdefault(ps_h, []).append(dict(spec))
        count += 1

    re_draw = re.compile(r'^draw \d+: vs ([0-9A-F]{16}) ps ([0-9A-F]{16}) prim (\d+) ')
    re_tgt_ci = re.compile(r'^\s+target (\d+): .*colour info ([0-9A-F]{8}) ')
    re_tgt = re.compile(r'^\s+targets \d+x\d+ guest \d+x\d+ scale code (\d+)')
    re_key = re.compile(r'^\s+key depth control ([0-9A-F]{8}) .*colour mask ([0-9A-F]{8}) a2c \d+ \| bytes ([0-9A-F]+)')
    re_cc = re.compile(r'^\s+colour control ([0-9A-F]{8}) ')
    re_slot = re.compile(
        r'^\s+slot (\d+) \(ps[^)]*\): fetch ([0-9A-F]{8}) [0-9A-F]{8} [0-9A-F]{8} [0-9A-F]{8} ([0-9A-F]{8}) [0-9A-F]{8} '
        r'header [0-9A-F]{8} words ([0-9A-F]{8}) ([0-9A-F]{8}) ([0-9A-F]{8}) sampler word [0-9A-F]{8} -> dim (\d+) '
    )
    re_vsin = re.compile(r'^\s+vs inputs \(\d+\):\s*(.*)$')
    re_decl = re.compile(r'^\s+declaration [0-9A-F]{8} \(known\)\s*(.*)$')
    re_vfetch = re.compile(r'^\s+vertex fetch (\d+) words ([0-9A-F]{8}) ([0-9A-F]{8}):')

    for raw in open(cap_path, encoding='utf-8', errors='replace'):
        m = re_draw.match(raw)
        if m:
            flush()
            prim = int(m.group(3))
            cur = {
                'vs': m.group(1),
                'ps': m.group(2),
                'gs': prim in (8, 9),
                'targets_ci': {},
                'ps_slots': {},
                'vs_inputs': [],
                'decls': {},
                'vf_endian': {},
            }
            continue
        if cur is None:
            continue
        mtc = re_tgt_ci.match(raw)
        if mtc:
            cur['targets_ci'][int(mtc.group(1))] = int(mtc.group(2), 16)
            continue
        mt = re_tgt.match(raw)
        if mt:
            cur['target_scale'] = int(mt.group(1))
            continue
        mk = re_key.match(raw)
        if mk:
            cur['dc'] = int(mk.group(1), 16)
            cur['color_mask'] = int(mk.group(2), 16)
            cur['key_bytes'] = bytes.fromhex(mk.group(3))
            continue
        mc = re_cc.match(raw)
        if mc:
            cur['cc'] = int(mc.group(1), 16)
            continue
        ms = re_slot.match(raw)
        if ms:
            slot = int(ms.group(1))
            if slot < 16:
                cur['ps_slots'][slot] = (
                    int(ms.group(2), 16),
                    int(ms.group(3), 16),
                    int(ms.group(4), 16),
                    int(ms.group(5), 16),
                    int(ms.group(6), 16),
                    int(ms.group(7)),
                )
            continue
        mv = re_vsin.match(raw)
        if mv:
            for tok in mv.group(1).split():
                # usage.idx@fN/fmtN/flN/strideN/offN
                m_in = re.match(r'(\d+)\.(\d+)@f\d+/fmt\d+/fl(\d+)/', tok)
                if m_in:
                    cur['vs_inputs'].append((int(m_in.group(1)), int(m_in.group(2)), int(m_in.group(3))))
            continue
        md = re_decl.match(raw)
        if md:
            for tok in md.group(1).split():
                # s0+0:1A235A:0.0
                m_el = re.match(r's(\d+)\+(\d+):([0-9A-F]+):(\d+)\.(\d+)', tok)
                if m_el:
                    st = int(m_el.group(1))
                    cur['decls'].setdefault(st, []).append((
                        int(m_el.group(2)),
                        int(m_el.group(3), 16),
                        int(m_el.group(4)),
                        int(m_el.group(5)),
                    ))
            continue
        mf = re_vfetch.match(raw)
        if mf:
            cur['vf_endian'][int(mf.group(1))] = int(mf.group(3), 16) & 3
            continue
    flush()
    return count, cap_specs_by_sh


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
            1378: 1,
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
            mword = mask[w]
            if not mword:
                continue
            vword = values[w]
            for b in range(32):
                if (mword >> b) & 1:
                    spec[1000 + w * 32 + b] = (vword >> b) & 1
        if ps:
            spec[928] = 1
            spec[1406] = 1
            spec[1408] = 1
            if (reserved >> 4) & 0xF:
                spec[924] = (reserved >> 4) & 0xF
            if reserved >> 8:
                spec[925] = reserved >> 8
            if output_trim:
                spec[901] = output_trim
            if alpha_func:
                spec[903] = alpha_func
            if not depth_writes(dc, srm):
                spec[909] = 1
            add_variant(lines, seen, vs_h, ps_h, spec)
            if not alpha_func:
                for af in (8, 7):
                    g = dict(spec)
                    g[903] = af
                    add_variant(lines, seen, vs_h, ps_h, g)
        else:
            add_variant(lines, seen, vs_h, ps_h, spec)
        added += 1
    return added


def main() -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument('--log', default=r'G:\!Project\!port\Watch Dogs\output\watchdogs-nx\log\deko3d.log')
    ap.add_argument('--hash-maps', nargs='+', default=[
        os.path.join(ROOT, 'out', 'deko3d_shaders', 'wave10_glsl_opt_hashes.json'),
        os.path.join(ROOT, 'out', 'deko3d_shaders', 'wave9_glsl_opt_hashes.json'),
        os.path.join(ROOT, 'out', 'deko3d_shaders', 'wave8_glsl_opt_hashes.json'),
    ])
    ap.add_argument('--capture', default=os.path.join(ROOT, 'app', 'out', 'pc', 'captures', 'frame_01_0342s', 'index.txt'))
    ap.add_argument('--list', default=os.path.join(ROOT, 'app', 'out', 'pc', 'pipeline_list.bin'))
    ap.add_argument('--out', default=os.path.join(ROOT, 'out', 'deko3d_shaders', 'watchdogs_switch_predicted.txt'))
    a = ap.parse_args()

    lines: list[str] = []
    seen: set[str] = set()
    m_log, t_log, logged_items = load_deko3d_misses(a.log, a.hash_maps, lines, seen)
    n_cap, cap_specs_by_sh = parse_capture(a.capture, lines, seen)

    # For any logged VS miss that specialized fetch 9 (1389) before k=9 had g_ssasrBF9 (1370),
    # also emit a sibling line with 1370 inferred from the capture's matching VS draws.
    k9_added = 0
    for vs_h, ps_h, spec in logged_items:
        if vs_h != Z and 1389 in spec and 1370 not in spec:
            for csp in cap_specs_by_sh.get(vs_h, []):
                if 1370 in csp and csp.get(1389) == spec.get(1389):
                    s2 = dict(spec)
                    s2[1370] = csp[1370]
                    add_variant(lines, seen, vs_h, ps_h, s2)
                    k9_added += 1

    # Emit PS 924/925/927 base fallback and VS generic fallback variants to eliminate blocking render-thread waits.
    glsl_dir = os.path.join(ROOT, 'out', 'deko3d_shaders', 'glsl_opt')
    fallback_added = 0
    vs_seen: set[str] = set()
    ps_fallbacks: set[tuple[str, tuple[tuple[int, int], ...]]] = set()
    for vs_h, ps_h, spec in logged_items:
        if vs_h != Z and os.path.isfile(os.path.join(glsl_dir, f'vs_{vs_h}.glsl')):
            vs_seen.add(vs_h)
        if ps_h != Z and (924 in spec or 925 in spec) and os.path.isfile(os.path.join(glsl_dir, f'ps_{ps_h}.glsl')):
            base = tuple(sorted((k, spec[k]) for k in (924, 925, 927) if k in spec))
            ps_fallbacks.add((ps_h, base))
    for sh_h, specs in cap_specs_by_sh.items():
        if sh_h == Z:
            continue
        if os.path.isfile(os.path.join(glsl_dir, f'vs_{sh_h}.glsl')):
            vs_seen.add(sh_h)
        if os.path.isfile(os.path.join(glsl_dir, f'ps_{sh_h}.glsl')):
            for sp in specs:
                if 924 in sp or 925 in sp:
                    base = tuple(sorted((k, sp[k]) for k in (924, 925, 927) if k in sp))
                    ps_fallbacks.add((sh_h, base))
    for vs_h in sorted(vs_seen):
        add_variant(lines, seen, vs_h, Z, {904: 1, 929: 0, 932: 5, 1403: 1, -2: 1})
        add_variant(lines, seen, vs_h, Z, {904: 1, 929: 0, -2: 1})
        fallback_added += 2
    for ps_h, base in sorted(ps_fallbacks):
        d = dict(base)
        d[-2] = 1
        add_variant(lines, seen, Z, ps_h, d)
        fallback_added += 1

    n_list = load_pipeline_list(a.list, lines, seen)

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        for line in lines:
            f.write(line + '\n')
    print(f'watchdogs_spec_predict: log={m_log}/{t_log}, k9_siblings={k9_added}, '
          f'fallbacks={fallback_added}, capture_draws={n_cap}, list_records={n_list} -> {len(lines)} unique lines -> {a.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
