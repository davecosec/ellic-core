// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
// The stock MPC Sample 1.4.0.8 app's AIR parts (stock_air.h). Every step is the stock app's own, in single precision
// with its fused multiply-adds: the constants here are read from its machine code (sample-purist
// reference/session-1/FINDINGS.md "Pad FX: the AIR parts" and "Knob FX: the AIR effects").
#include "melodee/engine/stock_air.h"
#include <algorithm>
#include <cmath>

namespace melodee::stock {
namespace {
float fma(float a, float b, float c) { return std::fma(a, b, c); }
// A choice parameter as the stock app's type reads it: the first of `n + 1` at 0, the last at 1.
int choice(float v, int n) { return std::min(int(double(float(n) * v) + 0.5), n); }
// expf and logf correctly rounded, as the stock app's C library gives them.
float expf_(float x) { return float(std::exp(double(x))); }
float logf_(float x) { return float(std::log(double(x))); }
} // namespace

// Flanger (Air::H3M::VintageFlanger, prepare 0x415bdd0, setParameter 0x415bbf0, process 0x415b6f0 in the stock app):
// one line for both sides read 0.1 + 0.7 (1 - Depth)^2 ms back plus a triangle LFO's sweep of 13.5 - 13.4 (1 -
// Depth)^2 ms at 0.016 x 625^Rate Hz, the delay itself gliding at 25 Hz; fed back through a two-pole low pass at
// 16 kHz of both sides' sum, its first state held at -exp(2.5 Headroom - 4.15) or above, and its DC taken out.
// Feedback 0..0.91 feeds back 1.1 v, above that 1 + 1.5 (v - 0.91); above 0.6 the input drops by 1 - 3.125 (v -
// 0.6)^2. Mix and that input gain glide by 32 / rate of the way a frame, set once a call.
void VintageFlanger::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    k = inv * 32.0f; // the stock app's 64-frame calls: 32 x 64 / rate under 1
    for (unsigned n = 0; n < 5; ++n) set(n, value[n]);
    y1 = y2 = dc = 0;
    coef = inv * 16000.0f;
    length = 2 * int(rate * 0.015f);
    line.assign(std::size_t(length) + 2, 0.0f);
    at = 1;
    phase = 0;
    delay = base;
    gain_cur = gain;
    mix_cur = mix;
    smooth = inv * 25.0f;
}

void VintageFlanger::set(unsigned n, float v) {
    if (n >= 5) return;
    value[n] = v;
    switch (n) {
    case 0: inc = inv * (float(std::exp(double(v * 6.4377518f))) * 0.016f); break;
    case 1: {
        float d = (1.0f - v) * (1.0f - v);
        base = fma(d, 0.0007f, 0.0001f) * rate;
        width = rate * fma(-d, 0.0134f, 0.0135f);
        break;
    }
    case 2:
        feedback = v > 0.91f ? fma(v - 0.91f, 1.5f, 1.0f) : v * 1.1f;
        gain = v >= 0.6f ? fma((v - 0.6f) * 3.125f, 0.6f - v, 1.0f) : 1.0f;
        break;
    case 3: floor = -float(std::exp(double(fma(v, 2.5f, -4.15f)))); break;
    default: mix = v; break;
    }
}

void VintageFlanger::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        mix_step = (mix - mix_cur) * k;
        if (std::fabs(mix_step) < 1e-6f) { mix_step = 0; mix_cur = mix; }
        gain_step = (gain - gain_cur) * k;
        if (std::fabs(gain_step) < 1e-6f) { gain_step = 0; gain_cur = gain; }
    }
    for (unsigned i = 0; i < n; ++i) {
        dc = fma(smooth, fma(feedback, y1, -dc), dc);
        float fb = fma(feedback, y1, -dc);
        float x0 = l[i], x1 = r[i];
        line[std::size_t(at)] = fma(x1, gain_cur, fb);
        line[std::size_t(at - 1)] = fma(gain_cur, x0, fb);
        gain_cur += gain_step;
        float p = phase + inc;
        if (p > 1.0f) p -= 1.0f;
        phase = p;
        float tri = p > 0.5f ? 1.0f - p : p;
        delay = fma(smooth, fma(width, tri, base - delay), delay);
        float frac = delay - std::trunc(delay);
        int back = at - 1 + 2 * int(delay);
        if (back - length >= 0) back -= length;
        const float* d = &line[std::size_t(back)];
        at -= 2;
        float dl = fma(frac, d[2] - d[0], d[0]), dr = fma(frac, d[3] - d[1], d[1]);
        if (at < 0) { line[std::size_t(length) + 1] = line[1]; line[std::size_t(length)] = line[0]; at = length - 1; }
        float held = std::fmax(y1, floor);
        float s = (((1e-8f - y2) + dl) + dr) - held - held;
        y1 = fma(coef, s, held);
        y2 = fma(coef, y1, y2);
        l[i] = fma(mix_cur, dl - x0, x0);
        r[i] = fma(mix_cur, dr - x1, x1);
        mix_cur += mix_step;
    }
}

// Phaser (Air::H3M::VintagePhaser, ctor 0x415c950, setParameter 0x415ca50, prepare 0x415ce10, process 0x415c150 in the
// stock app). Rate 0.1 x 100^v Hz moves a triangle phase p (-1..1) once every 64 frames; the right side's phase is
// p plus Offset (1 + 2 v, gliding) or, with Offset Type on, a second LFO at 25 x 16^v % of the rate. Each side's
// coefficients are e - 1 (and g e - 1 for the second of a pair) of e = exp(lo + span x shape(phase)), stepped linearly
// over the 64 frames; Depth sets lo and span by Model (ln(2 pi / rate) + 4.605 (c + ...)). Feedback v feeds back
// -0.9 v (2 - v) (Vibe, Ninety: x 0.6 - 0.1); Tron's 0.4 v (1 + v) through a DC trap at 750 / rate. Out = dry x in +
// wet x the last stage, wet (2 - Mix) Mix and dry 1 - Mix^2 gliding at 32 / rate of the way a frame (set a call).
namespace {
constexpr float phaser_den = 1e-8f;   // added to the input: the stock app's 0x7a1b348
constexpr float phaser_eps = 1e-6f;   // a glide shorter than this snaps
constexpr float ln100 = 4.605f;       // 0x40935c29 as the stock app writes it
} // namespace

void VintagePhaser::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    for (unsigned n = 0; n < 7; ++n) set(n, value[n]);
    count = 1;
    phase = 0;
    phase_r = 0;
    a[1] = b[0] = b[1] = 0; // the left's first coefficient is kept, as the stock app keeps it
    a_step[0] = a_step[1] = b_step[0] = b_step[1] = 0;
    for (auto& side : s) for (float& v : side) v = 0;
    dc_coef = inv * 750.0f;
    fb = fb_to;
    fb2 = fb2_to;
    offset = offset_to;
    wet = (2.0f - value[6]) * value[6];
    dry = fma(-value[6], value[6], 1.0f);
}

void VintagePhaser::set(unsigned n, float v) {
    if (n >= 7) return;
    value[n] = v;
    switch (n) {
    case 0: {
        float hz = expf_(v * 4.6051702f) * 0.1f;
        step = (64.0f * hz) * (inv + inv);
        set(3, value[3]);
        break;
    }
    case 1: {
        float s0, s8 = 0, s9 = 0;
        switch (model) {
        case 0:
            s0 = fma(1.0f - v, v * 0.4f, v) * 0.287f;
            s9 = fma(v, 0.44f, s0);
            s8 = (s0 + 0.69f) * ln100;
            break;
        case 1:
            s8 = fma(v, 0.58f, 0.34f);
            s9 = fma(-(1.0f - v), 0.34f, s8);
            s8 = s8 * ln100;
            break;
        case 2:
            s9 = v * 0.82f;
            s8 = fma(v, 0.42f, 0.5f) * ln100;
            break;
        case 3:
            s0 = (2.0f - v) * (v * 0.14f);
            s9 = fma(v, 0.56f, s0);
            s8 = (s0 + 0.77f) * ln100;
            break;
        default: break;
        }
        shape = s9;
        span = s9 * ln100;
        lo = (logf_(inv * 6.2831855f) + s8) + ln100;
        break;
    }
    case 2:
        fb_to = (2.0f - v) * (v * -0.9f);
        fb2_to = (v + 1.0f) * (v * 0.4f);
        break;
    case 3:
        offset_to = fma(v, 2.0f, 1.0f);
        offset_step = (step * 0.01f) * (expf_(v * 2.7725887f) * 25.0f);
        break;
    case 4: {
        bool on = choice(v, 1) != 0;
        if (on != hz_offset) { hz_offset = on; set(3, value[3]); }
        break;
    }
    case 5:
        model = choice(v, 3);
        set(1, value[1]);
        break;
    default: break;
    }
}

