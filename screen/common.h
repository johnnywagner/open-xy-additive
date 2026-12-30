// Integer helpers shared by the screens' display code: no floating point, 32-bit only, as on the device.
// (Division by a constant still calls a helper on Blackfin; keep divides out of per-node loops.)
#pragma once
#include "screens.h"

// n / d (the device links the SDK's divide.s, which takes only as many steps as the quotient has bits)
static inline u32 sc_udiv(u32 n, u32 d) { return d ? n / d : 0xffffffffu; }
static inline i32 sc_sdiv(i32 n, i32 d) {
    const int neg = (n < 0) != (d < 0);
    const i32 q = (i32)sc_udiv((u32)(n < 0 ? -n : n), (u32)(d < 0 ? -d : d));
    return neg ? -q : q;
}
// 2^(x / 1024) for x in -16 .. 8 x 1024, Q10.
static inline i32 sc_exp2(i32 x) {
    static const u16 t[17] = {1024, 1069, 1116, 1166, 1217, 1271, 1328, 1386, 1448, 1512, 1579, 1649, 1722,
                              1798, 1878, 1961, 2048};
    i32 whole = x >> 10, f = x & 1023, j = f >> 6, w = f & 63;   // floor for negatives
    i32 m = t[j] + (((t[j + 1] - t[j]) * w) >> 6);
    if (whole >= 0) return m << (whole > 20 ? 20 : whole);
    return -whole > 30 ? 0 : m >> -whole;
}
// log2 of a positive value, Q10 result (x is any integer > 0).
static inline i32 sc_log2(u32 x) {
    if (!x) return -(32 << 10);
    i32 e = 31;
    while (!(x >> e)) --e;
    u32 m = e >= 10 ? x >> (e - 10) : x << (10 - e);   // 1024 .. 2047
    // log2(1 + f) ~ f (1.3466 - 0.3466 f), good to 0.005
    i32 f = (i32)m - 1024;
    return (e << 10) + ((f * (1379 - ((355 * f) >> 10))) >> 10);
}
static inline i32 sc_smooth(i32 a) {   // a a (3 - 2a), Q10
    a = xyd_clamp(a, 0, 1024);
    return (((a * a) >> 10) * (3072 - 2 * a)) >> 10;
}
static inline i32 sc_cos_turns(u32 t) { return xyd_cosine((i32)(((t & 0xffffu) * 3600u) >> 16)); }   // Q16 turns -> Q10
static inline i32 sc_sin_turns(u32 t) { return xyd_sine((i32)(((t & 0xffffu) * 3600u) >> 16)); }
static inline i32 sc_abs(i32 v) { return v < 0 ? -v : v; }
// a cheap repeatable random number for index i (0 .. 1023)
static inline i32 sc_hash(u32 i) { i = (i ^ 61u) ^ (i >> 16); i *= 9u; i ^= i >> 4; i *= 0x27d4eb2du; i ^= i >> 15; return (i32)(i & 1023u); }

// The SDK resets a synth display on page activation and track selection.
// Time in Q10 seconds. Ignore time spent away from the page, and finish
// immediately if reduced motion is enabled, including partway through.
static inline i32 sc_entrance(u16 *left, const xyd_input *in, int first, i32 duration) {
    if (in->reduced_motion) *left = 0;
    else if (first) *left = (u16)duration;
    else if (*left) *left -= xyd_clamp(in->elapsed, 0, *left);
    return *left;
}

