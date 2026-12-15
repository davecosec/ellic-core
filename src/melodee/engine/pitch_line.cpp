// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/pitch_line.h"
#include "melodee/engine/fft.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <limits>

// The line: at each step the periods the sound might have, by YIN's
// cumulative difference (de Cheveigné and Kawahara, 2002), and through them
// the path that jumps least (Viterbi). The notes: a second path through
// silence and, for every third of a semitone, a note's loose start and its
// steady part, so a glide or a vibrato stays one note and a new pitch held, or
// a fresh attack, begins another.
// Measured on vocadito's singing, on clips none of the numbers here were
// chosen on: F 0.74 (key, within 50 ms); two people who marked the same clips
// agree 0.72.
namespace melodee {
namespace {

using Complex = std::complex<float>;
constexpr double rate = 22050;
constexpr unsigned choices = 6;                       // periods kept a step
constexpr double none = 1e9, jump_cost = 0.12, voice_cost = 0.25, octave_cost = 0.02, unvoiced_cost = 0.3;
constexpr double gate_db = 55, sure_db = 40;          // under the loudest: not looked at; a sure note
constexpr double loose = 2, steady = 0.6;             // semitones the pitch strays by at a note's start and after it
constexpr double fresh = 9, attack_help = 2.5;        // what a new note costs, and what each dB of an attack takes off it
constexpr double least_rise = 2, least_seconds = 0.05, early = 0.01;
constexpr int thirds = 3;
constexpr int quarters = 4, reach = 8;                 // between whole periods: steps, and frames to each side read for one

double key_of(double hz) { return 69 + 12 * std::log2(hz / 440); }
bool stopped(const HearStatus* status) { return status && status->stop.load(std::memory_order_relaxed); }
float loudest_of(const std::vector<float>& db) { // near enough: a click is not the loudest
    std::vector<float> ranked(db);
    const size_t at = std::min(ranked.size() - 1, size_t(double(ranked.size()) * 0.98));
    std::nth_element(ranked.begin(), ranked.begin() + long(at), ranked.end());
    return ranked[at];
}

} // namespace

PitchLine pitch_line(const std::vector<float>& x, float lowest_hz, float highest_hz, HearStatus* status) {
    PitchLine out;
    out.lowest_hz = lowest_hz; out.highest_hz = highest_hz;
    const unsigned longest = unsigned(rate / lowest_hz) + 2, stretch = longest + reach + 1, window = std::max(768u, unsigned(2.5 * rate / lowest_hz));
    const size_t steps = x.size() / PitchLine::step;
    if (!steps) return out;
    unsigned size = 1;
    while (size < 2 * window + stretch) size <<= 1;
    std::vector<Complex> twiddle(size / 2), a(size), b(size);
    for (unsigned k = 0; k < size / 2; ++k) twiddle[k] = std::polar(1.0f, float(-2 * M_PI * k / size));
    const long lead = long(window / 2 + longest / 2);
    auto value = [&](long n) { return n >= 0 && size_t(n) < x.size() ? x[size_t(n)] : 0.0f; };
    struct Step { std::array<float, choices> key {}, cost {}; unsigned count = 0; };
    std::vector<Step> found(steps);
    std::vector<float> difference(longest), scale(longest);
    std::vector<double> energy(window + stretch + 1);
    std::array<std::array<float, 2 * reach>, quarters> between {}; // a windowed sinc at each quarter
    for (int q = 0; q < quarters; ++q)
        for (int n = 0; n < 2 * reach; ++n) {
            const double off = n - (reach - 1) - q / double(quarters), w = std::cos(M_PI * off / (2 * reach + 1));
            between[size_t(q)][size_t(n)] = float((off == 0 ? 1 : std::sin(M_PI * off) / (M_PI * off)) * w * w);
        }
    out.db.resize(steps);
    for (size_t t = 0; t < steps; ++t) {
        if (!(t & 63) && stopped(status)) return {};
        const long from = long(t * PitchLine::step) - lead;
        for (unsigned n = 0; n < window + stretch; ++n) energy[n + 1] = energy[n] + double(value(from + n)) * value(from + n);
        const double own = energy[window];
        out.db[t] = float(10 * std::log10(own / window + 1e-12));
        if (own <= 1e-9 * window) continue; // silence
        // The window against the longer stretch, both through one transform.
        for (unsigned n = 0; n < size; ++n) a[n] = Complex(n < window ? value(from + n) : 0.0f, n < window + stretch ? value(from + n) : 0.0f);
        fft(a, twiddle);
        for (unsigned n = 0; n < size; ++n) {
            const Complex p = a[n], q = std::conj(a[(size - n) & (size - 1)]), one = (p + q) * 0.5f, twice = p - q;
            const Complex two(twice.imag() * 0.5f, -twice.real() * 0.5f);
            b[n] = std::conj(two * std::conj(one)); // conjugated, so the same transform goes back
        }
        fft(b, twiddle);
        auto apart = [&](unsigned k, double alike) { return std::max(0.0, own + energy[k + window] - energy[k] - 2 * alike); };
        double sum = 0;
        difference[0] = 1;
        for (unsigned k = 1; k < longest; ++k) {
            const double d = apart(k, b[k].real() / size);
            sum += d;
            scale[k] = float(k / std::max(sum, 1e-9));
            difference[k] = float(d * scale[k]);
        }
        Step& step = found[t];
        for (unsigned k = std::max(unsigned(reach) + 1, unsigned(rate / highest_hz)); k + 1 < longest; ++k) {
            const float d = difference[k];
            if (!(d < difference[k - 1] && d <= difference[k + 1] && d < 0.6f)) continue;
            // The dip itself lies between two whole periods, and a bright high note's is narrower than one frame: read
            // only at whole ones, the note an octave down, whose period is twice as long, would win.
            std::array<float, 2 * quarters + 1> near {};
            for (int q = -quarters; q <= quarters; ++q) {
                const unsigned whole = k - (q < 0), part = unsigned(q < 0 ? q + quarters : q) % quarters, first = (q == quarters ? k + 1 : whole) - (reach - 1);
                float alike = 0;
                for (unsigned n = 0; n < 2 * reach; ++n) alike += b[first + n].real() * between[part][n];
                near[size_t(q + quarters)] = float(apart(q * 2 > quarters ? k + 1 : q * 2 < -quarters ? k - 1 : k, alike / size) * scale[k]);
            }
            const size_t lowest = size_t(std::min_element(near.begin() + 1, near.end() - 1) - near.begin());
            const float before = near[lowest - 1], after = near[lowest + 1], curve = before - 2 * near[lowest] + after;
            const float bend = curve <= 0 ? 0 : std::clamp(0.5f * (before - after) / curve, -0.5f, 0.5f);
            const float dip = std::max(0.0f, near[lowest] - 0.25f * (before - after) * bend);
            const float key = float(key_of(rate / (k + (float(lowest) - quarters + bend) / quarters)));
            // A steady high note dips as far at every multiple of its period, more than are kept: the highest key is it.
            const float cost = dip + float(octave_cost) * (84 - key) / 12;
            unsigned into = step.count;
            if (into == choices) {
                into = unsigned(std::max_element(step.cost.begin(), step.cost.end()) - step.cost.begin());
                if (step.cost[into] <= cost) continue;
            } else ++step.count;
            step.key[into] = key;
            step.cost[into] = cost;
        }
    }
    const double floor = std::max(loudest_of(out.db) - gate_db, -70.0);
    std::vector<std::array<uint8_t, choices + 1>> back(steps);
    std::array<double, choices + 1> cost {}, next {};
    for (size_t t = 0; t < steps; ++t) {
        const bool quiet = out.db[t] < floor;
        for (unsigned k = 0; k <= choices; ++k) {
            double here = none;
            if (k == choices) here = quiet ? 0 : unvoiced_cost;
            else if (k < found[t].count) here = found[t].cost[k] + (quiet ? 1 : 0);
            double best = none;
            unsigned from = choices;
            if (here < none)
                for (unsigned j = 0; j <= choices; ++j) {
                    double step = 0;
                    if (t) {
                        if (cost[j] >= none) continue;
                        step = j == choices && k == choices ? 0 : j == choices || k == choices ? voice_cost
                             : std::min(jump_cost * std::fabs(double(found[t - 1].key[j]) - found[t].key[k]), 0.6);
                        step += cost[j];
                    }
                    if (step < best) { best = step; from = j; }
                }
            next[k] = here >= none ? none : best + here;
            back[t][k] = uint8_t(from);
        }
        cost = next;
    }
    out.midi.assign(steps, std::numeric_limits<float>::quiet_NaN());
    unsigned k = unsigned(std::min_element(cost.begin(), cost.end()) - cost.begin());
    for (size_t t = steps; t-- > 0;) {
        if (k < choices) out.midi[t] = found[t].key[k];
        k = back[t][k];
    }
    return out;
}

std::vector<AudioNote> line_notes(const PitchLine& line) {
    std::vector<AudioNote> out;
    const long steps = long(line.midi.size());
    if (!steps) return out;
    std::vector<float> rise(size_t(steps), 0.0f), attack(size_t(steps), 0.0f);
    for (long t = 3; t < steps; ++t)
        rise[size_t(t)] = float(std::clamp(line.db[size_t(t)] - std::min({line.db[size_t(t - 1)], line.db[size_t(t - 2)], line.db[size_t(t - 3)]}) - least_rise, 0.0, 10.0));
    for (long t = 0; t < steps; ++t) {
        float most = 0;
        for (long k = std::max(0L, t - 3); k < std::min(steps, t + 4); ++k) most = std::max(most, rise[size_t(k)]);
        if (rise[size_t(t)] > 0 && rise[size_t(t)] >= most) attack[size_t(t)] = rise[size_t(t)];
    }
    // States: 0 silence, then a loose and a steady one for each third of a semitone.
    const int base = int(key_of(line.lowest_hz)) - 1, pitches = (int(key_of(line.highest_hz)) + 2 - base) * thirds, states = 1 + 2 * pitches;
    std::vector<double> score(size_t(states), -1e18), next(static_cast<size_t>(states));
    std::vector<int16_t> back(size_t(steps) * size_t(states));
    score[0] = 0;
    for (long t = 0; t < steps; ++t) {
        const float pitch = line.midi[size_t(t)];
        const bool voiced = !std::isnan(pitch);
        const double hit = attack[size_t(t)];
        int16_t* from = &back[size_t(t) * size_t(states)];
        const int ringing = int(std::max_element(score.begin() + 1 + pitches, score.end()) - score.begin());
        const double ended = score[size_t(ringing)] - fresh * 0.5;
        next[0] = std::max(score[0], ended) - (voiced ? 3 : 0);
        from[0] = score[0] >= ended ? int16_t(0) : int16_t(ringing);
        for (int n = 0; n < pitches; ++n) {
            double starting = -4, holding = -4;
            if (voiced) {
                const double off = pitch - base - n / double(thirds);
                starting = -0.5 * (off / loose) * (off / loose) - std::log(loose);
                holding = std::max(-12.0, -0.5 * (off / steady) * (off / steady) - std::log(steady));
            }
            double best = score[0] - fresh * 0.5, other = -1e18;
            int source = 0, other_source = 0;
            for (int m = std::max(0, n - 13 * thirds); m <= std::min(pitches - 1, n + 13 * thirds); ++m) {
                const double v = score[size_t(1 + pitches + m)];
                if (v > other && (std::abs(m - n) >= 2 || hit > 0)) { other = v; other_source = 1 + pitches + m; }
            }
            other -= fresh - hit * attack_help;
            if (other > best) { best = other; source = other_source; }
            if (const double stay = score[size_t(1 + n)] - 0.12; stay > best) { best = stay; source = 1 + n; }
            next[size_t(1 + n)] = best + starting;
            from[1 + n] = int16_t(source);
            double held = score[size_t(1 + pitches + n)];
            source = 1 + pitches + n;
            if (const double settled = score[size_t(1 + n)] - 0.5; settled > held) { held = settled; source = 1 + n; }
            next[size_t(1 + pitches + n)] = held + holding;
            from[1 + pitches + n] = int16_t(source);
        }
        std::swap(score, next);
    }
    std::vector<uint8_t> sounding(size_t(steps), 0), begins(size_t(steps), 0);
    int at = int(std::max_element(score.begin(), score.end()) - score.begin());
    for (long t = steps; t-- > 0;) {
        sounding[size_t(t)] = at > 0;
        const int was = back[size_t(t) * size_t(states) + size_t(at)];
        const bool start = at >= 1 && at <= pitches, started = was >= 1 && was <= pitches;
        if (start && !started) begins[size_t(t)] = 1;
        at = was;
    }
    const float loudest = loudest_of(line.db);
    const uint32_t shift = uint32_t(early * rate);
    auto early_by = [&](long t) { const uint32_t f = uint32_t(t) * PitchLine::step; return f > shift ? f - shift : 0; };
    for (long t = 0; t < steps;) {
        if (!sounding[size_t(t)]) { ++t; continue; }
        long end = t + 1;
        while (end < steps && sounding[size_t(end)] && !begins[size_t(end)]) ++end;
        std::vector<float> pitches_held;
        float level = -120, start_level = -120;
        for (long k = t; k < end; ++k) {
            if (!std::isnan(line.midi[size_t(k)])) pitches_held.push_back(line.midi[size_t(k)]);
            level = std::max(level, line.db[size_t(k)]);
            if (k < t + 8) start_level = level;
        }
        if (double(end - t) * PitchLine::step / rate >= least_seconds && !pitches_held.empty()) {
            std::nth_element(pitches_held.begin(), pitches_held.begin() + long(pitches_held.size() / 2), pitches_held.end());
            AudioNote note;
            note.start = early_by(t); note.end = early_by(end);
            note.key = uint8_t(std::clamp(std::lround(pitches_held[pitches_held.size() / 2]), 0L, 127L));
            note.strength = float(std::clamp(std::exp2((level - loudest + sure_db) / 15), 0.25, 4.0));
            note.velocity = uint8_t(std::clamp(127 + 1.5f * (start_level - loudest), 20.0f, 127.0f));
            if (note.strength >= 0.5f) out.push_back(note);
        }
        t = end;
    }
    return out;
}

} // namespace melodee