// One side's frame. Vibe, Stone, Ninety (`tron` false): four stages, coefficients a, b, a, b, the fourth fed back;
// Tron: six stages of a, the sixth less its DC fed back.
namespace {
float phaser_side(float in, float* st, float a, float b, float fb, float fb2, float wet, float dry, float dc_coef, bool tron) {
    if (!tron) {
        float x = in + phaser_den;
        float y1 = fma(a, x, st[1]);
        float y2 = fma(b, y1, st[2]);
        st[1] = fma(-a, y1, x);
        float u = fma(fb, st[0], y2);
        st[2] = fma(-b, y2, y1);
        float y3 = fma(a, u, st[3]);
        float y4 = fma(b, y3, st[4]);
        st[3] = fma(-a, y3, u);
        st[4] = fma(-b, y4, y3);
        st[0] = y4;
        return fma(dry, x, y4 * wet);
    }
    float u = in + fma(fb2, st[0], phaser_den);
    float y[6];
    float x = u;
    for (unsigned k = 0; k < 6; ++k) {
        y[k] = fma(a, x, st[1 + k]);
        st[1 + k] = fma(-a, y[k], x);
        x = y[k];
    }
    float f = y[5] - st[7];
    st[7] = fma(f, dc_coef, st[7]);
    st[0] = f;
    return fma(dry, in, y[5] * wet);
}
// The LFO's shape at phase p: Vibe and Tron 0.3 x (1 - x) - x (Tron: Depth's share for 0.3) of x = |p|; Stone and
// Ninety (p^2 - 2) p^2.
float phaser_exp(int model, float p, float lo, float span, float c) {
    if (model == 0 || model == 3) {
        float x = std::fabs(p);
        return fma(fma(1.0f - x, x * c, -x), span, lo);
    }
    float q = p * p;
    return fma(q - 2.0f, q * span, lo);
}
} // namespace

void VintagePhaser::process(float* l, float* r, unsigned n, bool start, bool end) {
    const bool tron = model == 3;
    if (start) {
        auto glide = [&](float& cur, float target, float& st) {
            st = (target - cur) * k;
            if (std::fabs(st) < phaser_eps) { st = 0; cur = target; }
        };
        glide(wet, (2.0f - value[6]) * value[6], wet_step);
        glide(dry, fma(-value[6], value[6], 1.0f), dry_step);
        if (tron) glide(fb2, fb2_to, fb_step);
        else glide(fb, model == 1 ? fb_to : fma(fb_to, 0.6f, -0.1f), fb_step);
    }
    // the coefficients' second of a pair: g e - 1 (Vibe 0.03, Stone 1, Ninety 0.39)
    const float g = model == 0 ? 0.03f : model == 1 ? 1.0f : 0.39f;
    for (unsigned i = 0; i < n; ++i) {
        if (--count == 0) { // the LFO's step, every 64 frames
            count = 64;
            float p = phase + step;
            if (p > 1.0f) p -= 2.0f;
            phase = p;
            float pr;
            if (hz_offset) pr = phase_r + offset_step;
            else { offset = fma(step, offset_to - offset, offset); pr = offset + p; }
            if (pr > 1.0f) { float was; do { was = pr; pr -= 2.0f; } while (was > 3.0f); }
            phase_r = pr;
            const float c = tron ? shape : 0.3f;
            float e0 = expf_(phaser_exp(model, p, lo, span, c));
            float e1 = expf_(phaser_exp(model, pr, lo, span, c));
            a_step[0] = ((-1.0f - a[0]) + e0) * 0.015625f;
            a_step[1] = ((-1.0f - a[1]) + e1) * 0.015625f;
            if (!tron) {
                b_step[0] = 0.015625f * fma(g, e0, -1.0f - b[0]);
                b_step[1] = 0.015625f * fma(g, e1, -1.0f - b[1]);
            }
        }
        a[0] += a_step[0]; a[1] += a_step[1];
        if (!tron) { b[0] += b_step[0]; b[1] += b_step[1]; }
        l[i] = phaser_side(l[i], s[0], a[0], b[0], fb, fb2, wet, dry, dc_coef, tron);
        r[i] = phaser_side(r[i], s[1], a[1], b[1], fb, fb2, wet, dry, dc_coef, tron);
        wet += wet_step; dry += dry_step;
        if (tron) fb2 += fb_step; else fb += fb_step;
    }
    if (end) {
        if (tron) fb = fb_to;
        else { s[0][7] = 0; s[1][7] = 0; fb2 = fb2_to; }
    }
}

// Tube Drive (Air::H3M::TubeDrive, ctor 0x4157270, setParameter 0x41572f0, prepare 0x4157530, process 0x4156ee0 in the
// stock app). Drive d = v (v^2 + 0.5); Headroom h sets e = exp(2 - 4 h): drive gain 24 e (0.072 + 2 d h), output
// gain exp(4.6 (Output - 0.5)) x 0.27778 / e x (0.5 - log10(0.072 + d)) (below d 0.028: 0.15 / (0.072 + d));
// Saturation s the one-pole at w = exp(9.9 - 4.38 s) / rate (the stock app's w (2 pi + 17.7 w (w - 1))) and the
// second at that c (0.25 + 0.1599 c + c^2 (c^2 + 0.4452) - 0.862 c^3). Every value glides at 32 / rate of the way a
// frame, the steps set once a call.
namespace {
// The stock app's one-pole coefficient from a frequency in cycles a frame.
float one_pole(float w) { return fma(w - 1.0f, w * 17.7f, 6.2831855f) * w; }
} // namespace

void TubeDrive::prepare(float rate) {
    inv = 1.0f / rate;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    dc_coef = inv * 250.0f;
    lp[0] = lp[1] = lp2[0] = lp2[1] = 0;
    dc[0] = dc[1] = -0.21891f;
    for (unsigned n = 0; n < 4; ++n) set(n, value[n]);
    c = c_to; c2 = c2_to; drive = drive_to; out = out_to;
}

void TubeDrive::set(unsigned n, float v) {
    if (n >= 4) return;
    value[n] = v;
    switch (n) {
    case 0: {
        float d = fma(v, v, 0.5f) * v;
        float base = d + 0.072f;
        float g = expf_((value[3] - 0.5f) * 4.6f) * post;
        g *= d < 0x1.cac088p-6f ? 0.15f / base : 0.5f - float(std::log10(double(base)));
        out_to = g;
        drive_to = pre * fma(value[1], d + d, 0.072f);
        break;
    }
    case 1: {
        float e = expf_(fma(-v, 4.0f, 2.0f));
        pre = e * 24.0f;
        post = 0x1.1c71dp-2f / e;
        set(0, value[0]);
        break;
    }
    case 2: {
        float w = one_pole(expf_(fma(-v, 4.38f, 9.9f)) * inv);
        float w2 = w * w;
        c_to = w;
        c2_to = fma(-w2, w * 0.862f, fma(w2, w2 + 0.4452f, fma(w, 0.1599f, 0.25f))) * w;
        break;
    }
    default: set(0, value[0]); break;
    }
}

void TubeDrive::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        auto glide = [&](float& cur, float target, float& st) {
            st = (target - cur) * k;
            if (std::fabs(st) < 1e-6f) { st = 0; cur = target; }
        };
        glide(drive, drive_to, drive_step);
        glide(out, out_to, out_step);
        glide(c, c_to, c_step);
        glide(c2, c2_to, c2_step);
    }
    auto side = [&](float in, unsigned ch) {
        float x = in + 1e-8f;
        lp[ch] = fma(x - lp[ch], c, lp[ch]);
        float y = fma(fma(x - lp[ch], 3.0f, x), drive, -0.22f);
        if (std::fabs(y) >= 2.0f) y = std::copysign(2.0f, y); // the stock app: bit 30 of the float set
        float y2 = y * y;
        y = fma(fma(y2, 0.002914f, -0.1025f), y2 * y, y);
        dc[ch] = fma(y - dc[ch], dc_coef, dc[ch]);
        y -= dc[ch];
        lp2[ch] = fma(fma(y, out, -lp2[ch]), c2, lp2[ch]);
        return fma(y, out, fma(-y, out, lp2[ch]) * 0.75f);
    };
    for (unsigned i = 0; i < n; ++i) {
        l[i] = side(l[i], 0);
        r[i] = side(r[i], 1);
        drive += drive_step; out += out_step; c += c_step; c2 += c2_step;
    }
}

// Ensemble (Air::H3M::Ensemble, ctor 0x40e6e70, setParameter 0x40e6f00, prepare 0x40e7070, process 0x40e6670 in the
// stock app). Rate: 1 + 1.98 (v - 0.5) Hz below 0.5, 1 + (v - 0.5)(1.98 + 64.08 (v - 0.5)^2) above; Depth and Delay
// 24 v^2 ms; Shimmer 0.1 v; Width 1.5 v; Mix m: dry 1 - m^2, the line's input 0.3 m - 0.15 m^2. The line (int(0.05
// rate) + 1 frames, written downwards) takes both sides' sum x that gain + 0.2 x the heads' sum. Every 64 frames the
// LFO's triangle phase p (-1..1) moves by 128 Hz / rate; head n aims at Delay x (1, 0.9, 1.1) + Depth x (c_n + Shimmer
// (1 + sin(k_n pi q)) + q (1 - |q|)) frames back (c 0.45, 0.4, 0.35; k 5, 6, 7; q = p, p moved by 0.64, by 1.27, kept
// in -1..1), its speed set to reach it in 64 frames (held there when more than 64 away); each head reads between two
// frames. Depth, Delay and Shimmer glide by 320 / rate of the way a step; Width, dry and the line's gain at 32 / rate a
// frame (set a call).
void Ensemble::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    last = int(r * 0.05f) - 1;
    if (line.size() < std::size_t(last) + 2) line.resize(std::size_t(last) + 2);
    std::fill(line.begin(), line.end(), 0.0f);
    count = 1;
    at = 0;
    for (int& v : read) v = 100;
    frac[0] = frac[1] = frac[2] = 0;
    phase = 0;
    for (unsigned n = 0; n < 6; ++n) set(n, value[n]);
    dry = dry_to;
    wet = 0;
    depth = depth_to; delay = delay_to; shimmer = shimmer_to; width = width_to;
}

