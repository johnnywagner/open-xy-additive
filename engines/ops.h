// engines/ops.h for an OP-XY machine folder (tools/export.sh puts it in place of the original): the same primitives
// through the SDK's opxy::q31 helpers, which keep the Blackfin instructions in the SDK's own headers, so the machine has
// no #if and no assembly. tests/golden.txt checks this file gives the same sound as engines/ops.h.
#pragma once
#include <opxy/math/Q31.hpp>
#include <opxy/math/Q15.hpp>

// The three entry points are file-local: each machine includes engines.cpp in its one engine.cpp, so six machines in
// one firmware never define the same names.
#define SYN_API static inline
#define ALY_R_CONST const

#define UNLIKELY(x) __builtin_expect(!!(x), 0)
#define INL static inline __attribute__((always_inline))

// floor(a b / 2^31), saturating the one overflow; saturating add and subtract.
INL q31 mul(q31 a, q31 b) { return opxy::q31::multiply(a, b); }
INL q31 adds(q31 a, q31 b) { return opxy::q31::add(a, b); }
// The product of two 16-bit values in the low halves of words: the one 16 x 16 multiply.
INL i32 prod16(i32 a, i32 b) { return opxy::q15::product(a, b); }
INL q31 subs(q31 a, q31 b) { return opxy::q31::subtract(a, b); }

// Redundant sign bits of x > 0: how far x shifts left before bit 30 is set (31 for x <= 0). A binary search: the device
// module has no count-leading-zeros helper. Used a few times a block at most.
INL int norm_bits(q31 x) {
    if (x <= 0) return 31;
    int n = 0;
    if (x < (1 << 15)) { n += 16; x <<= 16; }
    if (x < (1 << 23)) { n += 8; x <<= 8; }
    if (x < (1 << 27)) { n += 4; x <<= 4; }
    if (x < (1 << 29)) { n += 2; x <<= 2; }
    if (x < (1 << 30)) n += 1;
    return n;
}
// Redundant sign bits of x > 0 (norm_bits for x known positive): one instruction on the Blackfin (SIGNBITS), per sample.
INL int norm_pos(q31 x) { return __builtin_clrsb(x); }
// x << n (n 0 .. 31), saturating to 0x7fffffff / 0x80000000.
INL q31 sat_shlv(q31 v, int n) { return opxy::q31::shift_left(v, (u32)n); }

// x << 2 and x << 1, saturating to 0x7fffffff / 0x80000000.
// As saturating adds (v + v, twice for 2): the same value as the shift, and no register spent on its count.
INL q31 sat_shl1(q31 v) { return opxy::q31::add(v, v); }
INL q31 sat_shl2(q31 v) { const q31 d = opxy::q31::add(v, v); return opxy::q31::add(d, d); }
// Saturating left shift of a Q31 value by n (0..15), held at -Q1 below.
INL q31 sat_shl(q31 v, int n) {
    q31 lim = Q1 >> n;
    return v > lim ? Q1 : v < -lim ? -Q1 : v << n;
}
// sat_shl by a constant: the saturating shift, then held at -Q1 as sat_shl is.
template <int N> INL q31 sat_shlk(q31 v) {
    q31 r = opxy::q31::shift_left(v, N);
    return r + (r == (q31)0x80000000);                       // only 0x80000000 is below -Q1: no branch
}
// The saturating shift alone (0x80000000 left as it is: for an output, where -1 is as good as -Q1).
template <int N> INL q31 sat_shlk_out(q31 v) { return opxy::q31::shift_left(v, N); }
