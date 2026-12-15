// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

// A whole sound at a lower rate, for what listens to it (engine/audio_notes.cpp, engine/note_sections.cpp): a windowed
// sinc, its kernel read from a table. Not for the audio thread.
namespace melodee {

// What is under `top` Hz of it, after `before` frames of silence.
inline std::vector<float> at_rate(const float* in, uint32_t frames, double from, double to, double top, size_t before = 0) {
    const double step = from / to, cut = std::min(0.45 * from, top) / from; // cycles a frame
    const int half = int(std::ceil(16 * std::max(step, 1.0)));
    constexpr int fine = 256;
    std::vector<float> kernel(size_t(half) * fine + 2);
    for (size_t k = 0; k < kernel.size(); ++k) {
        const double x = double(k) / fine, w = std::min(1.0, x / half);
        const double window = 0.42 + 0.5 * std::cos(M_PI * w) + 0.08 * std::cos(2 * M_PI * w);
        kernel[k] = float((x == 0 ? 2 * cut : std::sin(2 * M_PI * cut * x) / (M_PI * x)) * window);
    }
    const size_t count = size_t(frames / step);
    std::vector<float> out(before + count);
    for (size_t m = 0; m < count; ++m) {
        const double centre = m * step;
        const long low = std::max(0L, long(std::ceil(centre - half))), high = std::min(long(frames) - 1, long(std::floor(centre + half)));
        float sum = 0;
        for (long n = low; n <= high; ++n) {
            const float at = float(std::fabs(double(n) - centre) * fine);
            const unsigned k = unsigned(at);
            sum += in[n] * (kernel[k] + (kernel[k + 1] - kernel[k]) * (at - float(k)));
        }
        out[before + m] = sum;
    }
    return out;
}

} // namespace melodee
