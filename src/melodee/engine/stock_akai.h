// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

// The stock MPC Sample 1.4.0.8 app's own Knob FX plug-ins (Akai's insert-effect library run by its AkaiInsertEffect
// host), for sample-purist's Purist (its docs/PLAN.md, phase 7c; reference/session-1/FINDINGS.md "Knob FX: Akai's
// plug-ins"). Each is the stock code's own steps in single precision with its fused multiply-adds, read from the
// stock app's machine code and checked frame for frame against that code run on the Mac. Melodee does not use it.
//
// The library keeps each value as a whole number (its descriptor's minimum to maximum); the host turns the plug-in's
// 0..1 value v into min + floor((max - min + 1) v), at most max. The host runs the effect on 64-frame interleaved
// blocks and plays each block one block later (its output is 64 frames late).
namespace melodee::stock {

// The library's values that follow the sample rate (0xe21c00 sets the rate; 0xe21ab0, 0xe21280 work them out).
struct AkaiRate {
    float rate = 44100;
    float smooth100 = 0; // one-pole coefficients at 100, 10 and 1000 Hz: (2 - c) - sqrt((3 - c)(1 - c)), c = cos(w)
    float smooth10 = 0;
    float smooth1k = 0;
    void prepare(float r);
    // The LFO rate table (1025 entries at 0x7a855e0): 64 / rate x 0.02 x 10000^(k / 1024), per 64-frame block.
    float lfo_table(int k) const;
};

// The library's sine (1024 entries at 0x4c908a0, sin(2 pi k / 1024), 0 at the half), read without interpolation
// at the phase's 1024ths.
float akai_sine(float phase);

// Autopan ('Autopan', descriptor 0x75dfd58; init 0xe23ae0, set 0xe23d70, reset 0xe23a80, process 0xe23900).
// Values in the state's order: DryWet (0..100, a hundredth), Rate (0..100).
struct AkaiAutoPan {
    int value[2] {100, 10};
    float wet_to = 1, wet = 1, rate_v = 0.1f;
    float step = 0;             // the LFOs' phase step a sample
    float phase[2] {0, 0.5f};   // left, right
    float gain[2] {0, 0};
    void set(unsigned n, int v, const AkaiRate& lib);
    void reset(const AkaiRate& lib);
    void begin() { wet = wet_to; }
    void process(float* lr, const AkaiRate& lib); // 64 interleaved frames, in place
};

// The Knob FX insert's Akai plug-ins as the stock app's AkaiInsertEffect plays them: the effect's list index
// (stock_knob_fx.h) and its state's values (0..1, the state's order).
class KnobAkai {
public:
    static bool decoded(unsigned fx);
    void prepare(float rate);
    void start(unsigned fx, const float* values, unsigned count);
    void set(unsigned n, float v);
    unsigned effect() const { return fx; }
    void process(float* l, float* r, unsigned n);

private:
    unsigned fx = ~0u, at = 0;
    bool first = true;
    AkaiRate lib;
    float in[128] {}, out[128] {};
    AkaiAutoPan pan;
    void run();
};

} // namespace melodee::stock