// A note's life on screen: time since the last start, whether held, and a rough level that rises with a
// note and rings out after its release (`ring` Q10 fraction of the gap closed per 1/60 s on the way down).
typedef struct { xyd_notes notes; u32 ready, serial; i32 since, level, released; } sc_life;
typedef struct { int fresh, held, started, ended; u32 count; } sc_note;   // count: notes started since the last frame (a chord all of them)
static inline sc_note sc_life_update(sc_life *l, const xyd_input *in, i32 ring) {
    sc_note n = {0, 0, 0, 0, 0};
    const i32 dt = xyd_clamp(in->elapsed, 0, 102);
    if (!l->ready) { l->ready = 1; l->serial = in->note_serial; l->since = 30 << 10; l->level = 0; l->released = 30 << 10; }
    xyd_note_events e = xyd_notes_update(&l->notes, in);
    n.count = in->note_serial - l->serial;
    n.fresh = n.count != 0;
    l->serial = in->note_serial;
    l->since = n.fresh ? 0 : xyd_clamp(l->since + dt, 0, 30 << 10);
    n.held = xyd_held(in);
    n.started = e.hold_started; n.ended = e.hold_ended;
    if (e.hold_ended) l->released = 0; else l->released = xyd_clamp(l->released + dt, 0, 30 << 10);
    if (n.held || n.fresh) xyd_ease(&l->level, 1024, in, 400);
    else xyd_ease(&l->level, 0, in, ring);
    if (in->reduced_motion) l->level = 0;
    return n;
}
// The amp envelope on screen: the OP-XY's own (firmware 1.2.1, its synth voices' envelope, as Hollow's engine
// ports it from the firmware's code and tables: ~/Desktop/xyfwmods/hollow/resonator.c), run a frame at a time
// from in->amp, so a screen knows which stage is shaping the sound now and how loud it is:
//   attack   the level rises by the attack's slope s a sample, l += s (1 - l/2), until 0.99
//   decay    l falls exponentially (time constant tau(decay)) until within 0.01 of the sustain
//   sustain  it glides to the sustain level (a gain), and holds
//   release  from the key-up, at any stage: l falls through decay's curve (tau(127 - release), stock reads
//            release mirrored) until -66 dB, and the voice is done
// Each knob is a position 0..127 (a word's top seven bits). Times are at 44.1 kHz. The newest note starts a
// voice from silence; the envelope follows it.
enum { SC_IDLE, SC_ATTACK, SC_DECAY, SC_SUSTAIN, SC_RELEASE };
typedef struct { i32 since, level, from, stage; } sc_env;   // level, from: Q20
typedef struct { i32 attack, decay, sustain, release; } sc_env_knobs;                 // positions; sustain Q20
static inline sc_env_knobs sc_env_read(const xyd_input *in) {
    sc_env_knobs k = {0, 64, 1 << 20, 63};                 // unknown: as the page's default envelope
    if (in->amp.attack >= 0 && in->amp.decay >= 0 && in->amp.sustain >= 0 && in->amp.release >= 0) {
        k.attack = in->amp.attack >> 24; k.decay = in->amp.decay >> 24;
        k.sustain = in->amp.sustain >> 11; k.release = 127 - (in->amp.release >> 24);
    }
    return k;
}
// the attack's slope a sample, log2 Q10: instant at 0, then 1/8 octave longer a step
static inline i32 sc_env_slope(i32 i) { return i <= 1 ? -4350 : -7881 - (i - 2) * 129; }
// decay's (and release's) time constant, samples: about 250 a step, longer toward the top (0.04 .. 50 s to -60 dB)
static inline i32 sc_env_tau(i32 i) {
    if (i <= 0) return 34;
    return 12 + 250 * i + (((sc_exp2(i * 118) - 1024) >> 4) * 184 >> 10);
}
// exp(-n / tau) over a frame of dt (Q10 s), Q10
static inline i32 sc_env_fall(i32 dt, i32 tau) {
    const i32 oct = (i32)sc_udiv((u32)dt * 44100u, ((u32)tau * 710u) >> 10);   // Q10 octaves
    return oct >= (16 << 10) ? 0 : sc_exp2(-oct);
}
// the time (Q10 s) to fall oct octaves (Q10) at time constant tau
static inline i32 sc_env_span(i32 tau, i32 oct) {
    if (oct <= 0) return 0;
    const u32 b = ((((u32)tau * 710u) >> 10) * (u32)oct) >> 10;              // samples
    return (i32)sc_udiv(b, 43u);                                               // / 44100 x 1024
}
// One frame of a voice's envelope (dt Q10 s): its level after the frame, by the stage it is in.
static inline void sc_env_step(sc_env *e, const sc_env_knobs *k, i32 dt) {
    i32 l = e->level;
    switch (e->stage) {
    case SC_ATTACK:
        if (k->attack <= 0) l = 1 << 20;
        else {
            const i32 a = sc_env_slope(k->attack) + sc_log2((u32)dt * 44100u) - (10 << 10) - 483;   // log2 (s n / 2 ln 2)
            const i32 x = a >= (4 << 10) ? 16 << 10 : sc_exp2(a);
            const i32 g = x >= (16 << 10) ? 0 : sc_exp2(-x);
            l = (2 << 20) - (((((2 << 20) - l) >> 4) * g) >> 6);
        }
        if (l >= 1038090) { l = xyd_clamp(l, 0, 1 << 20); e->stage = SC_DECAY; }   // 0.99
        break;
    case SC_DECAY:
        l = (i32)(((u32)l * (u32)sc_env_fall(dt, sc_env_tau(k->decay < 1 ? 1 : k->decay))) >> 10);
        if (l <= k->sustain + 10486) e->stage = SC_SUSTAIN;                                     // within 0.01
        break;
    case SC_SUSTAIN:
        l = k->sustain + (((l - k->sustain) * sc_env_fall(dt, 256)) >> 10);   // |l - sustain| < 2^20, x 2^10: 32 bits
        break;
    case SC_RELEASE:
        l = (i32)(((u32)l * (u32)sc_env_fall(dt, sc_env_tau(k->release))) >> 10);
        if (l <= 524) { l = 0; e->stage = SC_IDLE; }                                            // -66 dB: done
        break;
    default: l = 0;
    }
    e->level = xyd_clamp(l, 0, 1 << 20);
}
static inline void sc_env_start(sc_env *e) { e->stage = SC_ATTACK; e->level = 0; e->since = 0; }
static inline void sc_env_release(sc_env *e) { if (e->stage >= SC_ATTACK && e->stage <= SC_SUSTAIN) { e->stage = SC_RELEASE; e->from = e->level; } }
// How loud a level (Q20) sounds, Q12: 0 at -48 dB and below, rising evenly in dB to 1 at full
static inline i32 sc_env_loud(i32 level) {
    if (level <= 4) return 0;
    return xyd_clamp(4096 + ((sc_log2((u32)level) - (20 << 10)) >> 1), 0, 4096);   // 8 octaves (48 dB) to 0
}
// Header values: "12" or "-12"-style numbers and short words.
static inline void sc_number(char *out, i32 v) {
    char t[8]; int k = 0, neg = v < 0;
    if (neg) v = -v;
    do { t[k++] = (char)('0' + v % 10); v /= 10; } while (v && k < 6);
    int i = 0;
    if (neg) out[i++] = '-';
    while (k) out[i++] = t[--k];
    out[i] = 0;
}

