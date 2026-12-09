// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/shell/midi_route.h"
#include "melodee/model/sampler.h"
#include "melodee/model/scales.h"
#include <algorithm>
#include <cmath>

namespace melodee {

bool port_is(MidiPort port, const std::string& driver, bool surface) {
    if (surface) return false;
    bool external = driver == "SerialMIDI";
    return port == MidiPort::External ? external : !external;
}

bool dest_is(MidiDest dest, MidiPort config, const std::string& driver, bool surface) {
    if (surface) return false;
    switch (dest) {
    case MidiDest::External: return driver == "SerialMIDI";
    case MidiDest::UsbC: return driver == "MIDI Gadget";
    case MidiDest::AllUsb: return driver != "SerialMIDI";
    case MidiDest::UsbDevice: return driver != "SerialMIDI" && driver != "MIDI Gadget"; // the device by name is MidiIo's to find
    default: return port_is(config, driver, surface);
    }
}

uint16_t note_tracks(const MidiConfig& config, const std::array<uint8_t, track_count>& own, unsigned selected, unsigned channel) {
    return note_tracks(config, own, 0xffff, selected, channel, true);
}

uint16_t note_tracks(const MidiConfig& config, const std::array<uint8_t, track_count>& own, uint16_t heard, unsigned selected,
                     unsigned channel, bool config_port) {
    uint16_t tracks = 0;
    for (unsigned t = 0; t < track_count; ++t)
        if (own[t] && own[t] == channel && ((heard >> t) & 1)) tracks = uint16_t(tracks | (1u << t));
    if (tracks) return tracks; // a channel a track has taken is that track's (from the ports it listens on)
    if (config_port && (config.in_channel == 0 || config.in_channel == channel)) tracks = uint16_t(1u << (selected % track_count));
    return tracks;
}

bool track_hears(TrackMidiIn in, const std::string& driver, bool surface) {
    if (surface) return false;
    switch (in) {
    case TrackMidiIn::External: return driver == "SerialMIDI";
    case TrackMidiIn::Usb: return driver != "SerialMIDI";
    default: return true;
    }
}

namespace {
RemoteJob::Kind pedal_kind(uint8_t job) {
    using K = RemoteJob::Kind;
    switch (LooperPedalJob(job % LooperPedalJobCount)) {
    case LoopPedalStart: return K::LoopStart;
    case LoopPedalPunch: return K::Punch;
    case LoopPedalPlay: return K::LoopPlay;
    case LoopPedalStop: return K::LoopStop;
    case LoopPedalOverdub: return K::Overdub;
    case LoopPedalClear: return K::LoopClear;
    case LoopPedalUndo: return K::HistoryUndo;
    case LoopPedalSave: return K::Save;
    case LoopPedalNext: return K::LoopNext;
    default: return K::None;
    }
}
} // namespace

PedalJobs looper_pedal_jobs(const MidiConfig& config, unsigned channel, unsigned cc) {
    using K = RemoteJob::Kind;
    PedalJobs out;
    if (!config.looper_midi || !cc) return out;
    auto add = [&](uint8_t own_cc, uint8_t own_channel, uint8_t action, K kind, int loop = -1) {
        if (own_cc != cc || channel != unsigned(looper_pedal_channel(config, own_channel))) return;
        if (out.count < pedal_jobs_max)
            out.jobs[out.count++] = RemoteJob {kind, 0, PedalAction(action % PedalActionCount), loop};
    };
    add(config.loop_cc, config.loop_channel, config.loop_action, K::LoopNext);
    add(config.next_cc, config.next_channel, config.next_action, K::LoopNext);
    add(config.punch_cc, config.punch_channel, config.punch_action, K::Punch);
    add(config.loop_play_cc, config.play_channel, config.play_action, K::LoopPlay);
    add(config.loop_stop_cc, config.stop_channel, config.stop_action, K::LoopStop);
    add(config.overdub_cc, config.overdub_channel, config.overdub_action, K::Overdub);
    add(config.undo_cc, config.undo_channel, config.undo_action, K::HistoryUndo);
    add(config.save_cc, config.save_channel, config.save_action, K::Save);
    add(config.clear_all_cc, config.clear_all_channel, config.clear_all_action, K::LoopClearAll);
    // The unit pedal: its CC and channel, and what its four gestures do to the Looper as a unit.
    {
        const auto& p = config.unit_pedal;
        if (p.cc == cc && channel == unsigned(looper_pedal_channel(config, p.channel))) {
            const uint8_t jobs[] {p.tap, p.double_tap, p.hold, p.tap_then_hold};
            for (unsigned g = 0; g < 4; ++g) {
                const RemoteJob::Kind kind = pedal_kind(jobs[g]);
                if (kind == K::None) continue;
                if (out.count < pedal_jobs_max)
                    out.jobs[out.count++] = RemoteJob {kind, 0, PedalAction(g), -1};
            }
        }
    }
    // Each loop's own pedal: its CC and channel, and what its four gestures do to that loop.
    for (unsigned n = 0; n < loop_tracks; ++n) {
        const auto& p = config.loop_pedals[n];
        if (p.cc != cc || channel != unsigned(looper_pedal_channel(config, p.channel))) continue;
        const uint8_t jobs[] {p.tap, p.double_tap, p.hold, p.tap_then_hold};
        for (unsigned g = 0; g < 4; ++g) {
            const RemoteJob::Kind kind = pedal_kind(jobs[g]);
            if (kind == K::None) continue;
            if (out.count < pedal_jobs_max)
                out.jobs[out.count++] = RemoteJob {kind, 0, PedalAction(g), int(n)};
        }
    }
    return out;
}

RemoteJob remote_cc(const MidiConfig& config, unsigned channel, unsigned cc, unsigned value) {
    using K = RemoteJob::Kind;
    if (!cc) return {};
    auto press = [value](K kind, PedalAction action = PedalTap) {
        return value >= 64 ? RemoteJob {kind, 0, action} : RemoteJob {K::Ignored, 0};
    };
    // The Looper's pedals first (docs/LOOPER.md): each row has its own channel (0: the Remote channel), so one
    // pedal can sit on another channel than the rest. loop_cc picks a loop by value 1-4, or a press moves on.
    if (config.looper_midi) {
        auto on = [&](uint8_t own) { return channel == unsigned(looper_pedal_channel(config, own)); };
        if (cc == config.loop_cc && on(config.loop_channel)) {
            if (value >= 64) return press(K::LoopNext, PedalAction(config.loop_action % PedalActionCount));
            if (value >= 1 && value <= loop_tracks) return RemoteJob {K::Loop, unsigned(value - 1)};
            return RemoteJob {K::Ignored, 0};
        }
        if (cc == config.next_cc && on(config.next_channel))
            return press(K::LoopNext, PedalAction(config.next_action % PedalActionCount));
        if (cc == config.punch_cc && on(config.punch_channel)) return press(K::Punch, PedalAction(config.punch_action % PedalActionCount));
        if (cc == config.loop_play_cc && on(config.play_channel)) return press(K::LoopPlay, PedalAction(config.play_action % PedalActionCount));
        if (cc == config.loop_stop_cc && on(config.stop_channel)) return press(K::LoopStop, PedalAction(config.stop_action % PedalActionCount));
        if (cc == config.overdub_cc && on(config.overdub_channel)) return press(K::Overdub, PedalAction(config.overdub_action % PedalActionCount));
        if (cc == config.undo_cc && on(config.undo_channel)) return press(K::HistoryUndo, PedalAction(config.undo_action % PedalActionCount));
        if (cc == config.save_cc && on(config.save_channel)) return press(K::Save, PedalAction(config.save_action % PedalActionCount));
        if (cc == config.clear_all_cc && on(config.clear_all_channel))
            return press(K::LoopClearAll, PedalAction(config.clear_all_action % PedalActionCount));
        // The unit pedal, then a loop's own pedal: taken as remote too, so a port that is not MIDI Config's lets both through.
        {
            const auto& p = config.unit_pedal;
            if (p.cc == cc && channel == unsigned(looper_pedal_channel(config, p.channel))) {
                if (value < 64) return RemoteJob {K::Ignored, 0};
                const uint8_t jobs[] {p.tap, p.double_tap, p.hold, p.tap_then_hold};
                for (unsigned g = 0; g < 4; ++g) {
                    const RemoteJob::Kind kind = pedal_kind(jobs[g]);
                    if (kind != K::None) return RemoteJob {kind, 0, PedalAction(g), -1};
                }
                return RemoteJob {K::Ignored, 0};
            }
        }
        for (unsigned n = 0; n < loop_tracks; ++n) {
            const auto& p = config.loop_pedals[n];
            if (p.cc != cc || channel != unsigned(looper_pedal_channel(config, p.channel))) continue;
            if (value < 64) return RemoteJob {K::Ignored, 0};
            const uint8_t jobs[] {p.tap, p.double_tap, p.hold, p.tap_then_hold};
            for (unsigned g = 0; g < 4; ++g) {
                const RemoteJob::Kind kind = pedal_kind(jobs[g]);
                if (kind != K::None) return RemoteJob {kind, 0, PedalAction(g), int(n)};
            }
            return RemoteJob {K::Ignored, 0};
        }
    }
    if (!config.remote_channel || channel != config.remote_channel) return {};
    if (cc == config.track_cc) return value < track_count ? RemoteJob {K::Track, value} : RemoteJob {K::Ignored, 0};
    if (cc == config.pattern_cc) return value < pattern_count ? RemoteJob {K::Pattern, value} : RemoteJob {K::Ignored, 0};
    if (cc == config.scene_cc) return value < pattern_count ? RemoteJob {K::Scene, value} : RemoteJob {K::Ignored, 0};
    // The transport's (issue 7): a press, 64 or more; its let go (below 64) taken and nothing done.
    if (cc == config.play_cc) return press(K::Play);
    if (cc == config.record_cc) return press(K::Record);
    return {};
}

int note_key(const Track& track, int note, bool every_key) {
    if (note < 0 || note > 127) return -1;
    if (track.engine == EngineKind::Sampler) return every_key || note >= int(sampler_first_note) ? note : -1;
    return note;
}

int levels_key(const Track& track, int key, bool instrument, int root) {
    if (track.engine != EngineKind::Sampler || !track.levels || track.arp || track.repeat || key < 0 || key > 127) return -1;
    const unsigned kit = track.levels_pad % sampler_pads;
    const auto& pad = track.pads[kit];
    if (!pad.used()) return -1;
    return pad_note(int(sampler_first_note + kit), levels_key_semitones(track, key, instrument, root));
}

int levels_key_semitones(const Track& track, int key, bool instrument, int root) {
    // Issue 43: an instrument keeps its Semi on the keys, as its pads do under Scale, Tune and Chords; only Zones,
    // whose pads play its keys themselves, undoes it.
    const bool zones = instrument && LevelsKind(track.levels_kind % unsigned(LevelsKind::Count)) == LevelsKind::Zones;
    return key - 60 - (zones ? int(track.pads[track.levels_pad % sampler_pads].pitch) : instrument ? 0 : root);
}

void ClockFollower::pulse(uint64_t ns) {
    if (count && ns - stamps[(count - 1) % stamps.size()] > 250000000ull) count = 0; // a pause: start over
    stamps[count % stamps.size()] = ns;
    ++count;
}

unsigned ClockFollower::tempo_tenths() const {
    if (count < 13) return 0; // a dozen intervals first: USB brings pulses in bunches
    unsigned n = std::min<unsigned>(count, unsigned(stamps.size()));
    uint64_t first = stamps[(count - n) % stamps.size()], last = stamps[(count - 1) % stamps.size()];
    if (last <= first) return 0;
    double interval = double(last - first) / double(n - 1); // ns a pulse
    double bpm = 60e9 / (interval * 24);
    return unsigned(std::clamp(bpm * 10 + 0.5, 300.0, 3000.0));
}

unsigned ClockFollower::jitter_us() const {
    if (count < 13) return 0;
    unsigned n = std::min<unsigned>(count, unsigned(stamps.size()));
    double sum = 0, sum2 = 0;
    for (unsigned k = 1; k < n; ++k) {
        double d = double(stamps[(count - k) % stamps.size()] - stamps[(count - k - 1) % stamps.size()]);
        sum += d; sum2 += d * d;
    }
    double mean = sum / (n - 1);
    return unsigned(std::sqrt(std::max(0.0, sum2 / (n - 1) - mean * mean)) / 1000 + 0.5);
}

} // namespace melodee
