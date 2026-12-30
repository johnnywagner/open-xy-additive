// additive: "Mercury, from the edge". One white
// line across the screen; each note fires a liquid bar of light along it, a teardrop haloed in six greys, that grows in
// from past the left edge and shrinks evenly back into the line. Ported from the screen sketch (additive-screen-sketch,
// v85 "final", the user's saved settings "3", 3 Dec 2026), which is the reference for every number here.
//   shape    nothing on screen
//   growl    the white core's thickness, x0.53 at 00 to x2 at 99 (the glow keeps its full reach)
//   twin     the bend's height, flat at 00 to 12 px at 99
//   plasma   the line at rest, off at 00 up to the brightest grey at 99, in seven steps
// Each note is a pass: its head leaves the left edge fast and eases in (launch 0.5), its tail follows, and from 0.10 s
// the whole bar thins evenly (fast, then lingering: curve -0.75) into a 1 px thread over 0.98 s, its glow and bend
// thinning with it, then goes. Every pass on screen is folded into one profile (a soft fillet where two meet, a slope
// limit, 40 px join smoothing), bent as one by a slow wave (0.6 cycles a second), glowed outward in six greys and drawn
// as seven filled outlines, darkest first; the line under it warms ahead of the head and lingers 0.05 s behind.
// Drawing it: each grey is one quadratic outline (an extended display, SDK 1.20: "quadratic": 1, 18 commands each, 7 x
// 18 x 2 = 252 of the 256 points), fitted to the profile: eight curves along the top, a small flat end at the tip, eight
// back along the bottom, the knots shared out by length and by how much the edge turns. The line is up to twelve
// rectangles stretched across (affine nodes): each grey of the line where it shows beside the beam.
// Integer only: px in Q8, time in Q16 s, fractions in Q10 (S, the shrink, in Q12).
#include "common.h"

#define NOTES 24          // passes on screen at once (a 20/s run keeps 19)
#define MX0 (-30)         // the profile's columns: x = MX0 .. MX0 + MN - 1
#define MN 540
#define BANDS 7           // six glow greys, then the white
#define WHITE (BANDS - 1)
#define CMDS 18           // per outline: a move, eight curves, the end, eight curves
#define SEGS 8
#define LINE0 BANDS       // nodes: the outlines 0..6, then the line's rectangles (two sides of the beam, six greys)
#define LINES 12
#define NODES (LINE0 + LINES)
#define LINE_W 32         // the line's rectangles are authored 32 x 1 px and stretched
#define KNOT_TURN 110
#define PAD 13           // room either side of a padded row: the widest circle's reach in columns
#define NEG (-16384)     // an unlit column in a padded row     // the knots: px of length a radian of turning is worth

// One band's spline basis. While both ends are clipped, every band in this
// frame shares the same knots, samples and elimination factors. The two
// right sides still use each band's own heights and fixed-point rounding.
typedef struct {
    i32 kx[SEGS + 1], gx[SEGS + 2], al[SEGS + 1];
    i32 matrix[SEGS + 2][SEGS + 2];
    i16 end[SEGS];    // cumulative number of samples
    u32 missing;
    int full;
} fit_t;

typedef struct {
    i32 t[NOTES];         // each pass's age, Q16 s of the screen's time (1.2 x the clock)
    u32 serial;
    u32 phase;            // the bend's phase, Q16 turns
    u8 ready, count, was_lit, warm;
    u16 entrance;
    i16 bs[MN];           // the bend's height, following the shrink about 0.12 s behind, Q12
    u8 heat[480];         // the line's warmth, Q8
    // the frame's working rows (kept here, off the stack)
    i16 H[MN], S[MN], Y[MN], A[MN], B[MN], C[MN];
    i32 cum[MN + 1];      // the outlines' knot weights, summed column by column
    i16 G[MN], WH[MN];    // the closed glow base and the closed white
    i16 pad[MN + 2 * PAD];   // a row with room either side, so the circles' loops need no bounds
    fit_t fit;
} beam_state;

static const u32 band_grey[BANDS] = {G_19, G_32, G_4B, G_64, G_7D, G_96, G_CD};
static const u32 line_grey[6] = {G_32, G_4B, G_7D, G_96, G_AF, G_CD};
// each glow grey's reach out from the bar, px Q8 (HALO_EVEN 12, 6.7, 4.2, 2.6, 1.4, 0.45, staggered by sevenths)
static const i16 band_reach[WHITE] = {3035, 1719, 1170, 622, 329, 51};
// sqrt(i / 256), Q10, for a Q10 fraction in steps of 4
static const u16 sqt[257] = {0,64,91,111,128,143,157,169,181,192,202,212,222,231,239,248,256,264,272,279,286,293,300,307,314,320,326,333,339,345,351,356,362,368,373,379,384,389,395,400,405,410,415,420,425,429,434,439,443,448,453,457,462,466,470,475,479,483,487,492,496,500,504,508,512,516,520,524,528,532,535,539,543,547,551,554,558,562,565,569,572,576,580,583,587,590,594,597,600,604,607,611,614,617,621,624,627,630,634,637,640,643,646,650,653,656,659,662,665,668,671,674,677,680,683,686,689,692,695,698,701,704,707,710,713,716,718,721,724,727,730,733,735,738,741,744,746,749,752,755,757,760,763,765,768,771,773,776,779,781,784,786,789,792,794,797,799,802,804,807,810,812,815,817,820,822,825,827,830,832,834,837,839,842,844,847,849,851,854,856,859,861,863,866,868,870,873,875,878,880,882,884,887,889,891,894,896,898,901,903,905,907,910,912,914,916,919,921,923,925,927,930,932,934,936,938,941,943,945,947,949,951,954,956,958,960,962,964,966,968,971,973,975,977,979,981,983,985,987,989,991,994,996,998,1000,1002,1004,1006,1008,1010,1012,1014,1016,1018,1020,1022,1024};
// the line's warmth ahead of the beam at d px: (1 - d / 40)^1.6, Q8
static const u8 lead_heat[41] = {255,245,235,225,215,206,197,187,178,170,161,152,144,136,128,120,113,105,98,91,84,77,71,65,59,53,48,42,37,32,28,23,19,16,12,9,6,4,2,1,0};
// the round-off circle (6 px): sqrt(36 - u^2), px Q8, u = -6 .. 6
static const i16 arc6[13] = {0,849,1145,1330,1448,1515,1536,1515,1448,1330,1145,849,0};
// where the line's greys step up: 0.07, 0.18, 0.32, 0.5, 0.7, 0.9 of full warmth, Q8
// 1 / (1 + m^2) for slopes m = 0, 1/8 .. 4 (Q8): how much a change of slope turns the edge
static const u16 turn_w[33] = {256,252,241,224,205,184,164,145,128,113,100,89,79,70,63,57,51,46,42,39,35,32,30,28,26,24,22,21,19,18,17,16,15};
// 1 / (4 k) for the fillet, k = 16 .. 1536 in steps of 16 (px Q8): 2^20 / (4 x 16 x index)
static const u16 fillet_inv[97] = {0,16384,8192,5461,4096,3277,2731,2341,2048,1820,1638,1489,1365,1260,1170,1092,1024,964,910,862,819,780,745,712,683,655,630,607,585,565,546,529,512,496,482,468,455,443,431,420,410,400,390,381,372,364,356,349,341,334,328,321,315,309,303,298,293,287,282,278,273,269,264,260,256,252,248,245,241,237,234,231,228,224,221,218,216,213,210,207,205,202,200,197,195,193,191,188,186,184,182,180,178,176,174,172,171};
static const u8 heat_step[6] = {18, 46, 82, 128, 179, 230};

