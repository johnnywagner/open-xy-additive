// The display helpers that are the same in the screens' shim and on the OP-XY: plain integer C on the types xyd.h
// gives (the shim's own, or the SDK's in tools/export/xyd.h). Included by xyd.h; don't include it directly.
#pragma once

static inline i32 xyd_clamp(i32 v, i32 lo, i32 hi) { return v < lo ? lo : v > hi ? hi : v; }
// A control's Q31 value as 0..1024 (Q10).
static inline i32 xyd_amount(i32 q31) { return q31 < 0 ? 0 : (q31 >> 21); }
// a + (b - a) * t, t in Q10 (0..1024). 32-bit only (the firmware links no 64-bit helpers): |b - a| < 2^21.
static inline i32 xyd_lerp(i32 a, i32 b, i32 t) { return a + (((b - a) * t) >> 10); }
// Whole pixels (or any value) to Q10.
#define XYD_PX(v) ((i32)((v) * XYD_UNIT))

// sin of 0..90 degrees, Q10.
static const u16 xyd_sine_q10[91] = {
    0, 18, 36, 54, 71, 89, 107, 125, 143, 160, 178, 195, 213, 230, 248, 265, 282, 299, 316, 333, 350, 367, 384,
    400, 416, 433, 449, 465, 481, 496, 512, 527, 543, 558, 573, 587, 602, 616, 630, 644, 658, 672, 685, 698, 711,
    724, 737, 749, 761, 773, 784, 796, 807, 818, 828, 839, 849, 859, 868, 878, 887, 896, 904, 912, 920, 928, 935,
    943, 949, 956, 962, 968, 974, 979, 984, 989, 994, 998, 1002, 1005, 1008, 1011, 1014, 1016, 1018, 1020, 1022,
    1023, 1023, 1024, 1024};
// sin of an angle in tenths of a degree, Q10.
static inline i32 xyd_sine(i32 tenths) {
    if (tenths >= 3600 || tenths < 0) { tenths %= 3600; if (tenths < 0) tenths += 3600; }
    const i32 sign = tenths >= 1800 ? -1 : 1;
    if (tenths >= 1800) tenths -= 1800;
    if (tenths > 900) tenths = 1800 - tenths;
    const i32 d = (tenths * 6554) >> 16, fr = tenths - d * 10;
    const i32 lo = xyd_sine_q10[d], hi = xyd_sine_q10[d < 90 ? d + 1 : 90];
    return sign * (lo + ((((hi - lo) * fr) * 6554) >> 16));
}
static inline i32 xyd_cosine(i32 tenths) { return xyd_sine(tenths + 900); }
// A clockwise turn by tenths of a degree.
static inline xyd_turn_t xyd_rotation(i32 tenths) { xyd_turn_t t = {xyd_cosine(tenths), xyd_sine(tenths)}; return t; }
// A control mapped onto +/- half tenths of a degree either side of upright.
static inline xyd_turn_t xyd_sweep(i32 value, i32 half) {
    if (value < 0) value = 0;
    half = xyd_clamp(half, 0, 1800);
    return xyd_rotation(-half + (value >> 16) * 2 * half / 32767);
}

// ---- note activity, as opxy::draw::NoteTracker ---------------------------------------------------------

typedef struct { u8 hold_started, hold_ended, note_released; } xyd_note_events;
typedef struct { u32 initialized, track, held_notes, note_off_serial; } xyd_notes;
static inline void xyd_notes_reset(xyd_notes *t) { t->initialized = 0; }
static inline xyd_note_events xyd_notes_update(xyd_notes *t, const xyd_input *in) {
    xyd_note_events e = {0, 0, 0};
    if (in->held_notes > 128) { t->initialized = 0; return e; }
    if (t->initialized && t->track == in->track) {
        e.hold_started = !t->held_notes && in->held_notes;
        e.hold_ended = t->held_notes && !in->held_notes;
        e.note_released = t->note_off_serial != in->note_off_serial;
    }
    t->initialized = 1;
    t->track = in->track;
    t->held_notes = in->held_notes;
    t->note_off_serial = in->note_off_serial;
    return e;
}
static inline int xyd_held(const xyd_input *in) { return in->held_notes <= 128 && in->held_notes != 0; }

// ---- easing ------------------------------------------------------------------------------------------

// Moves *v toward target, exponentially, settling in about 0.15 s (ux.md "Motion"); jumps when reduced.
// k is the fraction of the gap closed per 1/60 s, Q10; elapsed is Q10 seconds. Values within +/- 2^20.
static inline void xyd_ease(i32 *v, i32 target, const xyd_input *in, i32 k) {
    if (in->reduced_motion) { *v = target; return; }
    if (in->elapsed <= 0) return;                 // no time: no move (and a bad, negative one never pushes it away)
    if (in->elapsed > 8 * XYD_UNIT / 60) { *v = target; return; }   // over 8 frames: there (tested before x 60, so no overflow)
    i32 steps = in->elapsed * 60;                 // Q10 frames of 1/60 s
    i32 d = target - *v;
    for (; steps >= XYD_UNIT; steps -= XYD_UNIT) d -= (d * k) >> 10;
    d -= (((d * k) >> 10) * steps) >> 10;
    *v = target - d;
}
