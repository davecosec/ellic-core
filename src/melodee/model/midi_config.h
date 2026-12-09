// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/model/limits.h"
#include <algorithm>
#include <array>
#include <cstdint>
#include <string>

// The MPC's MIDI Config (Shift + Pad 8, parity phase 9), kept with Melodee's
// settings: which port MIDI goes in and out of, the channels, whether MIDI
// plays the pads and the pads (and patterns) send MIDI, clock sync both
// ways, MIDI Thru, Program Change to sequences or plug-ins (and out again when
// a plug-in's preset is picked) and the CV clock on SYNC OUT.
// A track may also have a channel of its own (Track::midi_channel, kept with
// the project): notes on it play that track whatever is selected, from its own
// input (Track::midi_in: any port, the jacks or USB), so each track can have a
// controller of its own. Remote: CCs on one channel select a track, launch a
// pattern on the selected track or launch a scene, the CC's value saying which,
// and one knob steps the selected track's presets. The Looper's pedal CCs
// (loop select, punch, play, stop, overdub, undo, save) work there too, each on
// the Remote channel or a channel of its own.
namespace melodee {

enum class MidiPort : uint8_t { External, Usb, Count };     // External: the 1/8" jacks (UART5); USB: USB-C (the gadget) and USB host
enum class PadMidiOut : uint8_t { Never, Always, Empty, Count }; // Empty: only notes with no sound of their own (an empty pad or track)
enum class MidiSync : uint8_t { Off, Clock, Mtc, Count };
// Where one message goes out: MIDI Config's port (pads on audio tracks, the
// clocks, Thru), or a MIDI track's own (docs/MIDI_TRACKS.md): the 1/8" jacks,
// USB-C's gadget alone, or every USB output (the gadget and USB host devices).
enum class MidiDest : uint8_t { Config, External, UsbC, AllUsb, UsbDevice, Count }; // UsbDevice: a MIDI track's named device (roadmap P4)
// Where a track with a channel of its own listens: every port, the 1/8" jacks or USB (the gadget and USB host).
enum class TrackMidiIn : uint8_t { Any, External, Usb, Count };
inline const char* track_midi_in_name(TrackMidiIn in) {
    static const char* const names[] {"Any", "External", "USB"};
    return names[unsigned(in) % unsigned(TrackMidiIn::Count)];
}
// What a Program Change in does (MidiConfig::program_change): nothing; Sequence: 1..16 launches that sequence;
// Plug-in: the plug-in of each track the message reaches loads that preset (the Bank Select CCs before it pick the
// bank of 128). Plain numbers, so 0/1 read as the off/on of older settings files.
constexpr uint8_t program_off = 0, program_sequence = 1, program_plugin = 2, program_choices = 3;
inline const char* program_change_name(unsigned value) {
    static const char* const names[] {"Off", "Sequence", "Plug-in"};
    return names[value % program_choices];
}
// How a knob sends its turns (MidiConfig::preset_knob), by the names DAWs' MIDI mapping uses: Absolute its position;
// Binary offset 64 + the step (65 one right, 63 one left); 2's complement 1 one right, 127 one left; Signed bit bit 6
// set to the left (65 one left), Signed bit 2 the other way round (65 one right).
constexpr uint8_t knob_absolute = 0, knob_binary_offset = 1, knob_twos_complement = 2, knob_signed_bit = 3,
                  knob_signed_bit_2 = 4, knob_modes = 5;
inline const char* knob_mode_name(unsigned mode) {
    static const char* const names[] {"Absolute", "Binary offset", "2's complement", "Signed bit", "Signed bit 2"};
    return names[mode % knob_modes];
}
// How a Looper pedal's press is read (MidiConfig::*_action): One tap is the
// press itself, as a footswitch has always worked; Double tap is two taps in
// the double-tap window; Hold is one press held; Tap then hold is a tap, then a
// second press held. A CC may sit on several rows with different actions, so
// one pedal can do several jobs.
enum PedalAction : uint8_t { PedalTap, PedalDoubleTap, PedalHold, PedalTapThenHold, PedalActionCount };
inline const char* pedal_action_name(unsigned action) {
    static const char* const names[] {"One tap", "Double tap", "Hold", "Tap then hold"};
    return names[action % PedalActionCount];
}
// What a Looper pedal does (MidiConfig::unit_pedal, loop_pedals): Off, or one
// of the Looper's foot-pedal jobs. Start records an empty loop or plays a
// stopped one; Clear clears that loop; Undo is the project's undo/redo, not the
// Looper's overdub-only undo. A pedal has its own CC and channel and one job for
// each gesture, so four pedals can work L1-L4 one each.
enum LooperPedalJob : uint8_t { LoopPedalNone, LoopPedalPunch, LoopPedalPlay, LoopPedalStop, LoopPedalOverdub,
                               LoopPedalUndo, LoopPedalSave, LoopPedalNext, LoopPedalStart, LoopPedalClear,
                               LooperPedalJobCount };
inline const char* looper_pedal_job_name(unsigned job) {
    static const char* const names[] {"Off", "Punch", "Play", "Stop", "Overdub", "Undo", "Save", "Next loop", "Start", "Clear"};
    return names[job % LooperPedalJobCount];
}
struct LoopPedal {
    uint8_t cc = 0, channel = 0;
    uint8_t tap = LoopPedalNone, double_tap = LoopPedalNone, hold = LoopPedalNone, tap_then_hold = LoopPedalNone;
    bool operator==(const LoopPedal& o) const {
        return cc == o.cc && channel == o.channel && tap == o.tap && double_tap == o.double_tap && hold == o.hold &&
               tap_then_hold == o.tap_then_hold;
    }
    bool operator!=(const LoopPedal& o) const { return !(*this == o); }
};

struct MidiConfig {
    MidiPort port = MidiPort::External;
    uint8_t in_channel = 0;        // 0 All, 1..16: what plays the selected track
    uint8_t out_channel = 1;       // 1..16: what the pads and patterns send on (a track's own channel wins)
    bool pad_in = true;            // MIDI notes play the pads
    PadMidiOut pad_out = PadMidiOut::Never;
    MidiSync sync_in = MidiSync::Off, sync_out = MidiSync::Off;
    bool thru = false;             // what comes in goes out again, as it came
    uint8_t program_change = program_off; // program_sequence, program_plugin: what a Program Change in does
    bool send_program = false;     // a PLUGIN track's preset picked here goes out as Bank Select + Program Change
    bool cv_out = false;           // a clock on SYNC OUT (CV_CLK_OUT)
    uint8_t cv_base = 2, cv_division = 1; // pulses a quarter: base x division (2: Volca and Pocket Operator sync)
    // Remote (from any port): 0 Off, 1..16 the channel; each CC 0 Off, else its number. The value picks the track
    // (0 = T1), the selected track's pattern (0 = A01) or the scene (0 = the first); the preset CC's turns step the
    // selected track's presets, sent as `preset_knob` says. The transport's (issue 7, a foot pedal): a press (64 or more)
    // of the play CC plays, or stops while playing; of the record CC, as Seq Record. Off until learned.
    uint8_t remote_channel = 0;
    uint8_t track_cc = 102, pattern_cc = 103, scene_cc = 104, preset_cc = 0, preset_knob = knob_binary_offset;
    uint8_t play_cc = 0, record_cc = 0;
    // Looper pedals (docs/LOOPER.md, docs/guide/midi-and-sync.md): a foot pedal's CCs on the Remote channel or on a
    // channel of their own (a channel 0 uses remote_channel). loop_cc selects a loop (1..4) or, pressed (64 up), moves
    // to the next one; next_cc is a row of its own that only moves the selected loop on; punch_cc is the Push cycle;
    // loop_play_cc plays a stopped loop at the next boundary (and cancels a queued stop); loop_stop_cc stops a playing
    // loop at the next boundary (a recording take closes on its whole bars); overdub_cc punches in or out only while a
    // loop plays; undo_cc is the project's undo/redo (Shift + Minus / Plus), not the Looper's overdub undo; save_cc
    // saves the project (its loop files beside it); clear_all_cc clears L1-L4.
    // *_action is how that row hears its CC: PedalTap, PedalDoubleTap, PedalHold or PedalTapThenHold. loop_target: 0
    // the selected loop, 1 every loop (the Looper as one unit, the default). looper_midi: Off, none of them is heard.
    // Blank until assigned, except L1's pedal below: CC 64 on channel 1, tap Start, double tap Overdub, hold Stop,
    // tap then hold Clear.
    bool looper_midi = true;
    uint8_t loop_cc = 0, next_cc = 0, punch_cc = 0, loop_play_cc = 0, loop_stop_cc = 0, overdub_cc = 0, undo_cc = 0,
            save_cc = 0, clear_all_cc = 0;
    uint8_t loop_channel = 0, next_channel = 0, punch_channel = 0, play_channel = 0, stop_channel = 0,
            overdub_channel = 0, undo_channel = 0, save_channel = 0, clear_all_channel = 0;
    uint8_t loop_action = PedalTap, next_action = PedalTap, punch_action = PedalTap, play_action = PedalTap,
            stop_action = PedalTap, overdub_action = PedalTap, undo_action = PedalTap, save_action = PedalTap,
            clear_all_action = PedalTap;
    uint8_t loop_target = 1;
    // One pedal for the Looper as a unit (all loops, or the selected with loop_target), blank until assigned.
    LoopPedal unit_pedal {};
    // A pedal of one loop of its own, blank except L1: tap Start, double tap Overdub, hold Stop, tap then hold Clear.
    // L2-L4 stay blank, so one pedal starts one loop; more can be spread later.
    std::array<LoopPedal, loop_tracks> loop_pedals {
        LoopPedal {64, 1, LoopPedalStart, LoopPedalOverdub, LoopPedalStop, LoopPedalClear}};
    unsigned cv_ppqn() const { return unsigned(cv_base) * cv_division; }
    bool operator==(const MidiConfig& o) const {
        return port == o.port && in_channel == o.in_channel && out_channel == o.out_channel && pad_in == o.pad_in &&
               pad_out == o.pad_out && sync_in == o.sync_in && sync_out == o.sync_out && thru == o.thru &&
               program_change == o.program_change && send_program == o.send_program && cv_out == o.cv_out && cv_base == o.cv_base && cv_division == o.cv_division &&
               remote_channel == o.remote_channel && track_cc == o.track_cc && pattern_cc == o.pattern_cc && scene_cc == o.scene_cc &&
               preset_cc == o.preset_cc && preset_knob == o.preset_knob && play_cc == o.play_cc && record_cc == o.record_cc &&
               loop_cc == o.loop_cc && next_cc == o.next_cc && punch_cc == o.punch_cc && loop_play_cc == o.loop_play_cc &&
               loop_stop_cc == o.loop_stop_cc && overdub_cc == o.overdub_cc && undo_cc == o.undo_cc &&
               save_cc == o.save_cc && clear_all_cc == o.clear_all_cc && loop_channel == o.loop_channel &&
               next_channel == o.next_channel && punch_channel == o.punch_channel && play_channel == o.play_channel &&
               stop_channel == o.stop_channel && overdub_channel == o.overdub_channel && undo_channel == o.undo_channel &&
               save_channel == o.save_channel && clear_all_channel == o.clear_all_channel &&
               loop_action == o.loop_action && next_action == o.next_action && punch_action == o.punch_action &&
               play_action == o.play_action && stop_action == o.stop_action && overdub_action == o.overdub_action &&
               undo_action == o.undo_action && save_action == o.save_action && clear_all_action == o.clear_all_action &&
               looper_midi == o.looper_midi && loop_target == o.loop_target && unit_pedal == o.unit_pedal &&
               loop_pedals == o.loop_pedals;
    }
    bool operator!=(const MidiConfig& o) const { return !(*this == o); }
};

// A looper pedal's channel: its own, or the Remote channel when it has none.
inline uint8_t looper_pedal_channel(const MidiConfig& m, uint8_t channel) { return channel ? channel : m.remote_channel; }

inline const char* midi_port_name(MidiPort p) { return p == MidiPort::Usb ? "USB" : "External"; }
inline const char* pad_midi_out_name(PadMidiOut p) {
    static const char* const names[] {"Never", "Always", "Empty"};
    return names[unsigned(p) % unsigned(PadMidiOut::Count)];
}
inline const char* midi_sync_name(MidiSync s) {
    static const char* const names[] {"Off", "MIDI Clock", "MTC"};
    return names[unsigned(s) % unsigned(MidiSync::Count)];
}
inline std::string midi_channel_text(unsigned channel, const char* zero) { return channel ? std::to_string(channel) : std::string(zero); }
inline const char* loop_target_name(unsigned target) { return target ? "All loops" : "One loop"; }

// The settings file's keys (new keys only: older files load the defaults).
template <class Out> void write_midi_config(Out& out, const MidiConfig& m) {
    out << "midi_port=" << int(m.port) << "\nmidi_in_channel=" << int(m.in_channel) << "\nmidi_out_channel=" << int(m.out_channel)
        << "\npad_midi_in=" << int(m.pad_in) << "\npad_midi_out=" << int(m.pad_out) << "\nmidi_sync_in=" << int(m.sync_in)
        << "\nmidi_sync_out=" << int(m.sync_out) << "\nmidi_thru=" << int(m.thru) << "\nprogram_change=" << int(m.program_change)
        << "\nsend_program_change=" << int(m.send_program)
        << "\ncv_out=" << int(m.cv_out) << "\ncv_base=" << int(m.cv_base) << "\ncv_division=" << int(m.cv_division)
        << "\nremote_channel=" << int(m.remote_channel) << "\nremote_track_cc=" << int(m.track_cc)
        << "\nremote_pattern_cc=" << int(m.pattern_cc) << "\nremote_scene_cc=" << int(m.scene_cc)
        << "\nremote_preset_cc=" << int(m.preset_cc) << "\nremote_preset_knob=" << int(m.preset_knob)
        << "\nremote_play_cc=" << int(m.play_cc) << "\nremote_record_cc=" << int(m.record_cc)
        << "\nremote_loop_cc=" << int(m.loop_cc) << "\nremote_next_cc=" << int(m.next_cc) << "\nremote_punch_cc=" << int(m.punch_cc)
        << "\nremote_loop_play_cc=" << int(m.loop_play_cc) << "\nremote_loop_stop_cc=" << int(m.loop_stop_cc)
        << "\nremote_overdub_cc=" << int(m.overdub_cc) << "\nremote_undo_cc=" << int(m.undo_cc)
        << "\nremote_save_cc=" << int(m.save_cc) << "\nremote_clear_all_cc=" << int(m.clear_all_cc)
        << "\nremote_loop_channel=" << int(m.loop_channel)
        << "\nremote_next_channel=" << int(m.next_channel) << "\nremote_punch_channel=" << int(m.punch_channel)
        << "\nremote_loop_play_channel=" << int(m.play_channel)
        << "\nremote_loop_stop_channel=" << int(m.stop_channel) << "\nremote_overdub_channel=" << int(m.overdub_channel)
        << "\nremote_undo_channel=" << int(m.undo_channel) << "\nremote_save_channel=" << int(m.save_channel)
        << "\nremote_clear_all_channel=" << int(m.clear_all_channel)
        << "\nremote_loop_action=" << int(m.loop_action) << "\nremote_next_action=" << int(m.next_action)
        << "\nremote_punch_action=" << int(m.punch_action) << "\nremote_loop_play_action=" << int(m.play_action)
        << "\nremote_loop_stop_action=" << int(m.stop_action) << "\nremote_overdub_action=" << int(m.overdub_action)
        << "\nremote_undo_action=" << int(m.undo_action) << "\nremote_save_action=" << int(m.save_action)
        << "\nremote_clear_all_action=" << int(m.clear_all_action)
        << "\nremote_looper_midi=" << int(m.looper_midi) << "\nremote_loop_target=" << int(m.loop_target);
    out << "\nunit_pedal_cc=" << int(m.unit_pedal.cc) << "\nunit_pedal_channel=" << int(m.unit_pedal.channel)
        << "\nunit_pedal_tap=" << int(m.unit_pedal.tap) << "\nunit_pedal_double=" << int(m.unit_pedal.double_tap)
        << "\nunit_pedal_hold=" << int(m.unit_pedal.hold) << "\nunit_pedal_tap_hold=" << int(m.unit_pedal.tap_then_hold);
    for (unsigned n = 0; n < loop_tracks; ++n) {
        const auto& p = m.loop_pedals[n];
        out << "\nloop" << n + 1 << "_pedal_cc=" << int(p.cc) << "\nloop" << n + 1 << "_pedal_channel=" << int(p.channel)
            << "\nloop" << n + 1 << "_pedal_tap=" << int(p.tap) << "\nloop" << n + 1 << "_pedal_double=" << int(p.double_tap)
            << "\nloop" << n + 1 << "_pedal_hold=" << int(p.hold) << "\nloop" << n + 1 << "_pedal_tap_hold=" << int(p.tap_then_hold);
    }
    out << '\n';
}
// One key=value; false when the key is not MIDI Config's.
inline bool read_midi_config(MidiConfig& m, const std::string& key, int value) {
    auto clamp = [](int v, int lo, int hi) { return std::clamp(v, lo, hi); };
    if (key == "midi_port") m.port = MidiPort(clamp(value, 0, int(MidiPort::Count) - 1));
    else if (key == "midi_in_channel") m.in_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "midi_out_channel") m.out_channel = uint8_t(clamp(value, 1, 16));
    else if (key == "pad_midi_in") m.pad_in = value != 0;
    else if (key == "pad_midi_out") m.pad_out = PadMidiOut(clamp(value, 0, int(PadMidiOut::Count) - 1));
    else if (key == "midi_sync_in") m.sync_in = MidiSync(clamp(value, 0, int(MidiSync::Count) - 1));
    else if (key == "midi_sync_out") m.sync_out = MidiSync(clamp(value, 0, int(MidiSync::Count) - 1));
    else if (key == "midi_thru") m.thru = value != 0;
    else if (key == "program_change") m.program_change = uint8_t(clamp(value, 0, program_choices - 1));
    else if (key == "send_program_change") m.send_program = value != 0;
    else if (key == "cv_out") m.cv_out = value != 0;
    else if (key == "cv_base") m.cv_base = uint8_t(clamp(value, 1, 8));
    else if (key == "cv_division") m.cv_division = uint8_t(clamp(value, 1, 24));
    else if (key == "remote_channel") m.remote_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_track_cc") m.track_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_pattern_cc") m.pattern_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_scene_cc") m.scene_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_preset_cc") m.preset_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_preset_knob") m.preset_knob = uint8_t(clamp(value, 0, knob_modes - 1));
    else if (key == "remote_play_cc") m.play_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_record_cc") m.record_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_loop_cc") m.loop_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_next_cc") m.next_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_punch_cc") m.punch_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_loop_play_cc") m.loop_play_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_loop_stop_cc") m.loop_stop_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_overdub_cc") m.overdub_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_undo_cc") m.undo_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_save_cc") m.save_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_clear_all_cc") m.clear_all_cc = uint8_t(clamp(value, 0, 127));
    else if (key == "remote_loop_channel") m.loop_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_next_channel") m.next_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_punch_channel") m.punch_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_loop_play_channel") m.play_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_loop_stop_channel") m.stop_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_overdub_channel") m.overdub_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_undo_channel") m.undo_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_save_channel") m.save_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_clear_all_channel") m.clear_all_channel = uint8_t(clamp(value, 0, 16));
    else if (key == "remote_loop_action") m.loop_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_next_action") m.next_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_punch_action") m.punch_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_loop_play_action") m.play_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_loop_stop_action") m.stop_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_overdub_action") m.overdub_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_undo_action") m.undo_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_save_action") m.save_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_clear_all_action") m.clear_all_action = uint8_t(clamp(value, 0, PedalActionCount - 1));
    else if (key == "remote_looper_midi") m.looper_midi = value != 0;
    else if (key == "remote_loop_target") m.loop_target = uint8_t(clamp(value, 0, 1));
    else if (key == "unit_pedal_cc") m.unit_pedal.cc = uint8_t(clamp(value, 0, 127));
    else if (key == "unit_pedal_channel") m.unit_pedal.channel = uint8_t(clamp(value, 0, 16));
    else if (key == "unit_pedal_tap") m.unit_pedal.tap = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
    else if (key == "unit_pedal_double") m.unit_pedal.double_tap = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
    else if (key == "unit_pedal_hold") m.unit_pedal.hold = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
    else if (key == "unit_pedal_tap_hold") m.unit_pedal.tap_then_hold = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
    else {
        for (unsigned n = 0; n < loop_tracks; ++n) {
            const std::string prefix = "loop" + std::to_string(n + 1) + "_pedal_";
            if (key.compare(0, prefix.size(), prefix) != 0) continue;
            const std::string field = key.substr(prefix.size());
            auto& p = m.loop_pedals[n];
            if (field == "cc") p.cc = uint8_t(clamp(value, 0, 127));
            else if (field == "channel") p.channel = uint8_t(clamp(value, 0, 16));
            else if (field == "tap") p.tap = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
            else if (field == "double") p.double_tap = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
            else if (field == "hold") p.hold = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
            else if (field == "tap_hold") p.tap_then_hold = uint8_t(clamp(value, 0, LooperPedalJobCount - 1));
            else return false;
            return true;
        }
        return false;
    }
    return true;
}

} // namespace melodee
