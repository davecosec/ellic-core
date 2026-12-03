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
enum : unsigned { KnobSampleDelay = 3, KnobBusComp = 11, KnobAutoWah = 23, KnobAutoPan = 24 };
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

bool KnobAkai::decoded(unsigned fx) { return fx == KnobAutoPan || fx == KnobAutoWah || fx == KnobBusComp || fx == KnobSampleDelay; }

void KnobAkai::prepare(float rate) {
    lib.prepare(rate);
    if (fx != ~0u) {
        if (fx == KnobAutoPan) pan.reset(lib);
        if (fx == KnobAutoWah) wah.reset(lib);
        if (fx == KnobBusComp) comp.reset(lib);
        if (fx == KnobSampleDelay) sdelay.prepare(rate);
        first = true;
    }
}

namespace {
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
