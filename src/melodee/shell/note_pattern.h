// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/engine/audio_notes.h"
#include "melodee/model/pattern.h"

// Record to notes: what was heard in a take (engine/audio_notes.h) laid into a pattern, each note where it was played.
namespace melodee {

struct NoteLay {
    double ticks_per_frame = 0;  // of the take, at its own rate
    uint32_t bar_ticks = 0;
    uint32_t length = 0;         // the pattern's; 0: the whole bars that hold the notes
    uint32_t most = 0;           // the longest it may be
    bool from_first = true;      // tick 0 is the first note; false: the take's start
    unsigned semitones = 2;      // the bend range
    int bend_lane = -1;          // the Motion param bends go to; -1 none
    int bend_low = -64, bend_high = 63, bend_centre = 0;
};
// The strength a note needs at a SENSITIVITY of 0..100: 2 down to 0.5, 1 at 50.
float sensitivity_bar(unsigned sensitivity);
struct NoteRest {                // what lay_notes() left out, for the screen
    std::vector<Event> left_out; // the faint ones, where they would be
    uint32_t origin = 0;         // the take's frame at tick 0
};
// Lays the notes strong enough into `out` (its events, length and free length; the rest stays). False, and `out` as
// it was, when there is none.
bool lay_notes(const HeardNotes& heard, const NoteTake& take, const NoteLay& lay, Pattern& out, NoteRest* rest = nullptr);

} // namespace melodee