static i32 sq10(i32 x) {   // sqrt of a Q10 fraction 0..1024, Q10
    x = xyd_clamp(x, 0, 1024);
    const i32 i = x >> 2, f = x & 3;
    return i >= 256 ? 1024 : sqt[i] + (((sqt[i + 1] - sqt[i]) * f) >> 2);
}
static i32 smooth10(i32 a) { return sc_smooth(a); }   // a a (3 - 2a), Q10
// 1 - (1 - p)^5 for p Q16 (launch 0.5), Q16
static i32 head_curve(i32 p) {
    const u32 q = (u32)(65535 - xyd_clamp(p, 0, 65535));
    const u32 q2 = (q * q) >> 16, q4 = (q2 * q2) >> 16, q5 = (q4 * q) >> 16;
    return 65536 - (i32)q5;
}
// in-out cubic of p Q16, Q16
static i32 in_out(i32 p) {
    p = xyd_clamp(p, 0, 65536);
    if (p < 32768) { const u32 c = (u32)p; return (i32)((((c * c) >> 16) * c) >> 14); }
    const u32 c = (u32)xyd_clamp(131072 - 2 * p, 0, 65535);
    return 65536 - (i32)((((c * c) >> 16) * c) >> 17);
}
// where a pass's head is at age t (Q16 s): -20 + 560 x launch(t / 0.55), px Q8
static i32 head_px(i32 t) { return -20 * 256 + ((560 * (u32)head_curve((i32)(((u32)t * 1862u) >> 10))) >> 8); }
// where its tail is at age t: -230 + 770 x in-out((t - 0.04) / 0.78), px Q8
static i32 tail_px(i32 t) { return -230 * 256 + ((770 * (u32)in_out((i32)(((i32)(t - 2621) * 1313) >> 10))) >> 8); }
#define T_SHAT 6554       // 0.10 s, Q16: the shrink starts
#define TAIL_AT_SHAT (-58521)   // tail_px(0.10 s): -228.6 px, Q8

typedef struct {
    i32 x0, n, R, sc, fl, t;          // px Q8 (x0, R, fl), samples, Q10 (sc), Q16 s (t)
    i32 inv_n, sb, inv_sb, inv_tail, inv_tc, tcs;   // the shape's breakpoints and their reciprocals
} pass_t;

// One pass at age t: its length, thickness, head and tail shape, and how far it has shrunk. 0 if it has gone.
static int pass_at(pass_t *p, i32 t, i32 core) {
    p->t = t;
    const i32 hd = head_px(t);
    // the shrink: 1 - (0.25 s-curve + 0.75 (1 - (1 - q)^3)) of q = (t - 0.10) / 0.98
    i32 sc = 1024;
    if (t > T_SHAT) {
        const i32 q = xyd_clamp((i32)(((u32)(t - T_SHAT) * 1045u) >> 16), 0, 1024), r = 1024 - q;
        const i32 c3 = 1024 - ((((r * r) >> 10) * r) >> 10);
        sc = 1024 - ((smooth10(q) + 3 * c3) >> 2);
    }
    if (sc <= 0) return 0;
    // from 0.10 s the tail's own clock slows to a halt within about 0.06 s
    i32 tt = t;
    if (t > T_SHAT) tt = T_SHAT + (i32)(((u32)3932 * (u32)(65536 - (sc_exp2(-(i32)(((u32)(t - T_SHAT) * 24619u) >> 16)) << 6))) >> 16);
    const i32 tl = tail_px(tt), len = hd - tl > 0 ? hd - tl : 0;
    // its thickness: thinner the longer it is, kept from when the shrink began; never too tall for round ends
    const i32 lenR = t > T_SHAT ? (hd - TAIL_AT_SHAT > 0 ? hd - TAIL_AT_SHAT : 0) : len;
    i32 R = xyd_clamp(sc_sdiv(3400 << 8, (lenR >> 8) + 150) << 0, 640, 4352);   // 3400 / (len + 150), 2.5 .. 17 px
    {
        const i32 cr0 = core > 1024 ? core : 1024;
        const i32 cap = sc_sdiv((lenR >> 2) << 10, cr0 - 512);                    // 0.25 len / (core - 0.5)
        const i32 m = cap > 128 ? cap : 128;
        if (m < R) R = m;
    }
    i32 n = (len + 2 * R + 128) >> 8;
    if (n < 1) n = 1;
    p->x0 = tl - R; p->n = n; p->R = R; p->sc = sc;
    p->fl = (154 * xyd_clamp(sc_sdiv(sc << 10, 82), 0, 1024)) >> 10;   // the 0.6 px thread it ends as
    // the head: at least as long as the bar is tall, longer when the head moves fast (smear 0.63)
    const i32 cr = core > 1024 ? core : 1024;
    const i32 prev = t > 1092 ? t - 1092 : 0;
    const i32 hv = head_px(t) - head_px(prev);                                  // px Q8 in 1/60 s
    i32 hl = (R * cr) >> 10;
    const i32 sm = (hv * 968) >> 10;                                            // 0.63 x 1.5
    if (sm > hl) hl = sm;
    if (hl < (n * 256) / 5) hl = (n * 256) / 5;
    if (hl > n * 128) hl = n * 128;
    p->inv_n = (i32)sc_udiv(1u << 20, (u32)n);                                 // Q20
    p->sb = 1024 - sc_sdiv(hl << 2, n);                                         // Q10: where the head begins
    p->inv_sb = sc_sdiv(1 << 20, p->sb > 1 ? p->sb : 1);
    p->inv_tail = sc_sdiv(1 << 20, 1024 - p->sb > 1 ? 1024 - p->sb : 1);
    i32 tc = (R * cr) >> 10;                                                    // the tail's quarter circle, px Q8
    if (tc > n * 128) tc = n * 128;
    p->tcs = tc;
    p->inv_tc = sc_sdiv(1 << 26, tc > 16 ? tc : 16);
    return 1;
}
// the bar's own height at sample i before balance, px Q8
static i32 shape_at(const pass_t *p, i32 i) {
    if (i <= 0 || i >= p->n - 1) return 0;
    const i32 sN = (i * p->inv_n) >> 10;                                        // Q10
    i32 v;
    if (sN < p->sb) { const i32 r = xyd_clamp((sN * p->inv_sb) >> 10, 0, 1024); v = (p->R * ((r * sq10(r)) >> 10)) >> 10; }   // taper 1.5
    else { const i32 q = xyd_clamp(((sN - p->sb) * p->inv_tail) >> 10, 0, 1024); v = (p->R * sq10(1024 - ((q * q) >> 10))) >> 10; }
    if ((i << 8) < p->tcs) { const i32 q = 1024 - xyd_clamp((i * p->inv_tc) >> 8, 0, 1024); v = (v * sq10(1024 - ((q * q) >> 10))) >> 10; }
    return v;
}
// the pass's height at sample i: balance 0.125 (a touch of the reversed shape), slow waves rolling down it, the shrink
static i32 height_at(const pass_t *p, i32 i) {
    if (i < 0 || i >= p->n) return 0;
    i32 h = (7 * shape_at(p, i) + shape_at(p, p->n - 1 - i)) >> 3;
    if (h <= 0) return 0;
    const i32 sN = (i * p->inv_n) >> 10;
    const i32 ang = ((sN * 9360) >> 10) - (i32)(((u32)p->t * 11520u) >> 16);   // 2.6 sN - 3.2 t turns, in tenths of a degree
    const i32 ramp = sN * 3 < 1024 ? sN * 3 : 1024;
    h += (((h * 143) >> 10) * ((xyd_sine(ang) * ramp) >> 10)) >> 10;
    if (p->sc < 1024) { const i32 s = (h * p->sc) >> 10; h = s > p->fl ? s : p->fl; }
    return h;
}

