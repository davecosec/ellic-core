// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/engine/audio_notes.h"
#include <cstdint>
#include <vector>

// Both sides of a network that finds where notes begin (a product's own program runs it): the spectrum it reads, cut into
// sections of one length, and the starts its answer holds. A frame is 10 ms; silence is put before the sound, so that a
// note at its first moment has a "before".
namespace melodee {

constexpr unsigned section_frames = 501, section_edge = 50; // the frames a section gives up to its neighbours' at each side
constexpr unsigned section_bands = 229, section_keys = 88;  // from MIDI key 21
constexpr unsigned section_lead = 20;                       // frames of silence before the sound

std::vector<float> sound_16k(const float* mono, uint32_t frames, float rate);
std::vector<float> note_spectrum(const std::vector<float>& sound16k);                   // section_bands a frame: mel bands, in dB
std::vector<unsigned> section_starts(unsigned frames);                                  // their first frames
std::vector<float> section_input(const std::vector<float>& spectrum, unsigned start);   // one section of it, silence past the end
void keep_section(const std::vector<float>& found, unsigned start, std::vector<float>& onsets); // section_keys a frame; the sections in order
std::vector<NoteStart> start_peaks(const std::vector<float>& onsets);                   // of the whole sound, from 0.5 of a sure one's height

} // namespace melodee
