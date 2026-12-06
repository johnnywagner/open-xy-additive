// Fixed-point building blocks shared by the engines.
//
// Everything is Q31 (a signed 32-bit word, 1.0 = 2^31) or an unsigned 32-bit
// phase (one cycle = 2^32), the forms the OP-XY's Blackfin handles in one
// instruction. On the Blackfin the multiply and saturating add are the
// processor's own (T) and (S) forms; elsewhere portable C gives the same bits,
// so the browser build sounds exactly like the device build.
#pragma once
#include <stdint.h>

typedef int32_t q31;
typedef int32_t i32;
typedef uint32_t u32;
typedef int64_t i64;
typedef uint64_t u64;

#define Q1 ((q31)0x7fffffff)
#define HALF ((q31)0x40000000)
#define QF(x) ((q31)((x) * 2147483648.0))  // constant only, |x| < 1
#define Q16(x) ((i32)((x) * 65536.0))       // constant only
#define BLOCK 64
#define FS 44100

#include "tables.h"
#include "ops.h"   // the platform primitives: the one file a port swaps




INL q31 clampq(i32 x, i32 lo, i32 hi) { return x < lo ? lo : x > hi ? hi : x; }
INL q31 absq(q31 x) { return x ^ (x >> 31); }  // ones' complement |x|: never overflows

// ---- knob shapes (v is a control word, 0 .. 2^31-1) --------------------------
// Two stages that meet at 50, as stock's swarm, tremolo and ratio do.
INL q31 lo2(q31 v) { return v >= HALF ? Q1 : v << 1; }              // min(2v, 1)
INL q31 hi2(q31 v) { return v <= HALF ? 0 : (v - HALF) << 1; }      // 2 max(v - .5, 0)
INL q31 bip(q31 v) { return (v - HALF) << 1; }                      // -1 .. 1, 0 at 50
INL q31 sq(q31 v) { return mul(v, v); }
// floor(n v): which of n equal steps (stock's "word >> 28" and "floor(10 v)").
INL int stepn(q31 v, int n) { return (int)(((u32)v >> 16) * (u32)n >> 15); }
// Fraction inside that step, Q31.
INL q31 stepfrac(q31 v, int n) { return (q31)(((((u32)v >> 16) * (u32)n) & 0x7fff) << 16); }
INL q31 lerp(q31 a, q31 b, q31 t) { return a + mul(b - a, t); }

// ---- exp2: the one table behind pitch, time and gain -------------------------
// 2^(f/65536) for f in 0..65535, Q30 (1.0 .. 2.0).
INL u32 exp2_frac(u32 f16) {
    u32 i = f16 >> 8, fr = f16 & 255;
    u32 a = EXP2T[i], b = EXP2T[i + 1];
    return a + (((b - a) * fr) >> 8);
}
// 2^(x / 65536) * 2^sh, saturating at 0xffffffff. x is a log2 value in Q16.
INL u32 exp2s(i32 x, int sh) {
    int n = (x >> 16) + sh - 30;
    u32 m = exp2_frac((u32)x & 0xffff);
    if (n >= 0) return n >= 2 ? 0xffffffffu : m << n;
    return n > -32 ? m >> -n : 0;
}
// exp2s(x, 0) for x in 0 .. 30 octaves (Q16, x >> 16 at most 30): one shift, no branches (the same value).
INL u32 exp2s_u31(i32 x) { return exp2_frac((u32)x & 0xffff) >> (30 - (x >> 16)); }
// 2^(x/65536) as Q31, for x <= 0 (gains, decay factors).
INL q31 exp2q(i32 x) {
    u32 r = exp2s(x, 31);
    return r > 0x7fffffffu ? Q1 : (q31)r;
}
// log2 of the phase increment of a note (Q8 semitones), Q16.
INL i32 note_log2inc(i32 note_q8) { return LOG2_INC_A4 + (((note_q8 - 69 * 256) * 5461) >> 8); }

// ---- oscillators --------------------------------------------------------------
// sin(2 pi p / 2^32): two parabolas (Q31, error ~0.1%). 7 instructions, no table.
INL q31 sin_fast(u32 p) {
    q31 x = (q31)p;
    q31 y = mul(x, Q1 - absq(x)) << 2;
    return y + mul(mul(y, absq(y)) - y, QF(0.225));
}
// Accurate sine (error ~6e-7) for additive work: fold to a quarter, 7th-order odd polynomial.
INL q31 sin_hq(u32 p) {
    const q31 m = (q31)p >> 31;                  // -1 .. 1 is -pi .. pi; folded to a quarter without a branch:
    q31 a = (q31)p ^ m;                          // |x| (ones' complement)
    const q31 b = (q31)(0x80000000u - (u32)a);   // pi - |x|
    a = a < b ? a : b;
    a = a < HALF - 1 ? a : HALF - 1;
    q31 x = (a ^ m) << 1;                        // the sign back; -1 .. 1 is -pi/2 .. pi/2
    q31 x2 = mul(x, x);
    q31 t = SIN_C5 + mul(x2, SIN_C7);
    t = SIN_C3 + mul(x2, t);
    t = SIN_C1 + mul(x2, t);                     // Q30
    return adds(mul(x, t), mul(x, t));           // Q31, saturating at 1.0
}
// Sawtooth at half scale (-0.5 .. 0.5) with a polyBLEP at each edge.
// inv = floor(2^31 / inc), worked out once a block, so no divide per sample.
INL q31 saw_blep(u32 p, u32 inc, u32 inv) {
    q31 s = (q31)(p >> 1) - HALF;
    u32 u = p + inc;
    // Edges are rare (one sample in a few hundred): tell the compiler, so the usual path falls straight through.
    if (UNLIKELY(u < inc)) { q31 q = (q31)(u * inv); s -= mul(q, q) >> 1; }
    else if (UNLIKELY(p < inc)) { q31 q = (q31)((inc - p) * inv); s += mul(q, q) >> 1; }
    return s;
}
INL u32 inv_inc(u32 inc) { return inc > 1 ? 0x80000000u / inc : 0x7fffffff; }

