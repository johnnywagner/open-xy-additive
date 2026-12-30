// shim/xyd.h for an OP-XY machine (tools/export.sh puts it in place of the shim's): the same names on the SDK's own
// drawing types and helpers (opxy/ui/Drawing.hpp), so a screen's display code draws straight into the machine's frame.
// The machine's display.cpp says which frame first:  #define XYD_FRAME <its Frame type>
#pragma once
#include <opxy/ui/Drawing.hpp>
#include <opxy/ui/MachineScreen.hpp>

typedef opxy::i32 i32;
typedef opxy::u32 u32;
typedef opxy::i16 i16;
typedef opxy::u16 u16;
typedef opxy::u8 u8;

#define XYD_UNIT 1024
#define XYD_W 480
#define XYD_H 220
#define XYD_PALETTE_MAX 16
#define XYD_HEADER_CAP 8
#define XYD_TEXTS_MAX 16
#define XYD_TEXT_CAP 24
#define XYD_PATH_EXTENT 64
#define XYD_COUNTED_EXTENT 8192
#define XYD_HIDDEN_X 640
#define XYD_HIDDEN_Y 320

enum { XYD_KEEP = 0, XYD_STROKE = 1, XYD_FILL_AND_STROKE = 2 };

typedef opxy::draw::Point xyd_point;
typedef opxy::draw::Turn xyd_turn_t;
typedef XYD_FRAME xyd_frame;
typedef xyd_frame::path_type xyd_path;
typedef opxy::draw::Envelope xyd_envelope;
// Copy only the fields the shared C screens read. Preserve the counters (a chord
// may start between frames) and keep unavailable readings distinct from zero.
struct xyd_input {
    i32 parameters[4], elapsed;
    u32 track, note_serial, reduced_motion, held_notes, note_off_serial;
    xyd_envelope amp;

    explicit xyd_input(const opxy::SynthScreenInput& in)
        : parameters{in.position(0), in.position(1), in.position(2), in.position(3)},
          elapsed(in.elapsed()), track(in.track().firmwareIndex()), note_serial(in.noteSerial()),
          reduced_motion(in.reducedMotion()), held_notes(in.heldNotes().valueOr(opxy::draw::notes_unavailable)),
          note_off_serial(in.releaseSerial()), amp(in.ampEnvelope().valueOr({-1, -1, -1, -1})) {}
};
#define XYD_NOTES_UNAVAILABLE opxy::draw::notes_unavailable
#define XYD_ENVELOPE_UNAVAILABLE opxy::draw::envelope_unavailable

// ---- the frame helpers, onto opxy::draw's (each keeps to the frame's own counts) ----------------------------

// A node of either kind: Frame's (scale and turn) or an affine frame's (its matrix; a counted-outline screen's).
// On an affine frame, hide is the SDK's true hide (conceal), not a park off screen.
namespace xyd_node_kind {
static inline void place(opxy::draw::Node &n, i32 x, i32 y, i32 scale, u32 shade, u32 paint) {
    n.x = x; n.y = y; n.scale = scale; n.cos = XYD_UNIT; n.sin = 0; n.shade = shade;
    n.paint = static_cast<opxy::draw::Paint>(paint);
}
static inline void place(opxy::draw::AffineNode &n, i32 x, i32 y, i32 scale, u32 shade, u32 paint) {
    n.a = scale; n.b = 0; n.c = 0; n.d = scale; n.x = x; n.y = y; n.shade = shade;
    n.paint = static_cast<opxy::draw::Paint>(paint);
}
static inline void hide(opxy::draw::Node &n) { place(n, XYD_HIDDEN_X * XYD_UNIT, XYD_HIDDEN_Y * XYD_UNIT, XYD_UNIT, 0, XYD_KEEP); }
static inline void hide(opxy::draw::AffineNode &n) { place(n, 0, 0, XYD_UNIT, 0, XYD_KEEP); n.paint = opxy::draw::Paint::hidden; }
static inline void turn(opxy::draw::Node &n, xyd_turn_t t) { n.cos = t.cos; n.sin = t.sin; }
static inline void stretch(opxy::draw::Node &, i32) {}
static inline void stretch(opxy::draw::AffineNode &n, i32 sx) { n.a = sx; }   // after place: x scaled by sx, y by the scale
static inline void slant(opxy::draw::Node &, i32) {}
static inline void slant(opxy::draw::AffineNode &n, i32 skew) { n.c = skew; }   // after place: x offset by skew times y
// after place: the matrix is still scale times the identity
static inline void turn(opxy::draw::AffineNode &n, xyd_turn_t t) {
    const i32 s = n.d;
    n.a = opxy::draw::floor_q10(s * t.cos); n.b = opxy::draw::floor_q10(s * t.sin); n.c = -n.b; n.d = n.a;
}
}
static inline void xyd_place(xyd_frame *f, u32 node, i32 x, i32 y, i32 scale, u32 shade, u32 paint) {
    if (node < xyd_frame::node_count) xyd_node_kind::place(f->nodes[node], x, y, scale, shade, paint);
}
static inline void xyd_hide(xyd_frame *f, u32 node) { if (node < xyd_frame::node_count) xyd_node_kind::hide(f->nodes[node]); }
static inline void xyd_shade(xyd_frame *f, u32 node, u32 shade, u32 paint) {
    opxy::draw::shade(*f, node, shade, static_cast<opxy::draw::Paint>(paint));
}
static inline void xyd_turn(xyd_frame *f, u32 node, xyd_turn_t t) { if (node < xyd_frame::node_count) xyd_node_kind::turn(f->nodes[node], t); }
static inline void xyd_stretch(xyd_frame *f, u32 node, i32 sx) { if (node < xyd_frame::node_count) xyd_node_kind::stretch(f->nodes[node], sx); }
static inline void xyd_slant(xyd_frame *f, u32 node, i32 skew) {
    if (node < xyd_frame::node_count) xyd_node_kind::slant(f->nodes[node], skew);
}
// A quadratic outline (AffineQuadraticFrame), command by command; templates, so a frame without them never sees them.
template <class P> static inline void xyd_move_to(P *p, i32 x, i32 y) {
    p->count = 1; p->commands[0].kind = opxy::draw::PathVerb::move_to; p->commands[0].control.x = p->commands[0].control.y = 0;
    p->commands[0].end.x = x; p->commands[0].end.y = y;
}
template <class P> static inline void xyd_line_to(P *p, i32 x, i32 y) {
    if (p->count >= sizeof(p->commands) / sizeof(p->commands[0])) return;
    auto &c = p->commands[p->count++]; c.kind = opxy::draw::PathVerb::line_to; c.control.x = c.control.y = 0; c.end.x = x; c.end.y = y;
}
template <class P> static inline void xyd_quad_to(P *p, i32 cx, i32 cy, i32 x, i32 y) {
    if (p->count >= sizeof(p->commands) / sizeof(p->commands[0])) return;
    auto &c = p->commands[p->count++]; c.kind = opxy::draw::PathVerb::quadratic_to; c.control.x = cx; c.control.y = cy; c.end.x = x; c.end.y = y;
}
static inline void xyd_text_set(xyd_frame *f, u32 slot, i32 x, i32 y, i32 scale, const char *text) {
    opxy::draw::text(*f, slot, x, y, scale, text);
}
static inline void xyd_header(xyd_frame *f, u32 position, const char *text) { opxy::draw::header(*f, position, text); }

#include "xyd_util.h"   // the helpers that are the same on every platform
