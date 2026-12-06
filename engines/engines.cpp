// Synthlab engines: resonator, additive, barcode, ether, twist, gem (docs/ENGINES.md for what each knob does).
// Each one: a control routine once per 64-sample block (pitch, knob curves, coefficients, all in log2 through
// one exp2 table), then short sample loops with their state in registers, as stock's voices do.
// Change anything here, then run tools/test.sh: the golden test says whether any engine's sound changed.
#include "engines.h"

// Gem's anti-alias taper for an operator at increment inc, 20 (0.5 - f/fs)^4, Q30 (barcode and gem)
static inline q31 fm_nf(u32 inc) {
    if (inc >= 0x80000000u) return 0;
    q31 u = HALF - (q31)(inc >> 1);
    return mul(sq(sq(u)), QF(0.625)) << 4;
}
#define L2_FS Q16(15.428491)            // log2(44100)
#define L2_NYQ Q16(30.728)                    // log2 of ~18.3 kHz as a phase increment, Q16
#define NYQ_CAP 0x6a000000u             // ~18.3 kHz as a phase increment
#define HALF_CAP 0x3a000000u            // ~10 kHz: the half rate's top (resonator)
#define ADDITIVE_CAP 0x33ac0000u  // ~8.9 kHz: additive's, two semitones under (additive_set)

static void zero(void *p, int bytes) {
    u32 *w = (u32 *)p;
    for (int i = 0; i < bytes / 4; ++i) w[i] = 0;
}
// The segment of a knob split into n equal parts, and the fraction inside it (clamped at the top).
INL int seg_of(q31 v, int n, q31 *frac) {
    int i = stepn(v, n);
    if (i >= n) { *frac = Q1; return n - 1; }
    *frac = stepfrac(v, n);
    return i;
}
// sqrt(eps) for a ring time, as eps_t60 gives eps.
INL q31 sqrt_eps_t60(i32 t60) { return (q31)exp2s((Q16(18.36) - t60 + Q16(31)) >> 1, 0); }
// A half-sine mallet: increment and amplitude for a hit lasting 2^l2t seconds, its area held.
INL void mallet(i32 l2t, q31 level, u32 *inc, q31 *amp) {
    *inc = exp2s(Q16(32) - l2t - L2_FS, 0);                  // (at the half rate)
    if (*inc > 0x2aaaaaaau) *inc = 0x2aaaaaaau;              // at least three samples, or the pulse falls between them
    *amp = mul(mul(QF(0.9), (q31)*inc), level);
}

#define NOINL static __attribute__((noinline))
// To the output rate: the half-band's two allpass paths at the half rate (each 2 first-order sections; old Resonator's),
// the even outputs from one, the odd from the other. Worked at half scale, so no state overflows.
static const q31 HB_C[4] = { 291422081, 914074010, 1498467125, 1944787603 };
// (Q4 1: the input is at a quarter scale, as resonator sums it, so it is doubled, saturating, where the others are halved;
// Q4 2: at half scale already, as ether sums it.)
template <int Q4> NOINL q31 half_up(Half *z, const q31 *in, q31 *out) {
    q31 pk = 0;
    q31 h = z->h, a0 = z->a0, a1 = z->a1, b0 = z->b0, b1 = z->b1;
    const q31 c0 = HB_C[0], c1 = HB_C[1], c2 = HB_C[2], c3 = HB_C[3];
    for (int n = HB; n; --n) {
        const q31 s = Q4 == 1 ? adds(in[0], in[0]) : Q4 == 2 ? in[0] : in[0] >> 1; ++in;
        const q31 t0 = adds(mul(c0, subs(s, a0)), h), t1 = adds(mul(c2, subs(t0, a1)), a0);   // (saturating: a full-scale
        const q31 u0 = adds(mul(c1, subs(s, b0)), h), u1 = adds(mul(c3, subs(u0, b1)), b0);   // pulse swings the states past it)
        h = s; a0 = t0; a1 = t1; b0 = u0; b1 = u1;
        if (Q4 == 1) { out[0] = t1; out[1] = u1; out += 2;   // (rounded and doubled after: rs_pass, from the peak)
            const q31 ax = t1 ^ (t1 >> 31), ay = u1 ^ (u1 >> 31); pk = ax > pk ? ax : pk; pk = ay > pk ? ay : pk; continue; }
        out[0] = adds(t1, t1); out[1] = adds(u1, u1); out += 2;
    }
    z->h = h; z->a0 = a0; z->a1 = a1; z->b0 = b0; z->b1 = b1;
    return pk;
}
// ============================================================================
// 2. additive: additive, after Errorsmith's Razor.
//   shape  the source, through landmarks it slows into and out of (additive_shape): saw 00, square 10, a third pulse 23, an eighth
//          48, a hard sync climbing from 2 to 6 times the note (51 .. 87), the prime-numbered partials alone from 98. Every
//          source falls as 1/k^0.7 (a little brighter than a saw: the sheen)
//   growl  a resonant bump (+15 dB, a quarter octave wide) with 12 dB/octave above it (a quarter of that over the top two
//          octaves of the partials made: the sheen), harmonic 2 to the top; with growl low and
//          shape or twin up, the slope above the bump opens (up to .45 of the range) so they have harmonics to shape
//   twin   notches every P partials (squared: wide and deep), the first an octave above the bump, packing tighter to every 1.6
//   upper halves: each brightens its own way (additive_set): shape's primes ring out over the slope, growl's bump grows taller with a
//          second under it and a gentler slope, twin lifts the slope's start
//   plasma a front through the harmonics, set by the knob: 00 a few harmonics, the rest coming in from the bottom up
//          as it turns, each flashing (+9 dB) as the front nears it, to the full sound at 99. No movement of its own.
// Up to 128 harmonics, each with its own level, turned into a single-cycle table by an inverse FFT, the work spread as jobs over
// a round of 68 blocks (99 ms: so no block costs more than 2.6%) while the last table crossfades into the one before; a knob's
// move is heard over the next two rounds. The knobs only weigh partials, so nothing they do can move the pitch, ring or run
// away; the level holds because the total power is kept. A note's first table is built over its first 13 blocks (18.9 ms,
// silent).
// ============================================================================
#define L2_NYQ Q16(30.728)
INL int16_t clamp16(q31 v) { v = v < 32767 ? v : 32767; v = v > -32767 ? v : -32767; return (int16_t)v; }   // (MIN, MAX: no branch)
// plasma (zap in the code, its first name): a front through the harmonics, set by the knob (no movement): those under it in, flashing as they near it, those over
// it out. From 00 (where 16 was: a few harmonics) to 1.5 octaves past the top partial at 99 (the full sound, the flash all but faded).
// Octaves over the fundamental (Q16), so it takes the same share of every note's harmonics.
static void additive_zap(Additive *s, q31 m, i32 lK) {         // (the knob from 16 on: under that the fundamental is nearly
    m = QF(16.0 / 99) + mul(m, QF(83.0 / 99));                // alone, and the other knobs had nothing to shape)
    s->set.zF = Q16(0.8) + mul(lK - Q16(0.5), m);
}
// A knob's upper half, eased in: 0 to 50, then (2 (v - 1/2))^2 to 1 at 99.
INL q31 upper_half(q31 v) { return v > HALF ? sq((v - HALF) << 1) : 0; }
INL int additive_same(const AdditiveSet *a, const AdditiveSet *b) {
    return a->K == b->K && a->lg == b->lg && a->c == b->c && a->cs == b->cs && a->wi == b->wi && a->wf == b->wf &&
           a->wfe == b->wfe && a->pw == b->pw && a->sr == b->sr && a->cstep == b->cstep && a->zF == b->zF;
}
// e^-(d/w)^2, w 0.28 octave, for |d| under an octave (Q16 octaves)
INL q31 additive_gauss(i32 d) {
    i32 uu = mul(d < 0 ? -d : d, QF(0.2232)) << 4;           // |d| / w, Q16
    if (uu >= Q16(3.9)) return 0;
    int gi = uu >> 12;
    q31 gf = (uu & 0xfff) << 19;
    return GAUSS[gi] + mul(GAUSS[gi + 1] - GAUSS[gi], gf);
}
// The first k in lo .. hi - 1 whose log2 is over l (hi if none).
NOINL int additive_kb(i32 l, int lo, int hi) {
    int k = l < 0 ? lo : l >= Q16(8) ? hi : (int)exp2s(l, 0) + 1;   // (about 2^l, then a step along LOG2K at most)
    k = k < lo ? lo : k > hi ? hi : k;
    while (k > lo && LOG2K[k - 1] > l) --k;
    while (k < hi && LOG2K[k] <= l) ++k;
    return k;
}
// How far x is from a to b, 0 .. 1 (Q31; k64 is 1 / (64 (b - a)), Q31, so b - a at least 1/64): flat before a and after b.
INL q31 additive_t(q31 x, q31 a, q31 b, q31 k64) {
    x = x < a ? a : x > b ? b : x;
    const q31 t = mul(x - a, k64);
    return t < (Q1 >> 6) ? t << 6 : Q1;
}
INL q31 additive_ease(q31 t) { const q31 t2 = sq(t); return t2 + (mul(t2, Q1 - t) << 1); }   // 3t^2 - 2t^3
#define ADDITIVE_T(x, a, b) additive_t(x, QF(a), QF(b), QF(1.0 / (64 * ((b) - (a)))))
// Each zone's pacing: t at 0, 1/16 .. 1 of the way, fitted to its measured travel (the mean change in 1/6-octave band levels,
// within 35 dB of the loudest, notes C2 C3 C4; half the weight on the starting sound, half on three others) so every step moves
// about as much, slowing over the last three steps into each landmark (to a tenth: it eases in and out rather than stopping).
static const q31 ADDITIVE_W[6][17] = {
    { QF(0.0000), QF(0.0081), QF(0.0233), QF(0.0458), QF(0.0755), QF(0.1130), QF(0.1595), QF(0.2119), QF(0.2712), QF(0.3337), QF(0.4017), QF(0.4765), QF(0.5412), QF(0.5954), QF(0.6440), QF(0.6859), Q1 },   // saw to square
    { QF(0.0000), QF(0.0808), QF(0.1212), QF(0.1645), QF(0.2235), QF(0.2788), QF(0.3366), QF(0.3866), QF(0.4384), QF(0.4995), QF(0.5559), QF(0.6159), QF(0.6804), QF(0.7637), QF(0.8372), QF(0.8983), Q1 },   // square to third
    { QF(0.0000), QF(0.0248), QF(0.0738), QF(0.1344), QF(0.1896), QF(0.2476), QF(0.3037), QF(0.3606), QF(0.4199), QF(0.4852), QF(0.5571), QF(0.6204), QF(0.6848), QF(0.7550), QF(0.8538), QF(0.9450), Q1 },   // third to eighth
    { QF(0.0000), QF(0.0188), QF(0.0356), QF(0.0497), QF(0.0680), QF(0.0906), QF(0.1204), QF(0.1593), QF(0.2086), QF(0.2696), QF(0.3391), QF(0.4197), QF(0.5079), QF(0.6057), QF(0.7211), QF(0.8582), Q1 },   // the eighth to the sync
    { QF(0.0000), QF(0.1450), QF(0.2116), QF(0.2667), QF(0.3162), QF(0.3622), QF(0.4005), QF(0.4385), QF(0.4726), QF(0.5066), QF(0.5416), QF(0.5785), QF(0.6215), QF(0.6755), QF(0.7344), QF(0.8162), Q1 },   // the sync's climb
    { QF(0.0000), QF(0.0655), QF(0.1172), QF(0.1620), QF(0.2028), QF(0.2421), QF(0.2822), QF(0.3242), QF(0.3708), QF(0.4260), QF(0.4938), QF(0.5887), QF(0.6942), QF(0.7835), QF(0.8863), QF(0.9618), Q1 },   // the sync to the primes
};
INL q31 additive_w(q31 t, const q31 *w) {                   // (exactly 1 at the end: the sync's crossfade must finish)
    const int i = t >> 27; return t == Q1 ? Q1 : w[i] + mul(w[i + 1] - w[i], (t & 0x07ffffff) << 4); }
