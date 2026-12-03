// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// The stock MPC Sample 1.4.0.8 app's own Knob FX plug-ins (stock_akai.h). Every step is the stock app's own, in single
// precision with its fused multiply-adds: the constants are read from its machine code (sample-purist
// reference/session-1/FINDINGS.md "Knob FX: Akai's plug-ins").
#include "melodee/engine/stock_akai.h"
#include <algorithm>
#include <cmath>

namespace melodee::stock {
namespace {
float fma(float a, float b, float c) { return std::fma(a, b, c); }
// (2 - c) - sqrt((3 - c)(1 - c)) of c = cos(w / rate): the library's one-pole coefficient (0xe21ab0)
float one_pole(double w, float rate) {
    const float c = float(std::cos(w / double(rate)));
    return float(double(2.0f - c) - std::sqrt(double((3.0f - c) * (1.0f - c))));
}
// A value as the library reads it (0xe086a0) for its kinds 2 and 3: a hundredth of the whole number.
float hundredth(int v) { return float(v) * 0.01f; }
// Knob FX's index of each plug-in
enum : unsigned { KnobTapeDelay = 2, KnobSampleDelay = 3, KnobBusComp = 11, KnobAutoWah = 23, KnobAutoPan = 24 };
// (2 - c) - sqrt((1 - c)(3 - c)) of c = cos(w / rate), all in double (0xe2b5b0)
float one_pole_d(double w, float rate) {
    const double c = std::cos(w / double(rate));
    return float((2.0 - c) - std::sqrt((1.0 - c) * (3.0 - c)));
}
} // namespace

void AkaiRate::prepare(float r) {
    rate = r;
    smooth100 = one_pole(0x1.3a28c59d5433bp+9, r);  // 2 pi 100
    smooth10 = one_pole(0x1.f6a7a2955385ep+5, r);   // 2 pi 10
    smooth1k = one_pole(0x1.88b2f704a9409p+12, r);  // 2 pi 1000
    env_attack_slow = one_pole_d(0x1.3e7b6a9609ad6p-1, r);  // 2 pi 0.099
    env_attack_fast = one_pole_d(0x1.921fb54442d18p+4, r);  // 2 pi 4
    env_release_slow = one_pole_d(0x1.015bf8c0eff43p-4, r); // 2 pi 0.01
    comp_attack_slow = one_pole_d(0x1.1a575a3400a4dp+5, r);  // 2 pi 5.617
    comp_attack_fast = one_pole_d(0x1.89644c9a5443ep+12, r); // 2 pi 1001.764
    comp_release_slow = one_pole_d(0x1.197c982c286e6p+1, r); // 2 pi 0.35
    comp_release_fast = one_pole_d(0x1.60dd1a84c62a3p+4, r); // 2 pi 3.51
    // 0xe21280: f = 0.02 x (top / 0.02)^(k / 1024), in double
    const double top = double(std::fmin(r * 0.5f, 22050.0f)) / double(0.02f);
    for (int k = 0; k <= 1024; ++k) {
        const double f = std::pow(top, double(k) * 0x1p-10) * double(0.02f);
        ladder_table[size_t(k)] = float(1.0 - std::exp(f * 0.5 * -6.283185307179586 / double(r)));
        const double w = f * 6.283185307179586 / double(r);
        const double sn = std::sin(w), cs = std::cos(w);
        one_pole_table[size_t(k)] = cs == 0.0 ? 0.0f : float((1.0 - sn) / cs);
    }
}

float AkaiRate::svf_table(int k) const {
    const double top = double(std::fmin(rate * 0.5f, 22050.0f)) / double(0.02f);
    const double w = std::pow(top, double(k) * 0x1p-10) * double(0.02f) * 0.5 * 6.283185307179586 / double(rate);
    const double s = std::sin(w), c = std::cos(w);
    return s == 0.0 ? 0.0f : float(((1.0 - c) + (1.0 - c)) / s);
}

float AkaiRate::lfo_table(int k) const {
    const double per = (1.0 / (double(rate) * 0x1p-6)) * 0.02;
    return float(per * std::pow(10000.0, double(k) * 0x1p-10));
}

void AkaiSvf::coefficients(const AkaiRate& lib) {
    const float x = freq * 1024.0f;
    const int i = int(x);
    const float f = x - float(i);
    const int j = (i + 1) & ~(i & 1024);
    g = fma(lib.svf_table(i), 1.0f - f, f * lib.svf_table(j));
    k = 1.0f / fma(res, 7.5f, 0.5f);
    const float hg = g * 0.5f;
    h = 1.0f / fma(hg, k + hg, 1.0f);
    dirty = false;
}

// Two steps a frame: the first on the mean of this input and the last step's, the second on the input; the band
// output of the first.
void AkaiSvf::frame(float& l, float& r) {
    const float gh = g * h, d = fma(-gh, g + k, 1.0f);
    float* in[2] {&l, &r};
    for (unsigned s = 0; s < 2; ++s) {
        const float x = *in[s];
        const float m = (x + half[s]) * 0.5f;
        const float lo = fma(g, band[s], low[s]);
        const float b1 = fma(gh, m - low[s], d * band[s]);
        const float lo2 = fma(g, b1, lo);
        const float b2 = fma(gh, x - lo, d * b1);
        *in[s] = b1;
        band[s] = b2;
        low[s] = lo2;
        half[s] = m;
    }
}

float akai_sine(float phase) {
    const int k = int(phase * 1024.0f) & 1023;
    if (k == 512) return 0.0f;
    return float(std::sin(6.283185307179586 * double(k) / 1024.0));
}

// Autopan: two sine LFOs half a turn apart (left, right) at 0.04 x 10^(2.6 Rate) Hz, read once a block; each side's
// gain glides 5 % of the way a frame to (1 + LFO) / 2 x 0.05 / 0.05; out = DryWet x gain x in + (1 - DryWet) x in,
// DryWet gliding once a block at the 100 Hz coefficient.
void AkaiAutoPan::set(unsigned n, int v, const AkaiRate& lib) {
    if (n == 0) {
        value[0] = std::clamp(v, 0, 100);
        wet_to = hundredth(value[0]);
    } else if (n == 1) {
        value[1] = std::clamp(v, 0, 100);
        rate_v = hundredth(value[1]);
        const float x = rate_v * 0x1.4cccccp-1f * 1024.0f; // 0.65
        const int i = int(x);
        const float f = x - float(i);
        const int j = (i + 1) & ~(i & 1024);
        step = fma(lib.lfo_table(i), 1.0f - f, f * lib.lfo_table(j)) * 0.03125f;
    }
}

void AkaiAutoPan::reset(const AkaiRate& lib) {
    set(1, value[1], lib);
    phase[0] = 0.0f;
    phase[1] = 0.5f;
    gain[0] = gain[1] = 0.0f;
    wet = wet_to;
}

void AkaiAutoPan::process(float* lr, const AkaiRate& lib) {
    const float g = lib.smooth100;
    wet = fma(wet_to, 1.0f - g, g * wet);
    const float dry = 1.0f - wet;
    float to[2];
    for (unsigned s = 0; s < 2; ++s) to[s] = ((akai_sine(phase[s]) + 1.0f) * 0.5f) * 0x1.9999ap-5f; // 0.05 (0x3d4cccd0)
    for (unsigned i = 0; i < 64; ++i)
        for (unsigned s = 0; s < 2; ++s) {
            gain[s] = fma(gain[s], 0x1.e66666p-1f, to[s]); // 0.95
            const float x = lr[2 * i + s];
            lr[2 * i + s] = fma(wet, x * gain[s], x * dry);
        }
    const float inc = step * 64.0f;
    for (unsigned s = 0; s < 2; ++s) {
        float p = phase[s] + inc;
        if (p >= 1.0f) p -= 1.0f;
        phase[s] = p;
    }
}

// Auto Wah: an envelope of the louder side's level x Sens (attack while rising, release while falling: one-poles
// between 0.099 and 4 Hz and 0.01 and 4 Hz) moves the filter from 40 Hz up (0.5463 + 0.426 (Center - 0.5 +
// envelope) of the frequency table, within 0.5463 and 0.9723) every frame; Res 0.8 x the value; DryWet as Autopan's.
void AkaiAutoWah::set(unsigned n, int v, const AkaiRate& lib) {
    if (n >= 6) return;
    value[n] = std::clamp(v, 0, 100);
    const float x = hundredth(value[n]);
    switch (n) {
    case 0: attack = fma(1.0f - x, lib.env_attack_fast - lib.env_attack_slow, lib.env_attack_slow); break;
    case 1: center = x - 0.5f; break;
    case 2: wet_to = x; break;
    case 3: release = fma(1.0f - x, lib.env_attack_fast - lib.env_release_slow, lib.env_release_slow); break;
    case 4: svf.res = x * 0x1.99999ap-1f; svf.dirty = true; break; // 0.8
    default: sens = fma(x, 16.0f, 0.25f); break;
    }
}

void AkaiAutoWah::reset(const AkaiRate& lib) {
    env = 0.01f;
    svf.clear();
    svf.freq = 0;
    for (unsigned n = 0; n < 6; ++n) set(n, value[n], lib);
    wet = wet_to;
}

void AkaiAutoWah::process(float* lr, const AkaiRate& lib) {
    const float g = lib.smooth100;
    wet = fma(wet_to, 1.0f - g, g * wet);
    const float dry = 1.0f - wet;
    for (unsigned i = 0; i < 64; ++i) {
        const float x0 = lr[2 * i], x1 = lr[2 * i + 1];
        const float a0 = x0 > 0.0f ? x0 : -x0, a1 = x1 > 0.0f ? x1 : -x1;
        const float level = sens * (a0 > a1 ? a0 : a1);
        const float c = level < env ? release : attack;
        env = fma(1.0f - c, level, c * env);
        const float p = center + env;
        svf.freq = p < 0.0f ? 0x1.17b656p-1f : p > 1.0f ? 0x1.f1d288p-1f : fma(p, 0x1.b43864p-2f, 0x1.17b656p-1f);
        svf.coefficients(lib);
        float y0 = x0, y1 = x1;
        svf.frame(y0, y1);
        lr[2 * i] = fma(x0, dry, y0 * wet);
        lr[2 * i + 1] = fma(x1, dry, y1 * wet);
    }
}

// Bus Compressor: an envelope of the louder side's level (attack while rising, release while falling) in log10;
// above the threshold (4 x Thresh / 100: Thresh 0.8 dB a step) the gain is 10^((threshold - level)(1 - 1 / (Ratio +
// 0.5))); Output 10^(dB / 20) after it; DryWet mixes. Every value glides once a block at the 100 Hz coefficient.
// Oldskool (no Knob FX knob or state turns it on: its side-chain filters and saturation) plays as off.
void AkaiBusComp::set(unsigned n, int v, const AkaiRate& lib) {
    static constexpr int lo[7] {0, 0, 0, -6, 1, 0, -50}, hi[7] {100, 100, 1, 24, 20, 100, 0};
    if (n >= 7) return;
    value[n] = std::clamp(v, lo[n], hi[n]);
    const float x = hundredth(value[n]);
    switch (n) {
    case 0: to[1] = fma(1.0f - x, lib.comp_attack_fast - lib.comp_attack_slow, lib.comp_attack_slow); break;
    case 1: to[0] = x; break;
    case 2: break; // Oldskool
    case 3: to[5] = float(std::pow(10.0, double(float(value[3]) / 20.0f))); break;
    case 4: to[4] = 1.0f / fma(x, 100.0f, 0.5f); break;
    case 5: to[2] = fma(1.0f - x, lib.comp_release_fast - lib.comp_release_slow, lib.comp_release_slow); break;
    default: to[3] = x * 4.0f; break;
    }
}

void AkaiBusComp::reset(const AkaiRate& lib) {
    env = 0.01f;
    for (unsigned n = 0; n < 7; ++n) set(n, value[n], lib);
    begin();
}

void AkaiBusComp::process(float* lr, const AkaiRate& lib) {
    const float g = lib.smooth100;
    for (unsigned k = 0; k < 6; ++k) cur[k] = fma(to[k], 1.0f - g, g * cur[k]);
    const float wet = cur[0], attack = cur[1], release = cur[2], threshold = cur[3], ratio = cur[4], output = cur[5];
    const float dry = 1.0f - wet;
    for (unsigned i = 0; i < 64; ++i) {
        const float x0 = lr[2 * i], x1 = lr[2 * i + 1];
        const float a0 = x0 > 0.0f ? x0 : -x0, a1 = x1 > 0.0f ? x1 : -x1;
        const float level = a0 > a1 ? a0 : a1;
        const float c = level < env ? release : attack;
        env = fma(level, 1.0f - c, c * env);
        const float db = env > 0.0f ? float(std::log10(double(env))) : -1000.0f;
        const float over = threshold - db;
        const float s = over < 0.0f ? fma(-ratio, over, over) : 0.0f;
        const float gain = output * float(std::pow(10.0, double(s)));
        lr[2 * i] = fma(dry, x0, (gain * x0) * wet);
        lr[2 * i + 1] = fma(dry, x1, (gain * x1) * wet);
    }
}

// SampleDelayFX::prepareToPlay: a cleared line of trunc(rate / 4) + 1 frames, written from 0; each side's read place
// its time back, crossfading over 512 frames at 44.1 kHz from the place it had before (from the write place at the
// first prepare: the dry sound fades into the delayed one).
void AkaiSampleDelay::prepare(float r) {
    rate = r;
    length = std::min(int(r * 0.25f) + 1, int(most));
    for (auto& side : line) std::fill(side, side + most, 0.0f);
    write = 0;
    for (unsigned s = 0; s < 2; ++s) {
        old[s] = read[s];
        fade[s] = 1.0f;
        read[s] = write - int(r * (value[s] * 0.25f));
        if (read[s] < 0) read[s] += length;
        moved[s] = false;
    }
    step = (r / 44100.0f) * 0x1p-9f;
}

void AkaiSampleDelay::set(unsigned n, float v) {
    if (n < 2 && v != value[n]) { value[n] = v; moved[n] = true; }
}

void AkaiSampleDelay::process(float* l, float* r, unsigned n) {
    for (unsigned s = 0; s < 2; ++s) // a new time waits for a crossfade under way to end
        if (moved[s] && fade[s] == 0.0f) {
            old[s] = read[s];
            fade[s] = 1.0f;
            read[s] = write - int(rate * (value[s] * 0.25f));
            if (read[s] < 0) read[s] += length;
            moved[s] = false;
        }
    float* io[2] {l, r};
    for (unsigned i = 0; i < n; ++i) {
        line[0][write] = l[i];
        line[1][write] = r[i];
        for (unsigned s = 0; s < 2; ++s) {
            const float now = line[s][read[s]];
            if (fade[s] > 0.0f) {
                const float was = line[s][old[s]];
                if (++old[s] == length) old[s] = 0;
                io[s][i] = fma(was, fade[s], (1.0f - fade[s]) * now);
                const float f = fade[s] - step;
                fade[s] = f <= 0.0f ? 0.0f : f;
            } else {
                io[s][i] = now;
            }
            if (++read[s] == length) read[s] = 0;
        }
        if (++write == length) write = 0;
    }
}

namespace {
// fcvtzs then scvtf on a float register: towards zero, within the 32-bit whole numbers
float whole_part(float x) {
    if (!(x == x)) return 0.0f;
    if (x >= 0x1p31f) return 0x1p31f;
    if (x <= -0x1p31f) return -0x1p31f;
    return float(int32_t(x));
}
// A frequency 0..1 read from a 1025-entry table with linear interpolation (0xe1a780, 0xe1a8a0)
float table_at(const std::array<float, 1025>& t, float freq) {
    const float x = freq * 1024.0f;
    const int i = int(x);
    const float f = x - float(i);
    const int j = (i + 1) & ~((i >> 10) & 1);
    return fma(t[size_t(i)], 1.0f - f, f * t[size_t(j)]);
}
} // namespace

void AkaiLadder::coefficients(const AkaiRate& lib) {
    const float t = table_at(lib.ladder_table, freq);
    a = t * 0x1.f0c8dep-1f; // 0.9702883 (0x3f78646f)
    k = fma(t, 0.75f, 1.0f) * (res * -4.5f);
    dirty = false;
}

// Four one-pole stages of 1 - a on the input x 2^30 worked out at once (0xe17890); the fourth stage's output feeds back
// x k as a whole number.
void AkaiLadder::block(float* x, const AkaiRate& lib) {
    if (dirty) coefficients(lib);
    const float b = 1.0f - a, a4 = ((a * a) * a) * a, fb = fma(a4, k, b), ab = a4 * b;
    float z1 = z[0], z2 = z[1], z3 = z[2], z4 = z[3];
    for (unsigned i = 0; i < 64; ++i) {
        float in = x[i] * 0x1p30f;
        float s0 = ab * z1;
        float s1 = fma(b, z1, in);
        s0 = fma(a4, in, s0);
        const float u = fma(k, z4, s1);
        s1 = fma(b, z2, s1);
        s0 = fma(ab, z2, s0);
        s1 = fma(b, z3, s1);
        float s5 = fma(b, z2, u);
        s0 = fma(ab, z3, s0);
        float s2 = ab * u;
        s1 = fma(k, z4, s1);
        s2 = fma(a4, in, s2);
        in = fma(b, u, in);
        s0 = fma(fb, z4, s0);
        s2 = fma(ab, s5, s2);
        float s6 = fma(b, s5, in);
        s2 = fma(ab, s1, s2);
        s6 = fma(b, s1, s6);
        s0 = whole_part(s0);
        s2 = fma(fb, s0, s2);
        s1 = fma(k, s0, in);
        s6 = fma(k, s0, s6);
        s5 = fma(b, s5, s1);
        x[i] = s2 * 0x1p-30f;
        z1 = s1;
        z2 = s5;
        z3 = s6;
        z4 = whole_part(s2);
    }
    z[0] = z1;
    z[1] = z2;
    z[2] = z3;
    z[3] = z4;
}

void AkaiOnePole::coefficients(const AkaiRate& lib) {
    a = table_at(lib.one_pole_table, freq);
    dirty = false;
}

void AkaiOnePole::block(float* x, const AkaiRate& lib) {
    if (dirty) coefficients(lib);
    const float h = (a + 1.0f) * 0.5f, m = a - 1.0f;
    for (unsigned i = 0; i < 64; ++i) {
        const float in = x[i];
        x[i] = fma(h, in, m * s);
        s = fma(h, in, a * s);
    }
}

// Set (0xe4f580): the whole number, the value a hundredth of it (Time the number itself); Feedbk then x 1.2, Ramp
// 0.999995 - 1e-4 v, Spread 0.25 + 0.75 v, WowFlut x 0.05.
void AkaiTapeDelay::set(unsigned n, int x, const AkaiRate&) {
    if (n >= 11) return;
    value[n] = n == 1 ? std::clamp(x, 6, 14) : std::clamp(x, 0, 100);
    v[n] = n == 1 ? float(value[n]) : hundredth(value[n]);
    if (n == 2) v[2] = v[2] * 0x1.333334p+0f;                        // 1.2 (0x3f99999a)
    else if (n == 3) v[3] = fma(-v[3], 0x1.a36e2ep-14f, 0x1.ffff58p-1f); // 0.999995 - 1e-4 v
    else if (n == 9) v[9] = fma(v[9], 0.75f, 0.25f);
    else if (n == 10) v[10] = v[10] * 0x1.99999ap-5f;                  // 0.05 (0x3d4ccccd)
}

// The tempo clock (0xe083f0, given the tempo x 10 as a whole number): frames a beat, and a note's frames (0xe08560)
// from its table of beats (0x4c36860).
void AkaiTapeDelay::tempo(double bpm, const AkaiRate& lib) {
    const float b = float(int(std::lround(bpm * 10.0))) / 10.0f;
    beat = (lib.rate * 60.0f) / b;
}

float AkaiTapeDelay::frames(int note) const {
    static constexpr float beats[16] {1, 32, 24, 16, 12, 8, 4, 2, 1.5f, 1, 0.75f, 0.5f, 0.375f, 0.25f, 0.1875f, 0.125f};
    return beats[note & 15] * beat;
}

// Tone's two filters a side: the ladder at 0.8773085 + 0.0996396 Tone, the one-pole at 0.6911337 - 0.1654977 Tone.
void AkaiTapeDelay::tone_filters(float t) {
    const float lp = fma(t, 0x1.981fa8p-4f, 0x1.c12e94p-1f), hp = fma(-t, 0x1.52f07ap-3f, 0x1.61dc46p-1f);
    for (unsigned s = 0; s < 2; ++s) {
        ladder[s].freq = lp;
        ladder[s].dirty = true;
        one_pole[s].freq = hp;
        one_pole[s].dirty = true;
    }
}

// Reset (0xe4f7e0): the lines started again (not cleared: a place not written since is read as 0), the filters made
// again, the LFOs at their start (1.5e-5 and 1.8e-4 of a turn a frame), the gliding values at the values.
void AkaiTapeDelay::reset(const AkaiRate&) {
    write = bound = line_size - 1;
    const float t = v[8];
    for (unsigned s = 0; s < 2; ++s) {
        ladder[s].make(fma(t, 0x1.981fa8p-4f, 0x1.c12e94p-1f));
        one_pole[s].make(fma(-t, 0x1.52f07ap-3f, 0x1.61dc46p-1f));
    }
    lfo_phase[0] = lfo_phase[1] = 0.0f;
    lfo_step[0] = 0x1.f75104p-17f * 64.0f; // 1.5e-5 (0x377ba882)
    lfo_step[1] = 0x1.797cc4p-13f * 64.0f; // 1.8e-4 (0x393cbe62)
    dry_wet = v[0];
    feedback = v[2];
    for (unsigned k = 0; k < 4; ++k) head[k] = v[4 + k];
    tone = v[8];
    tone_filters(tone);
    spread = v[9];
    wow_flutter = v[10];
}

// Begin (0xe4f6e0, the first block after a reset): as reset's last steps, and the time at the note's frames.
void AkaiTapeDelay::begin() {
    dry_wet = v[0];
    feedback = v[2];
    for (unsigned k = 0; k < 4; ++k) head[k] = v[4 + k];
    tone = v[8];
    tone_filters(tone);
    spread = v[9];
    wow_flutter = v[10];
    time = frames(int(v[1]));
}

namespace {
// The heads' soft clip (0xe505b8): as is from -0.65 to 0.75, then a parabola to 0.95 at 1.15 (-1.25 below), then
// 0.95 + 1e-4 x; the sign kept; within 1e-16 of 0: 0.
float tape_clip(float x) {
    if (x > -0x1.cd2b2ap-54f && x < 0x1.cd2b2ap-54f) return 0.0f;
    const float x2 = x * x;
    float c[5];
    c[0] = x;
    c[1] = fma(x2, -0x1.3ff7cep+0f, x * 0x1.6ff9dap+1f) - 0x1.67f6c8p-1f;
    c[2] = fma(x, 0x1.a36e2ep-14f, 0x1.e66666p-1f);
    c[3] = fma(x2, 0x1.aa9fcp-1f, x * 0x1.0aa71ep+1f) + 0x1.687f5p-2f;
    c[4] = fma(x, 0x1.a36e2ep-14f, -0x1.e66666p-1f);
    int i = (x > 0.75f ? 1 : 0) + (x > 0x1.266666p+0f ? 1 : 0);
    if (x < -0x1.4cccccp-1f) i += 3;
    if (x < -1.25f) i += 1;
    return c[i];
}
} // namespace

// Process (0xe4fce0): 64 interleaved frames in place.
void AkaiTapeDelay::process(float* lr, const AkaiRate& lib) {
    constexpr int mask = line_size - 1;
    const float wow = akai_sine(lfo_phase[0]), flutter = akai_sine(lfo_phase[1]);
    const float c = lib.smooth100, oc = 1.0f - c;
    dry_wet = fma(v[0], oc, c * dry_wet);
    wow_flutter = fma(v[10], oc, c * wow_flutter);
    feedback = fma(v[2], oc, c * feedback);
    const float dry = 1.0f - dry_wet;
    const float to = frames(int(v[1]));
    const float t = fma(v[8], oc, tone * c);
    if (t != tone) tone_filters(t);
    tone = t;
    const float m = fma(wow, 0x1.99999ap-2f, flutter * 0x1.99999ap-4f); // 0.4, 0.1
    for (unsigned k = 0; k < 4; ++k) head[k] = fma(v[4 + k], oc, head[k] * c);
    const float length = fma(m, wow_flutter, 1.0f) * to;
    const float* l0 = line[0];
    const float* l1 = line[1];
    auto at = [&](const float* b, int p) { return p >= bound ? b[p] : 0.0f; };
    float wet[2][64];
    const float r = v[3];
    if (r > 0x1.fff2a2p-1f) { // 0.999959 (0x3f7ff951): Ramp below 0.37, the time glides a frame
        const float step = (1.0f - r) * length;
        float times[64];
        float tt = time;
        for (unsigned i = 0; i < 64; ++i) times[i] = tt = fma(r, tt, step);
        time = tt;
        int w = write;
        for (unsigned i = 0; i < 64; ++i) {
            const float d = times[i], n = whole_part(d), f = d - n;
            const int p = (int(n) + w) & mask, q = (p + 1) & mask;
            wet[0][i] = fma(1.0f - f, at(l0, p), f * at(l0, q)) * head[0];
            wet[1][i] = head[0] * fma(at(l1, p), 1.0f - f, f * at(l1, q));
            w = (w - 1) & mask;
        }
        const float spread_to = v[9] * 0x1.ff7ceep-1f; // 0.999 (0x3f7fbe77)
        float s = spread;
        for (unsigned k = 1; k < 4; ++k) {
            const float g = head[k];
            w = write;
            for (unsigned i = 0; i < 64; ++i) {
                s = fma(s, 0x1.0624dep-10f, spread_to); // 0.001 (0x3a83126f)
                const float d = s * times[i], n = whole_part(d), f = d - n;
                times[i] = d;
                const int p = (int(n) + w) & mask, q = (p + 1) & mask;
                wet[0][i] = fma(g, fma(1.0f - f, at(l0, p), f * at(l0, q)), wet[0][i]);
                wet[1][i] = fma(g, fma(at(l1, p), 1.0f - f, at(l1, q) * f), wet[1][i]);
                w = (w - 1) & mask;
            }
        }
        spread = s;
    } else {
        // The time steps to its target at once: a head reads its place and the one after it (written later), the
        // fraction of the way from that one; Spread does not glide. A step of more than a hundredth of a second
        // crossfades over the block from the old time's reads to the new.
        auto read = [&](const float* b, float d, float* out) {
            const float n = whole_part(d), f = d - n, g = 1.0f - f;
            int p = (int(n) + write) & mask;
            for (unsigned i = 0; i < 64; ++i) {
                const float x = at(b, p);
                p = (p - 1) & mask;
                out[i] = fma(g, at(b, p), f * x);
            }
        };
        float d = length;
        if (double(std::fabs(to - time)) > double(lib.rate) * 0.01) {
            float was = time, now[2][64], old[2][64];
            for (unsigned k = 0; k < 4; ++k) {
                if (k > 0) {
                    was = was * spread;
                    d = d * spread;
                }
                read(l0, was, old[0]);
                read(l1, was, old[1]);
                read(l0, d, now[0]);
                read(l1, d, now[1]);
                float x = 0.0f;
                for (unsigned i = 0; i < 64; ++i) {
                    const float o = 1.0f - x;
                    const float a = fma(now[0][i], x, o * old[0][i]), b = fma(now[1][i], x, o * old[1][i]);
                    x = x + 0.015625f;
                    if (k == 0) {
                        wet[0][i] = a * head[0];
                        wet[1][i] = b * head[0];
                    } else {
                        // the stock code adds the sum again to the left side's filtered copy here (a bug, not copied)
                        wet[0][i] = fma(head[k], a, wet[0][i]);
                        wet[1][i] = fma(head[k], b, wet[1][i]);
                    }
                }
            }
        } else {
            float x[64];
            for (unsigned side = 0; side < 2; ++side) {
                read(line[side], d, x);
                for (unsigned i = 0; i < 64; ++i) wet[side][i] = x[i] * head[0];
            }
            for (unsigned k = 1; k < 4; ++k) {
                d = d * spread;
                for (unsigned side = 0; side < 2; ++side) {
                    read(line[side], d, x);
                    for (unsigned i = 0; i < 64; ++i) wet[side][i] = fma(head[k], x[i], wet[side][i]);
                }
            }
        }
        time = to;
    }
    for (unsigned side = 0; side < 2; ++side) {
        ladder[side].block(wet[side], lib);
        one_pole[side].block(wet[side], lib);
        for (float& x : wet[side]) x = tape_clip(x);
    }
    float back[2][64];
    for (unsigned i = 0; i < 64; ++i) {
        const float x0 = lr[2 * i], x1 = lr[2 * i + 1];
        back[0][i] = fma(feedback, wet[0][i], x0);
        back[1][i] = fma(feedback, wet[1][i], x1);
        lr[2 * i] = fma(dry_wet, wet[0][i], dry * x0);
        lr[2 * i + 1] = fma(dry_wet, wet[1][i], dry * x1);
    }
    for (unsigned side = 0; side < 2; ++side) {
        int p = write;
        for (unsigned i = 0; i < 64; ++i) {
            line[side][p] = back[side][i];
            p = (p - 1) & mask;
        }
    }
    write = (write - 64) & mask;
    bound = std::max(bound - 64, 0);
    for (unsigned k = 0; k < 2; ++k) {
        float p = lfo_phase[k] + lfo_step[k];
        if (p >= 1.0f) p -= 1.0f;
        lfo_phase[k] = p;
    }
}

KnobAkai::KnobAkai() : tape_lines(2 * size_t(AkaiTapeDelay::line_size), 0.0f) {
    tape.line[0] = tape_lines.data();
    tape.line[1] = tape_lines.data() + AkaiTapeDelay::line_size;
    lib.prepare(44100.0f);
    tape.tempo(bpm, lib);
}

void KnobAkai::tempo(double b) {
    bpm = b;
    tape.tempo(bpm, lib);
}

bool KnobAkai::decoded(unsigned fx) { return fx == KnobAutoPan || fx == KnobAutoWah || fx == KnobBusComp || fx == KnobSampleDelay || fx == KnobTapeDelay; }

void KnobAkai::prepare(float rate) {
    lib.prepare(rate);
    if (fx != ~0u) {
        if (fx == KnobAutoPan) pan.reset(lib);
        if (fx == KnobAutoWah) wah.reset(lib);
        if (fx == KnobBusComp) comp.reset(lib);
        if (fx == KnobSampleDelay) sdelay.prepare(rate);
        if (fx == KnobTapeDelay) {
            tape.tempo(bpm, lib);
            tape.reset(lib);
        }
        first = true;
    }
}

namespace {
// Tape Delay's values in the state's order (DryWet, Feedbk, Head1-4, Ramp, Spread, Time, Tone, WowFlut): their
// places in the descriptor's.
constexpr unsigned tape_order[11] {0, 2, 4, 5, 6, 7, 3, 9, 1, 8, 10};
// The host's whole number for a 0..1 value (AkaiInsertEffect 0x2988220): min + floor((max - min + 1) v), at most max.
int whole(float v, int lo, int hi) {
    const float x = fma(float(hi + 1 - lo), v, float(lo));
    return int(std::floor(std::fmin(float(hi), x)));
}
} // namespace

void KnobAkai::start(unsigned f, const float* values, unsigned count) {
    fx = decoded(f) ? f : ~0u;
    std::fill(std::begin(in), std::end(in), 0.0f);
    std::fill(std::begin(out), std::end(out), 0.0f);
    at = 0;
    if (fx == KnobAutoPan) {
        pan = AkaiAutoPan {};
        for (unsigned n = 0; n < 2 && n < count; ++n) pan.set(n, whole(values[n], 0, 100), lib);
        pan.reset(lib);
    } else if (fx == KnobAutoWah) {
        wah = AkaiAutoWah {};
        for (unsigned n = 0; n < 6 && n < count; ++n) wah.set(n, whole(values[n], 0, 100), lib);
        wah.reset(lib);
    } else if (fx == KnobBusComp) {
        static constexpr int lo[7] {0, 0, 0, -6, 1, 0, -50}, hi[7] {100, 100, 1, 24, 20, 100, 0};
        comp = AkaiBusComp {};
        for (unsigned n = 0; n < 7 && n < count; ++n) comp.set(n, whole(values[n], lo[n], hi[n]), lib);
        comp.reset(lib);
    } else if (fx == KnobTapeDelay) {
        tape = AkaiTapeDelay {};
        tape.line[0] = tape_lines.data();
        tape.line[1] = tape_lines.data() + AkaiTapeDelay::line_size;
        for (unsigned d = 0; d < 11; ++d) tape.set(d, tape.value[d], lib); // init (0xe4fa10): the defaults
        for (unsigned n = 0; n < 11 && n < count; ++n) {
            const unsigned d = tape_order[n];
            tape.set(d, d == 1 ? whole(values[n], 6, 14) : whole(values[n], 0, 100), lib);
        }
        tape.tempo(bpm, lib);
        tape.reset(lib);
    } else if (fx == KnobSampleDelay) {
        sdelay.value[0] = count > 0 ? values[0] : 0.05f;
        sdelay.value[1] = count > 1 ? values[1] : 0.0f;
        sdelay.read[0] = sdelay.read[1] = 0;
        sdelay.prepare(lib.rate);
    }
    first = true;
}

void KnobAkai::set(unsigned n, float v) {
    if (fx == KnobAutoPan && n < 2) pan.set(n, whole(v, 0, 100), lib);
    else if (fx == KnobAutoWah && n < 6) wah.set(n, whole(v, 0, 100), lib);
    else if (fx == KnobBusComp && n < 7) {
        static constexpr int lo[7] {0, 0, 0, -6, 1, 0, -50}, hi[7] {100, 100, 1, 24, 20, 100, 0};
        comp.set(n, whole(v, lo[n], hi[n]), lib);
    } else if (fx == KnobTapeDelay && n < 11) {
        const unsigned d = tape_order[n];
        tape.set(d, d == 1 ? whole(v, 6, 14) : whole(v, 0, 100), lib);
    } else if (fx == KnobSampleDelay) sdelay.set(n, v);
}

void KnobAkai::run() {
    if (fx == KnobAutoPan) {
        if (first) pan.begin();
        pan.process(in, lib);
    } else if (fx == KnobAutoWah) {
        if (first) wah.begin();
        wah.process(in, lib);
    } else if (fx == KnobBusComp) {
        if (first) comp.begin();
        comp.process(in, lib);
    } else if (fx == KnobTapeDelay) {
        if (first) tape.begin();
        tape.process(in, lib);
    }
    first = false;
}

// AkaiInsertEffect's block (0x2988f50): the input goes into one 64-frame block, the output comes from the block
// before, values within 1e-16 of 0 as 0; a full block is run and the two swapped.
void KnobAkai::process(float* l, float* r, unsigned n) {
    if (fx == ~0u) return;
    if (fx == KnobSampleDelay) { sdelay.process(l, r, n); return; }
    for (unsigned i = 0; i < n; ++i) {
        const float x0 = l[i], x1 = r[i];
        const float y0 = out[2 * at], y1 = out[2 * at + 1];
        l[i] = std::fabs(y0) < 1e-16f ? 0.0f : y0;
        r[i] = std::fabs(y1) < 1e-16f ? 0.0f : y1;
        in[2 * at] = x0;
        in[2 * at + 1] = x1;
        if (++at == 64) {
            run();
            std::copy(std::begin(in), std::begin(in) + 128, std::begin(out));
            at = 0;
        }
    }
}

} // namespace melodee::stock