void Ensemble::set(unsigned n, float v) {
    if (n >= 6) return;
    value[n] = v;
    switch (n) {
    case 0: {
        float x = v - 0.5f;
        float hz = v < 0.5f ? fma(x, 1.98f, 1.0f) : fma(fma(64.08f, x * x, 1.98f), x, 1.0f);
        step = inv * 128.0f * hz;
        break;
    }
    case 1: depth_to = rate * 0.001f * (24.0f * (v * v)); break;
    case 2: delay_to = fma(rate, 24.0f * (v * v), 1.0f) * 0.001f; break;
    case 3: shimmer_to = v * 0.1f; break;
    case 4: width_to = v * 1.5f; break;
    default: {
        float m2 = v * v;
        dry_to = 1.0f - m2;
        wet_to = fma(v, 0.3f, -(m2 * 0.15f));
        break;
    }
    }
}

void Ensemble::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        auto glide = [&](float& cur, float target, float& st) {
            st = (target - cur) * k;
            if (std::fabs(st) < 1e-6f) { st = 0; cur = target; }
        };
        glide(width, width_to, width_step);
        glide(dry, dry_to, dry_step);
        glide(wet, wet_to, wet_step);
    }
    const int size = last + 1;
    // a head's speed for the next 64 frames toward `want` frames back (held when more than 64 away)
    auto aim = [&](unsigned h, float want, float mod) {
        int d = read[h] - at;
        if (d < 0) d += size;
        float x = ((want - frac[h]) + mod) - float(d);
        inc[h] = x > 64.0f ? 0.0f : fma(x, 0.015625f, -1.0f);
    };
    for (unsigned i = 0; i < n; ++i) {
        dry += dry_step; wet += wet_step; width += width_step;
        if (--count == 0) {
            count = 64;
            float p = phase + step;
            const float g = k * 10.0f;
            if (p > 1.0f) p -= 2.0f;
            phase = p;
            shimmer = fma(shimmer_to - shimmer, g, shimmer);
            depth = fma(depth_to - depth, g, depth);
            delay = fma(delay_to - delay, g, delay);
            auto mod = [&](float q, float c, float kpi) {
                float s = float(std::sin(double(q * kpi))) + 1.0f;
                return fma(1.0f - std::fabs(q), q, fma(shimmer, s, c)) * depth;
            };
            aim(0, delay, mod(p, 0.45f, 15.707964f));
            float q2 = p > 0.36f ? p - 1.36f : p + 0.64f;
            aim(1, delay * 0.9f, mod(q2, 0.4f, 18.849556f));
            float q3 = p > -0.27f ? p - 0.73f : p + 1.27f;
            aim(2, delay * 1.1f, mod(q3, 0.35f, 21.99115f));
        }
        float tap[3];
        for (unsigned h = 0; h < 3; ++h) {
            const float a = line[std::size_t(read[h])], b = line[std::size_t(read[h]) + 1];
            if (h < 2) tap[h] = fma(b - a, frac[h], a);
            else { const float t = (b - a) * frac[h]; tap[h] = a + t; } // the third unfused, as the stock app's
            float f = frac[h] + inc[h];
            while (f < 0.0f) { f += 1.0f; if (--read[h] < 0) read[h] = last; }
            frac[h] = f;
        }
        const float d12 = tap[0] - tap[1];
        const float sum = (tap[2] + tap[0]) + tap[1];
        const float xl = l[i], xr = r[i];
        l[i] = fma(dry, xl, fma(width, d12, sum));
        r[i] = fma(dry, xr, fma(-width, d12, sum));
        if (--at < 0) { at = last; line[std::size_t(last) + 1] = line[0]; }
        line[std::size_t(at)] = fma(wet, xl + xr, fma(sum, 0.2f, 1e-8f));
    }
}

// Noise Gate (Air::H3M::NoiseGate, ctor 0x4108880, setParameter 0x4108900, prepare 0x4108b80, process 0x41081c0 in the
// stock app), its Denoise Filter off. Threshold -120 + 120 v dB opens the gate; while open (and for Hold, 1000 v ms
// after) the threshold is 6 dB lower. Open: the gain rises by 1 / (Attack's frames) a frame (Attack 0.01 x 100000^v
// ms; one frame or less: at once); closed: x exp(-1000 ln 10 / (Release x rate)) a frame (Release 3000^v ms: -20 dB a
// Release); never under Depth (-120 v dB) or over 1. Both sides x the gain.
void NoiseGate::prepare(float r) {
    rate = r;
    for (unsigned n = 0; n < 7; ++n) set(n, value[n]);
    thr = close;
    count = 0;
    gain = 1;
}

void NoiseGate::set(unsigned n, float v) {
    if (n >= 7) return;
    value[n] = v;
    switch (n) {
    case 0: {
        float db = fma(120.0f, v, -120.0f);
        open = expf_(db * 0.05f * 2.3025851f);
        close = expf_((db - 6.0f) * 0.05f * 2.3025851f);
        break;
    }
    case 1: {
        float f = expf_(v * 11.512925f) * 0.01f * rate;
        attack = f >= 999.99994f ? 999.99994f / f : 1.0f;
        break;
    }
    case 2: hold = int(double(std::floor(rate * 0.001f * fma(1000.0f, v, 0.0f))) + 0.5); break;
    case 3: {
        float f = expf_(v * 8.0063677f) * rate;
        release = f * 0.001f > 0.0f ? expf_(-2302.585f / f) : 0.0f;
        break;
    }
    case 4: floor = expf_(fma(-120.0f, v, 0.0f) * 0x1.d791c6p-4f); break;
    default: break;
    }
}

void NoiseGate::process(float* l, float* r, unsigned n) {
    for (unsigned i = 0; i < n; ++i) {
        const float level = (std::fabs(r[i]) + std::fabs(l[i])) * 0.5f;
        int w = thr < level ? hold : count;
        if (w < 0) { gain *= release; thr = open; }
        else { gain += attack; thr = close; }
        count = w - 1;
        if (floor > gain) gain = floor;
        if (gain > 1.0f) gain = 1.0f;
        l[i] = gain * l[i];
        r[i] = r[i] * gain;
    }
}

// Soft Clipper (Air::H3M::SoftClipper, ctor 0x4126c90, setParameter 0x4127f20, prepare 0x4128150, process 0x41279e0,
// its curve 0x41274d0 in the stock app). Drive 1 x 10000^v % (x 0.01), Curve tanh(2 |x|) / |x|, sin(pi x / 2) / x or
// (2 - |x|) |x| / x within +-1 (1 / |x| past it) with the knee 0.5, 2 / pi or 1 (1 / knee at 0), Post Level v^2, Mix
// (wet 2 v up to 0.5, dry 1 - 2 (v - 0.5) above), Out Level 4 v^2. Out = Post x Mix x limiter x (x Drive through the
// curve, x knee x max(1, Drive / knee) / Drive) + dry, x Out Level. The limiter at a peak over 1: 1 / peak at once,
// back up by w(1.25 / rate) a frame (w the one-pole coefficient); True Peak adds the peak 0.00104976 past the larger
// of the last two steps. Release Mode (off in Knob FX) lets each side's curve gain rise by w(250 / (Release ms x
// rate)) a frame, Release 0.1 + 99.9 v^2 ms. Stereo Link (off in Knob FX) takes the smaller gain on both sides.
// Gains glide by 32 / rate of the way a frame (steps set a call, 1e-6 snap).
namespace {
constexpr float clip_eps = 1e-6f;
float clip_gain(float x, int curve, float knee) {
    if (x == 0.0f) return 1.0f / knee;
    if (curve == 0) { float a = std::fabs(x); return float(std::tanh(double(a + a))) / a; }
    if (x > 1.0f) return 1.0f / x;
    if (x < -1.0f) return -1.0f / x;
    if (curve == 1) return float(std::sin(double(x * 0x1.921fb6p+0f))) / x;
    return (x > 0.0f ? (2.0f - x) * x : (x + 2.0f) * x) / x;
}
} // namespace

void SoftClipper::prepare(float rate) {
    inv = 1.0f / rate;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    for (unsigned n = 0; n < 10; ++n) set(n, value[n]);
    post = post_to; wet = wet_to; dry = dry_to; drive = drive_to; out = out_to;
    gain[0] = gain[1] = 1.0f;
    limit = 1.0f;
    last[0] = last[1] = before[0] = before[1] = 0.0f;
    attack = one_pole(1.25f * inv);
}

void SoftClipper::set(unsigned n, float v) {
    if (n >= 10) return;
    value[n] = v;
    switch (n) {
    case 0: drive_to = expf_(v * 0x1.26bb1cp+3f) * 0x1.47ae14p-7f; break;
    case 1:
        curve = choice(v, 2);
        knee = curve == 0 ? 0.5f : curve == 1 ? 0x1.45f306p-1f : 1.0f;
        break;
    case 2: post_to = v * v; break;
    case 3:
        if (v > 0.5f) { wet_to = 1.0f; dry_to = fma(0.5f - v, 2.0f, 1.0f); }
        else { wet_to = v + v; dry_to = 1.0f; }
        break;
    case 4: out_to = v * v * 4.0f; break;
    case 6: link = v > 0.5f; break;
    case 7: release_mode = v > 0.5f; break;
    case 8: release = one_pole(0x1.f3fffep+7f / fma(99.9f, v * v, 0.1f) * inv); break;
    case 9: true_peak = v > 0.5f; break;
    default: break; // 5: ADAA, not made
    }
}