// every pass folded into one profile H (px Q8) and S, how far each column has shrunk (Q12)
static int merge(beam_state *s, const pass_t *ps, u32 np, i32 core) {
    i16 *H = s->H, *S = s->S;
    for (u32 j = 0; j < MN; j++) { H[j] = 0; S[j] = 0; }
    i32 first = MN, last = -1, peak = 0;
    for (u32 k = 0; k < np; k++) {
        const pass_t *p = &ps[k];
        const i32 off = MX0 * 256 - p->x0, di = off >> 8, fr = off & 255;   // sample = column + di + fr/256
        i32 j0 = -di; if (j0 < 0) j0 = 0;
        i32 j1 = p->n - 1 - di; if (fr) j1--; if (j1 > MN - 1) j1 = MN - 1;
        if (j0 > j1) continue;
        // the pass's heights at its samples j0 + di .. j1 + di + 1: exact within 12 px of its ends (and over the
        // tail's round end), every 4th between them, the rest drawn straight between those
        i16 *hp = s->pad;   // (free until the bands)
        {
            const i32 i0 = j0 + di, i1 = j1 + di + 1, ez = 12, tz = (p->tcs >> 8) + 2;
            const i32 lo = tz > ez ? tz : ez, hz = p->n - 1 - ez;
            i32 i = i0;
            for (; i <= i1 && i <= lo; i++) hp[i - i0] = (i16)height_at(p, i);                // the tail's end
            if (i <= i1 && i < hz) {                                                         // the middle
                const i32 m1 = hz - 1 < i1 ? hz - 1 : i1;
                i32 a = i, ha = height_at(p, a);
                hp[a - i0] = (i16)ha;
                while (a < m1) {
                    i32 g = (a | 3) + 1;
                    if (g > m1) g = m1;
                    const i32 hg = height_at(p, g), dh = hg - ha, gap = g - a;
                    hp[g - i0] = (i16)hg;
                    if (gap == 4) { hp[a + 1 - i0] = (i16)(ha + (dh >> 2)); hp[a + 2 - i0] = (i16)(ha + (dh >> 1)); hp[a + 3 - i0] = (i16)(ha + ((3 * dh) >> 2)); }
                    else for (i32 q = 1; q < gap; q++) hp[a + q - i0] = (i16)(ha + sc_sdiv(dh * q, gap));
                    a = g; ha = hg;
                }
                i = m1 + 1;
            }
            for (; i <= i1; i++) hp[i - i0] = (i16)height_at(p, i);                          // the head's end
        }
        if (j0 < first) first = j0;
        if (j1 > last) last = j1;
        i32 hi = hp[0];
        if (!k) {
            for (i32 j = j0; j <= j1; j++) {
                const i32 hn = hp[j - j0 + 1], h = (hi * (256 - fr) + hn * fr) >> 8;
                hi = hn;
                H[j] = (i16)h;
                if (h > 0) S[j] = (i16)(p->sc << 2);
                if (h > peak) peak = h;
            }
            continue;
        }
        for (i32 j = j0; j <= j1; j++) {
            const i32 hn = hp[j - j0 + 1];
            const i32 b = (hi * (256 - fr) + hn * fr) >> 8;
            hi = hn;
            if (b <= 0) continue;
            if ((p->sc << 2) > S[j]) S[j] = (i16)(p->sc << 2);
            // where two meet they flow together: a soft fillet of up to 1.5 px, its size growing with the thinner
            const i32 a = H[j], mx = a > b ? a : b, mn2 = 2 * (a < b ? a : b), kk = mn2 < 1536 ? mn2 : 1536;
            i32 v = mx;
            if (kk > 0) { const i32 g = kk - sc_abs(a - b); if (g > 0) v += (((g * g) >> 4) * fillet_inv[(kk + 8) >> 4]) >> 16; }
            H[j] = (i16)(v < 32767 ? v : 32767);
            if (v > peak) peak = v;
        }
    }
    if (!peak) return 0;
    // the shrink eases across the light at 1/48 a px (raised only), so the glow and bend change gradually
    if (np > 1) {   // one pass has a uniform shrink wherever it is lit
        for (i32 j = first + 1; j <= last; j++) if (H[j] > 0 && H[j - 1] > 0 && S[j - 1] - 85 > S[j]) S[j] = (i16)(S[j - 1] - 85);
        for (i32 j = last - 1; j >= first; j--) if (H[j] > 0 && H[j + 1] > 0 && S[j + 1] - 85 > S[j]) S[j] = (i16)(S[j + 1] - 85);
    }
    // where one pass's end meets another's body the edge climbs at most 1.5 px a px (inside the light)
    {
        const i32 cr = core > 1024 ? core : 1024, sl = sc_sdiv(1536 << 8, cr), fl = sc_sdiv(3072 << 8, cr);
        for (i32 j = first + 1; j <= last; j++) if (H[j] > fl && H[j - 1] > fl && H[j - 1] - sl > H[j]) H[j] = (i16)(H[j - 1] - sl);
        for (i32 j = last - 1; j >= first; j--) if (H[j] > fl && H[j + 1] > fl && H[j + 1] - sl > H[j]) H[j] = (i16)(H[j + 1] - sl);
    }
    // join smoothing, 40 px: two box passes inside the light, fading out near its ends so the round ends stay round
    {
        const i32 cr = core > 1024 ? core : 1024, fl = sc_sdiv(2048 << 8, cr), inv = sc_sdiv(1 << 20, 2 * fl);
        // The slope limit never raises the peak. Below the threshold every
        // window has zero weight, so both smoothing passes are identities.
        if (peak <= fl) return 1;
        // Only a run of columns above fl can contain a window that moves.
        // The minimum is over 81 columns, clamped at the screen margins.
        // Beyond each run both passes are identities, including any gaps.
        i16 *tmp = s->A, *prefix = s->B, *suffix = s->C;
        for (i32 lo = first; lo <= last; ) {
            if (H[lo] <= fl) { ++lo; continue; }
            i32 hi = lo;
            while (hi < last && H[hi + 1] > fl) ++hi;
            const i32 begin = lo ? lo + 40 : 0, end = hi == MN - 1 ? hi : hi - 40;
            if (begin <= end) {
                for (i32 j = lo; j < begin; ++j) tmp[j] = H[j];
                for (i32 j = end + 1; j <= hi; ++j) tmp[j] = H[j];
                for (int pass = 0; pass < 2; ++pass) {
                    const i16 *v = pass ? tmp : H;
                    i16 *out = pass ? H : tmp;
                    // Prefix and suffix minima in 81-column blocks. A whole
                    // window spans at most two blocks, or exactly one.
                    i32 block = lo;
                    for (i32 a = lo; a <= hi; a += 81) {
                        block = a;
                        const i32 b = a + 80 < hi ? a + 80 : hi;
                        i32 m = v[a];
                        for (i32 j = a; j <= b; ++j) { if (v[j] < m) m = v[j]; prefix[j] = (i16)m; }
                        m = v[b];
                        for (i32 j = b; j >= a; --j) { if (v[j] < m) m = v[j]; suffix[j] = (i16)m; }
                    }
                    i32 sum = 0;
                    for (i32 j = begin - 40; j <= begin + 40; ++j) sum += v[xyd_clamp(j, lo, hi)];
                    for (i32 j = begin; j <= end; ++j) {
                        const i32 a = j - 40, b = j + 40;
                        i32 mn;
                        if (a < lo) mn = prefix[b > hi ? hi : b];
                        else if (b > hi && a >= block) mn = suffix[a];
                        else {
                            const i32 right = prefix[b > hi ? hi : b];
                            mn = suffix[a] < right ? suffix[a] : right;
                        }
                        const i32 w = smooth10(xyd_clamp(((mn - fl) * inv) >> 10, 0, 1024));
                        const i32 avg = (sum * 809) >> 16;
                        out[j] = (i16)(v[j] + (((avg - v[j]) * w) >> 10));
                        sum += v[b + 1 > hi ? hi : b + 1] - v[a < lo ? lo : a];
                    }
                }
            }
            lo = hi + 1;
        }
    }
    return 1;
}

