#!/usr/bin/env python3
"""Combined single-pass structural gap + data/code pointer sweep for Watch Dogs TU1.

Combines tools/gap_sweep.py and tools/pointer_fixpoint.py candidates into one
scratch codegen + gap_classify check, writes out/wd_gapsweep/{accepted,rejected}.txt,
and appends accepted gap functions into app/overrides.toml without invoking
codegen.ps1 (CMake/Ninja triggers codegen + post_codegen automatically).
"""
import argparse
import os
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import pointer_fixpoint as pf  # noqa: E402
import gap_sweep as gs  # noqa: E402


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--image', default=os.path.join(pf.ROOT, 'out', 'renut_image.bin'))
    ap.add_argument('--scratch', default=os.path.join(pf.ROOT, 'out', 'wd_gapsweep'))
    ap.add_argument('--dry-run', action='store_true')
    args = ap.parse_args()

    rexglue = pf.find_rexglue()
    image = open(args.image, 'rb').read()
    lo, hi = pf.code_range()
    pf.CODE_LO, pf.CODE_HI = lo, hi
    os.makedirs(args.scratch, exist_ok=True)

    gaps = pf.read_gaps(args.scratch)
    g_cands = gs.candidates(image, gaps, lo, hi)
    p_cands = pf.pointer_candidates(image, gaps, lo, hi)
    cands = dict(g_cands)
    cands.update(p_cands)  # keep pointer/built refs when present

    print(f'code {lo:08X}-{hi:08X} | gaps={len(gaps)} | gap_sweep={len(g_cands)} | '
          f'ptr_cands={len(p_cands)} | union={len(cands)} | '
          f'0x83EE2248 in cands={0x83EE2248 in cands}')

    gen, log = pf.scratch_codegen(rexglue, args.scratch, cands)
    pf._owner_cache.clear()
    accepted, rejected, notes = pf.classify(gen, log, cands)

    reasons = {}
    for why in rejected.values():
        reasons[why] = reasons.get(why, 0) + 1
    in_acc = 0x83EE2248 in accepted
    print(f'accepted={len(accepted)}, rejected={len(rejected)} {reasons}, '
          f'0x83EE2248 accepted={in_acc}')

    with open(os.path.join(args.scratch, 'accepted.txt'), 'w', encoding='utf-8') as f:
        for a in sorted(accepted):
            refs = ','.join(f'0x{r:08X}' for r in cands[a][1][:4])
            f.write(f'0x{a:08X} refs={refs} | ' + ' ; '.join(accepted[a]) + '\n')
    with open(os.path.join(args.scratch, 'rejected.txt'), 'w', encoding='utf-8') as f:
        for a in sorted(rejected):
            refs = ','.join(f'0x{r:08X}' for r in cands[a][1][:4])
            f.write(f'0x{a:08X} {rejected[a]} refs={refs}\n')

    if not args.dry_run and accepted:
        pf.append_overrides('wd_combined_1', accepted, cands, notes)
        print(f'Appended {len(accepted)} entries to {pf.OVERRIDES}')


if __name__ == '__main__':
    main()
