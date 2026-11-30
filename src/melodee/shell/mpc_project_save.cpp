// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/shell/mpc_project_save.h"
#include <algorithm>
#include <cmath>

namespace melodee {

namespace {

using xpj::Value;

constexpr unsigned mpc_ticks = 960 / ticks_per_quarter; // the MPC's pulses a Melodee tick
constexpr int note_event = 3;                            // an event's "type"

// A note as the MPC Sample 1.4 writes one; its time, note, velocity, length, probability and Sample Slice are set.
constexpr const char* note_template =
    "{\"version\": 2, \"time\": 0, \"type\": 3, \"channel\": 0, \"selected\": false, \"muted\": false, \"invented\": false, "
    "\"note\": {\"version\": 1, \"note\": 36, \"velocity\": 1.0, \"length\": 240, \"probability\": 100, \"ratchet\": 1, "
    "\"articulation\": 197, \"modifierValue0\": 0.5, \"modifierActiveState0\": false, \"modifierValue1\": 0.5, "
    "\"modifierActiveState1\": false, \"modifierValue2\": 0.0, \"modifierActiveState2\": false, \"modifierValue3\": 0.0, "
    "\"modifierActiveState3\": false, \"modifierValue4\": 0.0, \"modifierActiveState4\": false, \"modifierValue5\": 0.5, "
    "\"modifierActiveState5\": false, \"modifierValue6\": 1.0, \"modifierActiveState6\": false, \"modifierValue7\": 0.0, "
    "\"modifierActiveState7\": false, \"modifierValue8\": 0.0, \"modifierActiveState8\": false, \"modifierValue9\": 0.0, "
    "\"modifierActiveState9\": false, \"modifierValue10\": 0.0, \"modifierActiveState10\": false, \"modifierValue11\": 0.0, "
    "\"modifierActiveState11\": false, \"modifierValue12\": 0.0, \"modifierActiveState12\": false, \"modifierValue13\": 0.0, "
    "\"modifierActiveState13\": false, \"modifierValue14\": 0.0, \"modifierActiveState14\": false, \"modifierValue15\": 0.0, "
    "\"modifierActiveState15\": false, \"EnumCerealisationWrapper(selectedModifierType)\": \"Tuning (coarse)\"}}";

// Melodee's 0..127 level (100 is 0 dB) as an MPC Volume: the inverse of mpc_level() (engine/keygroup.cpp).
double volume_of(unsigned level) {
    if (!level) return 0.0;
    const double db = level >= 100 ? (level - 100) / 27.0 * double(level_top_db) : 37 * std::log10(level / 100.0);
    return std::pow(10.0, (db - double(level_top_db)) / 40);
}

// The pad's filter as the MPC's filter table: the first type of each kind mpc_filter() reads.
int filter_code(PadFilter f) {
    switch (f) {
    case PadFilter::Classic: return 29;
    case PadFilter::Lpf2: return 1;
    case PadFilter::Lpf4: return 3;
    case PadFilter::Hpf2: return 6;
    case PadFilter::Hpf4: return 8;
    case PadFilter::Bpf2: return 11;
    case PadFilter::Bpf4: return 12;
    default: return 0;
    }
}

Value* at(Value* v, std::initializer_list<const char*> keys) {
    for (const char* key : keys) v = v ? v->find(key) : nullptr;
    return v;
}

// A number set as the file holds it there: whole where it was whole.
void put(Value* v, double value) {
    if (!v) return;
    if (v->is_number() && v->text.find_first_of(".eE") == std::string::npos) v->set_integer(std::llround(value));
    else v->set_number(value);
}
void put_flag(Value* v, bool on) {
    if (v) v->set_bool(on);
}

// The pad's fields that the file holds, written where they changed; true when the pad differs in any other way.
bool save_pad(Value& instrument, Value* layer, const MpcProjectMap::Pad& m, const PadSound& b, const PadSound& a) {
    Value* synth = instrument.find("synthSection");
    Value* amp = at(synth, {"ampEnvelope"});
    Value* filter = at(synth, {"filterData", "value0"});
    Value* fenv = at(synth, {"filterEnvelope"});
    Value* slice = at(layer, {"sliceInfo"});
    auto frames = [&](uint32_t f) { return double(f) / (m.to_model > 0 ? m.to_model : 1); };
    if (!m.layered && layer) {
        if (a.start != b.start) put(at(slice, {"Start"}), frames(a.start));
        if (a.end != b.end) put(at(slice, {"End"}), frames(a.end));
        if (a.loop_start != b.loop_start) put(at(slice, {"LoopStart"}), frames(a.loop_start));
        if (a.reverse != b.reverse) put(layer->find("direction"), a.reverse ? 1 : 0);
    }
    const int layer_coarse = layer && !m.layered ? int(at(layer, {"coarseTune"}) ? at(layer, {"coarseTune"})->integer() : 0) : 0;
    const int layer_fine = layer && !m.layered ? int(at(layer, {"fineTune"}) ? at(layer, {"fineTune"})->integer() : 0) : 0;
    if (a.pitch != b.pitch) put(instrument.find("coarseTune"), a.pitch - layer_coarse);
    if (a.fine != b.fine) put(instrument.find("fineTune"), a.fine - layer_fine);
    if (a.level != b.level) put(at(&instrument, {"mixable", "volume"}), volume_of(a.level));
    if (a.pan != b.pan) put(at(&instrument, {"mixable", "pan"}), 0.5 + a.pan / 100.0);
    if (a.play != b.play || a.loop != b.loop) {
        const bool gate = a.play == PadPlay::Gate;
        // 1.4's own: triggerMode 2 is Note On, 3 a loop, 0 a one shot; the envelope's OneShot as the MPC before 1.4 kept it.
        put(instrument.find("triggerMode"), gate ? 2 : a.loop ? 3 : 0);
        put_flag(at(amp, {"OneShot", "value0"}), !gate);
        if (layer && !m.layered) {
            const Value* overrides = layer->find("layerLoopModeOverridesSliceLoopMode");
            put(overrides && !overrides->boolean(true) ? at(slice, {"LoopMode"}) : layer->find("loopMode"), a.loop ? 1 : 0);
        }
    }
    if (a.group != b.group) put(instrument.find("whichMuteGroup"), a.group);
    if (a.mono != b.mono) put_flag(instrument.find("monophonic"), a.mono);
    if (a.loop_lock != b.loop_lock) put_flag(instrument.find("loopLock"), a.loop_lock);
    if (a.attack != b.attack) put(at(amp, {"Attack", "value0"}), a.attack / 100.0);
    if (a.decay != b.decay) put(at(amp, {"Decay", "value0"}), a.decay / 100.0);
    if (a.sustain != b.sustain) put(at(amp, {"Sustain", "value0"}), a.sustain / 100.0);
    if (a.release != b.release) put(at(amp, {"Release", "value0"}), a.release / 100.0);
    if (a.decay_from_start != b.decay_from_start) put_flag(at(amp, {"DecayFromEnd", "value0"}), !a.decay_from_start);
    if (a.velocity_sense != b.velocity_sense) put(at(synth, {"velocitySensitivity"}), a.velocity_sense / 100.0);
    if (a.filter != b.filter) put(at(filter, {"filterType"}), filter_code(a.filter));
    if (a.cutoff != b.cutoff) put(at(filter, {"filterCutoff"}), a.cutoff / 100.0);
    if (a.resonance != b.resonance) put(at(filter, {"filterResonance"}), a.resonance / 100.0);
    if (a.filter_amount != b.filter_amount) put(at(filter, {"filterEnvelopeAmount"}), a.filter_amount / 100.0);
    if (a.filter_attack != b.filter_attack) put(at(fenv, {"Attack", "value0"}), a.filter_attack / 100.0);
    if (a.filter_decay != b.filter_decay) put(at(fenv, {"Decay", "value0"}), a.filter_decay / 100.0);
    if (a.filter_sustain != b.filter_sustain) put(at(fenv, {"Sustain", "value0"}), a.filter_sustain / 100.0);
    if (a.filter_release != b.filter_release) put(at(fenv, {"Release", "value0"}), a.filter_release / 100.0);
    if (a.warp != b.warp) {
        put_flag(instrument.find("warpEnable"), a.warp != warp_off);
        put_flag(instrument.find("bpmLock"), a.warp == warp_seq);
        if (a.warp >= warp_min) put(instrument.find("stretchPercentage"), a.warp);
    }
    if (a.own_tempo != b.own_tempo && a.own_tempo) put(instrument.find("tempo"), a.own_tempo / 10.0);
    // What else a pad holds and the file does not take from here.
    return a.sample != b.sample || a.link != b.link || a.offset != b.offset || a.gain != b.gain || a.beats != b.beats
        || a.low_velocity != b.low_velocity || a.high_velocity != b.high_velocity;
}

bool same_pad(const PadSound& a, const PadSound& b) {
    return a.sample == b.sample && a.start == b.start && a.end == b.end && a.pitch == b.pitch && a.fine == b.fine && a.level == b.level
        && a.pan == b.pan && a.play == b.play && a.reverse == b.reverse && a.group == b.group && a.attack == b.attack && a.decay == b.decay
        && a.sustain == b.sustain && a.release == b.release && a.own_tempo == b.own_tempo && a.loop == b.loop && a.loop_lock == b.loop_lock
        && a.loop_start == b.loop_start && a.mono == b.mono && a.link == b.link && a.offset == b.offset && a.velocity_sense == b.velocity_sense
        && a.decay_from_start == b.decay_from_start && a.filter == b.filter && a.cutoff == b.cutoff && a.resonance == b.resonance
        && a.filter_attack == b.filter_attack && a.filter_decay == b.filter_decay && a.filter_sustain == b.filter_sustain
        && a.filter_release == b.filter_release && a.filter_amount == b.filter_amount && a.warp == b.warp && a.beats == b.beats
        && a.gain == b.gain && a.low_velocity == b.low_velocity && a.high_velocity == b.high_velocity;
}

// The note events the importer read from a clip (mpc_project.cpp read_notes()): unmuted notes of a mapped pad inside
// the pattern's old length. Those are replaced; every other event stays.
bool read_by_import(const Value& event, const std::array<int16_t, MpcProjectMap::pads>& pad_of_note, uint32_t old_length) {
    const Value* type = event.find("type");
    if (!type || type->integer() != note_event) return false;
    const Value* muted = event.find("muted");
    if (muted && muted->boolean()) return false;
    const Value* note = at(const_cast<Value*>(&event), {"note", "note"});
    const int64_t key = note ? note->integer(-1) : -1;
    if (key < 0 || key > 127 || pad_of_note[size_t(key)] < 0) return false;
    const Value* time = event.find("time");
    const uint32_t tick = uint32_t(std::lround((time ? time->number() : 0) / mpc_ticks));
    return tick < old_length;
}

Value* clip_of(Value& sequence, const std::string& name) {
    Value* maps = sequence.find("trackClipMaps");
    if (!maps) return nullptr;
    for (auto& map : maps->items)
        for (auto& clip : map.items) {
            const Value* key = clip.find("key");
            if (key && key->is_string() && key->text == name) return clip.find("value");
        }
    return nullptr;
}

// A pattern's notes written into its clip. False when a note has no place there (a pad with no note, a step lock).
bool save_notes(Value& clip, const MpcProjectMap::Track& m, const Pattern& before, const Pattern& after, bool slices_relative) {
    Value* events = at(&clip, {"eventList", "events"});
    if (!events || !events->is_array()) return false;
    std::array<int16_t, MpcProjectMap::pads> pad_of_note;
    pad_of_note.fill(-1);
    for (int pad = int(MpcProjectMap::pads) - 1; pad >= 0; --pad)
        if (m.note[size_t(pad)] >= 0 && m.note[size_t(pad)] < 128) pad_of_note[size_t(m.note[size_t(pad)])] = int16_t(pad);
    std::vector<Value> kept;
    for (auto& event : events->items)
        if (!read_by_import(event, pad_of_note, before.length)) kept.push_back(std::move(event));
    xpj::Document shape;
    xpj::parse(note_template, shape);
    bool all = true;
    for (const Event& e : after.events) {
        const int pad = int(e.key) - int(sampler_first_note);
        const int key = pad >= 0 && pad < int(MpcProjectMap::pads) ? m.note[size_t(pad)] : -1;
        if (key < 0) { all = false; continue; }
        if (e.pitch || e.ratchet > 1 || e.condition != trig_always || e.cutoff || e.sample || e.flags) all = false; // kept as a plain note
        Value v = shape.root;
        put(v.find("time"), double(e.tick) * mpc_ticks);
        Value* note = v.find("note");
        put(note->find("note"), key);
        note->find("velocity")->set_number(e.velocity / 127.0);
        put(note->find("length"), double(e.length) * mpc_ticks);
        put(note->find("probability"), e.chance);
        if (e.slice && e.slice != slice_random && !slices_relative) {
            note->find("modifierValue15")->set_number((e.slice - 1) / 127.0);
            note->find("modifierActiveState15")->set_bool(true);
        }
        kept.push_back(std::move(v));
    }
    std::stable_sort(kept.begin(), kept.end(), [](const Value& a, const Value& b) {
        const Value* ta = a.find("time");
        const Value* tb = b.find("time");
        return (ta ? ta->number() : 0) < (tb ? tb->number() : 0);
    });
    events->items = std::move(kept);
    return all;
}

} // namespace

void save_into_mpc_project(xpj::Document& document, const MpcProjectMap& map, const Project& before, const PatternBank& before_patterns,
                           const Project& after, const PatternBank& after_patterns, MpcSave& report) {
    Value* data = document.root.find("data");
    Value* tracks = data ? data->find("tracks") : nullptr;
    Value* sequences = data ? data->find("sequences") : nullptr;
    if (!tracks || !tracks->is_array()) return;
    const uint32_t bar_pulses = after.bar_ticks() * mpc_ticks;

    for (unsigned t = 0; t < track_count; ++t) {
        const auto& m = map.tracks[t];
        const Track& b = before.tracks[t];
        const Track& a = after.tracks[t];
        if (!m.kit || m.json < 0 || size_t(m.json) >= tracks->items.size()) {
            if (a.engine != b.engine) ++report.left_out; // a track made here: the file has none for it
            continue;
        }
        Value& track = tracks->items[size_t(m.json)];
        Value* program = track.find("program");
        if (a.mix.level != b.mix.level || a.mix.pan != b.mix.pan || a.mix.mute != b.mix.mute || a.mix.solo != b.mix.solo) {
            Value* mix = at(program, {"mixable"});
            if (a.mix.level != b.mix.level) put(at(mix, {"volume"}), volume_of(a.mix.level));
            if (a.mix.pan != b.mix.pan) put(at(mix, {"pan"}), 0.5 + a.mix.pan / 100.0);
            if (a.mix.mute != b.mix.mute) put_flag(at(mix, {"mute"}), a.mix.mute);
            if (a.mix.solo != b.mix.solo) put_flag(at(mix, {"solo"}), a.mix.solo);
            ++report.tracks;
        }
        Value* instruments = at(program, {"drum", "instruments"});
        for (unsigned n = 0; n < std::min<unsigned>(MpcProjectMap::pads, sampler_pads); ++n) {
            if (same_pad(a.pads[n], b.pads[n])) continue;
            const auto& pm = m.pad[n];
            if (pm.instrument < 0 || !instruments || size_t(pm.instrument) >= instruments->items.size()) { ++report.left_out; continue; }
            Value& instrument = instruments->items[size_t(pm.instrument)];
            Value* layers = instrument.find("layersv");
            Value* layer = layers && pm.layer >= 0 && size_t(pm.layer) < layers->items.size() ? &layers->items[size_t(pm.layer)] : nullptr;
            if (save_pad(instrument, layer, pm, b.pads[n], a.pads[n])) ++report.left_out;
            ++report.pads;
        }
        for (unsigned p = 0; p < pattern_count; ++p) {
            const Pattern& pb = before_patterns.at[t][p];
            const Pattern& pa = after_patterns.at[t][p];
            if (pa.length == pb.length && pa.events == pb.events) continue;
            const int s = map.sequence[p];
            if (s < 0 || !sequences || size_t(s) >= sequences->items.size()) { ++report.left_out; continue; }
            Value* sequence = sequences->items[size_t(s)].find("value");
            if (!sequence) { ++report.left_out; continue; }
            if (pa.length != pb.length) {
                const double old_pulses = double(pb.length) * mpc_ticks, pulses = double(pa.length) * mpc_ticks;
                const double bars = std::max(1.0, std::round(pulses / std::max(1u, bar_pulses)));
                Value* end = sequence->find("loopEndPulses");
                if (end && end->number() == old_pulses) put(end, pulses);
                Value* end_bar = sequence->find("loopEndBar");
                Value* old_bars = sequence->find("lengthBars");
                if (end_bar && old_bars && end_bar->number() == old_bars->number()) put(end_bar, bars);
                put(sequence->find("lengthPulses"), pulses);
                put(old_bars, bars);
            }
            if (!(pa.events == pb.events)) {
                Value* clip = clip_of(*sequence, m.name);
                if (!clip || !save_notes(*clip, m, pb, pa, map.slices_relative)) ++report.left_out;
            }
            ++report.patterns;
        }
    }

    // The tempo: the project's own (masterTempo) or each sequence's.
    if (after.seq_tempo != before.seq_tempo) put_flag(data->find("masterTempoEnabled"), !after.seq_tempo);
    if (after.tempo != before.tempo && !after.seq_tempo) { put(data->find("masterTempo"), after.tempo / 10.0); ++report.tempos; }
    for (unsigned p = 0; p < pattern_count; ++p) {
        if (after.pattern_tempo[p] == before.pattern_tempo[p] || !after.pattern_tempo[p]) continue;
        const int s = map.sequence[p];
        Value* sequence = s >= 0 && sequences && size_t(s) < sequences->items.size() ? sequences->items[size_t(s)].find("value") : nullptr;
        if (!sequence) { ++report.left_out; continue; }
        put(sequence->find("bpm"), after.pattern_tempo[p] / 10.0);
        ++report.tempos;
    }
}

} // namespace melodee