// the bend: each stretch of light gets one wave, riding from its left end; its height follows the shrink about 0.12 s
// behind, eased across the light so a fresh pass beside a shrinking one never tears it
static void bend(beam_state *s, i32 dt, i32 amp) {
    i16 *H = s->H, *S = s->S, *Y = s->Y, *BD = s->A;   // BD: the bend's height eased across the light
    const i32 k = 4096 - (sc_exp2(-(i32)(((u32)dt * 12311u) >> 16)) << 2);   // 1 - exp(-dt / 0.12), Q12
    for (u32 j = 0; j < MN; j++) {
        s->bs[j] = H[j] > 77 ? (i16)(s->bs[j] + (((S[j] - s->bs[j]) * k) >> 12)) : 4096;
        BD[j] = s->bs[j];
        Y[j] = 0;
    }
    if (!amp) return;
    for (u32 j = 1; j < MN; j++) if (H[j] > 77 && H[j - 1] > 77 && BD[j - 1] - 85 > BD[j]) BD[j] = (i16)(BD[j - 1] - 85);
    for (i32 j = MN - 2; j >= 0; j--) if (H[j] > 77 && H[j + 1] > 77 && BD[j + 1] - 85 > BD[j]) BD[j] = (i16)(BD[j + 1] - 85);
    const i32 ph = (i32)(((s->phase & 0xffffu) * 3600u) >> 16);
    i32 a = -1;
    for (i32 j = 0; j <= MN; j++) {
        const int on = j < MN && H[j] > 77;
        if (on && a < 0) a = j;
        if (!on && a >= 0) {
            const i32 L = j - a;
            if (L > 2) {
                const i32 A = (amp * smooth10(xyd_clamp((L << 10) / 320, 0, 1024))) >> 10;   // px Q8
                for (i32 c = a; c < j; c++) {
                    i32 e = 1024;
                    // Beyond 40 columns the smooth factor is exactly one.
                    if (a > 0 && c - a < 40) e = smooth10(((c - a) << 10) / 40);
                    if (j < MN && j - 1 - c < 40) e = (e * smooth10(((j - 1 - c) << 10) / 40)) >> 10;
                    const i32 w = xyd_sine(15 * (c - a) - ph);
                    Y[c] = (i16)(-((((A * w) >> 10) * e >> 10) * BD[c] >> 12));
                }
            }
            a = -1;
        }
    }
}

// The closed profile: W grown by a 6 px circle and shrunk back, filling notches, into E. Worked on every other
// column (the outlines sample every 2 px), the odd columns filled in between. P: a padded row to work in.
static void close6(const i16 *W, i16 *E, i16 *D, i16 *P) {
    i32 ja = -1, jb = -1;
    for (i32 j = 0; j < MN; j++) { E[j] = 0; if (W[j] > 0) { if (ja < 0) ja = j; jb = j; } }
    if (ja < 0) return;
    ja &= ~1;
    for (i32 j = 0; j < MN; j++) P[j] = W[j] > 0 ? W[j] : NEG;
    const i32 a = ja - 6 < 0 ? 0 : ja - 6, z = jb + 6 > MN - 1 ? MN - 1 : jb + 6;
    for (i32 i = a; i <= z; i += 2) {
        const i16 *q = P + i - 6;
        i32 m = q[0] + arc6[0];
        for (i32 u = 1; u < 13; u++) { const i32 v = q[u] + arc6[u]; m = v > m ? v : m; }
        D[i] = (i16)m;
    }
    for (i32 j = a - PAD; j <= z + PAD; j++) P[j] = j < a || j > z ? 16383 : D[j];   // past the ends the shape carries on
    for (i32 i = ja; i <= jb; i += 2) {
        const i32 w = W[i];
        if (w <= 0) continue;
        const i16 *q = P + i - 6;
        i32 m = q[0] - arc6[0];
        for (i32 u = 2; u < 13; u += 2) { const i32 v = q[u] - arc6[u]; m = v < m ? v : m; }
        E[i] = (i16)(m > w ? m : w);
    }
    for (i32 i = ja + 1; i < jb; i += 2) E[i] = E[i - 1] && E[i + 1] ? (i16)((E[i - 1] + E[i + 1]) >> 1) : 0;
    for (i32 j = a - PAD; j <= z + PAD; j++) P[j] = NEG;
}