void SoftClipper::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        auto step = [&](float to, float& now) {
            float s = (to - now) * k;
            if (!(std::fabs(s) >= clip_eps)) { s = 0; now = to; }
            return s;
        };
        wet_step = step(wet_to, wet);
        dry_step = step(dry_to, dry);
        drive_step = step(drive_to, drive);
        out_step = step(out_to, out);
        post_step = step(post_to, post);
    }
    for (unsigned i = 0; i < n; ++i) {
        post += post_step;
        out += out_step;
        drive += drive_step;
        wet += wet_step;
        dry += dry_step;
        const float ratio = drive > knee ? drive / knee : 1.0f;
        const float x0 = l[i], x1 = r[i];
        float g0 = clip_gain(drive * x0, curve, knee), g1 = clip_gain(drive * x1, curve, knee);
        if (release_mode) {
            if (!(gain[0] > g0)) g0 = fma(release, g0 - gain[0], gain[0]);
            if (!(gain[1] > g1)) g1 = fma(release, g1 - gain[1], gain[1]);
        }
        gain[0] = g0; gain[1] = g1;
        if (link) gain[0] = gain[1] = g0 = g1 = std::fmin(g0, g1);
        const float scale = knee * ratio;
        const float y0 = x0 * scale * g0, y1 = x1 * scale * g1;
        float p0 = std::fabs(y0), p1 = std::fabs(y1);
        if (true_peak) {
            float d0 = std::fabs(y0 - before[0]) >= std::fabs(y0 - last[0]) ? y0 - before[0] : y0 - last[0];
            float d1 = std::fabs(y1 - before[1]) >= std::fabs(y1 - last[1]) ? y1 - before[1] : y1 - last[1];
            p0 = std::fmax(p0, std::fabs(fma(0x1.133034p-10f, d0, y0)));
            p1 = std::fmax(p1, std::fabs(fma(0x1.133034p-10f, d1, y1)));
        }
        const float peak = std::fmax(p1, p0);
        before[0] = last[0]; before[1] = last[1];
        last[0] = y0; last[1] = y1;
        float g = limit;
        if (peak > 1.0f) {
            float to = 1.0f / peak;
            g = to >= g ? fma(1.0f - g, attack, g) : to;
        }
        limit = fma(1.0f - g, attack, g);
        const float w = post * wet * limit;
        l[i] = out * fma(y0, w, x0 * dry);
        r[i] = out * fma(y1, w, x1 * dry);
    }
}

// BP Filter (Air::H3M::SaturationFilter, ctor 0x4126040, setParameter 0x41263a0, prepare 0x41265d0, process 0x41256a0
// in the stock app; its filter 0x4237460 with set rate 0x42371f0, cutoff 0x4236030, resonance 0x4236150, per call
// 0x4236700 and 0x42361c0, a frame 0x4236420), as Knob FX sets it. Cutoff 55 x (20000 / 55)^v Hz: g = 1.95 f / rate
// (4e-6 under 2.05e-6, 0.99 above 0.5077), followed at 0.05 a frame; Resonance r = 0.8 v: q = (2 - r) r. Each frame
// h = g (3.1416 - 1.16 g^2) / 2, the input x 0.0625 (1 + q) less 0.85 x 1.1 q x the fed-back fourth stage (DC
// trapped at 20 Hz) x ((1 - g)^4 4.5 + (1 - (1 - g)^4)(1.8 - 1.2 g)), soft-clipped ((|u + 0.5| + 0.2 - |u - 0.7|) / 2,
// y (1 + (0.3 - y) y)), through four stages s += h (in - s) as the stock part writes them; out 4.15 x (4 x (2 s2 - 4
// s3 + 2 s4) + a 600 Hz high pass of a bias term gliding from 0 to -0.2 by 1e-4 a frame through c (12 - c^2) 0.015,
// c = |b + 1| - |b - 1|). Each side on its own. Distortion Gain, Output Gain and the other types are not made.
namespace {
// the stock filter's one-pole pair for hz: (k + 1) / 2 or (1 - k) / 2 and k = (cos - sin) / (cos + sin) of pi f / 2
void sat_pair(float x, bool high, float& a, float& b) {
    const double d = double(x);
    if (d < 0.0002) { a = high ? 0x1.4958p-12f : 0x1.ffd6d4p-1f; b = 0x1.ffadaap-1f; }
    else if (d > 0.999) { a = high ? 0x1.ff327p-1f : 0x1.9b1ep-10f; b = -0x1.fe64e2p-1f; }
    else {
        const float v = x * 0x1.921fb6p+0f;
        const float sn = float(std::sin(double(v))), cs = float(std::cos(double(v)));
        b = (cs - sn) / (cs + sn);
        a = high ? (1.0f - b) * 0.5f : (b + 1.0f) * 0.5f;
    }
}
} // namespace

void SaturationFilter::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    for (unsigned n = 0; n < 7; ++n) set(n, value[n]);
    {   // 20 Hz: the fed-back stage's DC trap (0x42370b0)
        const float x = inv * 20.0f;
        if (double(x) < 0.0002) { a4 = 0x1.ffd6d4p-1f; a8 = 0x1.ffadaap-1f; }
        else {
            const float v = x * 0x1.921fb6p+0f;
            const float sn = float(std::sin(double(v))), cs = float(std::cos(double(v)));
            a8 = (cs - sn) / (cs + sn);
            a4 = (a8 + 1.0f) * 0.5f;
        }
    }
    for (auto& c : ch) c = Channel {};
    state = 4;
    fade = 1.0f;
    fade_step = 0;
    started = false;
}

void SaturationFilter::set(unsigned n, float v) {
    if (n >= 7) return;
    value[n] = v;
    if (n == 4) {
        const float f = inv * (expf_(v * 0x1.795a98p+2f) * 55.0f);
        const float x = float(std::cbrt(double((f * f) * f)));
        g_to = x < 0x1.135184p-19f ? 0x1.0c6f7ap-18f : x <= 0x1.03f03ep-1f ? x * 0x1.f33334p+0f : 0x1.fae148p-1f;
    } else if (n == 5) {
        const float r = std::fmax(std::fmin(v, 1.0f), 0.0f) * 0x1.99999ap-1f;
        q = (2.0f - r) * r;
        q11 = q * 0x1.19999ap+0f;
    } else if (n == 6) {
        gain = v;
    }
}

float SaturationFilter::tick(Channel& c, float x) const {
    float b = c.bias, b2 = c.bias2;
    if (c.gliding) {
        b = fma(-0x1.99999ap-3f - b, 0x1.a36e2ep-14f, b);
        b2 = fma(0.0f - b2, 0x1.a36e2ep-14f, b2);
        c.bias = b; c.bias2 = b2;
        if (std::fabs(b - -0x1.99999ap-3f) < 0x1.4f8b58p-17f && std::fabs(b2 - 0.0f) < 0x1.4f8b58p-17f) {
            b = -0x1.99999ap-3f; b2 = 0.0f; c.bias = b; c.bias2 = b2; c.gliding = false;
        }
    }
    const float g = fma(g_to, 0x1.99999ap-5f, c.cut * 0x1.e66666p-1f);
    const float one = 1.0f - g;
    const float k27 = fma(g, -0x1.333334p+0f, 0x1.ccccccp+0f);
    const float g2 = g * g;
    float p = one * one;
    const float a26 = one * 4.5f;
    const float c19 = fma(-g2, 0x1.28f5c2p+0f, 0x1.921ff2p+1f);
    p = p * p;
    c.cut = g;
    const float k9 = q11 * c.fb;
    const float h2 = g * c19;
    float s1 = (1.0f - p) * k27;
    s1 = fma(a26, p, s1);
    const float h = h2 * 0.5f;
    const float m = 1.0f - h2;
    s1 = s1 * 0x1.b33334p-1f;
    const float fbk = c.fb * a8;
    s1 = s1 * k9;
    const float u = fma(c2c, x, -s1);
    float hp = c.hp1 * c0;
    const float y = ((std::fabs(u + 0.5f) + 0x1.99999ap-3f) - std::fabs(u - 0x1.666666p-1f)) * 0.5f;
    const float sat = fma(0x1.333334p-2f - y, y, 1.0f) * y;
    const float t1 = fma(h, sat, c.s[0]);
    const float t2 = fma(h, t1, c.s[1]);
    float o = t1 * 0.0f;                     // the taps of type 5: 0, 0, 2, -4, 2
    const float n0 = fma(h, sat, m * t1);
    o = fma(0.0f, sat, o);
    const float t3 = fma(h, t2, c.s[2]);
    const float n1 = fma(h, t1, m * t2);
    o = fma(2.0f, t2, o);
    const float t4 = fma(h, t3, c.s[3]);
    o = fma(-4.0f, t3, o);
    const float n2 = fma(h, t2, m * t3);
    const float n3 = fma(h, t3, m * t4);
    const float d27 = t4 - c.fb_prev;
    o = fma(2.0f, t4, o);
    c.s[0] = n0; c.s[1] = n1; c.s[2] = n2; c.s[3] = n3;
    c.fb_prev = t4;
    const float v26 = o + c.mix_prev;
    hp = fma(v26, bc, hp);
    c.fb = fma(d27, a4, fbk);
    c.hp1 = hp;
    c.mix_prev = o;
    const float b22 = fma(hp, c34, b2);
    float s1b = std::fabs(hp * c48);
    const float d8m = c.d8 * d0;
    c.count += c5c;
    const float v = b + b22;
    const float k = std::fabs(v + 1.0f) - std::fabs(v - 1.0f);
    s1b = fma(fma(-k, k, 12.0f), k * 0x1.eb851ep-7f, s1b);
    const float dd = s1b - c.d4;
    c.d4 = s1b;
    const float hp2 = fma(dd, cc, d8m);
    const float out = fma(c30, o, hp2);
    c.d8 = hp2;
    if (c.count >= 0.5f) { c.held = out; c.count -= 1.0f; }
    return fma(c40, out, c.held * c44) * 0x1.09999ap+2f;
}

