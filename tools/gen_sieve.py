#!/usr/bin/env python3
"""Generate the specialized sieve shaders from the checked-in CPU prime table."""

import argparse
from pathlib import Path
import re


ROOT = Path(__file__).resolve().parents[1]
PRIME_TABLE = ROOT / "include/ap27_v3d/small_primes.hpp"
MOD = 258559632607830
FIRST_STAGE_PRIMES = 24
ALU_PRIMES = 7
MID_A_STAGE_PRIMES = 34
MID_B_STAGE_PRIMES = 56
EARLY_EE_AFTER = (15, 20)


def read_primes():
    source = PRIME_TABLE.read_text()
    primes = [tuple(map(int, match)) for match in re.findall(
        r"^\s*\{(\d+)u, (\d+)u, (\d+)u\},$", source, re.MULTILINE
    )]
    if len(primes) != 83 or primes[-1][0] != 541:
        raise ValueError("unexpected AP27 prime table")
    offset = 0
    for prime, coefficient, row_offset in primes:
        if row_offset != offset or pow(2, 30, prime) != coefficient:
            raise ValueError(f"invalid prime-table entry for {prime}")
        offset += prime
    if offset != 23693:
        raise ValueError("unexpected mask-table size")
    return primes


def recip_hex(prime, max_w_sum=None):
    if max_w_sum is None:
        weights = [1] + [pow(4096, digit, prime) for digit in range(1, 4)]
        max_w_sum = sum(weights)
    max_value = 4095 * max_w_sum

    # Encode the smallest binary32 reciprocal at least as large as 1/prime.
    exponent = prime.bit_length()
    scale = 1 << (exponent + 23)
    significand = (scale + prime - 1) // prime
    bits = ((127 - exponent) << 23) | (significand - (1 << 23))

    max_quotient = max_value * significand // scale
    half_ulp_scaled = 1 << (exponent + max_quotient.bit_length() - 2)
    error_scaled = max_value * (significand * prime - scale) + prime * half_ulp_scaled
    if max_value >= 1 << 24 or error_scaled >= scale:
        raise ValueError(f"binary32 reciprocal is outside the exact range for sieve prime {prime}")
    return f"0x{bits:08x}u"


def weights_str(prime):
    ws = [pow(4096, digit, prime) for digit in range(1, 4)]
    return f"uvec3({ws[0]}u, {ws[1]}u, {ws[2]}u)"


def rot_weights(prime):
    invm = pow(MOD % prime, prime - 2, prime)
    return [(pow(4096, digit, prime) * invm) % prime for digit in range(4)]


def alu_nwords(prime):
    return 6 if prime == 61 else 7


def pc_alu_rot(prime, rvar, lane, pc_off, is_first):
    shift = lane * 8
    op = "b0=" if is_first else "b0&="
    sh_expr = f"({rvar}&31u)" if shift == 0 else f"(({rvar}>>{shift}u)&31u)"
    lines = ["        {"]
    if prime == 61:
        lines.append(f"            uint sh={sh_expr}; uint lsh=31u-sh; bool hi=({rvar}&{32 << shift}u)!=0u;")
        s = [f"params.alu[{pc_off + j}u]" for j in range(6)]
        lines.append(f"            uint w0=hi?{s[1]}:{s[0]}; uint w1=hi?{s[2]}:{s[1]}; uint w2=hi?{s[3]}:{s[2]}; uint w3=hi?{s[4]}:{s[3]}; uint w4=hi?{s[5]}:{s[4]};")
    else:
        # Bias-shifted 3-bucket extraction for p in 67..89 (bias=128-p >= 39 >= 32):
        # (c1=0,c0=1)->s[0..4], (c1=1,c0=0)->s[1..5], (c1=1,c0=1)->s[2..6].
        lines.append(f"            uint sh={sh_expr}; uint lsh=31u-sh; bool c0=({rvar}&{32 << shift}u)!=0u; bool c1=({rvar}&{64 << shift}u)!=0u;")
        s = [f"params.alu[{pc_off + j}u]" for j in range(7)]
        lines.append(f"            uint u0=c0?{s[2]}:{s[1]}; uint u1=c0?{s[3]}:{s[2]}; uint u2=c0?{s[4]}:{s[3]}; uint u3=c0?{s[5]}:{s[4]}; uint u4=c0?{s[6]}:{s[5]};")
        lines.append(f"            uint w0=c1?u0:{s[0]}; uint w1=c1?u1:{s[1]}; uint w2=c1?u2:{s[2]}; uint w3=c1?u3:{s[3]}; uint w4=c1?u4:{s[4]};")
    lines.append("            uint t1=w1<<lsh; uint t2=w2<<lsh; uint t3=w3<<lsh; uint t4=w4<<lsh;")
    lines.append(f"            {op}uvec4((w0>>sh)|(t1+t1), (w1>>sh)|(t2+t2), (w2>>sh)|(t3+t3), (w3>>sh)|(t4+t4));")
    lines.append("        }")
    return lines


