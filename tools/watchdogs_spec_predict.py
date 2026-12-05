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


def load_deko3d_misses(log_path: str, hash_map_paths: list[str], glsl_dir: str, lines: list[str], seen: set[str]) -> tuple[int, int, list[tuple[str, str, dict[int, int]]]]:
    if not os.path.isfile(log_path):
        return 0, 0, []
    hmap: dict[str, str] = {}
    for hp in reversed(hash_map_paths):
        if os.path.isfile(hp):
            hmap.update(json.load(open(hp, encoding='utf-8')))
    # Wave 12: match base GLSL directly by file size + FNV-1a against glsl_opt/ so 100% of current-build misses match.
    by_size: dict[int, list[str]] = {}
    if os.path.isdir(glsl_dir):
        for fn in os.listdir(glsl_dir):
            if fn.endswith('.glsl') and (fn.startswith('vs_') or fn.startswith('ps_')):
                by_size.setdefault(os.path.getsize(os.path.join(glsl_dir, fn)), []).append(fn)
    fnv_cache: dict[str, int] = {}
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import deko3d_variant_cache as dvc

    def match_base(base_sz_str: str, base_h_hex: str) -> str | None:
        bsz = int(base_sz_str)
        want = int(base_h_hex, 16)
        for cand in by_size.get(bsz, ()):
            if cand not in fnv_cache:
                fnv_cache[cand] = dvc.fnv1a64(open(os.path.join(glsl_dir, cand), 'rb').read())
            if fnv_cache[cand] == want:
                return cand
        return hmap.get(f'{base_sz_str}:{base_h_hex}')

    pat = re.compile(r'run-time variant \(stage (\d+), \d+ bytes, base (\d+) bytes ([0-9a-f]{16})\):\s*(.*)$')
    matched = total = 0
    logged_items: list[tuple[str, str, dict[int, int]]] = []
    for raw in open(log_path, encoding='utf-8', errors='replace'):
        m = pat.search(raw)
        if not m:
            continue
        total += 1
        stage, base_sz, base_h, defs = int(m.group(1)), m.group(2), m.group(3), m.group(4).strip()
        fn = match_base(base_sz, base_h)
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
                if cid == 926:
                    val &= 0x8000FFFF if stage == 4 else (0xFFFF0000 if stage == 0 else 0xFFFFFFFF)
                    if val == 0:
                        continue
                spec[cid] = val
        add_variant(lines, seen, vs_h, ps_h, spec)
        # Wave 12: for logged PS full-spec misses, also emit sibling with 909 toggled (Z-prepass vs depth-write).
        if stage == 4 and 926 in spec:
            sib = dict(spec)
            if 909 in sib:
                del sib[909]
            else:
                sib[909] = 1
            add_variant(lines, seen, vs_h, ps_h, sib)
            if spec.get(901) == 61440 and 924 in spec:
                s_no924 = {k: v for k, v in spec.items() if k != 924}
                add_variant(lines, seen, vs_h, ps_h, s_no924)
                s_no924_909 = dict(s_no924)
                if 909 in s_no924_909:
                    del s_no924_909[909]
                else:
                    s_no924_909[909] = 1
                add_variant(lines, seen, vs_h, ps_h, s_no924_909)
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
                spec[927] = 1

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
                    # Wave 12: exact mirror of draw.cpp SsasrTexelStepWords (L9945): both 2D (w0) and 3D (w1)
                    # check TexelStepKnown independently of dim (null 2D slot 0 and null 3D slot 1 are 1x1 scale 0).
                    if ((w0 >> 26) & 7) == 0:
                        step2d |= (1 << r)
                    if ((w1 >> 26) & 7) == 0:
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
        # Wave 12: emit 909/924 siblings for capture PS draws with plain/conv specs (Z-prepass vs depth-write G-buffer,
        # stencil-writing vs non-writing deferred lights) and 905=0 depth-only VS sibling for capture VS layouts.
        if ps_h != Z and 926 in spec:
            sib909 = dict(spec)
            if 909 in sib909:
                del sib909[909]
            else:
                sib909[909] = 1
            add_variant(lines, seen, vs_h, ps_h, sib909)
            if spec.get(901) in (61440, 65280):
                for g924 in (0, 1):
                    for d909 in (False, True):
                        sg = {k: v for k, v in spec.items() if k not in (909, 924)}
                        if g924:
                            sg[924] = g924
                        if d909:
                            sg[909] = 1
                        add_variant(lines, seen, vs_h, ps_h, sg)
        if vs_h != Z and ps_h != Z and (920 in spec or 1361 in spec):
            vs_only = {k: v for k, v in spec.items()
                       if k in (904, 929, 932, 1377, 1403) or (920 <= k <= 923) or (980 <= k <= 984)
                       or (1361 <= k <= 1376) or (1389 <= k <= 1395)}
            add_variant(lines, seen, vs_h, Z, vs_only)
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
                spec[927] = 1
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


