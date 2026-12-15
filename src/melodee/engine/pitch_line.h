// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/engine/audio_notes.h"

// One sound at a time: its pitch from moment to moment, and the notes sung or blown along it (engine/pitch_line.cpp).
// Sound and frames at 22050 Hz, as engine/audio_notes.cpp reads it.
namespace melodee {

struct PitchLine {
    static constexpr uint32_t step = 256; // frames a value
    std::vector<float> midi;              // a MIDI key with its fraction, NaN: none
    std::vector<float> db;                // the level there
    float lowest_hz = 0, highest_hz = 0;
};
PitchLine pitch_line(const std::vector<float>& at_22050, float lowest_hz, float highest_hz, HearStatus* status = nullptr);
std::vector<HeardNote> line_notes(const PitchLine& line);

} // namespace melodee
