// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <algorithm>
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
    // The filters' frequency table (1025 entries at 0x7a865f0): 2 tan(w / 2) of w = pi f / rate (the filters run at
    // twice the rate), f = 0.02 x (top / 0.02)^(k / 1024) Hz, top the lower of 22050 and half the rate.
    float svf_table(int k) const;
    // The envelope follower's coefficients (0xe2b5b0, in double precision): attack at 0.099 and 4 Hz, release 0.01 Hz.
    float env_attack_slow = 0, env_attack_fast = 0, env_release_slow = 0;
    // The bus compressor's: attack at 5.617 and 1001.764 Hz, release at 0.35 and 3.51 Hz (the same way).
    float comp_attack_slow = 0, comp_attack_fast = 0, comp_release_slow = 0, comp_release_fast = 0;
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

// The library's two-pole state-variable filter at twice the rate (filter type 5; coefficients 0xe1a9b0, a stereo
// frame 0xe0e310), its band-pass output: frequency 0..1 (svf_table), resonance r (k = 1 / (0.5 + 7.5 r)).
struct AkaiSvf {
    float freq = 0, res = 0, g = 0, k = 0, h = 0;
    float band[2] {}, low[2] {}, half[2] {};
    bool dirty = true;
    void clear() { band[0] = band[1] = low[0] = low[1] = half[0] = half[1] = 0; dirty = true; }
    void coefficients(const AkaiRate& lib);
    void frame(float& l, float& r);
};

// Auto Wah ('Auto Wah', descriptor 0x75dff88; init 0xe24680, set 0xe24320, reset 0xe24610, process 0xe24480).
// Values in the state's order: Attack, Center, DryWet, Rels, Res, Sens (0..100 each).
struct AkaiAutoWah {
    int value[6] {30, 50, 100, 30, 75, 50};
    float wet_to = 1, wet = 1, attack = 0, release = 0, center = 0, sens = 8.25f, env = 0.01f;
    AkaiSvf svf;
    void set(unsigned n, int v, const AkaiRate& lib);
    void reset(const AkaiRate& lib);
    void begin() { wet = wet_to; }
    void process(float* lr, const AkaiRate& lib);
};

// Bus Compressor ('Bus Compressor', descriptor 0x75e0910; init 0xe2b290, set 0xe2a410, reset 0xe2a590, process
// 0xe2a690). Values in the state's order: Attack (0..100), DryWet (0..100), Oldskool (0..1), Output (-6..24 dB),
// Ratio (1..20), Rels (0..100), Thresh (-50..0).
struct AkaiBusComp {
    int value[7] {50, 100, 0, 0, 1, 50, 0};
    // targets and the values gliding to them a block: DryWet, attack, release, threshold, ratio, output
    float to[6] {1, 0, 0, 0, 0, 1}, cur[6] {1, 0, 0, 0, 0, 1};
    float env = 0.01f;
    void set(unsigned n, int v, const AkaiRate& lib);
    void reset(const AkaiRate& lib);
    void begin() { std::copy(std::begin(to), std::end(to), std::begin(cur)); }
    void process(float* lr, const AkaiRate& lib);
};

// Sample Delay (SampleDelayFX, a JUCE processor of its own: prepare 0x299ecb0, process 0x299ef30; not run by
// AkaiInsertEffect, so not late). Values in the state's order: LeftDelay, RightDelay (0..1 of 250 ms), LinkDelay,
// UseSampleUnits (no Knob FX knob or state turns them on: played as off). Each side reads its line
// trunc(rate x v / 4) frames back; a new time crossfades from the old read place over 512 frames (at 44.1 kHz).
struct AkaiSampleDelay {
    static constexpr unsigned most = 24001; // 96 kHz x 0.25 + 1
    float value[2] {0.05f, 0};
    float line[2][most] {};
    int length = 1, write = 0, read[2] {0, 0}, old[2] {0, 0};
    float fade[2] {0, 0}, step = 0, rate = 44100;
    bool moved[2] {false, false};
    void prepare(float r);
    void set(unsigned n, float v);
    void process(float* l, float* r, unsigned n);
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
    AkaiAutoWah wah;
    AkaiBusComp comp;
    AkaiSampleDelay sdelay;
    void run();
};

} // namespace melodee::stock
