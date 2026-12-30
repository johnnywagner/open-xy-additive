// Synthlab engines: resonator, additive, barcode, ether, twist, gem.
// Each voice renders 64-sample blocks of Q31 audio from four knobs, written for the OP-XY's Blackfin
// (fixed point only, no float in the audio path). docs/ENGINES.md describes what every knob does.
#pragma once
#include "dsp.h"

// Engine ids. The numbers are fixed: saved profiles, the page and the golden test all use them.
enum {
    ENG_RESONATOR = 0,
    ENG_ADDITIVE  = 1,
    ENG_BARCODE   = 2,
    ENG_ETHER     = 3,
    ENG_TWIST     = 4,
    ENG_GEM       = 5,
    ENGINE_COUNT
};

// ---- resonator: six tuned resonators struck by a mallet, with a slow warble per mode
#define NM 6
typedef struct {
    Reso m[NM];                         // the six resonators
    Ramp g[NM];                         // each mode's level, smoothed
    q31 gs[NM], gb[NM];                 // each mode's level at the strike and while bowed
    u32 wph[NM];                        // each mode's warble phase
    u32 mph, minc;                      // the mallet's phase and increment (one half-cycle per strike)
    q31 mamp, nlp;                      // the mallet's level; the bowing noise's low-pass
    u32 kinc[NM]; i32 ktk[NM];          // each mode's tuning, kept while its pitch and ring time hold (kinc 0: none yet)
    q31 ksin[NM], ksq[NM], keps[NM];
    // what body, material, the note and velocity decide, kept while they hold (bkey: the body's step, material and the note;
    // bset 0: none yet)
    q31 bkey[3]; i32 bset, ph, st;   // ph: which half of the control this block runs; st: the note's start, by block
    i32 tq, tr;                         // the modes still to tune to the latest pitch, body or material (a mask), and the next
    i32 pend, rot;                      // the light slot's work still to do (1, 2: the body's two halves, 4: the light), whose turn
    i32 sti; q31 stf, se, lc;           // the body's halves between them (its type, the way to the next, the shares' power); color lit
    i32 btk[3];                         // the ring time of the fundamental, the second mode and the rest, before material
    i32 bx, blrs[NM], btop, boff, bhiR, bover;
    q31 bnk[NM], bbow, brw, be0; i32 brsh; u32 bcap;
    q31 lit[NM];                        // each mode's lit level (the light's half, for the levels')
    Half up;
} Resonator;