// Once a frame: the white is the profile times core, closed; the glow's base is max(profile, white), closed.
static void bases(beam_state *s, i32 core) {
    i16 *P = s->pad + PAD;
    for (i32 j = -PAD; j < MN + PAD; j++) P[j] = NEG;
    i16 *W = s->A;
    for (i32 j = 0; j < MN; j++) W[j] = (i16)((s->H[j] * (core > 1024 ? core : 1024)) >> 10);
    close6(W, s->G, s->B, P);
    if (core >= 1024) { for (i32 j = 0; j < MN; j++) s->WH[j] = s->G[j]; return; }
    for (i32 j = 0; j < MN; j++) W[j] = (i16)((s->H[j] * core) >> 10);
    close6(W, s->WH, s->B, P);
}

// One grey's half-thickness into C: a glow grows out from the closed base by its reach times
// the column's shrink (each lit column lends a circle of that radius). Worked on even columns, odd filled between.
static void band(beam_state *s, u32 b, i32 ja, i32 jb) {
    i16 *E = s->C;
    const i16 *G = s->G, *S = s->S;
    for (i32 j = 0; j < MN; j++) E[j] = G[j];  // close6 never produces negative heights
    if (ja > jb) return;
    const i32 k = band_reach[b];
    i32 tap[2 * PAD + 1], last = -1, Q = 0;   // the circle's heights, kept while the radius stays the same
    for (i32 j = ja; j <= jb; j++) {
        const i32 w = G[j];
        if (w <= 0) continue;
        const i32 kj = (k * S[j]) >> 12;
        if (kj < 32) continue;
        if (kj != last) {
            last = kj; Q = (kj + 255) >> 8;
            const i32 kk = (kj * kj) >> 8, inv = sc_sdiv(1 << 26, kk);             // kk: r^2 px^2 Q8
            for (i32 u = 0; u <= Q; u++) {
                const i32 r = ((u * u) * inv) >> 8;                               // (u / r)^2, Q10
                const i32 height = r > 1024 ? NEG : (kj * sq10(1024 - r)) >> 10;
                tap[Q - u] = height;
                tap[Q + u] = height;
            }
        }
        const i32 o0 = (j - Q) & 1;                // the first even column in reach
        if (j - Q + o0 < 0 || j + Q >= MN) {       // near the rows' ends: by the book
            for (i32 u = -Q + o0; u <= Q; u += 2) { const i32 i = j + u; if (i < 0 || i >= MN) continue; const i32 v = w + tap[u + Q]; if (v > E[i]) E[i] = (i16)v; }
            continue;
        }
        for (i32 u = o0; u <= 2 * Q; u += 2) {
            const i32 i = j - Q + u, v = w + tap[u];
            if (v > E[i]) E[i] = (i16)v;
        }
    }
    ja = ja - PAD < 0 ? 0 : ja - PAD; jb = jb + PAD > MN - 1 ? MN - 1 : jb + PAD;
    for (i32 i = ja | 1; i < jb; i += 2) E[i] = E[i - 1] > 0 && E[i + 1] > 0 ? (i16)((E[i - 1] + E[i + 1]) >> 1) : 0;
}

// ---- the outline: a band's profile fitted with quadratic curves ----

typedef struct { const i16 *d, *Y; i32 ja, jb; } prof_t;
// the band's half-thickness and centre at x (px Q8), between columns
static i32 prof_d(const prof_t *p, i32 x) {
    const i32 f = x - MX0 * 256, j = f >> 8, fr = f & 255;
    const i32 a = j >= p->ja && j <= p->jb ? p->d[j] : 0, b = j + 1 >= p->ja && j + 1 <= p->jb ? p->d[j + 1] : 0;
    return (a * (256 - fr) + b * fr) >> 8;
}
static i32 prof_c(const prof_t *p, i32 x) {
    const i32 f = x - MX0 * 256, j = xyd_clamp(f >> 8, 0, MN - 2), fr = xyd_clamp(f - (j << 8), 0, 256);
    return 120 * 256 + 128 + ((p->Y[j] * (256 - fr) + p->Y[j + 1] * fr) >> 8);
}
// an edge's height and slope at x: sg -1 the top, +1 the bottom (y Q8, slope Q8)
static i32 edge_y(const prof_t *p, i32 x, i32 sg) { return prof_c(p, x) + sg * prof_d(p, x); }

#define Q10(v) ((v) << 2)   // px Q8 to the frame's Q10

// The knots' weights, once a frame from the beam's centre line: a px of length plus 220 px a radian it turns, summed.
// (The tips get their own curve, so only the bend's turning is shared out.)
static void knot_weights(beam_state *s) {
    const i16 *Y = s->Y;
    i32 *cum = s->cum;
    cum[0] = 0;
    i32 pm = 0;
    for (i32 j = 0; j < MN; j++) {
        const i32 m = (j + 1 < MN ? Y[j + 1] : Y[j]) - Y[j];
        const i32 tu = j ? (sc_abs(m - pm) * turn_w[xyd_clamp(sc_abs(m) >> 5, 0, 32)]) >> 8 : 0;
        pm = m;
        cum[j + 1] = cum[j] + 256 + 2 * KNOT_TURN * tu;
    }
}