void SaturationFilter::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        if (state == 4) { state = 5; fade = 0; fade_step = 0x1.0aaaacp+5f / rate; }
        for (auto& c : ch) {
            if (!started) { // the stock filter's first call: Saturation Type 5's bias, its 600 Hz and 1400 Hz pairs
                if (std::fabs(c.bias) > 1.0f) { c.bias = -0x1.99999ap-3f; c.bias2 = 0; }
                sat_pair(inv * 600.0f, false, cc, d0);
                sat_pair(inv * 1400.0f, true, bc, c0);
                c.gliding = true;
            }
            for (float* st : {&c.s[0], &c.s[1], &c.s[2], &c.s[3], &c.fb_prev, &c.fb, &c.hp1, &c.d8})
                if (std::fabs(*st) < 0x1.2725dep-60f) *st = 0;
        }
        started = true;
        const float d = value[3] < 0 ? 0 : value[3] > 1 ? 1 : value[3];
        c2c = ((q + 1.0f) * (d + 1.0f)) * 0.0625f;
        c30 = fma(-d, 2.5f, 4.0f);
        c34 = d * d * 100.0f;
        c40 = 1; c44 = 0; c48 = 0; c5c = 0;
    }
    for (unsigned i = 0; i < n; ++i) {
        fade += fade_step;
        if (fade > 1.0f && state == 5) { state = 0; fade = 1.0f; fade_step = 0; }
        const float w = fade * gain;
        l[i] = w * tick(ch[0], l[i]);
        r[i] = w * tick(ch[1], r[i]);
    }
}

// Delay (Air::H3M::FinalDelay, ctor 0x40eaf00, setParameter 0x40eb260, prepare 0x40eb6e0, process 0x40e9fb0, tempo
// change 0x40eada0, its peaking filter 0x4242c70 and 0x4243be0 in the stock app). Times in samples of the interleaved
// line (two a frame): Sync's note values are a list of 20 from 1/32 to 8/4 (`notes`, in eighths), else 1 + 3999 v^2
// as rate / 2000 a unit (2 s at most); the line holds 4 s. L/R Ratio away from 0.5 shortens one side to 0.5 .. 1 of the
// time and feeds both sides from the longer; at 0.5 the heads read across (L from R, R from L one frame later).
namespace {
constexpr float notes[20] {0.25f, 0x1.555556p-2f, 0.375f, 0.5f, 0x1.555556p-1f, 0.75f, 1.0f, 0x1.555556p+0f, 1.5f, 2.0f,
                           0x1.555556p+1f, 3.0f, 4.0f, 5.0f, 6.0f, 7.0f, 8.0f, 10.0f, 12.0f, 16.0f};
int twice(float t) { return 2 * int(t); }
} // namespace

void FinalDelay::reserve(float r) { line.reserve(std::size_t(2 * int(r * 4.0f))); }

void FinalDelay::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    {
        const double per_frame = bpm * 0x1.1111111111111p-6 / double(rate);
        frames_per_beat = per_frame == 0 ? 0 : 1.0 / per_frame;
    }
    hp[0] = hp[1] = lp[0] = lp[1] = 0;
    len = twice(r * 4.0f);
    line.assign(std::size_t(len), 0.0f);
    at = 0;
    for (unsigned n = 0; n < 10; ++n) set(n, value[n]);
    time_new[0] = time[0] = time_to[0];
    time_new[1] = time[1] = time_to[1];
    wet = wet_to;
    dry = dry_to;
    seen = 0;
    fb = fb_value * fb_scale;
    width = width_to;
    changes = 0;
    pos = fade = 0;
    for (unsigned n = 0; n < 10; ++n) set(n, value[n]);
    pos = 0;
    level = 0;
    time[0] = time_new[0];
    time[1] = time_new[1];
    attack = 1.0f - expf_(inv * -0x1.f3fffep+10f);
    release = 1.0f - expf_(inv * -10.0f);
    design(true);
}

// Frames a beat as the stock app's H3 settings keep it (beats a frame, bpm / 60 / rate, inverted).
void FinalDelay::tempo(double b) {
    bpm = b;
    const double per_frame = bpm * 0x1.1111111111111p-6 / double(rate);
    frames_per_beat = per_frame == 0 ? 0 : 1.0 / per_frame;
    if (sync) times(); // the stock app's tempo change: the times again, the side gains as they were
}

// The heads' times (0x40eafc0), a change counted for the process to crossfade to.
void FinalDelay::times() {
    float t;
    int w;
    if (sync) {
        t = float(frames_per_beat) * 0.5f * notes[choice(value[0], 19)];
        w = twice(t);
        if (len != 0) while (len < w) { t *= 0.5f; w = twice(t); }
    } else {
        t = rate * 0.0005f * fma(3999.0f, value[0] * value[0], 1.0f);
        w = twice(t);
    }
    const float ratio = value[2];
    int a, b;
    if (ratio < 0.495f) { b = w - 1; a = twice(t * fma(ratio, 0x1.0295fap+0f, 0.5f)); }
    else if (ratio <= 0.505f) { b = w - 1; a = w; }
    else { b = twice(t * fma(-(ratio - 1.0f), 0x1.0295fap+0f, 0.5f)) - 1; a = w; }
    time_to[0] = ratio_on ? a : b;
    time_to[1] = b;
    ++changes;
}

// The sides' gains at a ratio: the shorter side's echoes lowered by its share of Width x (1 - Feedback).
void FinalDelay::gains() {
    if (!ratio_on) { side_gain[0] = side_gain[1] = 1.0f; return; }
    const float q = float(time_to[0]) / float(time_to[1]), s = (1.0f - fb_value) * value[8];
    if (q < 1.0f) { side_gain[0] = 1.0f; side_gain[1] = fma(-(1.0f / q - 1.0f), s, 1.0f); }
    else { side_gain[1] = 1.0f; side_gain[0] = fma(-(q - 1.0f), s, 1.0f); }
}

// The peaking filter at peak_hz, Q 0.8 and gain sqrt(peak_a) (RBJ's), gliding at w(10 / rate) a frame.
void FinalDelay::design(bool reset) {
    const float a = std::sqrt(peak_a), i = 1.0f / rate;
    const float x = peak_hz * i * 6.2831855f;
    const float sn = float(std::sin(double(x))), cs = float(std::cos(double(x)));
    bq_k = one_pole(i * 10.0f);
    const float alpha = sn * 0.5f / 0.8f, d = alpha / a;
    const float e = 1.0f / (d + 1.0f), c = cs * e;
    bq_to[0] = fma(a, alpha, 1.0f) * e;
    bq_to[1] = -2.0f * c;
    bq_to[2] = fma(-a, alpha, 1.0f) * e;
    bq_to[3] = c * -2.0f;
    bq_to[4] = (1.0f - d) * e;
    if (reset) {
        for (float& v : z) v = 0;
        for (unsigned n = 0; n < 5; ++n) bq[n] = bq_to[n];
    }
}

void FinalDelay::set(unsigned n, float v) {
    if (n >= 10) return;
    value[n] = v;
    switch (n) {
    case 0: times(); gains(); break;
    case 1: sync = v > 0.5f; set(0, value[0]); break;
    case 2: ratio_on = std::fabs(v - 0.5f) > 0.01f; set(0, value[0]); break;
    case 3: fb_value = v; gains(); break;
    case 4: lp_c = one_pole(expf_(v * 2.9957323f) * 1000.0f * inv); break;
    case 5:
        peak_a = fma(v * v, 3.0f, 1.0f);
        design(false);
        fb_scale = std::sqrt(1.0f / peak_a);
        fb_scale *= std::sqrt(fb_scale);
        break;
    case 6: peak_hz = expf_(v * 4.6051702f) * 100.0f; design(false); break;
    case 7: hp_c = one_pole(expf_(v * 3.9120231f) * 20.0f * inv); break;
    case 8: width_to = (1.0f - v) * 0.5f; gains(); break;
    default:
        if (v <= 0.5f) { wet_to = (v + v) * (v + v); dry_to = 1.0f; }
        else { const float d = fma(0.5f - v, 2.0f, 1.0f); wet_to = 1.0f; dry_to = d * d; }
        break;
    }
}

