// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/shell/note_pattern.h"
#include <algorithm>
#include <cmath>
#include <limits>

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

namespace {
// How far a note's pitch is from where it began, from moment to moment, in semitones.
struct Moved { uint32_t frame; float by; };

// Of notes[n], up to the next note; empty where another sounds with it: the line is no one's pitch there.
std::vector<Moved> movement(const HeardNotes& heard, const std::vector<AudioNote>& notes, size_t n) {
    std::vector<Moved> out;
    const auto& note = notes[n];
    if (heard.line.empty() || heard.line_step <= 0) return out;
    const uint32_t over = uint32_t(heard.rate * 0.05f); // a string still ringing as the next is struck is not a chord
    uint32_t end = note.end;
    for (size_t o = 0; o < notes.size(); ++o) {
        if (o == n) continue;
        if (notes[o].start + over < note.end && notes[o].end > note.start + over) return out;
        if (notes[o].start > note.start) end = std::min(end, notes[o].start);
    }
    const auto& line = heard.line;
    auto at = [&](size_t i) { return i < line.size() ? line[i] : std::numeric_limits<float>::quiet_NaN(); };
    for (size_t i = size_t(std::ceil(note.start / heard.line_step)); i < line.size() && i * heard.line_step < end; ++i) {
        float three[3] {at(i ? i - 1 : 0), at(i), at(i + 1)}; // one value read wrong is passed over
        if (std::isnan(three[1])) continue;
        for (float& v : three) if (std::isnan(v)) v = three[1];
        std::sort(three, three + 3);
        out.push_back({uint32_t(std::lround(i * heard.line_step)), three[1] - float(note.key)});
    }
    if (out.empty()) return out;
    // Out of tune all along is no bend: it is measured from where the note settles in its first 60 ms.
    // Until then the line may still hold the note before, so nothing moves.
    const uint32_t settled = out.front().frame + uint32_t(heard.rate * 0.06f);
    std::vector<float> first;
    for (const auto& m : out) if (m.frame < settled) first.push_back(m.by);
    std::nth_element(first.begin(), first.begin() + long(first.size() / 2), first.end());
    const float from = std::clamp(first[first.size() / 2], -0.5f, 0.5f);
    float last = 0;
    size_t kept = 0;
    for (auto& m : out) { // no hand moves this far in a step of the line: an octave read wrong
        if (m.frame < settled) { out[kept++] = {m.frame, 0}; continue; }
        if (std::fabs(m.by - from - last) > 6) continue;
        last = m.by - from;
        out[kept++] = {m.frame, last};
    }
    out.resize(kept);
    return out;
}

// Steps: a semitone arrived at and held for 80 ms is a note of its own, from where it was reached.
std::vector<AudioNote> in_steps(const AudioNote& note, const std::vector<Moved>& moved, float rate) {
    std::vector<AudioNote> out {note};
    const uint32_t hold = uint32_t(rate * 0.08f);
    int now = 0;
    for (size_t a = 0, b = 0; a < moved.size(); ++a) {
        while (b < moved.size() && moved[b].frame < moved[a].frame + hold) ++b;
        if (b >= moved.size()) break;
        const int semitone = int(std::lround(moved[a].by));
        if (semitone == now || note.key + semitone < 0 || note.key + semitone > 127) continue;
        if (!std::all_of(moved.begin() + long(a), moved.begin() + long(b) + 1, [&](const Moved& m) { return std::fabs(m.by - float(semitone)) < 0.3f; })) continue;
        out.back().end = moved[a].frame;
        out.push_back(note);
        out.back().start = moved[a].frame;
        out.back().key = uint8_t(note.key + semitone);
        now = semitone;
    }
    return out;
}

// Bend: the lane under one note, a point where its value changes and at least `apart` frames on; back at the centre just
// before the note ends or the next begins.
template <class Tick>
void lay_bend(const std::vector<Moved>& moved, const std::vector<AudioNote>& notes, size_t n, const NoteLay& lay, uint32_t apart, uint32_t length,
              Tick tick, std::vector<MotionPoint>& points) {
    const uint32_t start = notes[n].start;
    uint32_t end = notes[n].end;
    for (const auto& other : notes) if (other.start > start) end = std::min(end, other.start);
    auto point = [&](uint32_t at, int value) {
        MotionPoint m;
        m.tick = at; m.param = uint8_t(lay.bend_lane); m.value = int16_t(value);
        points.push_back(m);
    };
    int now = lay.bend_centre;
    uint32_t last = start;
    bool any = false;
    for (const auto& m : moved) {
        if (tick(m.frame) >= length) break; // past the clip's end
        if (any && m.frame < last + apart) continue;
        const float by = std::fabs(m.by) < 0.08f ? 0 : m.by; // steady: a hand is never quite still
        const int value = std::clamp(lay.bend_centre + int(std::lround(by / float(std::max(lay.semitones, 1u)) * 64)), lay.bend_low, lay.bend_high);
        if (value == now || tick(m.frame) + 1 >= tick(end)) continue;
        point(tick(m.frame), value);
        now = value; last = m.frame; any = true;
    }
    if (now != lay.bend_centre) point(std::min(tick(end), length) - 1, lay.bend_centre);
}
} // namespace

bool lay_notes(const HeardNotes& heard, const NoteTake& take, const NoteLay& lay, Pattern& out, NoteRest* rest) {
    const float bar = sensitivity_bar(take.sensitivity);
    auto notes = kept_notes(heard, bar);
    if (!take.chords()) // one at a time: a string left ringing ends where the next is struck
        for (size_t n = 0; n + 1 < notes.size(); ++n)
            if (notes[n + 1].start > notes[n].start) notes[n].end = std::min(notes[n].end, notes[n + 1].start);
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
    std::vector<std::vector<Moved>> moved(take.bending() == NoteBends::Off ? 0 : notes.size());
    for (size_t n = 0; n < moved.size(); ++n) moved[n] = movement(heard, notes, n);
    for (size_t n = 0; n < notes.size(); ++n) {
        const auto parts = take.bending() == NoteBends::Steps ? in_steps(notes[n], moved[n], heard.rate) : std::vector<AudioNote> {notes[n]};
        for (const auto& part : parts) if (Event e; event(part, e)) laid.add(e);
    }
    if (laid.events.empty()) return false;
    if (rest) {
        rest->origin = origin;
        rest->left_out.clear();
        for (const auto& note : heard.notes)
            if (Event e; note.strength < bar && note.start >= origin && event(note, e)) rest->left_out.push_back(e);
    }
    if (lay.bend_lane >= 0) out.clear_lane(unsigned(lay.bend_lane), 0);
    if (lay.bend_lane >= 0 && take.bending() == NoteBends::Bend) {
        const size_t room = motion_points - std::min<size_t>(out.motion.size(), motion_points);
        for (double apart = 0.01; ; apart *= 2) { // 10 ms, or as far as they have to be to fit
            std::vector<MotionPoint> points;
            for (size_t n = 0; n < notes.size(); ++n) lay_bend(moved[n], notes, n, lay, uint32_t(apart * heard.rate), length, tick, points);
            if (points.size() > room) continue;
            for (const auto& m : points) out.write_motion(m);
            break;
        }
    }
    out.events = std::move(laid.events);
    out.length = length;
    out.free = false;
    return true;
}

} // namespace melodee