// Factor once per set of knots. A and B are free between the closing
// pass and the line afterglow. A holds three Q10 weights per sample. The
// 488 px span needs at most 122 samples at 4 px, plus at most six extra
// per segment shorter than 24 px and one round-up per segment (178 * 3 < MN).
static void prepare_fit(fit_t *fit, i16 *weights, i16 *columns, const prof_t *p, const i32 *cum,
                        i32 xl, i32 xr, i32 segs, int ltip, int rtip) {
    fit->full = !ltip && !rtip;
    // the knots
    i32 *kx = fit->kx, *gx = fit->gx, *al = fit->al;
    {
        // a tip gets a curve of its own, about twice as long as the band is thick there (6 .. 30 px, at most a third)
        kx[0] = xl; kx[segs] = xr;
        i32 first = 1, last = segs - 1;
        const i32 tmax = (xr - xl) / 3;
        if (ltip && segs >= 3) { kx[1] = xl + xyd_clamp(xyd_clamp(2 * prof_d(p, xl + 4 * 256), 6 * 256, 30 * 256), 256, tmax); first = 2; }
        if (rtip && segs >= 3) { kx[segs - 1] = xr - xyd_clamp(xyd_clamp(2 * prof_d(p, xr - 4 * 256), 6 * 256, 30 * 256), 256, tmax); last = segs - 2; }
        // the rest shared out by the frame's knot weights, so each curve covers as much length and turning
        const i32 la = kx[first - 1], lb = kx[last + 1];
        const i32 parts = last - first + 2;
        if (!cum) {
            // With Twin flat, one pixel is exactly 256 units of weight.
            for (i32 i = first; i <= last; ++i)
                kx[i] = la + (i32)sc_udiv((u32)(lb - la) * (u32)(i - first + 1), (u32)parts);
        } else {
            const i32 ja = (la >> 8) - MX0, jb = (lb >> 8) - MX0;
            const i32 base = cum[ja] + (((cum[ja + 1] - cum[ja]) * (la & 255)) >> 8);
            const i32 total = cum[jb] + (((cum[jb + 1] - cum[jb]) * (lb & 255)) >> 8) - base;
            i32 j = ja;
            for (i32 s = first; s <= last; s++) {
                const i32 want = base + (i32)sc_udiv((u32)(total > 0 ? total : 0) * (u32)(s - first + 1), (u32)parts);
                while (j < jb && cum[j + 1] <= want) j++;
                const i32 wc = cum[j + 1] - cum[j];
                const i32 fr = sc_sdiv((want - cum[j]) << 8, wc > 0 ? wc : 1);
                kx[s] = ((MX0 + j) << 8) + xyd_clamp(fr, 0, 256);
            }
        }
        for (i32 s = 1; s < segs; s++) if (kx[s] < kx[s - 1] + 256) kx[s] = kx[s - 1] + 256;   // at least a px apart
        for (i32 s = segs - 1; s >= 1; s--) if (kx[s] > kx[s + 1] - 256) kx[s] = kx[s + 1] - 256;
    }
    const i32 n = segs;
    gx[0] = kx[0]; gx[n + 1] = kx[n];
    for (i32 i = 1; i <= n; i++) gx[i] = (kx[i - 1] + kx[i]) >> 1;
    if (n > 1 || !(ltip && rtip)) { if (ltip) gx[1] = kx[0]; if (rtip) gx[n] = kx[n]; }
    al[0] = 1024; al[n] = 0;   // join j = al[j] P[j] + (1 - al[j]) P[j + 1], Q10
    for (i32 j = 1; j < n; j++) al[j] = sc_sdiv((gx[j + 1] - kx[j]) << 10, gx[j + 1] - gx[j]);
    i32 (*A)[SEGS + 2] = fit->matrix;
    for (i32 i = 0; i < n + 2; i++) for (i32 j = 0; j < n + 2; j++) A[i][j] = 0;
    {
        i32 used = 0;
        const i32 xstart = kx[0] + 256, xend = kx[n];
        for (i32 k = 0; k < n; k++) {
            fit->end[k] = (i16)used;
            const i32 w = kx[k + 1] - kx[k], st = w >= 24 * 256 ? 4 : 2;      // long curves sampled every 4 px
            i32 X = (kx[k] + 255) >> 8;
            if ((X << 8) < xstart) X = xstart >> 8;
            if ((X << 8) >= kx[k + 1] || (X << 8) >= xend) continue;
            i32 f = sc_sdiv(((X << 8) - kx[k]) << 10, w);
            const i32 step = sc_sdiv((st << 8) << 10, w);
            const int kind = gx[k + 1] == kx[k] ? 1 : gx[k + 1] == kx[k + 1] ? 2 : 0;
            const i32 a0 = al[k], a1 = al[k + 1];
            i32 *A0 = A[k], *A1 = A[k + 1], *A2 = A[k + 2];
            for (; (X << 8) < kx[k + 1] && (X << 8) < xend; X += st, f += step) {
                const i32 fc = f > 1024 ? 1024 : f;
                const i32 t = kind == 1 ? sq10(fc) : kind == 2 ? 1024 - sq10(1024 - fc) : fc;
                const i32 u = 1024 - t, b0 = (u * u) >> 10, b1 = (2 * t * u) >> 10, b2 = (t * t) >> 10;
                const i32 c0 = (b0 * a0) >> 10, c1 = ((b0 * (1024 - a0)) >> 10) + b1 + ((b2 * a1) >> 10), c2 = (b2 * (1024 - a1)) >> 10;
                columns[used++] = (i16)(X - MX0);
                *weights++ = (i16)c0; *weights++ = (i16)c1; *weights++ = (i16)c2;
                A0[k] += (c0 * c0) >> 12; A0[k + 1] += (c0 * c1) >> 12; A0[k + 2] += (c0 * c2) >> 12;
                A1[k + 1] += (c1 * c1) >> 12; A1[k + 2] += (c1 * c2) >> 12;
                A2[k + 2] += (c2 * c2) >> 12;
            }
            fit->end[k] = (i16)used;
        }
        for (i32 i = 0; i < n + 2; i++) for (i32 j = 0; j < i; j++) A[i][j] = A[j][i];
    }
    fit->missing = 0;
    for (i32 i = 1; i <= n; i++)
        if (A[i][i] < 16) {
            for (i32 j = 0; j < n + 2; j++) A[i][j] = A[j][i] = 0;
            A[i][i] = 256;
            fit->missing |= 1u << i;
        }
    // Save the two subdiagonal multipliers in the entries eliminated.
    for (i32 i = 1; i <= n; i++)
        for (i32 q = i + 1; q <= n && q <= i + 2; q++) {
            if (!A[q][i]) continue;
            const i32 f = sc_sdiv(A[q][i] << 10, A[i][i]);
            A[q][i] = f;
            for (i32 j = i + 1; j <= n && j <= i + 2; j++) A[q][j] -= (f * A[i][j]) >> 10;
        }
}

