// The golden run: every engine over many settings (the knobs' ends and middle, random knobs, knobs moving mid-note, notes from 24 to
// 108 with detune, random velocities), hashed. Any change to an engine's sound changes its hash.
static Voice gv;
static u32 grng = 1;
static u32 grnd() { grng = grng * 1664525u + 1013904223u; return grng; }
static u64 golden_run(int e) {
    u64 h = 1469598103934665603ull; grng = 12345;
    static const int NOTES[] = { 24, 36, 48, 55, 60, 67, 72, 84, 96, 108 };
    for (int r = 0; r < 60; ++r) {
        int note = NOTES[r % 10];
        q31 p[4], p2[4];
        for (int k = 0; k < 4; ++k) { p[k] = (q31)(grnd() >> 1); p2[k] = (q31)(grnd() >> 1); }
        if (r < 8) for (int k = 0; k < 4; ++k) p[k] = r & 1 ? 0x7fffffff : r & 2 ? 0 : HALF;
        syn_start(&gv, e, (note << 8) + (r % 3) * 37, (q31)((grnd() >> 1) | 0x10000000), 777 + r);
        q31 out[BLOCK];
        for (int b = 0; b < 200; ++b) {
            q31 pp[4];
            for (int k = 0; k < 4; ++k) pp[k] = b < 100 ? p[k] : p[k] + (q31)(((i64)(p2[k] - p[k]) * (b - 100)) / 100);
            syn_render(&gv, pp, out);
            for (int i = 0; i < BLOCK; ++i) { h ^= (u32)out[i]; h *= 1099511628211ull; }
        }
    }
    return h;
}

// The extra run: what golden_run leaves out. Long notes (4.4 s each: drop, zap, orbit, gem's falls and resonator's ring play
// out), pitch bends (gliding two octaves, jumping an octave, vibrato), every knob at its edges (00, 50 and just either side,
// 51, 70, 06 and each step's boundary, with a jump to the far end), notes from 0 to 127 and velocities from 0 to full.
#include "defaults.h"
static void golden_hash_block(u64 *h, const q31 *out) { for (int i = 0; i < BLOCK; ++i) { *h ^= (u32)out[i]; *h *= 1099511628211ull; } }
static u64 golden_extra(int e) {
    u64 h = 1469598103934665603ull; grng = 54321;
    q31 out[BLOCK], p[4];
    // long notes
    static const int LN[4] = { 36, 60, 84, 48 };
    static const q31 LV[4] = { Q1, HALF, 0x02000000, 0 };
    for (int r = 0; r < 4; ++r) {
        for (int k = 0; k < 4; ++k) p[k] = r == 0 ? ENGINE_KNOBS[e][k] : r == 1 ? QF(0.75) : r == 2 ? (q31)(grnd() >> 1) : Q1;
        syn_start(&gv, e, LN[r] << 8, LV[r], 99 + r);
        for (int b = 0; b < 3000; ++b) { syn_render(&gv, p, out); golden_hash_block(&h, out); }
    }
    // bends
    static const int BN0[6] = { 30, 50, 70, 86, 40, 60 };
    for (int r = 0; r < 6; ++r) {
        for (int k = 0; k < 4; ++k) p[k] = r < 2 ? ENGINE_KNOBS[e][k] : (q31)(grnd() >> 1);
        const i32 n0 = BN0[r] << 8, dir = r & 1 ? 1 : -1;
        syn_start(&gv, e, n0, (q31)((grnd() >> 1) | 0x20000000), 300 + r);
        for (int b = 0; b < 300; ++b) {
            if (b >= 50 && b < 90) gv.note = n0 + dir * 24 * 256 * (b - 49) / 40;      // a glide of two octaves
            else if (b == 150) gv.note = n0 - dir * 12 * 256;                         // a jump of an octave the other way
            else if (b == 200) gv.note = n0;
            else if (b > 220) gv.note = n0 + ((b & 7) < 4 ? 64 : -64);                // vibrato, a quarter of a semitone
            syn_render(&gv, p, out); golden_hash_block(&h, out);
        }
    }
    // knob edges
    q31 edge[96]; int ne = 0;
    static const q31 FIX[] = { 0, 1, QF(0.06), HALF - 1, HALF, HALF + 1, QF(0.51) - 1, QF(0.51), QF(0.7) - 1, QF(0.7), QF(0.7) + 1, Q1 - 1, Q1 };
    for (unsigned i = 0; i < sizeof FIX / sizeof FIX[0]; ++i) edge[ne++] = FIX[i];
    static const int STEPS[] = { 3, 4, 5, 7, 15 };
    for (int s = 0; s < 5; ++s) for (int i = 1; i < STEPS[s]; ++i) {
        q31 v = (q31)(((i * 32768 + STEPS[s] - 1) / STEPS[s]) << 16);   // the first word of step i (stepn's boundary)
        edge[ne++] = v; edge[ne++] = v - 1;
    }
    static const int EN[5] = { 0, 36, 60, 96, 127 };
    for (int k = 0; k < 4; ++k) for (int j = 0; j < ne; ++j) {
        for (int i = 0; i < 4; ++i) p[i] = ENGINE_KNOBS[e][i];
        p[k] = edge[j];
        syn_start(&gv, e, EN[j % 5] << 8, j & 1 ? Q1 : HALF, 500 + j);
        for (int b = 0; b < 80; ++b) {
            if (b == 60) p[k] = edge[j] < HALF ? Q1 - edge[j] : 0;   // a jump to the other end
            syn_render(&gv, p, out); golden_hash_block(&h, out);
        }
    }
    if (e == ENG_ADDITIVE) {                                  // additive's loudest power: growl and plasma high, shape at the
        static const int AN[2] = { 42, 0 };                   // sync, 256 harmonics (its sum passes 2^31: additive_fill2)
        // Full scale is Q1. Scaling 1.0 by 2^31 would exceed the signed Q31 range.
        static const q31 AP[2][4] = { { QF(0.5354), Q1, 0, QF(0.9697) }, { QF(0.7273), QF(0.9899), 0, QF(0.9899) } };
        for (int r = 0; r < 2; ++r) {
            syn_start(&gv, e, AN[r] << 8, Q1, 900 + r);
            for (int b = 0; b < 120; ++b) { syn_render(&gv, AP[r], out); golden_hash_block(&h, out); }
        }
    }
    return h;
}
