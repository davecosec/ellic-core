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
enum : unsigned { KnobAutoPan = 24 };
} // namespace

void AkaiRate::prepare(float r) {
    rate = r;
    smooth100 = one_pole(0x1.3a28c59d5433bp+9, r);  // 2 pi 100
    smooth10 = one_pole(0x1.f6a7a2955385ep+5, r);   // 2 pi 10
    smooth1k = one_pole(0x1.88b2f704a9409p+12, r);  // 2 pi 1000
}

float AkaiRate::lfo_table(int k) const {
    const double per = (1.0 / (double(rate) * 0x1p-6)) * 0.02;
    return float(per * std::pow(10000.0, double(k) * 0x1p-10));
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

bool KnobAkai::decoded(unsigned fx) { return fx == KnobAutoPan; }

void KnobAkai::prepare(float rate) {
    lib.prepare(rate);
    if (fx != ~0u) {
        if (fx == KnobAutoPan) pan.reset(lib);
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
    }
    first = true;
}

void KnobAkai::set(unsigned n, float v) {
    if (fx == KnobAutoPan && n < 2) pan.set(n, whole(v, 0, 100), lib);
}

void KnobAkai::run() {
    if (fx == KnobAutoPan) {
        if (first) pan.begin();
        pan.process(in, lib);
    }
    first = false;
}

// AkaiInsertEffect's block (0x2988f50): the input goes into one 64-frame block, the output comes from the block
// before, values within 1e-16 of 0 as 0; a full block is run and the two swapped.
void KnobAkai::process(float* l, float* r, unsigned n) {
    if (fx == ~0u) return;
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
