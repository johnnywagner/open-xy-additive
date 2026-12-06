// src/screens.h for an OP-XY machine (tools/export.sh puts it in place of the original). The artwork is the machine's
// panel.svg.fragment, made on the host, so art() here is never run: its calls are empty stand-ins, and nothing
// reaches it, so the compiler leaves it (and its floats) out.
#pragma once
#include "xyd.h"

#define ART_NONE 0xFFFFFFFFu
#define ART_PI 3.14159265f
#define G_K  0x000000u
#define G_19 0x191919u
#define G_32 0x323232u
#define G_4B 0x4B4B4Bu
#define G_64 0x646464u
#define G_7D 0x7D7D7Du
#define G_96 0x969696u
#define G_AF 0xAFAFAFu
#define G_CD 0xCDCDCDu

typedef struct { u32 unused; } xyd_art;
static inline void art_begin(xyd_art *, u32, u32, u32, u32) {}
static inline void art_palette(xyd_art *, u32, u32, u32, float) {}
static inline void art_counted(xyd_art *) {}
static inline void art_quadratic(xyd_art *, u32) {}
static inline void art_quad_path(xyd_art *, int, const float *, u32, u32, float) {}
static inline void art_full_canvas(xyd_art *) {}
static inline void art_path(xyd_art *, int, const float *, u32, u32, u32, float) {}
static inline void art_path2(xyd_art *, int, const float *, u32, u32, u32, u32, float) {}
static inline void art_circle(xyd_art *, int, float, float, float, u32, u32, float) {}
static inline void art_text(xyd_art *, u32, float, u32) {}
static inline void art_own_header(xyd_art *) {}
static inline u32 art_zero(float *out, u32 n) { for (u32 i = 0; i < 2 * n; i++) out[i] = 0; return n; }
static inline u32 pts_rect(float *out, float, float, float, float) { return art_zero(out, 4); }
static inline u32 pts_ellipse(float *out, float, float, float, float, u32 k) { return art_zero(out, k); }
static inline u32 pts_arc(float *out, float, float, float, float, float, float, u32 k) { return art_zero(out, k); }
static inline u32 pts_line(float *out, float, float, float, float, float) { return art_zero(out, 4); }
static inline u32 pts_ribbon(float *out, const float *, u32 n, float) { return art_zero(out, 2 * n); }
static inline float art_sin(float) { return 0; }
static inline float art_cos(float) { return 0; }
static inline float art_sqrt(float) { return 0; }

#define SCREEN_STATE_MAX 16384
typedef struct {
    const char *id;
    const char *titles[4];
    u32 state_bytes;
    void (*art)(xyd_art *a);
    void (*reset)(void *state);
    void (*display)(void *state, const xyd_input *in, xyd_frame *f);
} xyd_screen;