def residue_lookup(i, prime, offset, extra=""):
    return (f"    uint index{i}=sieve_remainder(limbs, {weights_str(prime)}, "
            f"{prime}u, uintBitsToFloat({recip_hex(prime)}))+{offset}u{extra};")


def pack_early_registers(primes, n_early):
    regs = []
    idx = 0
    while idx < n_early:
        rem = n_early - idx
        if primes[min(idx + 3, n_early - 1)][0] <= 127 and rem >= 4:
            regs.append(("8", list(range(idx, idx + 4))))
            idx += 4
        elif primes[n_early - 1][0] <= 127 and rem <= 4:
            regs.append(("8", list(range(idx, n_early))))
            idx = n_early
        else:
            cnt = min(3, rem)
            regs.append(("10", list(range(idx, idx + cnt))))
            idx += cnt
    return regs


def early_stage_fragment(primes):
    n_early = FIRST_STAGE_PRIMES
    alu_list = list(range(ALU_PRIMES))
    alu_set = set(alu_list)
    regs = pack_early_registers(primes, n_early)
    pmap = {}
    for k, (kind, pids) in enumerate(regs):
        for lane, pi in enumerate(pids):
            pmap[pi] = (k, lane, kind)
    pc_offsets = {}
    cur = 0
    for pi in alu_list:
        pc_offsets[pi] = cur
        cur += alu_nwords(primes[pi][0])

    lines = [
        "// Generated by tools/gen_sieve.py.",
        f"// SWAR-packed advancing residues for early primes 1-{n_early} ({ALU_PRIMES} push-constant ALU + {n_early - ALU_PRIMES} TMU).",
        "void run_early_sieve(uvec2 n, uvec2 stride) {",
        "    uvec4 init_limbs=sieve_limbs(n);",
    ]
    for k, (kind, pids) in enumerate(regs):
        width = 8 if kind == "8" else 10
        bias_base = 128 if kind == "8" else 512
        terms = []
        for lane, pi in enumerate(pids):
            p = primes[pi][0]
            bias = bias_base - p
            if pi in alu_set:
                ws = rot_weights(p)
                rhex = recip_hex(p, sum(ws))
                expr = f"(sieve_remainder4(init_limbs, uvec4({ws[0]}u,{ws[1]}u,{ws[2]}u,{ws[3]}u), {p}u, uintBitsToFloat({rhex}))+{bias}u)"
            else:
                expr = f"(sieve_remainder(init_limbs, {weights_str(p)}, {p}u, uintBitsToFloat({recip_hex(p)}))+{bias}u)"
            if lane > 0:
                expr = f"({expr}<<{lane * width}u)"
            terms.append(expr)
        lines.append(f"    uint r{k}=" + " | ".join(terms) + ";")
    for k in range(len(regs)):
        lines.append(f"    uint d{k}=seed_data.deltas[{2 * k}u], w{k}=seed_data.deltas[{2 * k + 1}u];")

    alu_ops = [("alu", pi) for pi in alu_list]
    tmu_ops = [("tmu", pi) for pi in range(n_early) if pi not in alu_set]
    ops = []
    ti = 0
    for ao in alu_ops:
        if ti < len(tmu_ops):
            ops.append(tmu_ops[ti])
            ti += 1
        ops.append(ao)
    while ti < len(tmu_ops):
        ops.append(tmu_ops[ti])
        ti += 1

    lines.append("    for(uint iter=0u;iter<35u;iter++) {")
    lines.append("        uvec4 b0;")
    ee_fired = set()
    for step_i, (kind_op, pi) in enumerate(ops):
        is_first = step_i == 0
        if kind_op == "alu":
            k, lane, _ = pmap[pi]
            lines.extend(pc_alu_rot(primes[pi][0], f"r{k}", lane, pc_offsets[pi], is_first))
        else:
            k, lane, kind = pmap[pi]
            width = 8 if kind == "8" else 10
            mask = 255 if kind == "8" else 1023
            bias_base = 128 if kind == "8" else 512
            p, _, off = primes[pi]
            bias = bias_base - p
            ext = (f"(r{k}&{mask}u)" if lane == 0 else
                   (f"(r{k}>>24u)" if (lane == 3 and width == 8) else f"((r{k}>>{lane * width}u)&{mask}u)"))
            doff = off - bias
            idx_expr = ext if doff == 0 else (f"({ext}+{doff}u)" if doff > 0 else f"({ext}-{-doff}u)")
            assign = "b0=" if is_first else "b0&="
            lines.append(f"        {assign}pair_data.m[{idx_expr}];")
        done = step_i + 1
        for thresh in EARLY_EE_AFTER:
            if thresh not in ee_fired and done >= thresh and done < n_early:
                lines.append("        if((b0.x|b0.y|b0.z|b0.w)!=0u) {")
                ee_fired.add(thresh)
                break

    lines.append("        if((b0.x|b0.y)!=0u) { uint slot=atomicAdd(control_data.c[INTERMEDIATE_RECORD_COUNT],1u); if(slot<params.sizes.w) sieve_data.r[slot]=uvec4(n,b0.xy); }")
    lines.append("        if((b0.z|b0.w)!=0u) { uint slot=atomicAdd(control_data.c[INTERMEDIATE_RECORD_COUNT],1u); if(slot<params.sizes.w) sieve_data.r[slot]=uvec4(n.x,n.y|SECOND_SHIFT_TAG,b0.zw); }")
    for _ in ee_fired:
        lines.append("        }")
    lines.append("        uvec2 sum=add64(n,stride);")
    lines.append("        bool wrapped=!lt64(sum,MOD);")
    lines.append("        n=wrapped ? sub64(sum,MOD) : sum;")
    for k, (kind, pids) in enumerate(regs):
        width = 8 if kind == "8" else 10
        pconst = sum(primes[pi][0] << (lane * width) for lane, pi in enumerate(pids))
        fn = "adv8" if kind == "8" else "adv10"
        lines.append(f"        r{k}={fn}(r{k}, wrapped ? w{k} : d{k}, {pconst}u);")
    lines.extend(["    }", "}", ""])
    return "\n".join(lines)