#define ADDITIVE_TW(x, a, b, z) additive_w(ADDITIVE_T(x, a, b), ADDITIVE_W[z])
// shape's zones, each sized by how much it changes: 00 saw; the even partials fade to the square at 10; the pulse narrows to a
// third at 23 and an eighth at 48; a hard sync's spectrum takes over (48 .. 51) and its slave climbs from 2 to 6 times the note
// (51 .. 87); it gives way to only the prime-numbered partials (87 .. 98), alone from 98. The landmarks are points the motion
// slows into and out of, not held stretches.
static void additive_shape(AdditiveSet *z, q31 x) {
    i32 lr = Q16(1);                                          // the sync's slave, log2 of its ratio
    if (x < QF(0.10)) {                                       // saw to square: the even partials' share
        const q31 e = ADDITIVE_TW(x, 0.02, 0.10, 0);
        z->wi = 0; z->wf = 0; z->wfe = mul(Q1 - e, exp2q(-mul(Q16(4), e)));
    } else if (x < QF(0.48)) {                                // the pulse, w 1/2 to 1/3 to 1/8 (partial k weighs |sin(pi k w)|):
        const q31 t = ADDITIVE_TW(x, 0.23, 0.48, 2);          // 1 / w climbs 2 to 3 eased in and out, then 3 to 8 half eased
        const i32 n = Q16(2) + mul(Q16(1), additive_ease(ADDITIVE_TW(x, 0.10, 0.23, 1))) +
                      mul(Q16(5), (t >> 1) + (additive_ease(t) >> 1));
        z->wi = 1; z->wf = 0; z->wfe = 0; z->pw = (0x80000000u / (u32)(n >> 8)) << 8;
    } else if (x < QF(0.87)) {                                // the eighth pulse (wfe) gives way to the sync (wf), which climbs
        z->wi = 2; z->wf = ADDITIVE_TW(x, 0.48, 0.51, 3); z->wfe = Q1 - z->wf;
        const q31 t = ADDITIVE_TW(x, 0.51, 0.87, 4);          // (2t - t^2: each step moves the slave's upper partials further
        lr += mul(Q16(3.17), t - (sq(t) >> 1));                // the higher it is)
    } else {                                                  // the sync (wfe: fading evenly in dB) gives way to the primes (wf)
        const q31 q = ADDITIVE_TW(x, 0.87, 0.98, 5);
        z->wi = 3; z->wf = q; z->wfe = mul(Q1 - q, exp2q(-mul(Q16(4), q)));
        lr = Q16(2.585);
    }
    if (z->wi != 1) z->pw = 1u << 28;                         // (the eighth, for zone 2)
    z->sr = (i32)exp2s(Q16(16) + lr, 0); z->sir = (i32)exp2s(Q16(16) - lr, 0);
}
// The settings for one table.
NOINL void additive_set(Additive *s, const q31 *p, u32 inc) {
    AdditiveSet *z = &s->set;
    int K = (int)(NYQ_CAP / inc);                             // the knobs span the partials to ~18 kHz,
    if (K > BK) K = BK;
    if (K < 1) K = 1;
    // those to ~8.9 kHz are made (it plays at the half rate: two semitones under ~10 kHz, so a bend up to a table's next build
    // stays under the half rate's 11 kHz). A table plays from the end of its round to the end of the next, so while the note is
    // rising (a glide, a bend) the partials made are those under 8.9 kHz where it will be by then: as far again as it rose this
    // last round, twice (up to two octaves). Held or falling, the note's own.
    const i32 dx = s->nx - s->px;
    s->px = s->nx; s->rise = dx > Q16(1.0 / 12);
    i32 xk = dx > 0 ? s->nx + (dx > Q16(1) ? Q16(2) : dx << 1) : s->nx;
    if (xk > Q16(31.5)) xk = Q16(31.5);
    int Kh = (int)(ADDITIVE_CAP / (xk == s->nx ? inc : exp2s(xk, 0)));
    z->K = Kh > K ? K : Kh < 1 ? 1 : Kh;
    z->lg = z->K > BK / 2 ? 9 : 8;                            // a 256-point table holds up to 64 partials
    additive_shape(z, p[0]);
    i32 lK = LOG2K[K];
    i32 c_lo = Q16(1), c_hi = lK - Q16(0.25);
    if (c_hi < c_lo + Q16(0.5)) c_hi = c_lo + Q16(0.5);
    z->c = c_lo + mul(c_hi - c_lo, p[1]);
    // with tone low, as shape or phase leaves 00 the slope above the bump starts higher (the bump stays where it is), by less the
    // higher the bump; none at 99
    q31 u = p[0] > p[2] ? p[0] : p[2], lo = Q1 - p[1];
    // the upper halves of tone and shape open it up (eased in: (2 (v - 1/2))^2, so the lower halves are as they were), each its
    // own way: tone makes the bump taller (+15 to +21 dB), brings in a second bump 1.25 octaves under it (half its height: a
    // vowel's two formants) and eases the slope to 6 dB/octave (and gives each note its bite: additive_bite); shape's
    // primes fall less steeply (1/k to 1/k^0.6 through the last third) and the slope above the bump eases on them alone (to 3
    // dB/octave), so they ring out over it
    const q31 ut = upper_half(p[1]);
    z->cs = z->c + mul(c_hi - c_lo, mul(QF(0.45), mul(u, sq(lo))));
    if (z->cs > lK) z->cs = lK;
    s->bb = (Q1 >> 3) - (ut >> 4);                            // the floor under the bump: 1/8 to 1/16
    s->b2 = mul(QF(0.3125), ut);                              // the second bump's height (the first's 0.625)
    s->sk = Q1 - (ut >> 1);                                   // the slope, 12 to 6 dB/octave
    s->skp = s->sk - mul(s->sk - QF(0.25), z->wi == 3 ? z->wf : 0);   // the slope on the primes: theirs eases to 3 dB/octave as they come in
    i32 lP0 = z->c + Q16(1);                                  // phase: the first notch an octave above the bump
    if (lP0 > lK) lP0 = lK;
    if (lP0 < Q16(2.5)) lP0 = Q16(2.5);
    z->cstep = exp2s(Q16(32) - (lP0 + mul(Q16(0.678) - lP0, p[2])), 0);   // one comb cycle every P partials
    additive_zap(s, p[3], lK);
    z->zq = exp2s(Q16(31) - z->zF, 0);                       // 2^(31 - zF): k zq is k 2^-zF in Q31 (the zap's flash)
}
// Where the slope eases (to a quarter: the sheen): its top two octaves, or from its start if that is higher (log2 partial, Q16).
INL i32 additive_la(const AdditiveSet *z) { const i32 l = LOG2K[z->K] - Q16(2); return l > z->cs ? l : z->cs; }
// Where each of the partials' factors starts and ends, found once for the table (each chunk of them keeps to its own).
NOINL void additive_bounds(Additive *s) {
    const AdditiveSet *z = &s->set;
    const int K1 = z->K + 1;
    s->kz = additive_kb(z->zF - 1, 2, K1 > 2 ? K1 : 2);       // the zap's front (from it on, nothing), its ramp's start
    s->kr = additive_kb(z->zF - Q16(0.2), 2, s->kz);
    s->kb0 = additive_kb(z->c - Q16(0.73), 1, K1); s->kb1 = additive_kb(z->c + Q16(0.73) - 1, s->kb0, K1);    // the bump
    const i32 c2 = z->c - Q16(1.25);                          // tone's second bump (up to the first's start)
    s->kc0 = additive_kb(c2 - Q16(0.73), 1, s->kb0); s->kc1 = additive_kb(c2 + Q16(0.73) - 1, s->kc0, s->kb0);
    s->ksl = additive_kb(z->cs, 1, K1);                       // the slope's start
    s->ka = additive_kb(additive_la(z), s->ksl, K1);          // its top two octaves (or from its start, if that is higher)
}
// a 2^-y (y Q16, at least 1: 2^-1/65536), a cubic for the fraction
INL q31 additive_dn(q31 a, i32 y) {
    y = y > 1 ? y : 1;
    const i32 ny = -y;
    const q31 x = (ny & 0xffff) << 15;
    const u32 r = (1u << 30) + (u32)mul(746373472 + mul(244443166 + mul(82739821, x), x), x);   // 2^x, Q30
    return mul(a, (q31)(r >> ~(ny >> 16)));
}
// shape's sync at partial k (additive_part): kr = k / r (Q16), sw = r / 1.2 (Q16), flo the floor under the slave's first
INL q31 additive_sy(u32 kr, i32 sw, q31 flo) {
    const int m = (int)(kr >> 16);
    const i32 d1 = mul((i32)(kr & 0xffff) << 15, sw);
    int i1 = d1 >> 12, i2 = (sw - d1) >> 12; i1 = i1 < 64 ? i1 : 64; i2 = i2 < 64 ? i2 : 64;
    return (mul(INV_K[m], GAUSS[i1]) >> 1) + (mul(INV_K[m + 1], GAUSS[i2]) >> 1) + (flo & -(q31)(m == 0));
}
INL int bk_in(int k, int lo, int hi) { return k < lo ? lo : k > hi ? hi : k; }   // (a factor's start, kept to a chunk)
// Partials k0 .. k1 - 1: their levels into s->a. Each factor is a pass of its own over just the partials it touches, so every
// loop is short and keeps its values in registers: the source (WI: which third of shape), phase's comb, the zap's flash and
// its ramp, the bump (and tone's second, B2), the slope above the bump. Past the zap's front a partial is 0 and costs
// nothing more. The zap's flash, 2^-2dx at dx = zF - log2 k past the front, is (k 2^-zF)^2: a square, no exp2.
template <int WI, int B2> static __attribute__((noinline)) void additive_part(Additive *s, int k0, int k1) {
    const AdditiveSet *z = &s->set;
    q31 *a = s->a;
    const q31 wfe = z->wfe, wf = z->wf;
    const i32 zF = z->zF;
    const int kz = s->kz;                                     // the zap's front: from it on, nothing (the fundamental always sounds)
    const int ke = k1 < kz ? k1 : kz;
    for (int k = ke > k0 ? ke : k0; k < k1; ++k) a[k] = 0;
    if (ke <= k0) return;
    {                                                         // the source
        q31 *p = a + k0;
        if (WI == 0) for (int k = k0; k < ke; ++k) *p++ = mul((k & 1) ? Q1 : wfe, INV_K[k]);              // saw to square
        else if (WI == 1) {
            const u32 pw = z->pw; u32 pph = (u32)k0 * pw;
            for (int k = k0; k < ke; ++k, pph += pw) *p++ = mul(absq(sin_fast(pph)), INV_K[k]);           // the pulse narrows
        } else if (WI == 3 && wfe == 0) {                     // the primes alone (97 on)
            for (int k = k0; k < ke; ++k) *p++ = mul(wf & -(q31)ADDITIVE[k], INV_K[k] + mul(INV_KPD[k], wf));
        } else {
            // the sync: a slave saw r times the note, restarted every cycle. Its partials (1/m^0.7 at m r, m = 1, 2, ..) each
            // spread over the note's (e^-(d/1.2)^2, d partials away; k lies between the slave's m and m + 1), with a floor
            // (0.7 / r) under the first, all at half (under 0.81). Zone 2: with the eighth pulse (wfe; from 75 the sync alone);
            // zone 3: with the primes (wf).
            const i32 sw = mul(z->sr, QF(1 / 1.2)), sir = z->sir;   // (r / 1.2: d / 1.2 in 16ths is GAUSS's step)
            const q31 flo = mul(QF(0.35), sir << 15);
            u32 kr = (u32)k0 * (u32)sir;
            const u32 pw = z->pw; u32 pph = (u32)k0 * pw;
            // (where it crossfades the ratio holds, 2 then 6: its levels are tables, SYNC_LO and SYNC_HI)
            if (WI == 2 && wfe == 0) for (int k = k0; k < ke; ++k, kr += sir) *p++ = additive_sy(kr, sw, flo);
            else if (WI == 2) for (int k = k0; k < ke; ++k, pph += pw)
                *p++ = mul(SYNC_LO[k], wf) + mul(mul(absq(sin_fast(pph)), INV_K[k]), wfe);
            else for (int k = k0; k < ke; ++k)
                *p++ = mul(SYNC_HI[k], wfe) + mul(wf & -(q31)ADDITIVE[k], INV_K[k] + mul(INV_KPD[k], wf));   // (no branch)
        }
    }
    {                                                         // the bump: bb + 0.625 e^-(d/w)^2 (and the second, b2 high, 1.25
        const q31 bb = s->bb;                                 // octaves under), bb alone elsewhere
        const i32 c = z->c;
        const int b0 = bk_in(s->kb0, k0, ke), b1 = bk_in(s->kb1, b0, ke);
        int c0 = b0;
        if (B2) {
            const i32 c2 = c - Q16(1.25);
            c0 = bk_in(s->kc0, k0, b0);
            const int c1 = bk_in(s->kc1, c0, b0);
            const q31 h2 = s->b2;
            for (int k = c0; k < c1; ++k) a[k] = mul(a[k], bb + mul(additive_gauss(LOG2K[k] - c2), h2));
            for (int k = c1; k < b0; ++k) a[k] = mul(a[k], bb);
        }
        for (int k = k0; k < c0; ++k) a[k] = mul(a[k], bb);
        for (int k = b0; k < b1; ++k) a[k] = mul(a[k], bb + mul(additive_gauss(LOG2K[k] - c), QF(0.625)));
        for (int k = b1; k < ke; ++k) a[k] = mul(a[k], bb);
    }
    {                                                         // phase's comb, squared
        const u32 cstep = z->cstep; u32 cph = (u32)(k0 - 1) * cstep + 0x40000000u;
        q31 *p = a + k0;
        for (int k = ke - k0; k; --k, cph += cstep) { const q31 cg = (Q1 >> 1) + (sin_fast(cph) >> 1); *p = mul(*p, mul(cg, cg)); ++p; }
    }
    {                                                         // the zap: a quarter at most, each harmonic in over 0.2 octave of its
        const int j0 = k0 > 1 ? k0 : 2;                       // travel, flashing (+9 dB) and settling over 0.5 (the fundamental a
        if (k0 == 1) a[1] = mul(a[1], Q1 >> 2);               // quarter)
        const u32 zq = z->zq; u32 q = (u32)j0 * zq;
        for (int k = j0; k < ke; ++k, q += zq) {
            const q31 qq = q > 0x7fffffffu ? Q1 : (q31)q;
            a[k] = mul(a[k], (Q1 >> 2) + (mul(qq, qq) >> 1));
        }
        for (int k = bk_in(s->kr, j0, ke); k < ke; ++k) a[k] = mul(a[k], (q31)((zF - LOG2K[k]) * 163840));   // dx / 0.2
    }
    {                                                         // the slope: 2^-y, y = 2 (log2 k - cs) x the slope, then a quarter as
        const i32 cs = z->cs, ca = cs - mul(additive_la(z), QF(0.75));   // steep over its top two octaves: 2 (log2 k / 4 - ca) x it
        const q31 sk = s->sk, skp = s->skp;
        const int kl = bk_in(s->ksl, k0, ke), ka = bk_in(s->ka, kl, ke);
        for (int k = kl; k < ka; ++k) {                       // (the primes' own slope in zone 3: no table to fetch, no branch)
            const q31 sl = WI == 3 ? sk + ((skp - sk) & -(q31)ADDITIVE[k]) : sk;
            a[k] = additive_dn(a[k], mul((LOG2K[k] - cs) << 1, sl));
        }
        for (int k = ka; k < ke; ++k) {
            const q31 sl = WI == 3 ? sk + ((skp - sk) & -(q31)ADDITIVE[k]) : sk;
            a[k] = additive_dn(a[k], mul(((LOG2K[k] >> 2) - ca) << 1, sl));
        }
    }
}
NOINL void additive_partials(Additive *s, int k0, int k1) {
    if (k1 <= k0) return;
    const int wi = s->set.wi, b2 = s->b2 != 0;
    if (wi == 0) (b2 ? additive_part<0, 1> : additive_part<0, 0>)(s, k0, k1);
    else if (wi == 1) (b2 ? additive_part<1, 1> : additive_part<1, 0>)(s, k0, k1);
    else if (wi == 2) (b2 ? additive_part<2, 1> : additive_part<2, 0>)(s, k0, k1);
    else (b2 ? additive_part<3, 1> : additive_part<3, 0>)(s, k0, k1);
}
// The table's level: additive_fill1 finds the loudest over the fundamental, the shift that brings the loudest up near half
// (the partials can be small: the bump's headroom, zap's gate), safe bass (as Razor's: the fundamental never under 0.7 of the
// loudest partial) and the level G from their power; additive_pre then scales each partial as it takes it (the shift, G and the
// interpolation's droop undone).
NOINL void additive_fill1(Additive *s) {
    const AdditiveSet *z = &s->set;
    const int K = z->K;
    q31 *a = s->a;
    q31 top = 0;                                              // the loudest over the fundamental
    { const q31 *p = a + 2; for (int k = K - 1; k > 0; --k) { const q31 v = *p++; top = v > top ? v : top; } }
    const q31 tp = a[1] > top ? a[1] : top;
    int n = tp > 0 ? norm_bits(tp) - 1 : 0; n = n > 0 ? n : 0;
    top <<= n;
    q31 a1 = a[1] << n;
    if (a1 < mul(top, QF(0.7))) a1 = mul(top, QF(0.7));
    s->fn = n; s->fa1 = a1; s->ftop = a1 > top ? a1 : top;
}
NOINL void additive_fill2(Additive *s) {                      // (the power, a job of its own)
    const int K = s->set.K, n = s->fn;
    const q31 *a = s->a, a1 = s->fa1;
    q31 S = mul(a1, a1) >> 2;
    { const q31 *p = a + 2; for (int k = K - 1; k > 0; --k) { const q31 v = *p++ << n; S += mul(v, v) >> 2; } }
    if (S < 0x100000) S = 0x100000;
    Recip ri = recip(sqrt_q31(S));
    q31 G = mul(QF(0.07775), ri.m);                          // 0.311 / sqrt(4 S'), Q28, at half
    const int gs = ri.sh > 5 ? 5 : ri.sh;
    s->fg = gs >= 1 ? G << (gs - 1) : G >> 1;
}
// count butterflies (a at x, b half points on), the data stepping by step points and the twiddles by ts: out of line and
// counted down, so the compiler keeps a hardware loop. Points are (re, im) side by side, as are the twiddles (cos, sin).
static __attribute__((noinline)) void fft_run(q31 *x, int half, int step, const q31 *tw, int ts, int count) {
    q31 *a = x, *b = x + 2 * half;
    const int st2 = 2 * step, ts2 = 2 * ts;
    for (int n = count; n; --n) {
        q31 c = tw[0], sn = tw[1], xr = b[0], xi = b[1];
        q31 tr = (mul(xr, c) - mul(xi, sn)) >> 1, ti = (mul(xr, sn) + mul(xi, c)) >> 1;
        q31 ar = a[0] >> 1, ai = a[1] >> 1;
        a[0] = ar + tr; a[1] = ai + ti; b[0] = ar - tr; b[1] = ai - ti;
        a += st2; b += st2; tw += ts2;
    }
}
// Two radix-2 stages at once (st and st + 1: a radix-4 pass) of an inverse FFT, its butterflies b0 .. b1 - 1 (of n / 4; each
// four points h = 2^st apart, in groups of 4h): the four transforms of h under it (at 0, h, 2h and 3h: the points 0, 2, 1 and 3
// mod 4) times w^0, w^2j, w^j and w^3j (w = e^(2 pi i / 4h)) are T0 .. T3, then X_j = T0 + T1 + T2 + T3, X_j+h = T0 - T1 +
// i (T2 - T3), X_j+2h = T0 + T1 - T2 - T3, X_j+3h = T0 - T1 - i (T2 - T3): quartered, the two stages' halvings. The twiddles
// from TW128, a 128-point transform's (the largest).
template <int ST> NOINL void fft_r4(q31 *x, int b0, int b1) {
    const int h = 1 << ST, hw = 2 * h;                        // (hw: h in words)
    if (ST == 0) {                                            // all twiddles 1
        q31 *p = x + 8 * b0;
        for (int b = b1 - b0; b; --b, p += 8) {
            const q31 t0r = p[0] >> 2, t0i = p[1] >> 2, t1r = p[2] >> 2, t1i = p[3] >> 2;
            const q31 t2r = p[4] >> 2, t2i = p[5] >> 2, t3r = p[6] >> 2, t3i = p[7] >> 2;
            const q31 sr = t0r + t1r, si = t0i + t1i, dr = t0r - t1r, di = t0i - t1i;
            const q31 er = t2r + t3r, ei = t2i + t3i, fr = t2r - t3r, fi = t2i - t3i;
            p[0] = sr + er; p[1] = si + ei; p[4] = sr - er; p[5] = si - ei;
            p[2] = dr - fi; p[3] = di + fr; p[6] = dr + fi; p[7] = di - fr;
        }
        return;
    }
    int j = b0 & (h - 1);
    q31 *p = x + 2 * ((b0 >> ST) * 4 * h + j);
    const q31 *w0 = TW_R4 + (ST == 2 ? 0 : 24), *w = w0 + 6 * j;   // w^j, w^2j, w^3j side by side
    for (int b = b1 - b0; b; --b) {
        const q31 c1 = w[0], s1 = w[1], c2 = w[2], s2 = w[3], c3 = w[4], s3 = w[5];
        q31 xr = p[hw], xi = p[hw + 1];
        const q31 t1r = (mul(xr, c2) - mul(xi, s2)) >> 2, t1i = (mul(xr, s2) + mul(xi, c2)) >> 2;
        xr = p[2 * hw]; xi = p[2 * hw + 1];
        const q31 t2r = (mul(xr, c1) - mul(xi, s1)) >> 2, t2i = (mul(xr, s1) + mul(xi, c1)) >> 2;
        xr = p[3 * hw]; xi = p[3 * hw + 1];
        const q31 t3r = (mul(xr, c3) - mul(xi, s3)) >> 2, t3i = (mul(xr, s3) + mul(xi, c3)) >> 2;
        const q31 t0r = p[0] >> 2, t0i = p[1] >> 2;
        const q31 er = t2r + t3r, ei = t2i + t3i, fr = t2r - t3r, fi = t2i - t3i;
        const q31 sr = t0r + t1r, si = t0i + t1i, dr = t0r - t1r, di = t0i - t1i;
        p[0] = sr + er; p[1] = si + ei; p[2 * hw] = sr - er; p[2 * hw + 1] = si - ei;
        p[hw] = dr - fi; p[hw + 1] = di + fr; p[3 * hw] = dr + fi; p[3 * hw + 1] = di - fr;
        if (++j == h) { j = 0; p += 3 * hw + 2; w = w0; } else { p += 2; w += 6; }
    }
}
// The last radix-2 stage of a 128-point inverse FFT (its one group), butterflies j0 .. j1 - 1 of its 64.
NOINL void fft_r2last(q31 *x, int j0, int j1) { fft_run(x + 2 * j0, 64, 1, TW128 + 2 * j0, 1, j1 - j0); }
// The table is the sine series t(n) = sum a_k sin(2 pi k n / N) / 2^15 (N = 2^lg points), odd about its middle: its first half
// is a sine transform of L = N/2 points, done (as Numerical Recipes' sinft) by a real FFT of L, itself a complex FFT of H = L/2:
// half the points of a plain real inverse FFT of N, and a quarter of its butterflies' work.
// additive_pre (in chunks, k0 .. k1 - 1 of 1 .. L/2 - 1): the transform's input, y_j = sin(pi j / L) (a_j + a_(L-j)) + (a_j - a_(L-j))
// / 2: a_k is 0 past L / 2, so each k < L / 2 gives y_k = s b + b / 2 and y_(L-k) = s b - b / 2 (s = sin(pi k / L), b = a_k), and
// y_(L/2) = 2 a_(L/2) (the first chunk). Brought up so the loudest is near 2^28 (the FFT's halvings then lose nothing the table
// keeps: the odd points are a running sum, which would gather their rounding), and packed straight into their places as
// z_m = y_2m - i y_2m+1 (conjugated: the FFT runs inverse) in bit-reversed order.
NOINL void additive_pre(Additive *s, int k0, int k1) {
    const int lg = s->set.lg, L = 1 << (lg - 1), st = 1 << (9 - lg), dsh = 9 - lg, K = s->set.K, fn = s->fn;
    const uint8_t *at = lg == 9 ? PRE_AT9 : PRE_AT8;         // (where y_k goes)
    const q31 G = s->fg, *a = s->a; q31 *z = s->ri;
    if (k0 == 1) {                                            // the shift: from the loudest at the largest droop's undoing (it
        const q31 bd = mul(mul(s->ftop, G) << 3, DROOP[K << dsh]);   // grows with k), a bound on the loudest partial
        int n = norm_bits(bd) - 2; n = n < 0 ? 0 : n;         // (the loudest << n under 2^29)
        s->tn = n;
        z[0] = 0;
        z[at[L / 2]] = L / 2 <= K ? (mul(mul(a[L / 2] << fn, G) << 3, DROOP[(L / 2) << dsh]) << n) << 1 : 0;
        const q31 b = mul(mul(s->fa1, G) << 3, DROOP[1 << dsh]) << n, m = mul(SIN256[st], b), h = b >> 1;   // the fundamental
        z[at[1]] = -(m + h); z[at[L - 1]] = h - m;            // (floored), k = 1: odd
        k0 = 2;
    }
    const int n = s->tn, ke = k1 < K + 1 ? k1 : K + 1;
    for (int odd = 0; odd < 2; ++odd) {                       // even k: the real parts; odd: the imaginary (conjugated)
        const int k = (k0 & 1) == odd ? k0 : k0 + 1, c = (ke - k + 1) >> 1;
        const q31 sg = -odd;                                  // (x ^ sg) - sg: x, or -x for the odd
        if (c > 0) {
            const q31 *ap = a + k, *sp = SIN256 + k * st, *dr = DROOP + (k << dsh); const int ss = 2 * st, ds = 2 << dsh;
            const uint8_t *ia = at + k, *ib = at + L - k;
            int i1 = *ia, i2 = *ib;                           // (each index fetched a step ahead, so its address is ready)
            for (int j = c; j; --j) {
                ia += 2; ib -= 2;
                const int n1 = *ia, n2 = *ib;
                const q31 b = mul(mul(*ap << fn, G) << 3, *dr) << n, m = mul(*sp, b), h = b >> 1;
                ap += 2; sp += ss; dr += ds;
                z[i1] = ((m + h) ^ sg) - sg; z[i2] = ((m - h) ^ sg) - sg;
                i1 = n1; i2 = n2;
            }
        }
    }
    for (int k = ke > k0 ? ke : k0; k < k1; ++k) { z[at[k]] = 0; z[at[L - k]] = 0; }   // (no partials past K)
}
// additive_out (in chunks, m0 .. m1 - 1 of 0 .. H - 1, in order): the FFT's output (W_m = conj(Z_m) / H) untangled into the real
// FFT's R_m + i I_m, m and H - m together (they share their points and their twiddle, cos(2 pi (H - m) / L) = -cos(2 pi m / L):
// m's used at once, H - m's kept in its place for when its turn comes), then the series, t(2m) = -I_m, t(1) = R_0 / 2,
// t(2m + 1) = t(2m - 1) + R_m, the second half t(N - n) = -t(n), rounded, into table t; its peak kept for the headroom.
#define ADDITIVE_PUT(R, I) { odd += (R); \
    const i32 ve = clamp16((rd - (I)) >> sh), vo = clamp16((odd + rd) >> sh); \
    te[0] = (int16_t)ve; te[1] = (int16_t)vo; tb[0] = (int16_t)-ve; tb[-1] = (int16_t)-vo; te += 2; tb -= 2; \
    const i32 ae = ve < 0 ? -ve : ve, ao = vo < 0 ? -vo : vo; pk = ae > pk ? ae : pk; pk = ao > pk ? ao : pk; }
