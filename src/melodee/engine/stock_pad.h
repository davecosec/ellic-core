// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
#include <array>
#include <cmath>
#include <cstdint>

// A pad's sound as the stock MPC Sample 1.4.0.8 app plays it, for sample-purist's Purist (its docs/PLAN.md, "a pad's
// sound"; the stock app's machine code and its takes, reference/session-1/FINDINGS.md "A pad's sound"). Melodee does
// not use it: SamplerEngine::set_stock() and EngineHost::use_stock_pads() switch it on.
//
// The filter is the stock app's pad filter (its FilterS80): the cutoff 0..1 is 20 Hz x 1000^cutoff (to the lower of
// 20 kHz and half the rate) through a table of 1025 points read with a straight line between them. The 2- and 4-pole
// types are a state-variable filter run twice a frame, the input of the first half step for most of them the mean of
// the frame and the half step before; the coefficients glide to a new cutoff frame by frame. Classic is the 2-pole
// low pass with its own Q. The one-pole high pass is the stock app's filter type 6, which its Filter page shows as Off.
namespace melodee::stock {

enum class FilterKind : uint8_t { Off, Classic, Lp2, Lp4, Hp2, Hp4, Bp2, Bp4, Hp1 };

struct FilterTables {
    float rate = 0;
    std::array<float, 1025> two_pole {}; // 2 tan(pi f / 2 rate): the state-variable filter's g, run at twice the rate
    std::array<float, 1025> one_pole {}; // (1 - sin w) / cos w, w = 2 pi f / rate: the one-pole high pass
    float glide = 0;                     // the coefficients' glide a frame: exp(-2 pi 1000 / (1.5 rate))
};
// The tables at `rate` (made once a rate, kept; not for the audio thread's first call at a new rate).
const FilterTables& filter_tables(float rate);
// A table read at cutoff 0..1 as the stock app reads it.
float table_at(const std::array<float, 1025>& table, float cutoff);

class Filter {
public:
    // Its type and values, the states cleared and the coefficients at once (a voice's start).
    void start(FilterKind kind, float cutoff, float reso, float rate);
    // New values (a control tick): the coefficients glide there.
    void aim(float cutoff, float reso);
    void process(float& left, float& right);
    FilterKind kind() const { return type; }
private:
    struct Side { float a1 = 0, b1 = 0, a2 = 0, b2 = 0, m = 0, x1 = 0, y = 0; };
    void coefficients(float cutoff, float reso, float& g, float& k, float& d) const;
    float run(Side& s, float x, float g, float k, float d) const;
    FilterKind type = FilterKind::Off;
    const FilterTables* tables = nullptr;
    float g = 0, k = 0, d = 0, g_to = 0, k_to = 0, d_to = 0; // now (gliding) and where to
    Side sides[2];
};

// The amp and filter envelopes' times: frames at `rate` for a value 0..1 (1 ms x 30000^value).
inline float envelope_frames(float value, float rate) { return rate / 1000.0f * std::pow(30000.0f, value); }
// A stage's curve at its time over its length, x 0..1: the rise (an attack) and the fall (a decay or release).
inline float rise(float x) { return x >= 1.0f ? 1.0f : 8.0f / 7.0f * (1.0f - std::pow(8.0f, -x)); }
inline float fall(float x) { return x >= 1.0f ? 0.0f : (8.0f * std::pow(8.0f, -x) - 1.0f) / 7.0f; }
// The pitch of `semitones` as the stock app reads a sample: in single precision.
inline float pitch_ratio(float semitones) { return std::pow(2.0f, semitones / 12.0f); }
// Pan as the stock app plays it, a balance: -50..50, the far side's gain falling straight to 0, the near one's 1.
inline float pan_left(float pan) { return pan > 0 ? (50.0f - pan) / 50.0f : 1.0f; }
inline float pan_right(float pan) { return pan < 0 ? (pan + 50.0f) / 50.0f : 1.0f; }

} // namespace melodee::stock
