uint addc(uint a, uint b, inout uint carry) {
    uint s = a + b;
    carry += uint(s < a);
    return s;
}
uvec2 add64(uvec2 a, uvec2 b) {
    uint lo = a.x + b.x;
    return uvec2(lo, a.y + b.y + uint(lo < a.x));
}
uvec2 sub64(uvec2 a, uvec2 b) {
    uint lo = a.x - b.x;
    return uvec2(lo, a.y - b.y - uint(a.x < b.x));
}
bool lt64(uvec2 a, uvec2 b) {
    return a.y < b.y || (a.y == b.y && a.x < b.x);
}
uvec2 mul32wide(uint a, uint b) {
    uint hi, lo;
    umulExtended(a, b, hi, lo);
    return uvec2(lo, hi);
}
uvec2 mul64low(uvec2 a, uvec2 b) {
    uvec2 p00 = mul32wide(a.x, b.x);
    return uvec2(p00.x, p00.y + a.x * b.y + a.y * b.x);
}
uvec2 dblmod(uvec2 a, uvec2 n) {
    bool c = (a.y & 0x80000000u) != 0u;
    uvec2 s = uvec2(a.x << 1u, (a.y << 1u) | (a.x >> 31u));
    return (c || !lt64(s, n)) ? sub64(s, n) : s;
}
uvec2 inverse64(uvec2 n) {
    // Odd n satisfies n*n == 1 mod 8; lift to 32 bits in 4 steps, then 1 step to 64 bits.
    uint q32 = n.x;
    q32 *= 2u - n.x * q32;
    q32 *= 2u - n.x * q32;
    q32 *= 2u - n.x * q32;
    q32 *= 2u - n.x * q32;
    uvec2 p = mul32wide(n.x, q32);
    uint hi = p.y + n.y * q32;
    return uvec2(q32, 0u - q32 * hi);
}
uvec4 sqr64wide(uvec2 a) {
    uvec2 p00 = mul32wide(a.x, a.x), p01 = mul32wide(a.x, a.y), p11 = mul32wide(a.y, a.y);
    uint t0 = p01.x << 1u, t1 = (p01.y << 1u) | (p01.x >> 31u), t2 = p01.y >> 31u;
    uint c1 = 0u;
    uint w1 = addc(p00.y, t0, c1);
    uint c2 = 0u;
    uint w2 = addc(t1, p11.x, c2);
    w2 = addc(w2, c1, c2);
    return uvec4(p00.x, w1, w2, p11.y + t2 + c2);
}
uvec2 mont_sqr(uvec2 a, uvec2 n, uvec2 q) {
    uvec4 ab = sqr64wide(a);
    uvec2 m = mul64low(ab.xy, q);
    uvec2 p00 = mul32wide(m.x, n.x), p01 = mul32wide(m.x, n.y);
    uvec2 p10 = mul32wide(m.y, n.x), p11 = mul32wide(m.y, n.y);
    uint c1 = 0u;
    uint w1 = addc(p00.y, p01.x, c1);
    w1 = addc(w1, p10.x, c1);
    uint c2 = 0u;
    uint w2 = addc(p01.y, p10.y, c2);
    w2 = addc(w2, p11.x, c2);
    w2 = addc(w2, c1, c2);
    uvec2 mh = uvec2(w2, p11.y + c2);
    uvec2 r = sub64(ab.zw, mh);
    return lt64(ab.zw, mh) ? add64(r, n) : r;
}
uvec2 one_mont(uvec2 n) {
    // For odd n>1, 2^h<n: the first h doublings never need reduction.
    uint h = n.y != 0u ? 32u + uint(findMSB(n.y)) : uint(findMSB(n.x));
    uint bit = 1u << (h & 31u);
    uvec2 r = h < 32u ? uvec2(bit, 0u) : uvec2(0u, bit);
    for (uint i = h; i < 64u; i++) r = dblmod(r, n);
    return r;
}
uvec2 shr64(uvec2 x, uint s) {
    if (s == 0u) return x;
    if (s < 32u) return uvec2((x.x >> s) | (x.y << (32u - s)), x.y >> s);
    if (s == 32u) return uvec2(x.y, 0u);
    return uvec2(x.y >> (s - 32u), 0u);
}
uint trailing64(uvec2 x) {
    return x.x != 0u ? uint(findLSB(x.x)) : 32u + uint(findLSB(x.y));
}
bool strong_prp(uvec2 n, uvec2 q, uvec2 one) {
    uvec2 nm1 = sub64(n, uvec2(1u, 0u));
    uint t = trailing64(nm1);
    uvec2 e = shr64(nm1, t);
    int high = e.y != 0u ? 32 + findMSB(e.y) : findMSB(e.x);
    // Compute 2^top4 * one directly with cheap doublings to skip 4 squarings.
    uvec2 a = one;
    int start_i = high;
    if (high >= 3) {
        uint top4 = shr64(e, uint(high - 3)).x & 15u;
        for (uint k = 0u; k < top4; k++) a = dblmod(a, n);
        start_i = high - 4;
    }
    for (int i = start_i; i >= 0; i--) {
        uint bit = i < 32 ? ((e.x >> uint(i)) & 1u) : ((e.y >> uint(i - 32)) & 1u);
        a = mont_sqr(a, n, q);
        if (bit != 0u) a = dblmod(a, n);
    }
    uvec2 minus_one = sub64(n, one);
    if (all(equal(a, one)) || all(equal(a, minus_one))) return true;
    for (uint s = 1u; s < t; s++) {
        a = mont_sqr(a, n, q);
        if (all(equal(a, minus_one))) return true;
    }
    return false;
}