NOINL void additive_out(Additive *s, int16_t *t, int m0, int m1) {
    const int lg = s->set.lg, L = 1 << (lg - 1), H = L / 2, d = 2 << (9 - lg), sh = 17 - lg + s->tn;
    q31 *w = s->ri; const q31 rd = (q31)1 << (sh - 1);
    i32 pk = s->pk, odd = s->po;
    int16_t *te = t + 2 * m0, *tb = t + 2 * L - 2 * m0;
    if (m0 == 0) {                                            // m = 0: R_0 = 2 (p - q), I_0 = 0
        t[0] = 0; t[L] = 0; t[2 * L] = 0;                    // (and the guard)
        pk = 1; odd = (w[0] >> 1) - (w[1] >> 1);             // (R_0 / 2)
        const i32 vo = clamp16((odd + rd) >> sh);
        te[1] = (int16_t)vo; tb[-1] = (int16_t)-vo;
        const i32 ao = vo < 0 ? -vo : vo; pk = ao > pk ? ao : pk;
        te += 2; tb -= 2; m0 = 1;
    }
    if (m0 < H / 2) {
        const int e = m1 < H / 2 ? m1 : H / 2;
        const q31 *cp = SIN256 + 128 - d * m0, *sp = SIN256 + d * m0;   // cos(2 pi m / L), sin(2 pi m / L)
        q31 *wa = w + 2 * m0, *wb = w + 2 * (H - m0);
        for (int m = e - m0; m > 0; --m, cp -= d, sp += d, wa += 2, wb -= 2) {
            const q31 pr = wa[0] >> 1, qi = wa[1] >> 1, ur = wb[0] >> 1, vi = wb[1] >> 1, cs = *cp, sn = *sp;
            const q31 er = pr + ur, ei = vi - qi, orr = -(qi + vi), oi = ur - pr;
            const q31 co = mul(cs, orr), so = mul(sn, oi), ci = mul(cs, oi), sr = mul(sn, orr);
            wb[0] = er - co - so; wb[1] = ci - ei - sr;       // (H - m's, for later: p, q and u, v trade places, cos turns over)
            ADDITIVE_PUT(er + co + so, ei + ci - sr);
        }
        if (m0 < e) m0 = e;
    }
    if (m0 == H / 2 && m1 > H / 2) {                          // m = H / 2: its pair is itself, cos 0, sin 1
        const q31 pr = w[H] >> 1, qi = w[H + 1] >> 1;
        ADDITIVE_PUT(pr + pr, qi + qi);
        m0 = H / 2 + 1;
    }
    { const q31 *wa = w + 2 * m0; for (int m = m1 - m0; m > 0; --m, wa += 2) ADDITIVE_PUT(wa[0], wa[1]); }   // (kept)
    s->pk = pk; s->po = odd;
}
// The same, played: each sample at the level g ramps to (o: the output, at the half rate), the crossfade x stepping dx a sample
// (with the reese, at the level times the rest of its share: its second read is added after). One table alone (additive_play1:
// nothing building, so both sides of the crossfade are it) is one read; the usual crossfade, both tables one size LG over a round,
// has its own loop (the size and the step constants); the rest (additive_play2v: tables of two sizes, across a crossfade where a
// glide or bend took the note over ~139 Hz, or a crossfade over half a round, rising) the same with them in registers. Each read
// on to the guard point after the last, so no wrap, and each read's address worked out a sample ahead (on the Blackfin an
// address register used just after it is set stalls).
#define ADDITIVE_RDV(T, U, P, X, Y) { const u32 i0 = (P) >> (32 - LG), f = ((P) << LG) >> 17; const i32 a0 = (T)[i0]; \
    const u32 j0 = (P) >> (32 - LB), h = ((P) << LB) >> 17; const i32 b0 = (U)[j0]; \
    const i32 ya = a0 + ((((T)[i0 + 1] - a0) * (i32)f) >> 15), yb = b0 + ((((U)[j0 + 1] - b0) * (i32)h) >> 15); Y = ya + (((yb - ya) * (X)) >> 15); }
