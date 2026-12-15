// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/model/note_take.h"
#include <atomic>
#include <cstdint>
#include <vector>

// Record to notes: the notes played in a recording (engine/audio_notes.cpp), by signal processing alone: no trained
// model and no recorded data. For a thread of its own at a low priority: 30 s of chords take seconds on the MPC.
namespace melodee {

struct HeardNote {
    uint32_t start = 0, end = 0; // frames, at the sound's own rate
    uint8_t key = 60, velocity = 100;
    float strength = 1;          // how sure: 1 and more is a note, down to 0.5 a faint one (SENSITIVITY)
};
struct HeardNotes {
    std::vector<HeardNote> notes; // by start, then key
    std::vector<float> line;      // the pitch (a MIDI key with its fraction) every `line_step` frames, NaN where there is none
    double line_step = 0;
    uint32_t frames = 0;
    float rate = 0;
};
// Another thread's view of the work: `stop` calls it off (it then returns no notes), `done` runs 0..1.
struct HearStatus {
    std::atomic<bool> stop {false};
    std::atomic<float> done {0};
};
HeardNotes hear_notes(const float* mono, uint32_t frames, float rate, NoteSound sound, bool poly, HearStatus* status = nullptr);

} // namespace melodee
