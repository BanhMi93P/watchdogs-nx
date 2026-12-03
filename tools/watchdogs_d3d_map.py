#!/usr/bin/env python3
"""Watch Dogs TU1 (XDK 2.0.21256.16384) D3D9 hook & CDevice offset mapper.
Compares Watch Dogs state tables and D3D9 functions against DmC (XDK 2.0.21119),
performs structural queries for non-LTCG D3D9 APIs, and records argument registers
and CDevice offsets into out/watchdogs_d3d_audit.txt.
"""
import collections
import glob
import os
import re
import struct
import sys

WD_ROOT = r"G:\!Project\!port\Watch Dogs\watchdogs-nx"
DMC_ROOT = r"G:\!Project\!port\DmC - Devil May Cry\dmc_devil-nx"

WD_IMG = os.path.join(WD_ROOT, "out", "renut_image.bin")
WD_GEN = os.path.join(WD_ROOT, "app", "generated")
DMC_IMG = os.path.join(DMC_ROOT, "out", "renut_image.bin")
DMC_GEN = os.path.join(DMC_ROOT, "app", "generated")
DMC_HOOKS = os.path.join(DMC_ROOT, "app", "src", "renut_engine", "gpu", "d3d", "hooks")
OUT_PATH = os.path.join(WD_ROOT, "out", "watchdogs_d3d_audit.txt")

BASE = 0x82000000

FUNC_RE = re.compile(r"^DEFINE_REX_FUNC\((sub_[0-9A-Fa-f]{8})\)")
COMMENT_RE = re.compile(r"^\s*//\s*(\S.*)$")
CALL_RE = re.compile(r"\b(__imp__\w+|sub_[0-9A-Fa-f]{8})\(ctx,\s*base\)")
DFORM_RE = re.compile(r"^(l[bhwd]z?u?|lha|lwa|st[bhwd]u?|lfs|lfd|stfs|stfd|lmw|stmw)\s+\w+,(-?\d+)\((r\d+)\)")
IMM_RE = re.compile(r"^(li|lis|addi|addis|ori|oris|cmpwi|cmplwi|cmpdi|cmpldi|andi\.|andis\.|xori|subfic|mulli)\s+(?:cr\d,)?[^,]+(?:,[^,]+)?,(-?\d+)$")
RLW_RE = re.compile(r"^(rlwinm|rlwimi|rldicl|rldicr|clrlwi|clrldi|srwi|slwi|srawi)\.?\s+\w+,\w+,(.*)$")


def extract_features(ins_list, calls_list):
    feats = collections.Counter()
    imports = collections.Counter()
    for t in ins_list:
        op = t.split()[0]
        d = DFORM_RE.match(t)
        if d:
            feats[f"{d.group(1)} {d.group(2)}" + ("(r1)" if d.group(3) == "r1" else "")] += 1
            continue
        i = IMM_RE.match(t)
        if i:
            feats[f"{i.group(1)} {i.group(2)}"] += 1
            continue
        r = RLW_RE.match(t)
        if r:
            feats[f"{r.group(1)} {r.group(2)}"] += 1
            continue
        feats[op] += 1
    for c in calls_list:
        if c.startswith("__imp__"):
            imports[c[7:]] += 1
    return feats, imports, len(calls_list), len(ins_list)