#define ADDITIVE_ROUND 68                                     // a round: blocks to a table (99 ms)
#define ADDITIVE_DX (32768 / (ADDITIVE_ROUND * HB))           // the crossfade's step a sample (each block's start set exactly)
#define ADDITIVE_RD1(T, P, Y) { const u32 i0 = (P) >> (32 - LG), f = ((P) << LG) >> 17; const i32 a0 = (T)[i0]; \
    Y = a0 + ((((T)[i0 + 1] - a0) * (i32)f) >> 15); }
#define ADDITIVE_OUT(Y) { g += gd; *o++ = mul((Y) << 15, g) << 3; }
template <int LG> NOINL u32 additive_play1(const int16_t *t, u32 ph, u32 ih, Ramp *gr, q31 *o) {
    q31 g = gr->v; const q31 gd = gr->d;
    ph += ih; const int16_t *pp = t + (ph >> (32 - LG));
    for (int n = HB; n; --n) {
        const i32 a0 = pp[0], a1 = pp[1], f = (i32)((ph << LG) >> 17);
        ph += ih; pp = t + (ph >> (32 - LG));
        const i32 y = a0 + (((a1 - a0) * f) >> 15);
        ADDITIVE_OUT(y)
    }
    gr->v = g;
    return ph - ih;
}
template <int LG> NOINL u32 additive_play2(const int16_t *ta, const int16_t *tb, u32 ph, u32 ih, i32 x, Ramp *gr, q31 *o) {
    const i32 dx = ADDITIVE_DX;
    q31 g = gr->v; const q31 gd = gr->d;
    ph += ih; u32 i0 = ph >> (32 - LG);
    for (int n = HB; n; --n) {
        const int16_t *pa = ta + i0, *pb = tb + i0;
        const i32 f = (i32)((ph << LG) >> 17);
        ph += ih; i0 = ph >> (32 - LG); x += dx;
        const i32 a0 = pa[0], b0 = pb[0];
        const i32 ya = a0 + (((pa[1] - a0) * f) >> 15), yb = b0 + (((pb[1] - b0) * f) >> 15), y = ya + (((yb - ya) * x) >> 15);
        ADDITIVE_OUT(y)
    }
    gr->v = g;
    return ph - ih;
}
NOINL u32 additive_play2v(const int16_t *ta, const int16_t *tb, u32 ph, u32 ih, i32 x, i32 dx, int LG, int LB, Ramp *gr, q31 *o) {
    q31 g = gr->v; const q31 gd = gr->d;
    ph += ih; const int16_t *pa = ta + (ph >> (32 - LG)), *pb = tb + (ph >> (32 - LB));
    for (int n = HB; n; --n) {
        const i32 a0 = pa[0], a1 = pa[1], b0 = pb[0], b1 = pb[1], f = (i32)((ph << LG) >> 17), h = (i32)((ph << LB) >> 17);
        ph += ih; pa = ta + (ph >> (32 - LG)); pb = tb + (ph >> (32 - LB)); x += dx;
        const i32 ya = a0 + (((a1 - a0) * f) >> 15), yb = b0 + (((b1 - b0) * h) >> 15), y = ya + (((yb - ya) * x) >> 15);
        ADDITIVE_OUT(y)
    }
    gr->v = g;
    return ph - ih;
}
// The reese's second read (ph2, a step i2 every two samples) added at its own level (the level times its share; the reads played
// at the level times the rest): a point each two samples, from where the last block ended (gr its level there, gd2 its step a
// point), the even samples halfway between, so the mix of the two reads at the level, without a pass over the block between.
// One table (additive_rza1), or crossfaded as the first (from x, a step dr a point: its points first, additive_rz2 or additive_rzv,
// then added, additive_rzadd).
template <int LG> NOINL void additive_rza1(const int16_t *t, u32 *ph2, u32 i2, q31 gr, q31 gd2, q31 *o) {
    u32 q = *ph2; const int16_t *pp = t + (q >> (32 - LG));
    i32 a0 = pp[0], a1 = pp[1], f = (i32)((q << LG) >> 17);
    q += i2; pp = t + (q >> (32 - LG));
    i32 c0 = mul((a0 + (((a1 - a0) * f) >> 15)) << 15, gr) << 3;
    for (int j = HB / 2; j; --j) {
        a0 = pp[0]; a1 = pp[1]; f = (i32)((q << LG) >> 17);
        q += i2; pp = t + (q >> (32 - LG)); gr += gd2;
        const i32 c1 = mul((a0 + (((a1 - a0) * f) >> 15)) << 15, gr) << 3;
        o[0] += (c0 >> 1) + (c1 >> 1); o[1] += c1; o += 2; c0 = c1;
    }
    *ph2 = q - i2;
}
template <int LG> NOINL void additive_rz2(const int16_t *ta, const int16_t *tb, u32 *ph2, u32 i2, i32 x, i32 dr, i32 *c) {
    u32 q = *ph2, i0 = q >> (32 - LG);
    for (int j = HB / 2 + 1; j; --j) {
        const int16_t *pa = ta + i0, *pb = tb + i0;
        const i32 f = (i32)((q << LG) >> 17);
        q += i2; i0 = q >> (32 - LG);
        const i32 a0 = pa[0], b0 = pb[0];
        const i32 ya = a0 + (((pa[1] - a0) * f) >> 15), yb = b0 + (((pb[1] - b0) * f) >> 15);
        *c++ = ya + (((yb - ya) * x) >> 15); x += dr;
    }
    *ph2 = q - i2;
}
NOINL void additive_rzv(const int16_t *ta, const int16_t *tb, u32 *ph2, u32 i2, i32 x, i32 dr, int LG, int LB, i32 *c) {
    u32 q = *ph2;
    for (int j = HB / 2 + 1; j; --j) { i32 y; ADDITIVE_RDV(ta, tb, q, x, y); *c++ = y; q += i2; x += dr; }
    *ph2 = q - i2;
}
NOINL void additive_rzadd(const i32 *c, q31 gr, q31 gd2, q31 *o) {
    i32 c0 = mul(c[0] << 15, gr) << 3;
    for (int j = 1; j <= HB / 2; ++j) { gr += gd2; const i32 c1 = mul(c[j] << 15, gr) << 3; o[0] += (c0 >> 1) + (c1 >> 1); o[1] += c1; o += 2; c0 = c1; }
}
// tone's bite (its upper half): each note opens through a comb made of the sound itself, the table read again a fraction of a
// cycle ahead and mixed in, so the harmonics where the two reads cancel dip: the fraction shrinks to nothing, sending the dips up
// through the harmonics and out, a quick hollow "yow" into the knobs' sound. No resonance, no boost (two reads of one table never
// peak past it), locked to the note (the dips sit on harmonics), and gone without a trace. Deeper, wider and slower the further
// tone is past 50 (40 to 160 ms). While it sounds the table holds (no build runs: ta is tb), so it costs a second read alone.
static void additive_bite_start(Additive *s, q31 tone) {
    s->bt = 0;
    if (tone <= HALF) return;
    const q31 u = (tone - HALF) << 1;                          // 0 .. 1 past 50
    s->bt = 28 + (int)(mul(u, 82 << 16) >> 16);               // blocks: 40 .. 160 ms
    s->bq = Q1 / s->bt;                                       // (1 / its blocks)
    s->bD = (i32)(QF(0.12) + mul(u, QF(0.14)));               // the second read's lead at the start, of a cycle (Q31): the first
                                                              // dip near harmonic 4 .. 2
    s->bk = u > (Q1 >> 2) ? QF(0.22) + mul(u, QF(0.18)) : mul(u << 2, QF(0.22) + mul(u, QF(0.18)));   // its share: 0.22 .. 0.4
}
template <int LG> NOINL void additive_bite(Additive *s, const int16_t *t, u32 ph, u32 ih, q31 g, q31 gd, q31 *o) {
    const q31 bq = s->bq, e0 = s->bt * bq, e1 = e0 - bq;       // 1 .. 0 over the bite: this block's start and end
    const u32 l0 = (u32)mul(s->bD, sq(e0)) << 1, l1 = (u32)mul(s->bD, sq(e1)) << 1;   // the lead (u32 turns), falling as e^2
    const i32 dl = (i32)(l1 - l0) >> 5;                       // (a sample, HB 32)
    const i32 m0 = mul(s->bk, e0) >> 16, m1 = mul(s->bk, e1) >> 16;   // the share (Q15), falling as e
    i32 mq = m0 << 5; const i32 dmq = m1 - m0;                // (Q20, a step a sample)
    u32 q = ph + l0;
    for (int n = HB; n; --n) {
        ph += ih; q += ih + dl;
        i32 y1, y2; ADDITIVE_RD1(t, ph, y1); ADDITIVE_RD1(t, q, y2);
        g += gd;
        *o++ += mul((y2 - y1) * (mq >> 5), g) << 3;           // (the second read's share in, the first's out)
        mq += dmq;
    }
    --s->bt;
}
// The build, as jobs: each a chunk (i of n) of one step. A round's plan gives each block its jobs (a table of 512 points takes
// ADDITIVE_ROUND blocks); the note's first table has a plan of its own, silent and so with more to each block.
enum { BJ_END, BJ_SET, BJ_BND, BJ_PART, BJ_FILL1, BJ_FILL2, BJ_PRE, BJ_R4A, BJ_R4B, BJ_R4C, BJ_R2, BJ_OUT };
typedef struct { uint16_t op, f0, f1; } AdditiveJob;       // f0 .. f1: its share of the step, out of 256
#define BJ(o, i, n) { BJ_##o, 256 * (i) / (n), 256 * ((i) + 1) / (n) }
#define BJ_NONE { BJ_END, 0, 0 }
#define ADDITIVE_JOBS 4
static const AdditiveJob ADDITIVE_PLAN9[ADDITIVE_ROUND][ADDITIVE_JOBS] = {
    { { BJ_SET, 0, 256 }, BJ_NONE }, { { BJ_BND, 0, 256 }, BJ_NONE }, { { BJ_PART, 0, 12 }, BJ_NONE },
    { { BJ_PART, 12, 27 }, BJ_NONE }, { { BJ_PART, 27, 38 }, BJ_NONE }, { { BJ_PART, 38, 49 }, BJ_NONE },
    { { BJ_PART, 49, 60 }, BJ_NONE }, { { BJ_PART, 60, 71 }, BJ_NONE }, { { BJ_PART, 71, 82 }, BJ_NONE },
    { { BJ_PART, 82, 93 }, BJ_NONE }, { { BJ_PART, 93, 104 }, BJ_NONE }, { { BJ_PART, 104, 115 }, BJ_NONE },
    { { BJ_PART, 115, 126 }, BJ_NONE }, { { BJ_PART, 126, 137 }, BJ_NONE }, { { BJ_PART, 137, 148 }, BJ_NONE },
    { { BJ_PART, 148, 159 }, BJ_NONE }, { { BJ_PART, 159, 170 }, BJ_NONE }, { { BJ_PART, 170, 181 }, BJ_NONE },
    { { BJ_PART, 181, 192 }, BJ_NONE }, { { BJ_PART, 192, 201 }, BJ_NONE }, { { BJ_PART, 201, 210 }, BJ_NONE },
    { { BJ_PART, 210, 219 }, BJ_NONE }, { { BJ_PART, 219, 228 }, BJ_NONE }, { { BJ_PART, 228, 237 }, BJ_NONE },
    { { BJ_PART, 237, 246 }, BJ_NONE }, { { BJ_PART, 246, 256 }, BJ_NONE }, { { BJ_FILL1, 0, 256 }, BJ_NONE },
    { { BJ_FILL2, 0, 256 }, BJ_NONE }, { { BJ_PRE, 0, 12 }, BJ_NONE }, { { BJ_PRE, 12, 33 }, BJ_NONE },
    { { BJ_PRE, 33, 54 }, BJ_NONE }, { { BJ_PRE, 54, 75 }, BJ_NONE }, { { BJ_PRE, 75, 97 }, BJ_NONE },
    { { BJ_PRE, 97, 118 }, BJ_NONE }, { { BJ_PRE, 118, 139 }, BJ_NONE }, { { BJ_PRE, 139, 160 }, BJ_NONE },
    { { BJ_PRE, 160, 184 }, BJ_NONE }, { { BJ_PRE, 184, 208 }, BJ_NONE }, { { BJ_PRE, 208, 232 }, BJ_NONE },
    { { BJ_PRE, 232, 256 }, BJ_NONE }, { { BJ_R4A, 0, 128 }, BJ_NONE }, { { BJ_R4A, 128, 256 }, BJ_NONE },
    { { BJ_R4B, 0, 64 }, BJ_NONE }, { { BJ_R4B, 64, 128 }, BJ_NONE }, { { BJ_R4B, 128, 192 }, BJ_NONE },
    { { BJ_R4B, 192, 256 }, BJ_NONE }, { { BJ_R4C, 0, 64 }, BJ_NONE }, { { BJ_R4C, 64, 128 }, BJ_NONE },
    { { BJ_R4C, 128, 192 }, BJ_NONE }, { { BJ_R4C, 192, 256 }, BJ_NONE }, { { BJ_R2, 0, 86 }, BJ_NONE },
    { { BJ_R2, 86, 171 }, BJ_NONE }, { { BJ_R2, 171, 256 }, BJ_NONE }, { { BJ_OUT, 0, 16 }, BJ_NONE },
    { { BJ_OUT, 16, 32 }, BJ_NONE }, { { BJ_OUT, 32, 48 }, BJ_NONE }, { { BJ_OUT, 48, 64 }, BJ_NONE },
    { { BJ_OUT, 64, 80 }, BJ_NONE }, { { BJ_OUT, 80, 96 }, BJ_NONE }, { { BJ_OUT, 96, 112 }, BJ_NONE },
    { { BJ_OUT, 112, 124 }, BJ_NONE }, { { BJ_OUT, 124, 136 }, BJ_NONE }, { { BJ_OUT, 136, 160 }, BJ_NONE },
    { { BJ_OUT, 160, 184 }, BJ_NONE }, { { BJ_OUT, 184, 208 }, BJ_NONE }, { { BJ_OUT, 208, 232 }, BJ_NONE },
    { { BJ_OUT, 232, 256 }, BJ_NONE }, { BJ_NONE },
};
static const AdditiveJob ADDITIVE_PLAN8[ADDITIVE_ROUND][ADDITIVE_JOBS] = {
    { { BJ_SET, 0, 256 }, BJ_NONE }, { { BJ_BND, 0, 256 }, BJ_NONE }, { { BJ_PART, 0, 21 }, BJ_NONE },
    { { BJ_PART, 21, 43 }, BJ_NONE }, { { BJ_PART, 43, 64 }, BJ_NONE }, { { BJ_PART, 64, 85 }, BJ_NONE },
    { { BJ_PART, 85, 107 }, BJ_NONE }, { { BJ_PART, 107, 128 }, BJ_NONE }, { { BJ_PART, 128, 149 }, BJ_NONE },
    { { BJ_PART, 149, 171 }, BJ_NONE }, { { BJ_PART, 171, 192 }, BJ_NONE }, { { BJ_PART, 192, 213 }, BJ_NONE },
    { { BJ_PART, 213, 235 }, BJ_NONE }, { { BJ_PART, 235, 256 }, BJ_NONE }, { { BJ_FILL1, 0, 256 }, BJ_NONE },
    { { BJ_FILL2, 0, 256 }, BJ_NONE }, { { BJ_PRE, 0, 16 }, BJ_NONE }, { { BJ_PRE, 16, 32 }, BJ_NONE },
    { { BJ_PRE, 32, 64 }, BJ_NONE }, { { BJ_PRE, 64, 96 }, BJ_NONE }, { { BJ_PRE, 96, 128 }, BJ_NONE },
    { { BJ_PRE, 128, 160 }, BJ_NONE }, { { BJ_PRE, 160, 192 }, BJ_NONE }, { { BJ_PRE, 192, 224 }, BJ_NONE },
    { { BJ_PRE, 224, 256 }, BJ_NONE }, { { BJ_R4A, 0, 86 }, BJ_NONE }, { { BJ_R4A, 86, 171 }, BJ_NONE },
    { { BJ_R4A, 171, 256 }, BJ_NONE }, { { BJ_R4B, 0, 86 }, BJ_NONE }, { { BJ_R4B, 86, 171 }, BJ_NONE },
    { { BJ_R4B, 171, 256 }, BJ_NONE }, { { BJ_R4C, 0, 86 }, BJ_NONE }, { { BJ_R4C, 86, 171 }, BJ_NONE },
    { { BJ_R4C, 171, 256 }, BJ_NONE }, { { BJ_OUT, 0, 16 }, BJ_NONE }, { { BJ_OUT, 16, 32 }, BJ_NONE },
    { { BJ_OUT, 32, 48 }, BJ_NONE }, { { BJ_OUT, 48, 64 }, BJ_NONE }, { { BJ_OUT, 64, 80 }, BJ_NONE },
    { { BJ_OUT, 80, 96 }, BJ_NONE }, { { BJ_OUT, 96, 112 }, BJ_NONE }, { { BJ_OUT, 112, 128 }, BJ_NONE },
    { { BJ_OUT, 128, 160 }, BJ_NONE }, { { BJ_OUT, 160, 192 }, BJ_NONE }, { { BJ_OUT, 192, 224 }, BJ_NONE },
    { { BJ_OUT, 224, 256 }, BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE },
    { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE },
    { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE }, { BJ_NONE },
};
#define ADDITIVE_WARM 13                // (the note sounds from block 14, 18.9 ms)
static const AdditiveJob ADDITIVE_WARM9[13][ADDITIVE_JOBS] = {
    { { BJ_SET, 0, 256 }, { BJ_BND, 0, 256 }, BJ_NONE }, { { BJ_PART, 0, 64 }, BJ_NONE }, { { BJ_PART, 64, 128 }, BJ_NONE },
    { { BJ_PART, 128, 184 }, BJ_NONE }, { { BJ_PART, 184, 232 }, BJ_NONE },
    { { BJ_PART, 232, 256 }, { BJ_FILL1, 0, 256 }, { BJ_FILL2, 0, 256 }, BJ_NONE }, { { BJ_PRE, 0, 128 }, BJ_NONE },
    { { BJ_PRE, 128, 256 }, BJ_NONE }, { { BJ_R4A, 0, 256 }, { BJ_R4B, 0, 128 }, BJ_NONE },
    { { BJ_R4B, 128, 256 }, { BJ_R4C, 0, 128 }, BJ_NONE }, { { BJ_R4C, 128, 256 }, { BJ_R2, 0, 224 }, BJ_NONE },
    { { BJ_R2, 224, 256 }, { BJ_OUT, 0, 96 }, BJ_NONE }, { { BJ_OUT, 96, 256 }, BJ_NONE },
};
static const AdditiveJob ADDITIVE_WARM8[13][ADDITIVE_JOBS] = {
    { { BJ_SET, 0, 256 }, { BJ_BND, 0, 256 }, BJ_NONE }, { { BJ_PART, 0, 128 }, BJ_NONE }, { { BJ_PART, 128, 256 }, BJ_NONE },
    { { BJ_FILL1, 0, 256 }, { BJ_FILL2, 0, 256 }, BJ_NONE }, { { BJ_PRE, 0, 128 }, BJ_NONE }, { { BJ_PRE, 128, 256 }, BJ_NONE },
    { { BJ_R4A, 0, 256 }, { BJ_R4B, 0, 128 }, BJ_NONE }, { { BJ_R4B, 128, 256 }, { BJ_R4C, 0, 128 }, BJ_NONE },
    { { BJ_R4C, 128, 256 }, BJ_NONE }, { { BJ_OUT, 0, 128 }, BJ_NONE }, { { BJ_OUT, 128, 256 }, BJ_NONE }, { BJ_NONE },
    { BJ_NONE },
};
INL int bj_at(int T, int f) { return (T * f) >> 8; }     // where a share f of T starts
NOINL void additive_job(Additive *s, const q31 *p, u32 inc, const AdditiveJob *j) {
    const int f0 = j->f0, f1 = j->f1, lg = s->set.lg, H = 1 << (lg - 2), K = s->set.K;
    switch (j->op) {
    case BJ_SET:
        additive_set(s, p, inc);
        s->skip = !s->warm && additive_same(&s->set, &s->tset[s->ib]) && additive_same(&s->tset[s->ia], &s->tset[s->ib]);
        break;
    case BJ_BND: additive_bounds(s); break;
    case BJ_PART: additive_partials(s, 1 + bj_at(K, f0), 1 + bj_at(K, f1)); break;
    case BJ_FILL1: additive_fill1(s); break;
    case BJ_FILL2: additive_fill2(s); break;
    case BJ_PRE: additive_pre(s, 1 + bj_at(H - 1, f0), 1 + bj_at(H - 1, f1)); break;
    case BJ_R4A: fft_r4<0>(s->ri, bj_at(H / 4, f0), bj_at(H / 4, f1)); break;
    case BJ_R4B: fft_r4<2>(s->ri, bj_at(H / 4, f0), bj_at(H / 4, f1)); break;
    case BJ_R4C: fft_r4<4>(s->ri, bj_at(H / 4, f0), bj_at(H / 4, f1)); break;
    case BJ_R2: if (lg == 9) fft_r2last(s->ri, bj_at(64, f0), bj_at(64, f1)); break;
    case BJ_OUT:
        additive_out(s, s->tab[s->ic], bj_at(H, f0), bj_at(H, f1));
        if (f1 == 256) { s->hr[s->ic] = (i32)((30000u << 14) / (u32)s->pk); s->lg[s->ic] = lg; s->tset[s->ic] = s->set; }
        break;
    }
}
// A block's jobs (the plan chosen by the table's size, known once the first job, the settings, has run).
NOINL void additive_jobs(Additive *s, const q31 *p, u32 inc, int st) {
    for (int k = 0; k < ADDITIVE_JOBS; ++k) {
        const AdditiveJob *j = s->warm ? (s->set.lg == 9 ? &ADDITIVE_WARM9[st][k] : &ADDITIVE_WARM8[st][k])
                                    : (s->set.lg == 9 ? &ADDITIVE_PLAN9[st][k] : &ADDITIVE_PLAN8[st][k]);
        if (j->op == BJ_END) return;
        additive_job(s, p, inc, j);
    }
}
INL i32 additive_rq(q31 ur) { return (ur > (Q1 >> 3) ? HALF : ur << 2) >> 16; }   // the reese's share, 0 .. 1/2 (Q15), by phase's upper half
static void additive_render(Voice *v, const q31 *p, q31 *final) {
    Additive *s = &v->u.additive;
    q31 out[HB];                                              // played at the half rate
    const i32 nx = note_log2inc(v->note);
    u32 inc = exp2s(nx, 0);
    s->nx = nx;
    q31 lvl = QF(0.9 * 0.92 * 1.0593);                        // (0.92 the level velocity 0.8 gave before the OP-XY's own took it over;
                                                              // +0.5 dB on 5 Dec 2026: its loudest peak, high growl and plasma low down, at 0.92)
    if (v->first) {                                           // the first table is built over ADDITIVE_WARM blocks (silent: so a note
        s->nb = 0; s->stage = 0; s->warm = 1; s->px = nx;     // start costs no more than a block of a held note); the note sounds
        s->ia = 0; s->ib = 1; s->ic = 0;                      // from the block after
        s->set.lg = 9;                                        // (the first job, the settings, sets it)
    }
    const int st = s->stage;
    if (s->warm) {
        additive_jobs(s, p, inc, st);
        for (int n = 0; n < BLOCK; ++n) final[n] = 0;
        if (st == ADDITIVE_WARM - 1) {                        // then both sides of the crossfade are it, the next one is built in table 1
            s->ia = 0; s->ib = 0; s->ic = 1; s->warm = 0;
            ramp_set(&s->g, 0);                               // it starts at the cycle's start and fades in over its first two
            s->ph = (u32)0 - (inc << 6);                      // blocks: coming in at full, part way through a cycle, it thumped
            s->fade = 2;                                      // at every note
            s->ph2 = s->ph;                                   // (the reese's second read starts with it, the same at every note)
            s->rq = additive_rq(upper_half(p[2]));            // (and at its share: it glides only when phase moves)
            additive_bite_start(s, p[1]);
        }
        s->ph += inc << 6;
        if (s->nb < 65536) s->nb++;
        s->stage = st == ADDITIVE_WARM - 1 ? 0 : st + 1;
        return;
    }
    // a round: a table built (its plan) while the last two crossfade, over ADDITIVE_ROUND blocks
    const int bite = s->bt;
    if (!bite && (st == 0 || !s->skip)) {                     // (the same table again: nothing to build, nothing to fade;
        additive_jobs(s, p, inc, st);                         // during the bite, the table holds)
        if (st == 0) s->fast = s->rise && !s->skip && s->set.lg == 8;   // (rising: a 256-point table in half a round)
        if (s->fast) additive_jobs(s, p, inc, st + 1);
    }
    if (bite) s->fast = 0;
    const int step = 1 + s->fast, last = st + step == ADDITIVE_ROUND;
    const int16_t *ta = s->tab[s->ia], *tb = s->tab[s->ib];
    const u32 ih = inc << 1;                                  // the half rate's step
    // phase's upper half: the reese, a second read of the same tables detuned 0.3% to 3.5% above (eased in: (2 (v - 1/2))^2), its
    // share coming in to half by phase 68; it starts with the first at every note, and each harmonic beats at its own rate (k x the
    // detune x the note): locked to the note, slow and rolling low, quicker up the keyboard
    const q31 ur = upper_half(p[2]);
    i32 rq = additive_rq(ur);                                     // its share, Q15: at most 1/128 a block from the last block's, so
    const i32 rq0 = s->rq;                                        // a knob's step can't click (and ramped across the block, from
    { const i32 d = rq - rq0; rq = rq0 + (d > 256 ? 256 : d < -256 ? -256 : d); s->rq = rq; }   // the last block's: stepped at its
                                                                  // start, each read's level jumped, a crackle while phase turned)
    const u32 ih2 = ih + ((u32)mul((q31)(ih >> 1), QF(0.003) + mul(QF(0.032), ur)) << 1);   // (no 64-bit multiply on the Blackfin)
    {                                                         // the level: the tables are at half, so 2, up to 2.5 with the reese
        i32 f = 32768 + (rq >> 1), h = s->hr[s->ia] < s->hr[s->ib] ? s->hr[s->ia] : s->hr[s->ib];   // (two reads that beat lose
        if (f > h) f = h;                                     // some to it), but never past the tables' headroom (the peak at 30000)
        const q31 L = mul(lvl, (q31)((u32)f << 15));          // (f / 8, the output shifted 3)
        if (s->fade) { --s->fade; ramp_to(&s->g, s->fade ? L >> 1 : L); } else ramp_to(&s->g, L);
    }
    const u32 ph0 = s->ph;
    const int lga = s->lg[s->ia], lgb = s->skip ? lga : s->lg[s->ib];   // (each table's own size: they differ when a glide crossed
    const int v1 = lga != lgb || step > 1;                    // ~139 Hz between their builds; and rising, the quick crossfade)
    // the crossfade: from st / round to (st + 1) / round over the block, x out of 32768 (a step dx a sample at the half rate)
    const i32 x0 = (st * ((4 * 32768 + ADDITIVE_ROUND - 1) / ADDITIVE_ROUND)) >> 2;   // (st / round, no divide)
    if (s->skip) { tb = ta; }                                 // (one table: the crossfade between it and itself)
    Ramp g = s->g; g.d <<= 1;                                 // (a block's ramp in HB)
    const q31 g0 = g.v;
    if (rq | rq0) {                                           // the reese: the reads at the level times the rest of its share,
        u32 p2 = s->ph2;                                      // then its second read (at the quarter rate: its top past ~5 kHz
        const q31 km = (q31)((u32)(32768 - rq) << 16), kr = (q31)((u32)rq << 16);   // isn't what beats) added at the level times
        Ramp gm = { mul(g.v, km), mul(g.d, km) };            // its share, from the last block's end, crossfaded the same way
        q31 gr = mul(g.v, kr), gd2 = mul(g.d, kr) << 1;
        if (rq != rq0) {                                      // its share moving: each level from the last block's share at its
            const q31 ge = g.v + g.d * HB, kr0 = (q31)((u32)rq0 << 16);   // end to this one's at this block's end
            const q31 r0 = mul(g.v, kr0), r1 = mul(ge, kr);
            gm.v = g.v - r0; gm.d = ((ge - r1) - gm.v) >> 5;   // (HB samples)
            gr = r0; gd2 = (r1 - r0) >> 4;                     // (HB / 2 points)
        }
        if (s->skip) {
            s->ph = (lga == 9 ? additive_play1<9> : additive_play1<8>)(ta, ph0, ih, &gm, out);
            (lga == 9 ? additive_rza1<9> : additive_rza1<8>)(ta, &p2, ih2 << 1, gr, gd2, out);
        } else {
            i32 c[HB / 2 + 1];
            if (!v1) {
                s->ph = (lga == 9 ? additive_play2<9> : additive_play2<8>)(ta, tb, ph0, ih, x0, &gm, out);
                (lga == 9 ? additive_rz2<9> : additive_rz2<8>)(ta, tb, &p2, ih2 << 1, x0, ADDITIVE_DX << 1, c);
            } else {
                s->ph = additive_play2v(ta, tb, ph0, ih, x0, ADDITIVE_DX * step, lga, lgb, &gm, out);
                additive_rzv(ta, tb, &p2, ih2 << 1, x0, (ADDITIVE_DX * step) << 1, lga, lgb, c);
            }
            additive_rzadd(c, gr, gd2, out);
        }
        g.v += g.d * HB;
        s->ph2 = p2;
    } else {
        s->ph = s->skip ? (lga == 9 ? additive_play1<9> : additive_play1<8>)(ta, ph0, ih, &g, out)
              : !v1 ? (lga == 9 ? additive_play2<9> : additive_play2<8>)(ta, tb, ph0, ih, x0, &g, out)
                    : additive_play2v(ta, tb, ph0, ih, x0, ADDITIVE_DX * step, lga, lgb, &g, out);
        s->ph2 = s->ph;                                       // (in step with the first until it comes in)
    }
    s->g.v = g.v;
    if (bite) (lga == 9 ? additive_bite<9> : additive_bite<8>)(s, ta, ph0, ih, g0, g.d, out);   // (ta is tb)
    half_up<0>(&s->up, out, final);
    if (last && !s->skip) {                       // the next crossfade: into the table just built
        const int t = s->ia; s->ia = s->ib; s->ib = s->ic; s->ic = t == s->ia ? 3 - s->ia - s->ib : t;   // (after the first, both sides one table)
    }
    if (s->nb < 65536) s->nb++;
    s->stage = bite || last ? 0 : st + step;
}

