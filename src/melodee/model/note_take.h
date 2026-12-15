// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

// Record to notes: how a take on a PLUGIN, KEYGROUP or MIDI track becomes notes (engine/audio_notes.h finds them,
// shell/note_pattern.h lays them into a clip). Plain data, kept with the input settings (model/input_config.h).
namespace melodee {

enum class NoteSound : uint8_t { Voice, Guitar, Bass, Piano, Other, Count }; // what is played; kept in settings: add at the end
enum class NoteBends : uint8_t {
    Off,   // a bent note is one plain note
    Steps, // each semitone a bend arrives at is a note
    Bend,  // one note, with the bend in the clip's pitch bend lane
    Count
};
constexpr std::array<uint8_t, 4> note_ranges {2, 3, 4, 12}; // Bend: the lane's full throw, semitones

struct NoteTake {
    NoteSound sound = NoteSound::Guitar;
    bool poly = false;
    NoteBends bends = NoteBends::Off;
    uint8_t range = 0;        // index into note_ranges
    uint8_t sensitivity = 50; // 0..100: how faint a note is kept
    bool chords() const { return poly && sound != NoteSound::Voice; } // a voice sings one note at a time
    NoteBends bending() const { return sound == NoteSound::Piano ? NoteBends::Off : bends; } // a piano's keys do not bend
    void clamp() {
        sound = NoteSound(std::min<unsigned>(unsigned(sound), unsigned(NoteSound::Count) - 1));
        bends = NoteBends(std::min<unsigned>(unsigned(bends), unsigned(NoteBends::Count) - 1));
        range = std::min<uint8_t>(range, uint8_t(note_ranges.size() - 1));
        sensitivity = std::min<uint8_t>(sensitivity, 100);
    }
};

} // namespace melodee