// ---- additive: a single-cycle wavetable rebuilt by an inverse FFT, its work spread over a size-dependent number of blocks
// Three tables (fading out, fading in, being built), the FFT buffers, and the partial levels in progress.
#define BN 1024                         // largest table, points
#define BK 256                          // most partials
typedef struct {                        // the settings of the table being built, worked out once and used across the round
    i32 K, lg;                          // partials, log2 of the table size
    i32 c, cs;                          // tone: the peak's place, and the place its upper side is measured from (log2 partial, Q16)
    i32 wi; q31 wf, wfe;                // shape: its zone (saw-square, pulse, pulse-sync, sync-primes) and the two sources' shares
    u32 pw, cstep;                      // the pulse's width; phase: the comb's step per partial
    i32 sr, sir;                        // shape's sync: the slave's ratio and its inverse (Q16)
    i32 zF;                             // zap: the front (log2 partial, Q16)
    u32 zq;                             // 2^(31 - zF) (set by zF, so not compared)
} AdditiveSet;
typedef struct {
    AdditiveSet set;
    u32 ph, kq;                         // the table's phase; additive_set's quotients for the note, K | Kh << 16 (0: none yet)
    u32 ph2;                            // phase's upper half: the detuned second read's phase (the reese)
    i32 stage, ia, ib, ic, lg[3];       // the build's stage and which table plays, fades in and is built
    i32 hr[3];                          // each table's headroom: the gain (Q14) that plays its peak at 30000 (tables are made at half level)
    Ramp g;
    // (what every block reads, together: fewer data lines)
    i32 skip;                           // 1: this round's table would be the one playing (both tables already are): not built
    i32 warm;                           // 1 while the note's first table is built, over the first ADDITIVE_WARM blocks (silent)
    i32 fade;                           // blocks left of the fade-in once it sounds (two)
    i32 bt;                             // tone's bite: blocks left (additive_bite_start)
    i32 rq;                             // the reese's share last block (Q15), so it glides
    i32 rr;                             // and over the rest's (Q15: rq / (1 - rq))
    i32 stdy, vn; u32 ih, ih2;          // settled (held, its level and the reese's share still): the note it was for and its reads'
                                        // steps, so a block plays straight from them (additive_held)
    i32 nx, px, rise;                   // the note now and at the last table's settings (log2 increment, Q16): a pitch on the rise
                                        // (a glide, a bend: rise) builds the next table for where it is going (additive_set)
    AdditiveSet tset[3];                // the settings each table was built from
    i32 tn;                             // the sine transform's input shift (additive_pre to additive_out)
    i32 fn; q31 fg, fa1, ftop;          // the level (additive_fill1 to additive_pre): the shift, the gain, the fundamental, the loudest
    int16_t kz, kr, kb0, kb1, kc0, kc1, ksl, ka;   // where the partials' factors start and end (the zap, its ramp, the bump, the
                                        // second, the slope, the slope's top two octaves)
    i32 pk, po;                         // additive_out's peak and odd points' running sum, from chunk to chunk
    q31 bb, b2, sk, skp;                // tone's and shape's upper halves, for the table being built: the floor under the bump, the
                                        // second bump, the slope (on the primes) (set by c, K, wi and wf, so not in AdditiveSet)
    q31 bD, bq, bk;                     // tone's bite: the second read's lead at the start (of a cycle), 1 / its blocks, its share
    q31 sp[4];                          // the knobs the settings were last worked out for (held, with the note: not again)
    // last, and not cleared at a note's start (each is written before it is read: ADDITIVE_KEEP)
    int16_t tab[3][BN + 2];             // (each with a guard point after its last: 0, as its first, so a read needs no wrap)
    q31 ri[BN / 2], a[BK + 1];              // the FFT's complex points, real and imaginary side by side
} Additive;
#define ADDITIVE_KEEP ((int)(sizeof(int16_t) * 3 * (BN + 2) + sizeof(q31) * (BN / 2 + BK + 1)))

// ---- barcode: FM, a carrier and two pairs of operators at neighbouring ratios, crossfaded
typedef struct { u32 pc, p1[2], p2[2]; q31 f0, f1[2], f2[2]; Ramp t, t2, d; Dc dc; i32 r[2], ro[2], fade[2]; } Barcode;   // r: op1's, op2's ratio; ro, fade: the one it left, fading out

// ---- ether: ten sine partials (1 .. 5, 7, 9, 11, 13, 14 of the note) in orbit
#define NE 10
typedef struct {
    u32 ph[NE], ph2[NE], dh[NE]; u32 orb;   // each partial's copies' phases, half their difference (unison); the orbit's
    i32 key[4];                         // the knobs and note the rest was worked out for
    u32 ic[NE], ua[NE]; q31 cv[NE];     // by key: each partial's increment, its upper copy's, and its cos w
    i32 du; q31 uq;                     // the unison: its spread, its level
    uint16_t tp, hp; uint8_t tr, hr, rr; i32 ws; u32 bi, cap, ud; q31 wd, wl;   // partials still to retune (a mask), those to take halo's level; the
                                        // next of each; the orbit's round robin; light's step (and under 13 its two voices' detune, up and down, Q30); the
                                        // note's increment, the highest a partial may have,
                                        // unison's ratio, for them
    q31 a0[NE], tg[NE];                 // each partial's level, and on the orbit (a third renewed a block)
    q31 gl[NE], gg[NE];                 // each partial's level and gain the last block ended on
    i32 hl, ht; q31 hk[2], hg; uint8_t hn;  // the level that holds halo even (log2, Q16; ETH_LEVEL), where it is going, the halo and
                                        // orbit that was for; partials still to take before it lands
    Half up;
} Ether;