// ============================================================================
typedef void (*RenderFn)(Voice *, const q31 *, q31 *);
static const RenderFn RENDER[ENGINE_COUNT] = {
    additive_render, additive_render, additive_render, additive_render, additive_render, additive_render,
};
// Each engine's state: syn_start clears only the voice's header and that (additive's less its tables, the others are under 400 bytes).
static const int STATE_BYTES[ENGINE_COUNT] = {
    (int)sizeof(Additive) - ADDITIVE_KEEP, (int)sizeof(Additive) - ADDITIVE_KEEP, (int)sizeof(Additive) - ADDITIVE_KEEP, (int)sizeof(Additive) - ADDITIVE_KEEP, (int)sizeof(Additive) - ADDITIVE_KEEP, (int)sizeof(Additive) - ADDITIVE_KEEP,
};
SYN_API void syn_start(Voice *v, i32 engine, i32 note_q8, q31 velocity, u32 seed) {
    engine = engine < 0 || engine >= ENGINE_COUNT ? 0 : engine;
    zero(v, (int)((char *)&v->u - (char *)v) + STATE_BYTES[engine]);
    v->engine = engine;
    v->note = note_q8;
    v->vel = clampq(velocity, 0, Q1);
    v->rng = seed ? seed : 0x9e3779b9u;
    v->first = 1;
}

