// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <cstdint>
#include <vector>

// Where a kit pad's Quantum loop (PadSound::quantum) holds the tail of its sound: the auto sampler's loop
// (engine/loop_find.h) on a sound that dies away. The sound is heard up to its last place within 30 dB of its
// loudest, its steady fade is taken out, and the loop is looked for in what is left, so a ringing string, a chord or
// a cymbal goes round at one level. Nothing is written to the sample: the sampler plays the loop from these numbers
// (engine/sampler.cpp seam()), raising the frames from `start` by up to `gain` at `end` and fading the last `fade` of
// them into those before `start`.
namespace melodee {

struct QuantumFound {
    uint32_t start = 0, end = 0; // frames of what was given; `end` the frame it jumps back from
    uint32_t fade = 0;           // frames before `end` crossfaded
    float gain = 0;              // dB made up over the loop, in a straight line of dB
    bool equal = false;          // an equal-power crossfade (the two places unlike), else a straight one
    bool found() const { return end > start; }
};

// `left` and `right`: the pad's region. None for a sound under 0.3 s long, or silence.
QuantumFound find_quantum(std::vector<float> left, std::vector<float> right, float rate);

} // namespace melodee
