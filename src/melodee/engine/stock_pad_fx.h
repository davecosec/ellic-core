// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <array>
#include <cstdint>
#include <vector>

// Pad FX's effects as the stock MPC Sample 1.4.0.8 app plays them (its "Trigger FX", the first insert on the Outputs
// 1/2 track), for sample-purist's Purist (its docs/PLAN.md, phase 7c; reference/session-1/FINDINGS.md "Pad FX"). Read
// from the stock app's machine code (classes PadControlledLoFi, ...LfoFilter, ...RingModulator, ...CombFilter,
// ...Delay, ...RevStepper, ...BeatRepeat) and null-tested against its takes. Melodee does not use it:
// EngineHost::use_stock_pad_fx() switches it on.
//
// The sixteen in the stock app's order (Half Speed, Chorus, Flanger, Phaser, Comb Filter, LP, HP and BP Filter, Ring
// Mod, LoFi, Color, Granulator, Beat Repeat, Rev Stepper, Delay, Reverb; PunchKind's MPC kinds in the same order).
// One of each, as the stock app keeps them: an effect's amount is the pad's pressure 0..1 (velocity / 127 at a press);
// 0 lets it go. The stock app runs its effects in blocks of 64 frames (the LFOs step once a block), so this does too,
// whatever the caller's block. Effects not made here (decoded() false) pass the sound through; their caller plays
// Melodee's stand-in.
namespace melodee::stock {

class PadFxBank {
public:
    static constexpr unsigned count = 16, block = 64;
    // `buffers` false: none made (a print host's): process() then passes everything through.
    explicit PadFxBank(bool buffers = true);
    static bool decoded(unsigned fx);
    // The rate: lengths and coefficients from it, every state cleared.
    void prepare(float rate);
    void set_tempo(float bpm);
    // Trigger FX's "<name> 1..3", 0..1 as the project file keeps them.
    void set_value(unsigned fx, unsigned n, float value);
    void set_values(const std::array<std::array<float, 3>, 16>& values);
    static std::array<std::array<float, 3>, 16> defaults(); // every stock project's (the blank's Trigger FX)
    // The pad's pressure 0..1; 0 lets the effect go.
    void set_amount(unsigned fx, float amount);
    bool active(unsigned fx) const { return fx < count && fxs[fx].on; }
    // For tests: an LFO's phase (-1..1) or LoFi's hold count (frames, 0 or below) now.
    void set_phase(unsigned fx, float phase) { if (fx < count) fxs[fx].lfo.phase = fxs[fx].phase = phase; }
    void process(float* left, float* right, unsigned frames);

private:
    struct Ramp { float cur = 0, target = 0, step = 0; };
    // An LFO as the stock app's (its shape 3, a sine from two parabolas, 0..1): a phase -1..1 moved by `inc` a step.
    struct Lfo {
        float phase = 0, inc = 0;
        float next() {
            float p = phase;
            if (p >= 1.0f) p -= 2.0f;
            phase = inc + p;
            float q = p > 0 ? (1.0f - p) * p : (p + 1.0f) * p;
            return q * 2.0f + 0.5f;
        }
    };
    struct Fx {
        bool on = false;
        Ramp amount, mix;
        std::array<float, 3> value {};
        Lfo lfo;
        // the filters' 2x state-variable filter: coefficient and damping now, their states a side
        float g = 0, damp = 0, res = 0;
        bool jump = true;
        float lp[2] {}, bp[2] {};
        // LoFi
        float phase = 0, held[2] {}, last[2] {};
        // Comb Filter, Delay, Rev Stepper and Beat Repeat
        std::vector<float> line[2];
        unsigned at = 0, mask = 0;
        float out[2] {};
        int state = 0, left = 0, pos = 0, turns = 0, length = 0;
        unsigned start = 0, end = 0, read = 0;
        bool filled = false;
    };
    void run(unsigned fx, float* l, float* r, unsigned n);
    void idle(unsigned fx, float* l, float* r, unsigned n);
    void lfo_filter(Fx& f, unsigned type, float* l, float* r, unsigned n);
    void lofi(Fx& f, float* l, float* r, unsigned n);
    void ring(Fx& f, float* l, float* r, unsigned n);
    void comb(Fx& f, float* l, float* r, unsigned n);
    void delay(Fx& f, float* l, float* r, unsigned n);
    void rev_stepper(Fx& f, float* l, float* r, unsigned n);
    void beat_repeat(Fx& f, float* l, float* r, unsigned n);
    void tempo_lengths();
    std::array<Fx, count> fxs {};
    bool buffers = true;
    float rate = 44100, bpm = 120, smooth = 0;
    unsigned frames25 = 1102, frames10 = 441, phase64 = 0;
};

} // namespace melodee::stock