// Keep the low 16 bits in the stock percentage conversion, including near a boundary.
static inline i32 sc_percent(i32 q31) {
    const u32 v = q31 < 0 ? 0u : (u32)q31;
    return (i32)(((v >> 16) * 100u + (((v & 0xffffu) * 100u) >> 16)) >> 15);
}
static inline void sc_two_digits(char t[3], i32 q31) {
    const i32 pc = sc_percent(q31);
    const i32 tens = (pc * 205) >> 11;  // exact floor(pc / 10) for 00..99
    t[0] = (char)('0' + tens); t[1] = (char)('0' + pc - 10 * tens); t[2] = 0;
}

// Prism, Dissolve and Wavetable use x = 4.9999 / 64.9999 + 120 per column,
// y = 10 / 17.4399. Match the stock SVG parser's integer Q10 conversion.
// Keep the fractional part until after scaling, with no extra pixel offset.
static inline void sc_header_pair(xyd_frame *f, u32 i, const char *title, const char *value) {
    const i32 column = (i32)i * 120 * XYD_UNIT;
    const i32 title_x = 49999 * XYD_UNIT / 10000;
    const i32 value_y = 174399 * XYD_UNIT / 10000;
    xyd_text_set(f, i, column + title_x, 10 * XYD_UNIT, XYD_UNIT, title);
    xyd_text_set(f, 4 + i, column + title_x + 60 * XYD_UNIT, value_y, XYD_UNIT, value);
}
static inline void sc_own_header(xyd_frame *f, const xyd_input *in, const char *const titles[4]) {
    for (u32 i = 0; i < 4; i++) {
        char t[3]; sc_two_digits(t, in->parameters[i]);
        sc_header_pair(f, i, titles[i], t);
    }
}

// Draw once in the panel. Full canvas removes the redundant SDK text and bar.
static inline void sc_canvas(xyd_art *a) {
    float p[8];
    art_full_canvas(a);
    pts_rect(p, 0, 0, 480, 220);
    art_path(a, -1, p, 4, G_K, ART_NONE, 0);
}
static inline void sc_panel(xyd_art *a, int stepped) {
    static const u32 bar[8] = {G_K, G_32, G_4B, G_64, G_7D, G_96, G_AF, G_CD};
    sc_canvas(a);
    for (u32 i = 0; i < 8; i++) {
        if (stepped) {
            float p[8];
            pts_rect(p, 60.f * i, 0, 60, 20);
            art_path(a, -1, p, 4, bar[i], ART_NONE, 0);
        }
        art_text(a, i, i < 4 ? 10.f : 20.f, stepped && (i & 3) >= 2 ? G_K : 0xCBCBCBu);
    }
}
