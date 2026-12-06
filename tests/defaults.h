// Each engine's name, knob names and starting sound: its four knobs and the amp envelope (attack, decay, sustain, release),
// as tuned by ear in the lab (profile can4). The one place these are kept: the page, the tests and the measuring tools read
// them from here. Knobs as the engines take them (Q31, 0 .. 1); the readout the OP-XY would show in the comment.
// The envelope is the host's, not the engine's: 0 .. 1 as web/host.cpp maps it (attack 1 ms .. 4 s, decay and release
// 1.5 ms .. 2.2 s time constants, sustain the level). docs/ENGINES.md lists the same numbers.
#pragma once
#include "../engines/engines.h"

static const char *const ENGINE_NAMES[ENGINE_COUNT] = { "resonator", "additive", "barcode", "ether", "twist", "gem" };
static const char *const KNOB_NAMES[ENGINE_COUNT][4] = {
    { "body", "color", "texture", "warble" },
    { "shape", "growl", "twin", "plasma" },
    { "ratio", "depth", "feedback", "color" },
    { "halo", "light", "orbit", "unison" },
    { "tone", "pinch", "res", "drive" },
    { "cut", "polish", "clang", "shine" },
};
static const q31 ENGINE_KNOBS[ENGINE_COUNT][4] = {
    { 0x04fed61b, 0x26666666, 0x00000000, 0x7ffcb923 },   // resonator 03 30 00 99
    { 0x7ffcb923, 0x218b0df6, 0x22691bed, 0x7ffcb923 },   // additive     99 26 26 99
    { 0x50df6b0d, 0x66666666, 0x1dac37da, 0x5ce5a094 },   // barcode   63 80 23 72
    { 0x64bef3e5, 0x20000000, 0x7ffcb923, 0x614e8ba2 },   // ether     78 25 99 76
    { 0x40000000, 0x40000000, 0x33333333, 0x33333333 },   // twist     50 50 40 40
    { 0x00000000, 0x62f36a03, 0x5d98a685, 0x60a8f0fe },   // gem       00 77 73 75
};
static const q31 ENGINE_ENV[ENGINE_COUNT][4] = {
    { 0x00000000, 0x40000000, 0x7fffffff, 0x62e8b904 },   // resonator 00 50 99 77
    { 0x3c4094f2, 0x60e2e8ba, 0x7ffcb923, 0x649528d9 },   // additive     47 75 99 78
    { 0x00000000, 0x40000000, 0x7fffffff, 0x26666666 },   // barcode   00 50 99 30
    { 0x19999999, 0x4ccccccc, 0x7fffffff, 0x40000000 },   // ether     20 60 99 50
    { 0x00000000, 0x4ccccccc, 0x7fffffff, 0x26666666 },   // twist     00 60 99 30
    { 0x00000000, 0x4c68253c, 0x6147ae14, 0x40000000 },   // gem       00 59 76 50
};