void FinalDelay::process(float* l, float* r, unsigned n, bool start, bool end) {
    auto step = [&](float to, float& now) {
        float s = (to - now) * k;
        if (std::fabs(s) < 1e-6f) { s = 0; now = to; }
        return s;
    };
    if (start) {
        changing = changes != seen || pos != 0;
        width_step = step(width_to, width);
        dry_step = step(dry_to, dry);
        wet_step = step(wet_to, wet);
        fb_step = step(fb_value * fb_scale, fb);
        fade_step = step(1.0f, fade);
        ratio_now = ratio_on;
        pos_step = k;
        if (changing) {
            if (fma(64.0f, k, pos) > 1.0f) pos_step = (1.0f - pos) / 64.0f;
            if (pos == 0) { time_new[0] = time_to[0]; time_new[1] = time_to[1]; seen = changes; }
        }
    }
    const int cross = ratio_now ? 0 : 1; // at a ratio of 0.5 the right head reads a sample on: the left side
    auto back = [&](int d) { int i = at - d; return i < 0 ? i + len : i; };
    for (unsigned f = 0; f < n; ++f) {
        float yl, yr;
        const float x0 = l[f], x1 = r[f];
        if (changing) {
            pos += pos_step;
            const float ol = line[std::size_t(back(time[0]))], orr = line[std::size_t(back(time[1] - cross))];
            const float nl = line[std::size_t(back(time_new[0]))], nr = line[std::size_t(back(time_new[1] - cross))];
            lp[0] = fma(lp_c, fma(pos, nl - ol, ol) - lp[0], lp[0]);
            lp[1] = fma(lp_c, (orr - lp[1]) + (nr - orr) * pos, lp[1]);
        } else {
            const float ol = line[std::size_t(back(time[0]))], orr = line[std::size_t(back(time[1] - cross))];
            lp[0] = fma(lp_c, ol - lp[0], lp[0]);
            lp[1] = fma(lp_c, orr - lp[1], lp[1]);
        }
        {   // the peaking filter (0x4243be0): its coefficients glide a step, then direct form II on each side
            for (unsigned c = 0; c < 5; ++c) bq[c] = fma(bq_to[c] - bq[c], bq_k, bq[c]);
            const float wl = lp[0] - fma(z[0], bq[3], z[1] * bq[4]);
            yl = fma(wl, bq[0], fma(z[0], bq[1], bq[2] * z[1]));
            const float wr = lp[1] - fma(bq[3], z[2], z[3] * bq[4]);
            yr = fma(wr, bq[0], fma(z[2], bq[1], z[3] * bq[2]));
            z[1] = z[0]; z[0] = wl; z[3] = z[2]; z[2] = wr;
        }
        const float lvl = std::fmax(std::fabs(yl) + 0.01f, std::fabs(yr));
        level = lvl > level ? fma(attack, lvl - level, level) : fma(release, 0.69f - level, level);
        if (level > 0.7f) { const float g = 0.7f / level; yl *= g; yr *= g; }
        fade += fade_step;
        float wl, wr;
        if (ratio_now) { // both sides fed from the longer head
            const float a = time[1] >= time[0] ? yr : yl;
            const float b = time_new[0] <= time_new[1] ? yr : yl;
            const float sel = changing ? fma(pos, b - a, a) : a;
            wl = fma(fb, sel, x0);
            wr = fma(fb, sel, x1);
        } else {
            wl = fma(fb, yl, x0);
            wr = fma(fb, yr, x1);
        }
        line[std::size_t(at)] = fma(fade, wl, 1e-8f);
        line[std::size_t(at) + 1] = fma(fade, wr, 1e-8f);
        at += 2;
        if (at == len) at = 0;
        width += width_step;
        fb += fb_step;
        wet += wet_step;
        dry += dry_step;
        const float d = yl - yr;
        const float sl = fma(-width, d, yl), sr = fma(width, d, yr);
        hp[0] = fma(hp_c, sl - hp[0], hp[0]);
        hp[1] = fma(hp_c, sr - hp[1], hp[1]);
        const float hl = sl - hp[0], hr = sr - hp[1];
        if (ratio_now) {
            l[f] = fma(dry, x0, hl * side_gain[0] * wet);
            r[f] = fma(dry, x1, side_gain[1] * wet * hr);
        } else {
            l[f] = fma(dry, x0, wet * hl);
            r[f] = fma(dry, x1, hr * wet);
        }
    }
    if (end && changing && pos > 0x1.fae148p-1f) { time[0] = time_new[0]; time[1] = time_new[1]; pos = 0; }
}

// Spring Reverb (Air::H3M::SpringReverb, ctor 0x41304e0, setParameter 0x4130710, prepare 0x4130a00, process 0x412f9e0
// in the stock app). Lines: one of 0.65 s (the input, the pre-delay and four nested all-passes at 0.29 s and on, their
// lengths 0.275 x 0.72^n of the 0.2 s lines), four of 0.2 s read at 1, 0.72, 0.72^2, 0.72^3 of their length (the
// last two through one-poles at 2500 Hz) and at 0.05 x 0.72^3 for the sides. The spring's impulse response
// (stock_spring_ir.inc, from the stock binary) runs on every third frame (sixth above 64 kHz) between two 11 kHz low
// passes of two all-pass sections each (0.1489, 0.6017 and their 2.2978, 3.2034 terms).
namespace {
#include "melodee/engine/stock_spring_ir.inc"
int wrap(int x, int size) { return x >= size ? x - size : x; }
} // namespace

void SpringReverb::Section::start(float cycles) {
    for (double& v : s) v = 0;
    s[7] = -0x1.777a5d003b333p-26; s[8] = -0x1.af62fbb18bb1ep-25; s[9] = -0x1.30f27bb2fec68p-3;
    s[10] = -0x1.2cb3983a1aee2p-24; s[11] = -0x1.341205bc01a3ap-1; s[12] = double(-1e-10f);
    const double d = double(cycles);
    if (d < 0x1.a36e2eb1c432dp-12 || d > 0x1.ff7ced916872bp-1) return; // not reached at 44.1 to 192 kHz
    const double x = d * double(0x1.921fb6p+0f);
    const double sn = std::sin(x), cs = std::cos(x);
    const double a = (cs - sn) / (cs + sn), a2 = a * a;
    const double n1 = 1.0 / std::fma(a2, 0x1.30f27bb2fec57p-3, 1.0), n2 = 1.0 / std::fma(a2, 0x1.341205bc01a37p-1, 1.0);
    s[7] = a;
    s[8] = a * 0x1.261e4f765fd8bp+1 * n1;
    s[9] = -(n1 * (a2 + 0x1.30f27bb2fec57p-3));
    s[10] = a * 0x1.9a0902de00d1cp+1 * n2;
    s[11] = -(n2 * (a2 + 0x1.341205bc01a37p-1));
}

double SpringReverb::Section::tick(double in) {
    const double x = std::fma(in, 0.5, s[12]);
    double t1 = std::fma(s[4] - s[0], s[10], s[1]);
    t1 = std::fma(s[5] - x, s[11], t1);
    double t0 = std::fma(s[2] - s[0], s[8], s[1]);
    t0 = std::fma(s[3] - x, s[9], t0);
    const double u = std::fma(s[7], s[6] - t1, s[4]);
    s[5] = s[4]; s[4] = t1; s[3] = s[2]; s[2] = t0; s[1] = s[0]; s[0] = x; s[6] = u;
    return t0 + u;
}

void SpringReverb::reserve(float r) {
    a.reserve(std::size_t(int(r * 0.65f) + 1));
    for (auto& v : b) v.reserve(std::size_t(int(r * 0.2f) + 1));
    hist.reserve(1000);
}

void SpringReverb::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    a_size = int(r * 0.65f) + 1;
    a_at = 0;
    a.assign(std::size_t(a_size), 0.0f);
    b_size = int(r * 0.2f) + 1;
    b_at = 0;
    for (auto& v : b) v.assign(std::size_t(b_size), 0.0f);
    lp = 0;
    for (float& t : tap) t = 0;
    tap_c = one_pole(inv * 2500.0f);
    post.start(inv * 11000.0f);
    aa.start(inv * 11000.0f);
    fir_out = 0;
    hist.assign(1000, 0.0f);
    dec = 1;
    hist_at = 1;
    dec_n = 3;
    for (float x = r; x > 64000.0f;) { const float was = x; dec_n += dec_n; x *= 0.5f; if (!(was > 128000.0f)) break; }
    if (r > 46000.0f) { ir = spring_ir_48k; taps = 266; } else { ir = spring_ir_44k; taps = 244; }
    for (unsigned n = 0; n < 6; ++n) set(n, value[n]);
    lc = lc_to; lc_gain = lc_gain_to;
    wet = wet_to; dry = dry_to; width = width_to; rt = rt_to; diff_a = diff_a_to; diff_b = diff_b_to;
    pending = false;
    duck = 0;
    b_len = float(b_size - 1);
    predelay = int(rate * 0.001f * (250.0f * (value[0] * value[0])));
}

void SpringReverb::set(unsigned n, float v) {
    if (n >= 6) return;
    const float was = value[n];
    value[n] = v;
    switch (n) {
    case 0: // a new pre-delay: the reverb fades out, takes it, and comes back after 0.1 s
        if (std::fabs(v - was) > 0.001f) { pending = true; duck = int(rate * 0.1f); }
        break;
    case 1: rt_to = fma(v, 0.4f, 0.5f); set(3, value[3]); break;
    case 2:
        lc_to = one_pole(fma(v * v, 1000.0f, 100.0f) * inv);
        lc_gain_to = fma((1.0f - v) * (1.0f - v), 4.0f, -1.0f);
        break;
    case 3: {
        diff_a_to = v * 0.5f;
        const float c = fma(value[1], 0.15f, 0.25f);
        diff_b_to = v * c + c;
        break;
    }
    case 4: width_to = (1.0f - v) * 0.5f; set(5, value[5]); break;
    default: {
        dry_to = 1.0f - v * v;
        wet_to = fma(-value[4], 0.07f, 0.4f) * (v <= 0.5f ? v * v : v * 0.5f);
        break;
    }
    }
}