def final_stage_fragment(primes, start=None, function_name="apply_late_prime_masks", ee_step=4):
    start = FIRST_STAGE_PRIMES if start is None else start
    lines = [
        f"// Generated by tools/gen_sieve.py; apply primes {start+1}-{len(primes)} to one tagged shift.",
        f"uvec2 {function_name}(uvec2 n,uvec2 m,bool second_shift) {{",
        "    uvec4 limbs=sieve_limbs(n);",
        "    uint sh_off=second_shift ? 23693u : 0u;",
    ]
    for i in range(start, len(primes)):
        prime, _, offset = primes[i]
        lines.extend([
            residue_lookup(i, prime, offset, "+sh_off"),
            f"    m &= mask_data.m[index{i}];",
        ])
        if (i - start + 1) % ee_step == 0 and i + 1 < len(primes):
            lines.append("    if((m.x|m.y)==0u) return m;")
    return "\n".join([*lines, "    return m;", "}", ""])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--check", action="store_true",
                        help="verify generated shaders match the checked-in files")
    args = parser.parse_args()
    layout = (ROOT / "include/ap27_v3d/tile_layout.hpp").read_text()
    count = re.search(r"FIRST_STAGE_PRIME_COUNT\s*=\s*(\d+)", layout)
    alu_count = re.search(r"ALU_PRIME_COUNT\s*=\s*(\d+)", layout)
    mid_a_count = re.search(r"MID_A_STAGE_PRIME_COUNT\s*=\s*(\d+)", layout)
    mid_b_count = re.search(r"MID_B_STAGE_PRIME_COUNT\s*=\s*(\d+)", layout)
    if (count is None or int(count[1]) != FIRST_STAGE_PRIMES or
            alu_count is None or int(alu_count[1]) != ALU_PRIMES or
            mid_a_count is None or int(mid_a_count[1]) != MID_A_STAGE_PRIMES or
            mid_b_count is None or int(mid_b_count[1]) != MID_B_STAGE_PRIMES):
        raise ValueError("host sieve layout constants do not match gen_sieve.py")
    primes = read_primes()
    outputs = {
        ROOT / "shaders/sieve_masks_early.glsl": early_stage_fragment(primes),
        ROOT / "shaders/sieve_masks_mid_a.glsl": final_stage_fragment(
            primes[:MID_A_STAGE_PRIMES], start=FIRST_STAGE_PRIMES,
            function_name="apply_mid_a_masks", ee_step=2),
        ROOT / "shaders/sieve_masks_mid_b.glsl": final_stage_fragment(
            primes[:MID_B_STAGE_PRIMES], start=MID_A_STAGE_PRIMES,
            function_name="apply_mid_b_masks", ee_step=2),
        ROOT / "shaders/sieve_masks_late.glsl": final_stage_fragment(
            primes, start=MID_B_STAGE_PRIMES, function_name="apply_late_prime_masks", ee_step=4),
    }
    for path, source in outputs.items():
        if args.check:
            if not path.exists() or path.read_text() != source:
                raise SystemExit(f"outdated generated shader: {path}")
        else:
            path.write_text(source)
    print(f"{'checked' if args.check else 'generated'} {len(primes)} sieve primes")


if __name__ == "__main__":
    main()
