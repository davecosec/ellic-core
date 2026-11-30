// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include "melodee/shell/xpj_document.h"
#include <map>
#include <string>
#include <string_view>
#include <vector>

// An older MPC Sample project brought up to the layout the stock app writes, as the stock app does when it opens one
// (Purist, docs/PLAN.md phase 1: what its SAVE writes is the stock app's version, not the file's). The layout comes
// from a schema made from the stock app's own files (sample-purist tools/xpj/make_schema.py):
//   - every object's members in the stock app's order, members it no longer writes dropped;
//   - every object's `version` as the stock app writes it;
//   - a member an older file lacks given the value the stock app gives it;
// and the stock app 1.4.0.8's own changes to projects of data version 27 (app 0.1.0) and 28 (1.0 to 1.3) on top,
// found from its upgrades of 14 projects (xpj_upgrade.cpp). Numbers nothing changes keep their text. What the stock
// app reads again from the WAV files (a sample's tempo, its load path) and its state at the time (MIDI ports, the
// mode it opened in) stays as the file had it; so do plug-in states, which the stock app reads in their older form.
// Plain data, no JUCE: for the store and the host tests.
namespace melodee::xpj {

struct UpgradeSchema {
    struct Layout {
        std::vector<std::string> keys;                          // the members, in order
        bool has_version = false;
        Value version;                                          // what the object's `version` becomes
        std::vector<std::pair<std::string, Value>> defaults;    // what a member a file lacks is given
    };
    std::string app;                     // the app version it writes ("1.4.0.8")
    int64_t data_version = 0;            // data.version in it (31)
    std::map<std::string, Layout> layouts; // by path: "" the root, ".data", ".data.tracks[]" (array items as [])
};

// The schema's text (an MPC-style document: five header lines, then {"patterns": [{"path", "keys", "version",
// "defaults"}...]}). Empty on success, else why not.
std::string read_schema(std::string_view text, UpgradeSchema& out);
// An MPC Sample project older than the schema (data.version below the schema's).
bool needs_upgrade(const Document& document, const UpgradeSchema& schema);
// Brings `document` up to the schema in place: true when it did, false (untouched) when there was nothing to do.
bool upgrade(Document& document, const UpgradeSchema& schema);

} // namespace melodee::xpj