void SpringReverb::process(float* l, float* r, unsigned n, bool start) {
    auto step = [&](float to, float& now) {
        float s = (to - now) * k;
        if (std::fabs(s) < 1e-6f) { s = 0; now = to; }
        return s;
    };
    if (start) {
        if (pending && wet < 1e-4f) { // faded out: the new pre-delay
            pending = false;
            b_len = float(b_size - 1);
            predelay = int(rate * 0.001f * (250.0f * (value[0] * value[0])));
        }
        if (duck > 0) duck -= 64;
        off_38 = int(rate * 0.038f);
        off_ap = int(rate * 0.29f);
        float t = b_len * 0.275f;
        off[0] = int(t);
        for (unsigned i = 1; i < 4; ++i) { t *= 0.72f; off[i] = int(t); }
        diff_a_step = step(diff_a_to, diff_a);
        diff_b_step = step(diff_b_to, diff_b);
        rt_step = step(rt_to, rt);
        lc_step = step(lc_to, lc);
        lc_gain_step = step(lc_gain_to, lc_gain);
        float u = b_len;
        off_b[0] = int(u);
        u *= 0.72f; off_b[1] = int(u);
        u *= 0.72f; off_b[2] = int(u);
        u *= 0.72f; off_b[3] = int(u);
        off_b[4] = int(u * 0.05f);
        width_step = step(width_to, width);
        dry_step = step(dry_to, dry);
        wet_step = step(pending || duck > 0 ? 0.0f : wet_to, wet);
    }
    for (unsigned f = 0; f < n; ++f) {
        const float x0 = l[f], x1 = r[f];
        const int w = a_at;
        a[std::size_t(w)] = (x0 + x1) + 1e-8f;
        a_at = w == 0 ? a_size - 1 : w - 1;
        const int pd = wrap(w + predelay, a_size);
        const double in = double(fma(a[std::size_t(wrap(pd + off_38, a_size))], 0.5f, a[std::size_t(pd)]));
        const double low = aa.tick(in);
        if (--dec == 0) { // the spring's response, at a third of the rate (as summed in the stock app's four lanes)
            dec = dec_n;
            hist_at = hist_at == 0 ? 999 : hist_at - 1;
            hist[std::size_t(hist_at)] = float(low);
            const int first = std::min(1000 - hist_at, taps);
            auto sum = [&](const float* t, const float* h, int count, float acc, bool table_first) {
                int j = 0;
                if (count > 3) {
                    float lane[4] {};
                    for (; j + 4 <= count; j += 4)
                        for (int q = 0; q < 4; ++q) lane[q] = fma(t[j + q], h[j + q], lane[q]);
                    acc = table_first ? (lane[0] + lane[1]) + (lane[2] + lane[3]) : acc + ((lane[0] + lane[1]) + (lane[2] + lane[3]));
                }
                for (; j < count; ++j) acc = table_first ? fma(t[j], h[j], acc) : fma(h[j], t[j], acc);
                return acc;
            };
            float acc = sum(ir, &hist[std::size_t(hist_at)], first, 0.0f, true);
            if (first < taps) acc = sum(ir + first, hist.data(), taps - first, acc, false);
            fir_out = acc;
        }
        float x = float(post.tick(double(fir_out)));
        {   // the low shelf: Low Cut's one-pole, its part taken out (above) or added (below 0.5)
            const float c = lc, g = lc_gain;
            lc += lc_step;
            lc_gain += lc_gain_step;
            const float d = x - lp;
            const float y = 1e-8f + x;
            lp = fma(c, d, lp);
            x = fma(g, lp, y);
        }
        int p[5];
        p[0] = wrap(w + off_ap, a_size);
        for (unsigned i = 0; i < 4; ++i) p[i + 1] = wrap(p[i] + off[i], a_size);
        float v = x;
        for (unsigned i = 0; i < 4; ++i) { // nested all-passes: each writes where the one before read
            const float c = i < 2 ? diff_a : diff_b;
            const float next = fma(-c, v, a[std::size_t(p[i + 1])]);
            a[std::size_t(p[i])] = fma(c, next, v);
            v = next;
        }
        rt += rt_step;
        diff_a += diff_a_step;
        diff_b += diff_b_step;
        b_at = b_at == 0 ? b_size - 1 : b_at - 1;
        const float y = fma(rt, ((tap[0] + tap[1]) + tap[2]) + tap[3], v);
        for (unsigned i = 0; i < 4; ++i) b[i][std::size_t(b_at)] = fma(y, 0.5f, -(rt * tap[i]));
        auto at = [&](unsigned i, int d) { return b[i][std::size_t(wrap(b_at + d, b_size))]; };
        tap[0] = at(0, off_b[0]);
        const float side0 = at(0, off_b[4]);
        tap[1] = at(1, off_b[1]);
        const float side1 = at(1, off_b[4]);
        tap[2] = fma(tap_c, at(2, off_b[2]) - tap[2], tap[2]);
        tap[3] = fma(tap_c, at(3, off_b[3]) - tap[3], tap[3]);
        width += width_step;
        wet += wet_step;
        dry += dry_step;
        const float d = side1 - side0;
        const float sl = fma(width, d, x + side0), sr = fma(-width, d, x + side1);
        l[f] = fma(dry, x0, wet * sl);
        r[f] = fma(dry, x1, sr * wet);
    }
}

// Diff Delay (Air::H3M::DiffusorDelayMKII, ctor 0x40d02c0, setParameter 0x40d0550, its times 0x40d0370, prepare
// 0x40d0850, process 0x40cfc20, tempo change 0x40d04c0 in the stock app). Sync's 17 note lengths are frames a beat over
// a list (0x669a740: 16 .. 0.25, plain note values but for the binary's rounding of 4/3, 2/3 and 1/3); free Delay 1 +
// 999 v^2 ms; the time halved while 1.5 x it passes the line; Diffusion d spreads the heads by rate x d^2 x 0.04 and
// sets the all-passes' lengths at 0.4 x d^2 x the shorter head x 0.3747, 0.2823, 0.7309, 1.
namespace {
constexpr float diff_notes[17] {16.0f, 8.0f, 6.0f, 0x1.555556p+2f, 4.0f, 3.0f, 0x1.555556p+1f, 2.0f, 1.5f, 0x1.5555p+0f, 1.0f,
                                0.75f, 0x1.5556p-1f, 0.5f, 0.375f, 0x1.55553ep-2f, 0.25f};
} // namespace

void DiffusorDelay::reserve(float r) { line.reserve(std::size_t(int(r * 0x1.828f5cp+0f) + 100)); }

void DiffusorDelay::tempo(double b) {
    bpm = b;
    const double per_frame = bpm * 0x1.1111111111111p-6 / double(rate);
    beat = 1.0f / float(per_frame); // the stock app's tempo call: 1 / (beats a frame)
    if (size > 0) times();          // not yet prepared: prepare() takes the tempo
}

void DiffusorDelay::times() {
    float t;
    if (sync) t = beat / diff_notes[choice(value[1], 16)];
    else t = rate * 0.001f * fma(999.0f, value[1] * value[1], 1.0f);
    const float last = float(size - 1);
    while (t * 1.5f > last) t *= 0.5f;
    const int a = int(t), b = int(rate * spread_to * 0.04f);
    const int l = a + b, r = a - b >= 0 ? a - b : a;
    if (l != time_to[0] || r != time_to[1]) ++changes;
    time_to[0] = l;
    time_to[1] = r;
}

void DiffusorDelay::prepare(float r) {
    rate = r;
    inv = 1.0f / r;
    {
        const double per_frame = bpm * 0x1.1111111111111p-6 / double(rate);
        beat = float(1.0 / per_frame); // the settings' frames a beat
    }
    k = inv * 32.0f;
    if (k * 64.0f > 1.0f) k = 1.0f / 64.0f;
    size = int(r * 0x1.828f5cp+0f);
    line.assign(std::size_t(size + 100), 0.0f);
    for (unsigned n = 0; n < 9; ++n) set(n, value[n]);
    at = 0;
    damp = 0;
    lc[0] = lc[1] = 0;
    changes = seen = 0;
    fading_in = fading_out = false;
    fade = 0;
    spread = spread_to;
    time[0] = time_to[0];
    time[1] = time_to[1];
    pan[0] = pan_to[0];
    pan[1] = pan_to[1];
}

void DiffusorDelay::set(unsigned n, float v) {
    if (n >= 9) return;
    value[n] = v;
    switch (n) {
    case 1: times(); break;
    case 2: fb = v * 0x1.fd70a4p-1f; break;
    case 3:
        damp_c = 1.0f;
        if (v < 0x1.f5c29p-1f) damp_c = 1.0f - expf_(-(fma(v * v, v * 95000.0f, 5000.0f) * inv));
        break;
    case 4: {
        const float was = spread_to;
        spread_to = v * v;
        times();
        if (spread_to != was) ++changes;
        break;
    }
    case 5: sync = v >= 0.5f; times(); break;
    case 6: lc_c = one_pole(expf_(v * 3.9120231f) * 20.0f * inv); break;
    case 7:
        if (v > 0.5f) { pan_to[1] = 1.0f; pan_to[0] = fma(0.5f - v, 2.0f, 1.0f); }
        else { pan_to[0] = 1.0f; pan_to[1] = v + v; }
        break;
    case 8: width = v; break;
    default: break;
    }
}