def emit_family_ps_specs(glsl_dir: str, list_path: str, lines: list[str], seen: set[str]) -> int:
    """Wave 12: emit family-inferred full plain/conv specs (with exact 926, 950..973, 1350..1354, 1401, 1402, 1404..1408,
    and both 909=1 and no-909) for hot outdoor Watch Dogs shaders absent from the single indoor PC capture."""
    sys.path.insert(0, os.path.join(ROOT, 'tools'))
    import deko3d_variant_cache as dvc

    def make_ps_spec(slot_convs: list[int], trim: int, clamp990: int = 0, g924: int = 0,
                     early_z: bool = True, exp_cube_slots: tuple[int, ...] = ()) -> dict[int, int]:
        n = len(slot_convs)
        plain = 0x80000000
        scales = [0] * 6
        step = (1 << n) - 1
        sp: dict[int, int] = {
            901: trim,
            903: 8,
            928: 1,
            977: 1,
            1378: 1,
            1401: step,
            1402: step,
            1403: 1,
            1404: 1,
            1405: 1,
            1406: 1,
            1408: 1,
            -2: 1,
        }
        if early_z:
            sp[909] = 1
        if clamp990:
            sp[990] = clamp990
        if g924:
            sp[924] = g924
        for r, cv in enumerate(slot_convs):
            if cv == 32768:
                plain |= (1 << r)
            if r < 8:
                sp[950 + r] = cv
                sp[958 + r] = 128
                sp[966 + r] = 128
            else:
                sp[1300 + r] = cv
                sp[1316 + r] = 128
                sp[1332 + r] = 128
            for d in range(3):
                scales[2 * d + (r // 8)] |= 8 << (4 * (r & 7))
        for ec in exp_cube_slots:
            sp[966 + ec] = 128
        sp[926] = plain
        for i, sv in enumerate(scales):
            if sv:
                sp[1350 + i] = sv
        return sp

    # Discover all 901=65416 deferred light PS from pipeline_list.bin + known hot outdoor PS from Switch logs.
    light_ps: set[str] = {
        '540A9949E17BEBB2', 'F243F1F26A069708', '94C6B784FF05279A', 'F746D2DA1CF61DF1',
        'DC74FF1EB20C49A8', '58E0DFB1F4A9C4B7', '5CA448124B1231DB', '0308F5C47A7E381E',
        '17A37216E5E145F1', '1A811DF8ECF67675', '3D8070982797DA8A', '967BCDD27A8EAF07',
        'A35D210CE7B15FC9',
    }
    if os.path.isfile(list_path):
        data = open(list_path, 'rb').read()
        magic, _, key_size, _ = struct.unpack_from('<4sIII', data, 0)
        if magic == b'RNPL' and key_size >= 472:
            at = 16
            while at + 4 <= len(data):
                (size,) = struct.unpack_from('<I', data, at)
                at += 4
                if at + size > len(data) or size < key_size:
                    break
                vs, ps = struct.unpack_from('<QQ', data, at)
                output_trim = struct.unpack_from('<I', data, at + 176)[0]
                at += size
                if ps and output_trim == 65416:
                    light_ps.add(f'{ps:016X}')

    added = 0
    # 1. All 901=65416 deferred lighting shaders (3-slot, 4-slot, 5-slot)
    for psh in sorted(light_ps):
        p = os.path.join(glsl_dir, f'ps_{psh}.glsl')
        if not os.path.isfile(p):
            continue
        cids = {c for c, _ in dvc.spec_defaults(open(p, 'rb').read().decode('utf-8'))}
        slots = [c - 950 for c in sorted(cids) if 950 <= c <= 957]
        layouts: list[list[int]] = []
        if slots == [0, 1, 2]:
            layouts = [[32768, 32768, 32768], [32768, 32775, 32880]]
        elif slots == [0, 1, 2, 3]:
            layouts = [[32768, 32775, 32880, 32768]]
        elif slots == [0, 1, 2, 3, 4]:
            layouts = [
                [32768, 32768, 32775, 32880, 32768],  # depth + shadow + G-buffer (DC74FF1E)
                [32768, 32775, 32775, 32880, 32768],  # depth + sRGB cookie + G-buffer (90A565BE)
            ]
        for lay in layouts:
            for trim in (65416, 65528):
                for ez in (True, False):
                    add_variant(lines, seen, Z, psh, make_ps_spec(lay, trim, clamp990=3, early_z=ez))
                    added += 1

    # 2. Sky / Ambient / Sun / Volume 7-slot & 8-slot (901=65280, 990=3)
    sky8_ps = ('3926F6F4F2FAB586', '9CFBA9278133EC58', '4831D2E43398F8EB', 'EE10B112A3F905AD', 'C4AC8596870CF5CC')
    for psh in sky8_ps:
        if os.path.isfile(os.path.join(glsl_dir, f'ps_{psh}.glsl')):
            lay = [32768, 32768, 32775, 32775, 33408, 32775, 32880, 32768]
            for ez in (True, False):
                add_variant(lines, seen, Z, psh, make_ps_spec(lay, 65280, clamp990=3, early_z=ez, exp_cube_slots=(2, 3)))
                added += 1

    sky7_ps = ('884A3FF1E12313DA', 'C93F38978B699C33', '8B11A9672D005B65', 'C992BF9A31C916A6', '40F2DAEB7772493E')
    for psh in sky7_ps:
        if os.path.isfile(os.path.join(glsl_dir, f'ps_{psh}.glsl')):
            for lay in (
                [32768, 32768, 32775, 33408, 32775, 32880, 32768],
                [32768, 32768, 32775, 32768, 32775, 32880, 32768],
            ):
                for ez in (True, False):
                    add_variant(lines, seen, Z, psh, make_ps_spec(lay, 65280, clamp990=3, early_z=ez, exp_cube_slots=(2,)))
                    added += 1

    vol7_ps = ('34DBD4F82526567D', '78D6AFC4AE1BA3C4', '22D52D87FF659B42')
    for psh in vol7_ps:
        if os.path.isfile(os.path.join(glsl_dir, f'ps_{psh}.glsl')):
            lay = [32775, 32775, 33408, 32768, 32775, 32880, 32768]
            for c990 in (0, 3):
                for ez in (True, False):
                    add_variant(lines, seen, Z, psh, make_ps_spec(lay, 65280, clamp990=c990, early_z=ez))
                    added += 1

    # 3. Hot outdoor G-buffer opaque shaders (901=61440, 924=0/1, 909=0/1)
    gbuf_families: dict[tuple[int, ...], list[list[int]]] = {
        (0,): [[32775], [32768]],
        (0, 1): [[32775, 32880], [32775, 32768], [32775, 32775]],
        (0, 1, 2): [[32775, 32880, 32768], [32775, 32880, 32775], [32775, 32775, 32768], [32768, 32880, 32768]],
        (0, 1, 2, 3): [[32775, 32775, 32880, 32768], [32775, 32880, 32768, 32768], [32775, 32880, 32775, 32768]],
    }
    hot_gbuf_ps = (
        'EEB8239BED9E1293', '9411E8C6E6106874', '6196772965044A6D', '6E2E0F3E10D58C83',
        'E1334BBCC8AAA659', 'B7AC5BC2BFDF397C', 'F52D79E12CE46FC3', '04EE1846AD6865FB',
        '3EDD2235BF0FE10D', 'FDF9D9FC8A85EDF4', 'CED1AB2D2CBBC0A8', 'CC36D822CFC0794A',
        'FE95E3F66218DAC6', 'F123ACBD9A810655', '731C4EE3A1247444', '026095ADFFF23533',
        '411FA5825F2E103B',
    )
    for psh in hot_gbuf_ps:
        p = os.path.join(glsl_dir, f'ps_{psh}.glsl')
        if not os.path.isfile(p):
            continue
        cids = {c for c, _ in dvc.spec_defaults(open(p, 'rb').read().decode('utf-8'))}
        slots = tuple(c - 950 for c in sorted(cids) if 950 <= c <= 957)
        trims = (65535,) if psh == '411FA5825F2E103B' else (61440,)
        g924s = (0,) if psh == '411FA5825F2E103B' else (0, 1)
        for lay in gbuf_families.get(slots, ()):
            for trim in trims:
                for g924 in g924s:
                    for ez in (True, False):
                        add_variant(lines, seen, Z, psh, make_ps_spec(lay, trim, g924=g924, early_z=ez))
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

    glsl_dir = os.path.join(ROOT, 'out', 'deko3d_shaders', 'glsl_opt')
    lines: list[str] = []
    seen: set[str] = set()
    m_log, t_log, logged_items = load_deko3d_misses(a.log, a.hash_maps, glsl_dir, lines, seen)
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
    n_fam = emit_family_ps_specs(glsl_dir, a.list, lines, seen)
    n_list = load_pipeline_list(a.list, lines, seen)
    for line in list(lines):
        parts = line.split()
        if len(parts) < 4:
            continue
        if parts[1] != Z:
            vs_seen.add(parts[1])
        if parts[3] != Z:
            kv = {int(p.partition('=')[0]): int(p.partition('=')[2]) for p in parts[4:] if '=' in p and p.partition('=')[0] != '-2'}
            base924 = tuple(sorted((k, kv[k]) for k in (924, 925, 927) if k in kv))
            ps_fallbacks.add((parts[3], base924))
            ps_fallbacks.add((parts[3], ((924, 1),)))
            # Mid-tier fallback keeping alpha/trim/early-Z/gamma (pipeline.cpp ClearPsFetchSpecFieldsKeepAlpha)
            mid_base = tuple(sorted((k, kv[k]) for k in (901, 903, 909, 924, 925, 927, 928, 977, 1403) if k in kv))
            if mid_base:
                ps_fallbacks.add((parts[3], mid_base))
    for vs_h in sorted(vs_seen):
        add_variant(lines, seen, vs_h, Z, {904: 1, 929: 0, 932: 5, 1377: 1, 1403: 1, -2: 1})
        add_variant(lines, seen, vs_h, Z, {904: 1, 929: 0, 932: 5, 1403: 1, -2: 1})
        add_variant(lines, seen, vs_h, Z, {904: 1, 929: 0, -2: 1})
        fallback_added += 3
    for ps_h, base in sorted(ps_fallbacks):
        d = dict(base)
        d[-2] = 1
        add_variant(lines, seen, Z, ps_h, d)
        fallback_added += 1

    os.makedirs(os.path.dirname(os.path.abspath(a.out)), exist_ok=True)
    with open(a.out, 'w', encoding='utf-8', newline='\n') as f:
        for line in lines:
            f.write(line + '\n')
    print(f'watchdogs_spec_predict: log={m_log}/{t_log}, k9_siblings={k9_added}, '
          f'fallbacks={fallback_added}, family_ps={n_fam}, capture_draws={n_cap}, '
          f'list_records={n_list} -> {len(lines)} unique lines -> {a.out}')
    return 0


if __name__ == '__main__':
    sys.exit(main())
