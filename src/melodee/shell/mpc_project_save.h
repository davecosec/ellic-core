// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/model/project.h"
#include "melodee/shell/mpc_project.h"
#include "melodee/shell/xpj_document.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// A Melodee project read from an MPC Sample project (shell/mpc_project.h, with its MpcProjectMap) written back into
// that project's own text (shell/xpj_document.h): only what changed since it was read, each part where it came from,
// so the rest of the file stays as the MPC wrote it. Written: a kit pad's level, pan, tune, region, Note On, loop,
// reverse, mute group, mono, envelopes, velocity sense, filter, filter envelope and warp; a WAV file put on a pad (its
// layer, its slice, the project's samples list; the file itself is for the caller to copy into the project's data
// folder); a kit track's level, pan, mute and solo; the tempo (the project's or each sequence's); a kit track's notes
// and its sequences' lengths, a sequence made in the MPC's own shape the first time a pattern has notes. `map` follows
// what was written. A change the file has no place for here (a new track, a step lock) is counted, not written.
// Plain data: no JUCE, for the shell and the host tests.
namespace melodee {

struct MpcSave {
    unsigned pads = 0, tracks = 0, patterns = 0, tempos = 0, sequences = 0; // parts written; sequences: made
    unsigned left_out = 0; // changes not written: no place for them in the file yet
    std::vector<std::string> copy; // sample files put on pads: to copy into the project's data folder (by file name)
};

// `frames`: a WAV file's length in frames (for a pad's slice that runs to the end); none: 0.
void save_into_mpc_project(xpj::Document& document, MpcProjectMap& map, const Project& before, const PatternBank& before_patterns,
                           const Project& after, const PatternBank& after_patterns, MpcSave& report,
                           const std::function<uint32_t(const std::string&)>& frames = {});

} // namespace melodee