// White noise: xorshift32, three shifts and xors.
INL u32 rnd(u32 *s) { u32 x = *s; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return *s = x; }

// A value ramped linearly across one block, so a knob never clicks.
typedef struct { q31 v, d; } Ramp;
INL void ramp_to(Ramp *r, q31 target) { r->d = ((target >> 1) - (r->v >> 1)) >> 5; }
INL void ramp_set(Ramp *r, q31 v) { r->v = v; r->d = 0; }
INL q31 ramp_tick(Ramp *r) { return r->v += r->d; }

// Half rate: an engine part worked out at FS / 2, HB samples a block, brought to FS by a half-band filter (half_up, engines.cpp):
// flat to ~10.5 kHz, its images 44 dB down. Half the work for whatever runs there.
#define HB (BLOCK / 2)
typedef struct { q31 h, a0, a1, b0, b1; } Half;
// One-pole DC blocker, pole at 1 - 2^-9 (about 14 Hz).
typedef struct { q31 x1, y; } Dc;
INL q31 dc_tick(Dc *d, q31 x) { d->y += (x - d->x1) - (d->y >> 9); d->x1 = x; return d->y; }

// ---- reciprocal, resonator, square root, clipping ----------------------------
// 1 / x for x > 0: normalise, a 65-point table seed, one Newton step (~22 bits). The result is
// m * 2^sh with m in Q29 (1 .. 2): 1/x = m 2^(sh - 29) for x in Q31 units.
typedef struct { q31 m; int sh; } Recip;
INL Recip recip(q31 x) {
    int n = norm_bits(x);
    q31 xn = x << n;                                         // 0.5 .. 1 in Q31
    q31 off = xn - HALF;
    int i = off >> 24;                                       // 0 .. 63
    q31 r = RECIP_T[i] + mul(RECIP_T[i + 1] - RECIP_T[i], (off << 7) & 0x7fffffff);
    q31 e = (1 << 29) - mul(xn, r);                          // 1 - x r, Q29
    r += mul(r, e) << 2;
    Recip out = { r, n };
    return out;
}
// Two-pole resonator. c = 2 r cos w (Q30), r2 = r^2. Tuned from sin(w/2) so low modes stay exact.
typedef struct { q31 y1, y2, c, r2; } Reso;
INL void reso_tune(Reso *z, u32 inc, q31 eps) {
    q31 r = Q1 - eps, sh = sin_hq(inc >> 1), t = mul(r, mul(sh, sh));
    // r cos w = r - 2 r sin^2(w/2); past a quarter of the rate (t over 1/2) 2t wraps, so halve first there (the same value, a bit coarser)
    z->c = t < 0x40000000 ? r - (t << 1) : ((r >> 1) - t) << 1;
    z->r2 = mul(r, r);
}
INL q31 reso_tick(Reso *z, q31 x) {
    q31 y = (mul(z->c, z->y1) << 1) - mul(z->r2, z->y2) + x;
    z->y2 = z->y1; z->y1 = y;
    return y;
}
// eps (Q31) for a ring time: r = 1 - eps decays 60 dB in 2^t60 seconds (t60 log2, Q16).
INL q31 eps_t60(i32 t60) { i32 l = Q16(18.36) - t60; return (q31)exp2s(l > Q16(29) ? Q16(29) : l, 0); }

// Square root of a Q31 value, as Q31: normalise to 0.25..1, a 1/sqrt seed from a 49-point table,
// two Newton steps (y (1.5 - x y^2 / 2), no divide). About 22 bits, a dozen instructions.
static inline q31 sqrt_q31(q31 v) {
    if (v <= 0) return 0;
    int n = norm_bits(v) & ~1;
    q31 xn = v << n;                                          // 0.25 .. 1
    int i = (xn >> 25) - 16;                                  // 0 .. 47
    q31 y = RSQRT_T[i];                                       // 1/sqrt, Q30
    for (int k = 0; k < 2; ++k) {
        q31 t = mul(xn, mul(y, y));                           // x y^2, Q29
        y = mul(y, (3 << 28) - (t >> 1)) << 2;
    }
    return mul(xn, y) >> (n >> 1) << 1;
}
// Cubic soft clip: 1.5 v - 0.5 v^3 for v in -1..1 (Q31), a smooth limit at +-1.
INL q31 soft_clip(q31 v) {
    q31 h = (v >> 1) + (v >> 2) - (mul(mul(v, v), v) >> 2);
    return adds(h, h);
}