def load_funcs(gen_dir, wanted=None):
    """Load functions from recomp cpp files. If wanted is set, load only those names."""
    out = {}
    files = sorted(glob.glob(os.path.join(gen_dir, "*_recomp.*.cpp")))
    for path in files:
        txt = open(path, encoding="utf-8", errors="replace").read()
        if wanted is not None and not any(w in txt for w in wanted):
            continue
        cur = None
        ins = []
        calls = []
        raw_lines = []
        for line in txt.splitlines():
            m = FUNC_RE.match(line)
            if m:
                if cur is not None:
                    out[cur] = (extract_features(ins, calls), ins, calls, raw_lines)
                name = m.group(1)
                if wanted is not None and name not in wanted:
                    cur = None
                else:
                    cur = name
                    ins, calls, raw_lines = [], [], []
                continue
            if cur is None:
                continue
            if line.startswith("}"):
                out[cur] = (extract_features(ins, calls), ins, calls, raw_lines)
                cur = None
                continue
            raw_lines.append(line)
            cm = COMMENT_RE.match(line)
            if cm:
                t = cm.group(1).strip()
                if not t.startswith(("PPC_", "0x", "ERROR", "(tools/")):
                    ins.append(t)
            for c in CALL_RE.findall(line):
                calls.append(c)
        if cur is not None:
            out[cur] = (extract_features(ins, calls), ins, calls, raw_lines)
    return out


def jaccard(a_feat, b_feat):
    fa, ia, ca, na = a_feat
    fb, ib, cb, nb = b_feat
    inter = sum((fa & fb).values()) + 3 * sum((ia & ib).values())
    union = sum((fa | fb).values()) + 3 * sum((ia | ib).values())
    s = inter / union if union else 0.0
    if na and nb:
        s *= 0.85 + 0.15 * min(na, nb) / max(na, nb)
    return s


def parse_dmc_hooks():
    hooks = []
    pat = re.compile(
        r"(DMC_RENUT_HOOK(?:_RAW)?)\s*\(\s*(sub_[0-9A-Fa-f]{8})(?:\s*,\s*([^)]+?))?\s*\)(?:[^;\n]*;\s*(?://\s*(.+))?|\s*\{?\s*(?://\s*(.+))?)",
        re.M,
    )
    for fn in ["device.cpp", "draw.cpp", "resource.cpp", "shader.cpp", "state.cpp"]:
        p = os.path.join(DMC_HOOKS, fn)
        txt = open(p, encoding="utf-8", errors="replace").read()
        for m in pat.finditer(txt):
            kind, sub, handler, cmt1, cmt2 = m.groups()
            cmt = (cmt1 or cmt2 or "").strip()
            if "SetRenderStateHook" in (handler or "") or "SetSamplerStateHook" in (handler or ""):
                continue
            label = cmt or (handler.strip() if handler else sub)
            hooks.append((fn, kind, sub, label))
    return hooks