// Which knobs glide (a bit each, knob 1 the lowest): as stock's engines do, each continuous knob follows the host's word through
// a one-pole, a fifth of the way a block (6.5 ms, stock Wavetable's), so an LFO, a turn or a p-lock, which the OP-XY steps once a
// block, moves the sound smoothly. The three that change the sound most a step (barcode's depth and feedback, twist's res;
// KNOB_SLOW) go a tenth of the way (13.8 ms, stock Hardsync's). It takes the word at once on a note's first block, and once within 1/1024 of it, so a
// held knob is exactly the host's (and the engines' change detectors rest). The stepped knobs take it as it is, as stock's do:
// resonator's body, barcode's ratio and color, ether's light, gem's cut. Additive's are all left as they are: it takes its
// knobs once a table round (99 ms) and crossfades.
#define KNOB_SMOOTH 0xefd60eu                                 // four bits an engine, resonator's the lowest: 0xe 0x0 0x6 0xd 0xf 0xe
#define KNOB_SLOW 0x040600u                                   // of those, the slow ones: barcode 0x6, twist 0x4
SYN_API void syn_render(Voice *v, const q31 *params, q31 *out) {
    u32 sm = v->first ? 0 : KNOB_SMOOTH >> (v->engine << 2), sl = KNOB_SLOW >> (v->engine << 2);
    q31 *kp = v->kp;
    for (int i = 4; i; --i, sm >>= 1, sl >>= 1, ++kp) {
        const q31 w = clampq(*params++, 0, Q1), d = w - *kp;
        if (UNLIKELY(d != 0))                                 // (a held knob: nothing to do)
            *kp = sm & 1 && (u32)d + (1u << 21) >= (1u << 22) ? *kp + mul(d, sl & 1 ? QF(0.1) : QF(0.2)) : w;
    }
    RENDER[v->engine](v, v->kp, out);
    v->first = 0;
}