void DiffusorDelay::process(float* l, float* r, unsigned n, bool start) {
    if (start) {
        for (unsigned c = 0; c < 2; ++c) {
            pan_step[c] = (pan_to[c] - pan[c]) * k;
            if (std::fabs(pan_step[c]) < 1e-6f) { pan_step[c] = 0; pan[c] = pan_to[c]; }
        }
        head[0] = time[0];
        head[1] = time[1];
        const float d = float(time[0] < time[1] ? time[0] : time[1]) * 0.4f * spread;
        const int o[4] {int(d * 0x1.7fb15cp-2f), int(d * 0x1.21134p-2f), int(d * 0x1.763886p-1f), int(d)};
        ap[0] = 1 + o[0];
        for (unsigned i = 1; i < 4; ++i) ap[i] = ap[i - 1] + 1 + o[i];
        const float m = value[0];
        dry = fma(-m, m, 1.0f);
        wet = fma(-m, m, m + m);
        from_right = time[0] <= time[1];
    }
    auto pos = [&](int off) { return (at + off) % size; };
    for (unsigned f = 0; f < n; ++f) {
        if (!fading_out && !fading_in && changes != seen) { fading_out = true; fade = 0; }
        const float x0 = l[f], x1 = r[f];
        const float hl = line[std::size_t(pos(head[0]))], hr = line[std::size_t(pos(head[1]))];
        pan[1] += pan_step[1];
        pan[0] += pan_step[0];
        lc[0] = fma(lc_c, hl - lc[0], lc[0]);
        lc[1] = fma(lc_c, hr - lc[1], lc[1]);
        const float right = hr - lc[1];
        const float mid = (right - lc[0]) + hl, side = ((lc[0] - hl) + right) * (width * 0.5f);
        float yl = fma(fma(mid, 0.5f, side), pan[0] * wet, dry * x0);
        float yr = fma(fma(mid, 0.5f, -side), pan[1] * wet, dry * x1);
        if (fading_out || fading_in) { yl = fma(fade, x0, (1.0f - fade) * yl); yr = fma(fade, x1, (1.0f - fade) * yr); }
        l[f] = yl;
        r[f] = yr;
        damp = fma(fma(x0 + x1, 0.5f, fma(from_right ? hr : hl, fb, 1e-8f - damp)), damp_c, damp);
        float w = damp;
        if (fading_out || fading_in) w *= 1.0f - fade;
        {   // three nested all-passes at 0.5, writing the line
            const int p0 = pos(ap[0]), p1 = pos(ap[1]), p2 = pos(ap[2]), p3 = pos(ap[3]);
            const float a = line[std::size_t(p0)] - w * 0.5f, ah = a * 0.5f;
            line[std::size_t(at)] = ah + w;
            const float b = line[std::size_t(p1)] - ah, bh = b * 0.5f;
            line[std::size_t(p0)] = a + bh;
            const float c = line[std::size_t(p2)] - bh, ch = c * 0.5f;
            line[std::size_t(p1)] = ch + b;
            const float e = line[std::size_t(p3)] - ch;
            line[std::size_t(p2)] = fma(e, 0.5f, c);
            line[std::size_t(p3)] = e;
        }
        at = at == 0 ? size - 1 : at - 1;
        if (fading_out) {
            fade += k;
            if (fade > 0x1.ff7ceep-1f) { // faded out: the line cleared, the new times taken, fading in
                std::fill(line.begin(), line.end(), 0.0f);
                spread = spread_to;
                time[0] = time_to[0];
                time[1] = time_to[1];
                seen = changes;
                fading_out = false;
                fading_in = true;
                fade = 1.0f;
            }
        } else if (fading_in) {
            const float g = fade - k;
            if (g < 0.001f) { fading_in = false; fade = 0; }
            else fade = g;
        }
    }
}

// The Knob FX insert's AIR effects, by their list index (stock_knob_fx.h): the part alone, as the stock app's AirEffect
// plays it, on the stock app's 64-frame grid.
namespace {
enum : unsigned { KnobDelay = 0, KnobDiffDelay = 1, KnobSpring = 7, KnobBPFilter = 10, KnobNoiseGate = 15, KnobTubeDrive = 17, KnobSoftClipper = 18, KnobEnsemble = 19, KnobPhaser = 21, KnobFlanger = 22 };
} // namespace

bool KnobAir::decoded(unsigned fx) { return fx == KnobDelay || fx == KnobDiffDelay || fx == KnobSpring || fx == KnobBPFilter || fx == KnobNoiseGate || fx == KnobSoftClipper || fx == KnobTubeDrive || fx == KnobEnsemble || fx == KnobPhaser || fx == KnobFlanger; }

KnobAir::KnobAir() { delay.reserve(96000); spring.reserve(96000); diff.reserve(96000); prepare(96000); prepare(44100); }

void KnobAir::prepare(float r) {
    rate = r;
    flanger.prepare(r);
    phaser.prepare(r);
    tube.prepare(r);
    ensemble.prepare(r);
    gate.prepare(r);
    clipper.prepare(r);
    bp.prepare(r);
    if (fx == KnobDelay) delay.prepare(r); // their lines only for the effect in use
    if (fx == KnobSpring) spring.prepare(r);
    if (fx == KnobDiffDelay) diff.prepare(r);
    phase64 = 0;
}

void KnobAir::tempo(double bpm) {
    if (!(bpm > 0) || bpm == bpm_) return; // none yet: the last one stays
    bpm_ = bpm;
    delay.tempo(bpm);
    diff.tempo(bpm);
}

void KnobAir::start(unsigned f, const float* values, unsigned count) {
    fx = decoded(f) ? f : ~0u;
    if (fx == KnobFlanger) {
        for (unsigned n = 0; n < 5 && n < count; ++n) flanger.value[n] = values[n];
        flanger.prepare(rate);
    } else if (fx == KnobPhaser) {
        for (unsigned n = 0; n < 7 && n < count; ++n) phaser.value[n] = values[n];
        phaser.prepare(rate);
    } else if (fx == KnobTubeDrive) {
        for (unsigned n = 0; n < 4 && n < count; ++n) tube.value[n] = values[n];
        tube.prepare(rate);
    } else if (fx == KnobEnsemble) {
        for (unsigned n = 0; n < 6 && n < count; ++n) ensemble.value[n] = values[n];
        ensemble.prepare(rate);
    } else if (fx == KnobNoiseGate) {
        for (unsigned n = 0; n < 7 && n < count; ++n) gate.value[n] = values[n];
        gate.prepare(rate);
    } else if (fx == KnobSoftClipper) {
        for (unsigned n = 0; n < 10 && n < count; ++n) clipper.value[n] = values[n];
        clipper.prepare(rate);
    } else if (fx == KnobBPFilter) {
        for (unsigned n = 0; n < 7 && n < count; ++n) bp.value[n] = values[n];
        bp.prepare(rate);
    } else if (fx == KnobDelay) {
        for (unsigned n = 0; n < 10 && n < count; ++n) delay.value[n] = values[n];
        delay.bpm = bpm_;
        delay.prepare(rate);
    } else if (fx == KnobSpring) {
        for (unsigned n = 0; n < 6 && n < count; ++n) spring.value[n] = values[n];
        spring.prepare(rate);
    } else if (fx == KnobDiffDelay) {
        for (unsigned n = 0; n < 9 && n < count; ++n) diff.value[n] = values[n];
        diff.bpm = bpm_;
        diff.prepare(rate);
    }
    phase64 = 0;
}

void KnobAir::set(unsigned n, float v) {
    if (fx == KnobFlanger) flanger.set(n, v);
    else if (fx == KnobPhaser) phaser.set(n, v);
    else if (fx == KnobTubeDrive) tube.set(n, v);
    else if (fx == KnobEnsemble) ensemble.set(n, v);
    else if (fx == KnobNoiseGate) gate.set(n, v);
    else if (fx == KnobSoftClipper) clipper.set(n, v);
    else if (fx == KnobBPFilter) bp.set(n, v);
    else if (fx == KnobDelay) delay.set(n, v);
    else if (fx == KnobSpring) spring.set(n, v);
    else if (fx == KnobDiffDelay) diff.set(n, v);
}

void KnobAir::process(float* l, float* r, unsigned n) {
    ringing_ = false;
    if (fx == ~0u) return;
    unsigned at = 0;
    while (at < n) {
        const unsigned m = std::min(n - at, block - phase64);
        const bool start = phase64 == 0, end = phase64 + m == block;
        if (fx == KnobFlanger) flanger.process(l + at, r + at, m, start);
        else if (fx == KnobPhaser) phaser.process(l + at, r + at, m, start, end);
        else if (fx == KnobTubeDrive) tube.process(l + at, r + at, m, start);
        else if (fx == KnobEnsemble) ensemble.process(l + at, r + at, m, start);
        else if (fx == KnobSoftClipper) clipper.process(l + at, r + at, m, start);
        else if (fx == KnobBPFilter) bp.process(l + at, r + at, m, start);
        else if (fx == KnobDelay) delay.process(l + at, r + at, m, start, end);
        else if (fx == KnobSpring) spring.process(l + at, r + at, m, start);
        else if (fx == KnobDiffDelay) diff.process(l + at, r + at, m, start);
        else gate.process(l + at, r + at, m);
        phase64 = end ? 0 : phase64 + m;
        at += m;
    }
    if (fx == KnobDelay || fx == KnobSpring || fx == KnobDiffDelay)
        for (unsigned f = 0; f < n && !ringing_; ++f) ringing_ = std::fabs(l[f]) > 1e-6f || std::fabs(r[f]) > 1e-6f;
}

} // namespace melodee::stock