def analyze_arg_regs(ins_list, raw_lines):
    """Best-effort linear scan for arg registers r3..r10 / f1..f4 read before overwritten,
    and large device displacements (>= 10240) / stack reads."""
    # Check both comments and C++ ctx reads in prologue before first call/branch!
    arg_r = set()
    arg_f = set()
    written_r = set()
    written_f = set()
    stack_reads = set()
    dev_offsets = set()

    # Collect device offsets >= 10240 or notable 0x2800..0x6080 anywhere in comments
    for t in ins_list:
        d = DFORM_RE.match(t)
        if d:
            disp = int(d.group(2))
            reg = d.group(3)
            if reg != "r1" and 10000 <= disp <= 26000:
                dev_offsets.add(disp)
            elif reg == "r1" and 56 <= disp <= 200 and d.group(1).startswith("l"):
                stack_reads.add(disp)

    # First-read tracking until branch/call using raw C++ ctx reads
    # Wait: look at instruction comments up to first bl/bctrl/blr
    REG_READ_MAP = {
        "lwz": (1,), "lwzu": (1,), "lbz": (1,), "lbzu": (1,), "lhz": (1,), "lha": (1,), "lfs": (1,), "lfd": (1,), "ld": (1,),
        "stw": (0, 1), "stwu": (0, 1), "stb": (0, 1), "sth": (0, 1), "stfs": (0, 1), "stfd": (0, 1), "std": (0, 1),
        "mr": (1,), "addi": (1,), "addis": (1,), "ori": (1,), "oris": (1,), "andi.": (1,), "rlwinm": (1,), "clrlwi": (1,),
        "cmpwi": (0, 1), "cmplwi": (0, 1), "cmpdi": (0, 1), "cmpldi": (0, 1), "add": (1, 2), "subf": (1, 2), "or": (1, 2),
        "fmr": (1,), "stfs": (0, 1),
    }
    for line in raw_lines:
        for m in re.finditer(r"\bctx\.(r([3-9]|10)|f([1-4]))\b", line):
            full = m.group(1)
            # Check if LHS assignment
            before = line[:m.start()].strip()
            after = line[m.end():].lstrip()
            is_write = after.startswith((".", "=")) and not after.startswith("==")
            # Simpler: inspect `ctx.rX.u64 =` vs RHS
            if re.match(r"^(?:ctx\.\w+\.\w+\s*=)", line.strip()) and line.find(m.group(0)) < line.find("="):
                if full.startswith("r"): written_r.add(full)
                else: written_f.add(full)
            else:
                if full.startswith("r") and full not in written_r:
                    arg_r.add(full)
                elif full.startswith("f") and full not in written_f:
                    arg_f.add(full)
        if re.search(r"(?:__imp__|sub_[0-9A-Fa-f]{8}|REX_CALL)", line) and not line.strip().startswith("//"):
            break

    args_str = ",".join(sorted(arg_r, key=lambda s: int(s[1:])) + sorted(arg_f, key=lambda s: int(s[1:])))
    if stack_reads:
        args_str += " +stk[" + ",".join(str(x) for x in sorted(stack_reads)) + "]"
    offs_str = ",".join(f"{o}(0x{o:X})" for o in sorted(dev_offsets)[:16])
    return args_str or "-", offs_str or "-"