// Fits the band in d (half-thickness, px Q8) about the line 120.5 + Y into the outline; 0 if there is none.
static int outline(beam_state *s, xyd_path *path, const i16 *d, const i16 *Y, const i32 *cum, i32 *cover_a, i32 *cover_b) {
    prof_t p = {d, Y, 0, MN - 1};
    while (p.ja < MN && d[p.ja] <= 77) ++p.ja;
    if (p.ja == MN) return 0;
    while (d[p.jb] <= 77) --p.jb;
    if (cover_a) { *cover_a = p.ja; *cover_b = p.jb; }   // where the white is drawn: the line never shows across it
    const i32 xa = (MX0 + p.ja) * 256, xe = (MX0 + p.jb + 1) * 256;
    const int ltip = xa > -4 * 256, rtip = xe < 484 * 256;
    const i32 xl = ltip ? xa : -4 * 256, xr = rtip ? xe : 484 * 256;
    if (xr - xl < 512) return 0;
    i32 segs = (xr - xl) >> 9;
    if (segs > SEGS) segs = SEGS;
    if (segs < 1) segs = 1;
    fit_t *fit = &s->fit;
    if (!fit->full || ltip || rtip) prepare_fit(fit, s->A, s->B, &p, cum, xl, xr, segs, ltip, rtip);
    const i32 *kx = fit->kx, *gx = fit->gx, *al = fit->al;
    const i32 (*A)[SEGS + 2] = fit->matrix;
    const i32 n = segs, tip = 38;
    i32 P[2][SEGS + 2], r[2][SEGS + 2];
    const i32 ref = 120 * 256 + 128;
    for (int e = 0; e < 2; e++) {
        const i32 sg = e ? 1 : -1;
        P[e][0] = (ltip ? prof_c(&p, kx[0]) + sg * tip : edge_y(&p, kx[0], sg)) - ref;
        P[e][n + 1] = (rtip ? prof_c(&p, kx[n]) + sg * tip : edge_y(&p, kx[n], sg)) - ref;
    }
    for (i32 i = 0; i < n + 2; i++) r[0][i] = r[1][i] = 0;
    const i16 *weights = s->A;
    i32 used = 0;
    for (i32 k = 0; k < n; ++k) {
        i32 *R0 = r[0] + k, *R1 = r[1] + k;
        while (used < fit->end[k]) {
            const i32 j = s->B[used++], yc = Y[j], dd = j >= p.ja && j <= p.jb ? d[j] : 0;
            const i32 c0 = *weights++, c1 = *weights++, c2 = *weights++;
            const i32 yt = yc - dd, yb = yc + dd;
            R0[0] += (c0 * yt) >> 12; R0[1] += (c1 * yt) >> 12; R0[2] += (c2 * yt) >> 12;
            R1[0] += (c0 * yb) >> 12; R1[1] += (c1 * yb) >> 12; R1[2] += (c2 * yb) >> 12;
        }
    }
    for (int e = 0; e < 2; e++)
        for (i32 i = 1; i <= n; i++) {
            if (fit->missing & (1u << i)) r[e][i] = (edge_y(&p, gx[i], e ? 1 : -1) - ref) >> 2;
            else r[e][i] -= (A[i][0] * P[e][0] + A[i][n + 1] * P[e][n + 1]) >> 10;
        }
    for (i32 i = 1; i <= n; i++)
        for (i32 q = i + 1; q <= n && q <= i + 2; q++) {
            const i32 f = A[q][i];
            r[0][q] -= (f * r[0][i]) >> 10; r[1][q] -= (f * r[1][i]) >> 10;
        }
    for (int e = 0; e < 2; e++) {
        for (i32 i = n; i >= 1; i--) {
            i32 v = r[e][i] << 2;                                            // Q8 px x Q8
            for (i32 j = i + 1; j <= n && j <= i + 2; j++) v -= (A[i][j] * P[e][j]) >> 8;
            P[e][i] = sc_sdiv(v << 8, A[i][i]);
        }
        for (i32 i = 0; i <= n + 1; i++) P[e][i] += ref;
    }
    for (i32 i = 1; i <= n; i++) if (P[1][i] < P[0][i] + 26) { const i32 m = (P[0][i] + P[1][i]) >> 1; P[0][i] = m - 13; P[1][i] = m + 13; }
    if (ltip) { if (P[0][1] > P[0][0] - 32) P[0][1] = P[0][0] - 32; if (P[1][1] < P[1][0] + 32) P[1][1] = P[1][0] + 32; }
    if (rtip) { if (P[0][n] > P[0][n + 1] - 32) P[0][n] = P[0][n + 1] - 32; if (P[1][n] < P[1][n + 1] + 32) P[1][n] = P[1][n + 1] + 32; }
    i32 J[2][SEGS + 1];
    for (int e = 0; e < 2; e++)
        for (i32 j = 0; j <= n; j++) J[e][j] = j == 0 ? P[e][0] : j == n ? P[e][n + 1] : ((al[j] * P[e][j] + (1024 - al[j]) * P[e][j + 1]) >> 10);
    // Command kinds are fixed by the segment count. The joins and controls
    // sometimes stop moving before the trail disappears. Keep the key in
    // that case so the renderer can reuse the already installed curve.
    int same = path->key && path->count == (u32)(2 * n + 2);
    for (i32 j = 0; same && j <= n; ++j) {
        const i32 top = j, bottom = 2 * n + 1 - j;
        same = path->commands[top].end.x == Q10(kx[j]) && path->commands[top].end.y == Q10(J[0][j]) &&
               path->commands[bottom].end.x == Q10(kx[j]) && path->commands[bottom].end.y == Q10(J[1][j]);
        if (same && j) {
            same = path->commands[top].control.x == Q10(gx[j]) && path->commands[top].control.y == Q10(P[0][j]) &&
                   path->commands[bottom + 1].control.x == Q10(gx[j]) && path->commands[bottom + 1].control.y == Q10(P[1][j]);
        }
    }
    if (same) return 1;
    if (!++path->key) path->key = 1;
    xyd_move_to(path, Q10(kx[0]), Q10(J[0][0]));
    for (i32 s = 0; s < n; s++) xyd_quad_to(path, Q10(gx[s + 1]), Q10(P[0][s + 1]), Q10(kx[s + 1]), Q10(J[0][s + 1]));
    xyd_line_to(path, Q10(kx[n]), Q10(J[1][n]));
    for (i32 s = n - 1; s >= 0; s--) xyd_quad_to(path, Q10(gx[s + 1]), Q10(P[1][s + 1]), Q10(kx[s]), Q10(J[1][s]));
    return 1;
}

static void art(xyd_art *a) {
    art_begin(a, BANDS, 0, NODES, 1);
    art_quadratic(a, CMDS);
    sc_panel(a, 0);                       // no header bar: the titles and values sit on black
    art_palette(a, 0, G_CD, G_CD, 0);
    float q[2 * (2 * CMDS - 1)];
    for (u32 i = 0; i < 2 * CMDS - 1; i++) { q[2 * i] = 100.f + 8.f * (float)i; q[2 * i + 1] = 120.f + (i & 1 ? 4.f : -4.f); }
    for (u32 b = 0; b < WHITE; b++) art_quad_path(a, (int)b, q, band_grey[b], ART_NONE, 0);   // the glow, darkest first
    for (u32 side = 0; side < 2; side++)                                                       // the line beside it
        for (u32 k = 0; k < 6; k++) {
            float r[8];
            pts_rect(r, 0, 0, LINE_W, 1);
            art_path(a, (int)(LINE0 + 6 * side + k), r, 4, line_grey[k], ART_NONE, 0);
        }
    art_quad_path(a, WHITE, q, 0xFFFFFFu, ART_NONE, 0);                                       // the white over it all, true white
}
static void reset(void *sv) { beam_state *s = (beam_state *)sv; s->ready = 0; }

static void line_piece(xyd_frame *f, u32 node, i32 a, i32 b) {   // columns a..b of row 120, or hidden
    if (a < 0 || b < a) { xyd_hide(f, node); return; }
    xyd_place(f, node, a << 10, 120 << 10, XYD_UNIT, 0, XYD_KEEP);
    xyd_stretch(f, node, ((b - a + 1) << 10) / LINE_W);
}