// ---- twist: a saw through a resonant, driven filter with a throat
typedef struct { u32 inc, inv; i32 dep, lb; q31 kd, dg, lvl, tq, g[3]; } TwistK;     // g: the filter's q, the throat's level x and pitch tf
typedef struct { u32 ph; q31 e, lo, bp, t1, t2; Dc dc; q31 ft[33], lv, pdg, plv;   // ft: the cutoff by the sweep's level; lv: the level;
                                                         // pdg, plv: drive and the level the last block ended on
                 TwistK k; i32 kn, kw, kr, gl, gt; q31 kp[4];     // the block's settings, for the note kn and knobs kp; kw: parts
                                                         // waiting; gl: the filter's settings still gliding, gt: blocks the table
                                                         // has left to glide (twist_glide_t)
                 i32 tb, td, ts, tl, tx, tbk[2]; q31 tc, tr;   // the table being rebuilt: the next point, more to do (td), taken at
                                                         // once (ts: the note moved; tl, tx the note it was for), for tbk, c, r
                 i32 lt, ld, lg; q31 lpk[4], nq, nx, ndg;   // the level's pass: the next step, more to do, the sum, for lpk
                 q31 gg[3], ftt[33]; } Twist;            // where k.g and ft are going

// ---- gem: two-operator metal with feedback, and the note held under it
typedef struct { i32 key[5]; u32 inc, i1, i2; q31 n1, n2, ki, kf, kc, ie, fe, cmax, cl, lvl; } GemK;     // by note and knobs
typedef struct { u32 pc, pm, pn; q31 fb, cl, ie, fe, dp, fp, pa, pb; u32 q1, q2; Ramp ax, an; GemK k; q31 ex, nm, dk; u32 blk; i32 kw, kr; } Gem;       // ax, an: the note held
                                                              // under the metal, and the level kept (ex, nm their targets, for depth dk);
                                                              // pa, pb: each modulator's depth where the last block ended; q1, q2 its increment

typedef struct Voice {
    i32 engine, note;   // note: Q8 semitones (60 << 8 is middle C); the host may change it for bends
    q31 vel;
    u32 rng;
    i32 first;          // 1 until the first block has rendered
    q31 kp[4];          // the knobs as the engine takes them: the host's, smoothed (KNOB_SMOOTH in engines.cpp)
    union {
        Additive additive;
    } u;
} Voice;

// Start a note: clears the voice. engine 0 .. 5 (anything else plays resonator); velocity Q31 0 .. 1 (held to that);
// seed starts the voice's noise.
SYN_API void syn_start(Voice *v, i32 engine, i32 note_q8, q31 velocity, u32 seed);
// Render one block: params[0 .. 3] the four knobs (Q31, 0 .. 1 as 00 .. 99), out 64 samples of Q31.
SYN_API void syn_render(Voice *v, const q31 *params, q31 *out);
SYN_API i32 syn_voice_size(void);
// The note (Q8 semitones) of a phase increment (one cycle = 2^32 a sample at 44.1 kHz), rounded to the nearest 1/256
// semitone: for a host that gives pitch as increments (the OP-XY does, 64 a block). An in-tune key's increment gives
// exactly that key (key << 8), so the engines sound as when given the key; bends land in between. Once a block; one divide.
SYN_API i32 syn_note_q8(u32 inc);
// Resonator's body knob: the body at each of its fifteen places (0 .. 8 gong, gong-drum, drum, drum-string, string,
// string-bar, bar, marimba, tine; 9 .. 14 kettle, plate, tube, bell, glass, bowl), ordered by how far the first overtone
// sits over the fundamental, from close and clangy to far and pure: skins, strings, bell and plate, glass, bar, bowl, tube,
// marimba, tine (x1.17 on the gong to x6.27 on the tine).
static const unsigned char RESONATOR_ORD[15] = { 0, 1, 2, 9, 3, 4, 12, 10, 13, 5, 6, 14, 11, 7, 8 };