def main():
    lines = []
    def log(s=""):
        lines.append(s)

    wd_data = open(WD_IMG, "rb").read()
    dmc_data = open(DMC_IMG, "rb").read()

    # 1. State table comparison
    log("====================================================================")
    log("1. RENDER STATE TABLE (101) & SAMPLER STATE TABLE (20) COMPARISON")
    log("====================================================================")
    WD_RS, WD_SS = 0x83FF0930, 0x83FF0DF0
    DMC_RS, DMC_SS = 0x835D4A10, 0x835D4ED0

    def read_table(buf, addr, n):
        return [struct.unpack_from(">III", buf, addr - BASE + 12 * i) for i in range(n)]

    wd_rs = read_table(wd_data, WD_RS, 101)
    dmc_rs = read_table(dmc_data, DMC_RS, 101)
    rs_diffs = [(i, dmc_rs[i][2], wd_rs[i][2]) for i in range(101) if dmc_rs[i][2] != wd_rs[i][2]]
    log(f"RenderState defaults match DmC 101: {101 - len(rs_diffs)}/101; diffs={rs_diffs}")

    wd_ss = read_table(wd_data, WD_SS, 20)
    dmc_ss = read_table(dmc_data, DMC_SS, 20)
    ss_diffs = [(i, dmc_ss[i][2], wd_ss[i][2]) for i in range(20) if dmc_ss[i][2] != wd_ss[i][2]]
    log(f"SamplerState defaults match DmC 20: {20 - len(ss_diffs)}/20; diffs={ss_diffs}")

    log("\n--- Watch Dogs RS[10..100] (get, set, def) ---")
    for i in range(10, 101):
        g, s, d = wd_rs[i]
        log(f"  RS[{i:3d}] set=0x{s:08X} get=0x{g:08X} def=0x{d:08X} (dmc_set=0x{dmc_rs[i][1]:08X})")
    log("\n--- Watch Dogs SS[0..19] (get, set, def) ---")
    for i in range(20):
        g, s, d = wd_ss[i]
        log(f"  SS[{i:2d}] set=0x{s:08X} get=0x{g:08X} def=0x{d:08X} (dmc_set=0x{dmc_ss[i][1]:08X})")

    # 2. Load DmC hooks and Watch Dogs functions
    dmc_hooks = parse_dmc_hooks()
    dmc_subs = {h[2] for h in dmc_hooks}
    dmc_funcs = load_funcs(DMC_GEN, dmc_subs)
    wd_funcs = load_funcs(WD_GEN)

    d3d_cands = {
        k: v for k, v in wd_funcs.items()
        if (0x82410000 <= int(k[4:], 16) < 0x82426000) or (0x824C6000 <= int(k[4:], 16) < 0x82520000)
    }

    log("\n====================================================================")
    log(f"2. DMC HOOKS -> WATCH DOGS JACCARD MATCHES ({len(dmc_hooks)} hooks, D3D cands={len(d3d_cands)}, all={len(wd_funcs)})")
    log("====================================================================")
    for src, kind, sub, label in dmc_hooks:
        if sub not in dmc_funcs:
            log(f"[{src}] {label:42s} {sub} -> NOT IN DMC GEN")
            continue
        dfeat = dmc_funcs[sub][0]
        scored = sorted(((jaccard(dfeat, v[0]), k) for k, v in d3d_cands.items()), reverse=True)[:3]
        if scored[0][0] < 0.45:
            scored = sorted(((jaccard(dfeat, v[0]), k) for k, v in wd_funcs.items()), reverse=True)[:3]
        top_k = scored[0][1]
        args_str, offs_str = analyze_arg_regs(wd_funcs[top_k][1], wd_funcs[top_k][3])
        matches_str = "  ".join(f"{k}={s:.2f}(n={wd_funcs[k][0][3]})" for s, k in scored[:2])
        log(f"[{src:12s}] {label:42s} dmc={sub}(n={dfeat[3]:3d}) -> {matches_str} | args:[{args_str}] | offs:[{offs_str}]")

    # 3. Structural search for non-LTCG & extra D3D9 APIs in Watch Dogs D3D range
    log("\n====================================================================")
    log("3. EXTRA D3D9 APIs IN WATCH DOGS D3D RANGE (STRUCTURAL SCAN)")
    log("====================================================================")
    # Callers of XGRegisterVertexShader / XGRegisterPixelShader candidates, SetViewport, SetRenderTarget, BeginTiling, BeginCommandBuffer, etc.
    queries = [
        ("XGRegisterV/PShader callers", lambda fn, ins, calls: any("sub_824D" in c for c in calls) and any("1024" in t or "60(" in t or "872(" in t for t in ins)),
        ("SetViewport (stores 0x32E0=13024 or 0x2908=10504)", lambda fn, ins, calls: any("13024(" in t or "10504(" in t for t in ins)),
        ("SetScissorRect (13052=0x32FC)", lambda fn, ins, calls: any("13052(" in t for t in ins)),
        ("SetRenderTarget (12816=0x3210)", lambda fn, ins, calls: any("12816(" in t for t in ins)),
        ("SetDepthStencilSurface (12832=0x3220)", lambda fn, ins, calls: any("12832(" in t for t in ins)),
        ("SetPixelShaderConstantF/I/B", lambda fn, ins, calls: any("1152(" in t or "10112(" in t or "10176(" in t or "2176(" in t for t in ins)),
        ("SetPredication (13084=0x331C)", lambda fn, ins, calls: any("13084(" in t for t in ins)),
        ("Begin/EndTiling (13124=0x3344 or 13128=0x3348)", lambda fn, ins, calls: any("13124(" in t or "13128(" in t for t in ins)),
        ("CommandBuffer (13920=0x3660)", lambda fn, ins, calls: any("13920(" in t for t in ins)),
        ("Begin/EndVertices RingEnd (13844=0x3614)", lambda fn, ins, calls: any("13844(" in t for t in ins)),
        ("VdGetCurrentDisplayGamma / Gamma", lambda fn, ins, calls: any("VdGetCurrentDisplayGamma" in c or "VdSetDisplayMode" in c for c in calls)),
        ("Callback (VdCallGraphicsNotification)", lambda fn, ins, calls: any("VdCallGraphicsNotification" in c for c in calls)),
        ("SetTextureHeader / AlignTextureDims", lambda fn, ins, calls: any("BlockSize" in c or "786432" in t for t in ins for c in calls) or any("0x10000" in t for t in ins)),
    ]
    # Also scan ALL functions in d3d_cands for stores/loads to key CDevice offsets
    interesting_offs = {
        "CreateDevice_alloc": ("24704", "0x6080"),
        "ThreadId_11016": ("11016",),
        "BehaviorFlags_24392": ("24392",),
        "VDecl_12240": ("12240",),
        "VertexDecl_12568": ("12568",),
        "Indices_12812": ("12812",),
        "RenderTarget_12816": ("12816",),
        "DepthStencil_12832": ("12832",),
        "StreamSrc_12836": ("12836",),
        "StreamStrides_12904": ("12904",),
        "Textures_12920": ("12920",),
        "PS_13068": ("13068",),
        "VS_13072": ("13072",),
        "Viewport_13024": ("13024",),
        "Scissor_13052": ("13052",),
        "Predication_13084": ("13084",),
        "Tiling_13124": ("13124", "13128"),
        "VerticesRingEnd_13844": ("13844",),
        "CmdBuf_13920": ("13920",),
        "PresentInterval_13992": ("13992", "0x36A8", "0x36B0"),
        "PresentFenceTag_15344": ("15344",),
        "SwapCount_16968": ("16968",),
    }
    for label, pats in interesting_offs.items():
        hits = []
        for k in sorted(d3d_cands):
            txt_ins = "\n".join(d3d_cands[k][1])
            if any((f",{p}(" in txt_ins or f" {p}(" in txt_ins or f",{p}" in txt_ins) for p in pats):
                args_str, offs_str = analyze_arg_regs(d3d_cands[k][1], d3d_cands[k][3])
                hits.append(f"{k}(n={d3d_cands[k][0][3]}, args={args_str})")
        log(f"  {label:24s}: {', '.join(hits[:12])}")

    # 4. Inspect CDevice lifecycle functions in Watch Dogs
    log("\n====================================================================")
    log("4. CDEVICE LIFECYCLE & OFFSET AUDIT (sub_824CDC60, sub_824E0600, sub_824DF9B0, sub_82422FE8)")
    log("====================================================================")
    for fn in ["sub_824CDC60", "sub_824E0600", "sub_824DF9B0", "sub_824DFFD0", "sub_824E00D8", "sub_824E01A8", "sub_824CD7F8", "sub_824D0688", "sub_82422FE8"]:
        if fn not in wd_funcs:
            log(f"  {fn}: NOT FOUND")
            continue
        feat, ins, calls, raw = wd_funcs[fn]
        args_str, offs_str = analyze_arg_regs(ins, raw)
        log(f"\n--- {fn} (n={feat[3]}, args=[{args_str}]) ---")
        log(f"  calls: {sorted(set(calls))}")
        log(f"  cdevice offsets: [{offs_str}]")
        # Show key constant loads (li/lis/addi/ori) and Vd/Rtl calls
        key_lines = []
        for idx_l, t in enumerate(ins):
            if any(w in t for w in ["li r", "lis r", "24704", "24392", "11016", "11020", "11036", "11056", "11069", "13920", "13992", "15344", "16968", "32(", "28(", "13844", "12568"]):
                key_lines.append(t)
        log(f"  notable insns ({len(key_lines)}): " + " | ".join(key_lines[:35]))

    os.makedirs(os.path.dirname(OUT_PATH), exist_ok=True)
    with open(OUT_PATH, "w", encoding="utf-8") as f:
        f.write("\n".join(lines) + "\n")
    print(f"Wrote {OUT_PATH} ({len(lines)} lines)")


if __name__ == "__main__":
    main()