static void display(void *sv, const xyd_input *in, xyd_frame *f) {
    beam_state *s = (beam_state *)sv;
    static const char *const titles[4] = {"smear", "growl", "twin", "plasma"};
    sc_own_header(f, in, titles);
    // the knobs, as the sketch read its 00..99: growl x0.53 .. x2 (to 0.01), twin 0 .. 12 px (to 0.1), plasma 7 steps
    const i32 core = sc_sdiv((53 + sc_sdiv(147 * sc_percent(in->parameters[1]) + 49, 99)) << 10, 100);
    const i32 amp = sc_sdiv((sc_sdiv(120 * sc_percent(in->parameters[2]) + 49, 99)) << 8, 10);
    const i32 line = 6 - sc_sdiv(6 * sc_percent(in->parameters[3]) + 49, 99);   // 6 off .. 0 the brightest
    const i32 rest = line >= 6 ? -1 : 5 - line;                             // its grey among the line's six
    const i32 left = sc_entrance(&s->entrance, in, !s->ready, 192);
    const i32 opening = left ? (left * left + 18) / 36 : 0;   // squared remaining fraction, Q10
    if (!s->ready) {
        s->ready = 1; s->was_lit = s->warm = 0; s->count = 0; s->serial = in->note_serial; s->phase = 0;
        for (u32 j = 0; j < MN; j++) s->bs[j] = 4096;
        for (u32 i = 0; i < 480; i++) s->heat[i] = 0;
    }
    // the screen's time: 1.2 x the clock, a frame at most 0.05 s
    const i32 raw = xyd_clamp(in->elapsed, 0, 51) << 6, dt = (raw * 1229) >> 10;   // Q16 s
    // each note starts a pass (up to 24 at once; the oldest gives way)
    u32 fresh = in->note_serial - s->serial;
    s->serial = in->note_serial;
    if (fresh > 8) fresh = 8;
    for (u32 i = 0; i < fresh; i++) {
        if (s->count >= NOTES) { for (u32 k = 1; k < NOTES; k++) s->t[k - 1] = s->t[k]; s->count--; }
        s->t[s->count++] = 0;
    }
    pass_t ps[NOTES];
    u32 np = 0, keep = 0;
    for (u32 i = 0; i < s->count; i++) {
        s->t[i] += dt;
        if (pass_at(&ps[np], s->t[i], core)) { np++; s->t[keep++] = s->t[i]; }
    }
    s->count = (u8)keep;
    s->phase += (u32)(((u32)dt * 39322u) >> 16);   // 0.6 turns a second, Q16 turns
    const int lit = np && merge(s, ps, np, core);
    if (lit) bend(s, dt, amp);
    else if (s->was_lit) for (u32 j = 0; j < MN; j++) s->bs[j] = 4096;
    s->was_lit = (u8)lit;
    // the seven greys
    i32 ca = -1, cb = -1;
    i32 ja = 0, jb = MN - 1;
    if (lit) {
        bases(s, core);
        if (amp) knot_weights(s);
        s->fit.full = 0;
        // All six glow bands grow from the same nonempty columns.
        while (ja < MN && s->G[ja] <= 0) ++ja;
        while (jb >= ja && s->G[jb] <= 0) --jb;
    }
    for (u32 b = 0; b < BANDS; b++) {
        xyd_path *path = &f->paths[b];
        int shown = 0;
        if (lit) {
            if (b != WHITE) band(s, b, ja, jb);
            shown = outline(s, path, b == WHITE ? s->WH : s->C, s->Y, amp ? s->cum : 0, b == WHITE ? &ca : 0, b == WHITE ? &cb : 0);
        }
        if (!shown) {
            // The SDK validates hidden outlines too. Seed each once and
            // leave its geometry alone on subsequent hidden frames.
            if (!path->key) {
                xyd_move_to(path, 0, 0);
                xyd_line_to(path, 1 << 10, 1 << 10);
                path->key = 1;
            }
            xyd_hide(f, b);
        } else xyd_place(f, b, 0, 0, XYD_UNIT, 0, XYD_KEEP);
    }
    // Once the last afterglow has faded, the line is uniform. The clock and
    // note tracking still advance, including on a change to plasma.
    if (!lit && !s->warm) {
        // Draw the thread out from its centre. A real note takes over immediately.
        // Even with Plasma off, a faint thread appears and fades on selection.
        const i32 inset = (opening * 112 + 512) >> 10;
        const i32 shine = xyd_clamp(rest + ((3 * opening + 512) >> 10), -1, 5);
        for (i32 k = 0; k < 6; ++k) {
            line_piece(f, LINE0 + k, k <= shine ? inset : -1, 479 - inset);
            line_piece(f, LINE0 + 6 + k, -1, -1);
        }
        return;
    }
    // the line: warm where the beam is (over 0.5 px of profile), ahead of it over 40 px, fading 0.05 s behind
    {
        const i16 *H = s->H;
        i16 *dist = s->A;
        for (i32 j = 0; j < MN; j++) dist[j] = lit && H[j] > 128 ? 0 : (j ? (i16)(dist[j - 1] < 255 ? dist[j - 1] + 1 : 255) : 255);
        for (i32 j = MN - 2; j >= 0; j--) if (dist[j + 1] + 1 < dist[j]) dist[j] = (i16)(dist[j + 1] + 1);
        const i32 rise = xyd_clamp((dt * 8456) >> 16, 0, 256);                       // dt / 0.03, Q8
        const i32 fade = sc_exp2(-(i32)(((u32)dt * 29545u) >> 16));                   // exp(-dt / 0.05), Q10
        i16 *ranks = s->B;
        u32 warm = 0;
        for (i32 i = 0; i < 480; i++) {
            const i32 dd = dist[i - MX0], target = dd <= 0 ? 255 : dd < 41 ? lead_heat[dd] : 0;
            i32 h = s->heat[i];
            h = target > h ? h + (((target - h) * rise) >> 8) : ((h * fade) >> 10 > target ? (h * fade) >> 10 : target);
            s->heat[i] = (u8)xyd_clamp(h, 0, 255);
            warm |= s->heat[i];
            i32 r = 5;
            while (r > rest && s->heat[i] <= heat_step[r]) --r;
            ranks[i] = (i16)r;
        }
        s->warm = (u8)warm;
        // each grey of the line, on each side of where the white covers it, from its first to its last column
        const i32 c0 = ca >= 0 ? ca + MX0 : 480, c1 = cb >= 0 ? cb + MX0 : -1;   // screen columns the white covers
        for (u32 side = 0; side < 2; side++) {
            i32 lo = side ? (c1 + 1 > 0 ? c1 + 1 : 0) : 0, hi = side ? 479 : (c0 - 1 < 479 ? c0 - 1 : 479);
            // Each brighter interval is contained in the previous one. Walk
            // the two ends inward at most once across the line, even with gaps.
            for (i32 k = 0; k < 6; k++) {
                while (lo <= hi && ranks[lo] < k) ++lo;
                while (lo <= hi && ranks[hi] < k) --hi;
                line_piece(f, LINE0 + 6 * side + (u32)k, lo <= hi ? lo : -1, hi);
            }
        }
    }
}

typedef beam_state sc_state;   // the screen's state by one name, so a machine can check it fits its DisplayState
const xyd_screen screen_additive = {"additive", {"smear", "growl", "twin", "plasma"}, sizeof(beam_state), art, reset, display};
