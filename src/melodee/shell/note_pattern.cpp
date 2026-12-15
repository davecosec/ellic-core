// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/shell/note_pattern.h"
#include <algorithm>
#include <cmath>

namespace melodee {

float sensitivity_bar(unsigned sensitivity) { return std::exp2((50.0f - float(std::min(sensitivity, 100u))) / 50.0f); }

// The notes over the bar. One left out that struck a key still ringing gives its time to the note it struck.
static std::vector<AudioNote> kept_notes(const HeardNotes& heard, float bar) {
    const uint32_t close = uint32_t(heard.rate * 0.03f);
    std::vector<AudioNote> out;
    for (const auto& note : heard.notes) {
        if (note.strength >= bar) { out.push_back(note); continue; }
        const auto last = std::find_if(out.rbegin(), out.rend(), [&](const AudioNote& n) { return n.key == note.key; });
        if (last != out.rend() && note.start <= last->end + close) last->end = std::max(last->end, note.end);
    }
    return out;
}

bool lay_notes(const HeardNotes& heard, const NoteTake& take, const NoteLay& lay, Pattern& out, NoteRest* rest) {
    const float bar = sensitivity_bar(take.sensitivity);
    const auto notes = kept_notes(heard, bar);
    if (notes.empty() || !lay.bar_ticks) return false;
    const uint32_t origin = lay.from_first ? notes.front().start : 0;
    auto tick = [&](uint32_t frame) { return uint32_t(std::lround((frame - origin) * lay.ticks_per_frame)); };
    uint32_t length = lay.length;
    if (!length) {
        uint32_t end = 1;
        for (const auto& note : notes) end = std::max(end, tick(note.end));
        length = (end + lay.bar_ticks - 1) / lay.bar_ticks * lay.bar_ticks;
        if (lay.most) length = std::min(length, lay.most);
    }
    auto event = [&](const AudioNote& note, Event& e) { // false: past the end
        e.tick = tick(note.start);
        if (e.tick >= length) return false;
        e.length = std::clamp<uint32_t>(tick(note.end) - e.tick, 1, length - e.tick);
        e.key = note.key; e.velocity = note.velocity;
        return true;
    };
    Pattern laid;
    for (const auto& note : notes) if (Event e; event(note, e)) laid.add(e);
    if (laid.events.empty()) return false;
    if (rest) {
        rest->origin = origin;
        rest->left_out.clear();
        for (const auto& note : heard.notes)
            if (Event e; note.strength < bar && note.start >= origin && event(note, e)) rest->left_out.push_back(e);
    }
    out.events = std::move(laid.events);
    out.length = length;
    out.free = false;
    return true;
}

} // namespace melodee