SYN_API i32 syn_voice_size(void) { return (i32)sizeof(Voice); }
// log2 of x > 0, Q16: the top bit by a binary search, then the place in EXP2T (2^(i/256), Q30) by another, and a straight
// line inside that 1/256 octave (good to a unit of Q16).
static i32 log2_q16(u32 x) {
    i32 e = 31;
    if (!(x >> 16)) { x <<= 16; e -= 16; }
    if (!(x >> 24)) { x <<= 8; e -= 8; }
    if (!(x >> 28)) { x <<= 4; e -= 4; }
    if (!(x >> 30)) { x <<= 2; e -= 2; }
    if (!(x >> 31)) { x <<= 1; e -= 1; }
    const u32 m = x >> 1;                                     // 1.0 .. 2.0 in Q30, as EXP2T
    u32 i = 0;
    for (u32 step = 128; step; step >>= 1)
        if (EXP2T[i + step] <= m) i += step;
    const u32 a = EXP2T[i], b = EXP2T[i + 1];
    return (e << 16) + (i32)(i << 8) + (i32)(((m - a) << 8) / (b - a));
}
SYN_API i32 syn_note_q8(u32 inc) {
    if (inc == 0) return 0;
    // Equal temperament (12 x 256 Q8 a Q16 octave), so an in-tune key's increment gives that key exactly, as the player
    // plays it (note_log2inc's own step, 5461 / 256, is 0.006% wider: up to 0.4 cent at the keyboard's ends).
    const i32 d = log2_q16(inc) - LOG2_INC_A4;
    return 69 * 256 + ((d * 3 + 32) >> 6);
}
