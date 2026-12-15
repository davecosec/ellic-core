// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/quantum_find.h"
#include "melodee/engine/loop_find.h"
#include <algorithm>
#include <cmath>

namespace melodee {

namespace {
constexpr float quietest = 30.0f;  // dB under the loudest: a tail is held no later than here
constexpr float most_gain = 60.0f; // dB made up over one loop at most
} // namespace

QuantumFound find_quantum(std::vector<float> left, std::vector<float> right, float rate) {
    QuantumFound out;
    const size_t frames = std::min(left.size(), right.size());
    const size_t piece = size_t(std::max(0.0f, 0.05f * rate));
    if (!piece || frames < 6 * piece) return out;
    std::vector<float> level; // of each twentieth of a second, dB
    for (size_t at = 0; at + piece <= frames; at += piece) {
        double sum = 0;
        for (size_t f = at; f < at + piece; ++f) sum += double(left[f]) * left[f] + double(right[f]) * right[f];
        level.push_back(float(10 * std::log10(sum / double(2 * piece) + 1e-14)));
    }
    const float loudest = *std::max_element(level.begin(), level.end());
    if (loudest < -70.0f) return out;
    size_t last = level.size();
    while (last && level[last - 1] < loudest - quietest) --last;
    const size_t held = last == level.size() ? frames : last * piece;
    if (last < 6) return out;
    // The fade: the straight line of dB nearest the levels of its last two thirds.
    double fall = 0; // dB a frame, 0 for a sound that does not fade
    {
        const size_t from = last / 3;
        double n = 0, sx = 0, sy = 0, sxx = 0, sxy = 0;
        for (size_t k = from; k < last; ++k) { n += 1; sx += double(k); sy += level[k]; sxx += double(k) * double(k); sxy += double(k) * level[k]; }
        const double under = n * sxx - sx * sx;
        if (under > 0) fall = std::max(0.0, -(n * sxy - sx * sy) / under / double(piece));
    }
    // Taken out, and the sound brought to full, so what the fade took from its level does not count as silence.
    left.resize(held); right.resize(held);
    float peak = 0;
    for (size_t f = 0; f < held; ++f) {
        const float g = float(std::pow(10.0, fall * (double(f) - double(held)) / 20.0));
        left[f] *= g; right[f] *= g;
        peak = std::max({peak, std::fabs(left[f]), std::fabs(right[f])});
    }
    if (peak <= 0) return out;
    for (size_t f = 0; f < held; ++f) { left[f] /= peak; right[f] /= peak; }
    const LoopPoints loop = find_loop(left, right, held, rate, true);
    if (!loop.found()) return out;
    out.start = loop.start; out.end = loop.end; out.fade = loop.fade; out.equal = loop.equal;
    out.gain = std::min(most_gain, float(fall * double(loop.end - loop.start)) + loop.raised);
    return out;
}

} // namespace melodee
