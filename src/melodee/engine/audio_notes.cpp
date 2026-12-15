// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/audio_notes.h"
#include "melodee/engine/fft.h"
#include "melodee/engine/pitch_line.h"
#include <algorithm>
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <limits>

// How it hears chords: first the strums and plucks, where the sound jumps (a
// spectral flux that ignores vibrato); then, at each, which keys began. The
// spectrum just after a strum is explained as a share of the one just before
// it and a sum of note shapes, each key's partials falling at 1/h^p as theory
// has a plucked string's. That is done twice, for what is new and for all that
// sounds; a key's score is of both, with the neighbouring strums as a hint,
// marked down under an octave or beside a stronger key, against a bar that
// falls for the high keys, which ring softer.
// Measured on GuitarSet's acoustic guitar, on players none of the numbers here
// were chosen on (a note right: its key, within 50 ms): chords F 0.68, single
// lines 0.84. Shapes averaged from recordings did no better than these.
namespace melodee {
namespace {

using Complex = std::complex<float>;
constexpr float rate = 22050;          // what it reads at
constexpr unsigned hop = 256;          // 11.6 ms
constexpr unsigned size = 4096;        // 186 ms: semitones apart on the low strings
constexpr unsigned quick = 1024;       // the strums' window
constexpr unsigned lead = 10;          // hops of silence put before the sound, so one that starts at once has a "before"
constexpr unsigned per_key = 4;        // bins a semitone
constexpr unsigned top_bin = 114;      // the MIDI key the bins reach
constexpr unsigned partials = 24, hums = 9; // a shape's partials; wide bumps that take what is no note
constexpr float tiny = 1e-5f;

struct Tuning { // Mono and Poly, as chosen on the tuning recordings
    float fall, power, level, jump;    // the partials' p; spectra to this power; how far the range is levelled; a strum's least jump
    int after, after_to, before;       // hops from the strum the two spectra are taken at
    float keep;                        // the most of the "before" that still rings
    float bar, tilt, octave, hint, reach;
    unsigned most;
};
constexpr Tuning chords {1.6f, 0.4f, 0.5f, 0.11f, 4, 14, 4, 0.4f, 0.5f, 0.4f, 0.25f, 0.05f, 80, 6};
constexpr Tuning lines {1.0f, 0.5f, 0.0f, 0.23f, 4, 10, 8, 0.6f, 0.6f, 0.3f, 0.1f, 0.0f, 40, 1};
constexpr float content = 0.5f, beside = 0.5f, least_peak = 0.17f;

using Four = float __attribute__((vector_size(16)));
Four four(const float* p) { Four v; std::memcpy(&v, p, sizeof v); return v; }
// `n` is a multiple of four in both.
float dot(const float* a, const float* b, unsigned n) {
    Four s {}, t {};
    unsigned k = 0;
    for (; k + 8 <= n; k += 8) { s += four(a + k) * four(b + k); t += four(a + k + 4) * four(b + k + 4); }
    for (; k < n; k += 4) s += four(a + k) * four(b + k);
    s += t;
    return s[0] + s[1] + s[2] + s[3];
}
void add_scaled(float* to, const float* from, float by, unsigned n) {
    for (unsigned k = 0; k < n; k += 4) {
        const Four v = four(to + k) + four(from + k) * by;
        std::memcpy(to + k, &v, sizeof v);
    }
}
double hz_of(double key) { return 440 * std::exp2((key - 69) / 12); }

// The sound at 22050 Hz after `lead` hops of silence: a windowed sinc, its kernel read from a table.
std::vector<float> to_rate(const float* in, uint32_t frames, float from) {
    const double step = from / rate, cut = std::min(0.45 * from, 10000.0) / from; // cycles a frame
    const int half = int(std::ceil(16 * std::max(step, 1.0)));
    constexpr int fine = 256;
    std::vector<float> kernel(size_t(half) * fine + 2);
    for (size_t k = 0; k < kernel.size(); ++k) {
        const double x = double(k) / fine, w = std::min(1.0, x / half);
        const double window = 0.42 + 0.5 * std::cos(M_PI * w) + 0.08 * std::cos(2 * M_PI * w);
        kernel[k] = float((x == 0 ? 2 * cut : std::sin(2 * M_PI * cut * x) / (M_PI * x)) * window);
    }
    const size_t count = size_t(frames / step), before = size_t(lead) * hop;
    std::vector<float> out(before + count);
    for (size_t m = 0; m < count; ++m) {
        const double centre = m * step;
        const long low = std::max(0L, long(std::ceil(centre - half))), high = std::min(long(frames) - 1, long(std::floor(centre + half)));
        float sum = 0;
        for (long n = low; n <= high; ++n) {
            const float at = float(std::fabs(double(n) - centre) * fine);
            const unsigned k = unsigned(at);
            sum += in[n] * (kernel[k] + (kernel[k + 1] - kernel[k]) * (at - float(k)));
        }
        out[before + m] = sum;
    }
    return out;
}

// The magnitudes of two windows centred on `at` and `at + hop` through one transform.
struct Spectra {
    unsigned n;
    std::vector<float> window;
    std::vector<Complex> twiddle, buffer;
    Spectra(unsigned length, float scale) : n(length), window(length), twiddle(length / 2), buffer(length) {
        for (unsigned k = 0; k < n; ++k) window[k] = float(0.5 - 0.5 * std::cos(2 * M_PI * k / n)) * scale;
        for (unsigned k = 0; k < n / 2; ++k) twiddle[k] = std::polar(1.0f, float(-2 * M_PI * k / n));
    }
    // Powers, n / 2 + 1 each.
    void run(const std::vector<float>& x, size_t at, float* first, float* second) {
        const long from = long(at) - long(n / 2);
        auto value = [&](long i) { return i >= 0 && size_t(i) < x.size() ? x[size_t(i)] : 0.0f; };
        for (unsigned k = 0; k < n; ++k) buffer[k] = Complex(value(from + k) * window[k], value(from + long(hop) + k) * window[k]);
        fft(buffer, twiddle);
        for (unsigned k = 0; k <= n / 2; ++k) {
            const Complex a = buffer[k & (n - 1)], b = std::conj(buffer[(n - k) & (n - 1)]);
            const Complex f = (a + b) * 0.5f, g = (a - b) * 0.5f; // g is i times the second's
            first[k] = f.real() * f.real() + f.imag() * f.imag();
            second[k] = g.real() * g.real() + g.imag() * g.imag();
        }
    }
};

float percentile(std::vector<float> v, double share) { // between the two nearest, as a ranked list is read
    if (v.empty()) return 0;
    const double at = share * (v.size() - 1);
    const size_t low = size_t(at), high = std::min(low + 1, v.size() - 1);
    std::nth_element(v.begin(), v.begin() + long(low), v.end());
    const float a = v[low];
    const float b = high == low ? a : *std::min_element(v.begin() + long(high), v.end());
    return float(a + (b - a) * (at - low));
}

// The bins the spectra are folded into, and each key's shape over them.
struct Bins {
    int low_key;                 // the lowest bin's, and the lowest key heard
    unsigned keys, bins;
    struct Share { uint16_t line; float weight; };
    std::vector<std::vector<Share>> shares; // of the transform's lines in each bin, squared
    std::vector<float> shapes;   // keys + hums rows of `bins`
    std::vector<float> sums;     // each row's
    Bins(int low, int high) : low_key(low), keys(unsigned(high - low + 1)), bins((top_bin - unsigned(low)) * per_key), shares(bins) {
        for (unsigned b = 0; b < bins; ++b) {
            const double centre = hz_of(low_key + double(b) / per_key), line = rate / size;
            const double half = std::max(centre * (std::exp2(1.0 / (12 * per_key)) - 1), line);
            double total = 0;
            for (unsigned k = unsigned(std::max(0.0, std::ceil((centre - half) / line))); k <= size / 2 && k * line < centre + half; ++k) {
                const double w = 1 - std::fabs(k * line - centre) / half;
                if (w <= 0) continue;
                shares[b].push_back({uint16_t(k), float(w * w)});
                total += w * w;
            }
            for (auto& s : shares[b]) s.weight = float(s.weight / total);
        }
    }
    const float* row(unsigned r) const { return &shapes[size_t(r) * bins]; }
    void fold(const float* power, float* out) const {
        for (unsigned b = 0; b < bins; ++b) {
            float sum = 0;
            for (const auto& s : shares[b]) sum += power[s.line] * s.weight;
            out[b] = std::sqrt(sum);
        }
    }
    void make_shapes(float fall, float to_power) {
        shapes.assign(size_t(keys + hums) * bins, 0.0f);
        sums.assign(keys + hums, 0.0f);
        std::vector<float> lines(size / 2 + 1), one(bins);
        for (unsigned k = 0; k < keys; ++k) {
            std::vector<double> power(bins, 0.0);
            for (unsigned h = 1; h <= partials; ++h) {
                const double hz = hz_of(low_key + int(k)) * h * std::sqrt(1 + 4e-5 * h * h); // a string's partials run a little sharp
                if (hz > rate * 0.47) continue;
                std::fill(lines.begin(), lines.end(), 0.0f); // a Hann window's own spectrum around it
                const double at = hz * size / rate;
                for (long n = std::max(0L, long(std::ceil(at - 6))); n <= std::min(long(size / 2), long(at + 6)); ++n) {
                    const double d = n - at, off = std::fabs(std::fabs(d) - 1);
                    const double sinc = d == 0 ? 1 : std::sin(M_PI * d) / (M_PI * d), v = off < 1e-6 ? 0.5 : sinc / (1 - d * d);
                    lines[size_t(n)] = float(v * v);
                }
                fold(lines.data(), one.data());
                const double amp = std::pow(double(h), -double(fall));
                for (unsigned b = 0; b < bins; ++b) power[b] += amp * amp * one[b] * one[b];
            }
            for (unsigned b = 0; b < bins; ++b) shapes[size_t(k) * bins + b] = float(std::pow(std::sqrt(power[b]), to_power));
        }
        for (unsigned h = 0; h < hums; ++h)
            for (unsigned b = 0; b < bins; ++b) {
                const double d = (b - double(bins) * h / (hums - 1)) / 30;
                shapes[size_t(keys + h) * bins + b] = float(std::exp(-0.5 * d * d));
            }
        for (unsigned r = 0; r < keys + hums; ++r) {
            float* v = &shapes[size_t(r) * bins];
            const float norm = std::sqrt(dot(v, v, bins));
            for (unsigned b = 0; b < bins; ++b) { v[b] /= std::max(norm, 1e-9f); sums[r] += v[b]; }
        }
    }
};

struct Strum { unsigned at; float jump; };
std::vector<Strum> find_strums(const std::vector<float>& x, unsigned hops, float least) {
    constexpr unsigned bands = 84;
    const unsigned lines = quick / 2 + 1;
    std::array<std::vector<std::pair<uint16_t, float>>, bands> shares;
    for (unsigned b = 0; b < bands; ++b) {
        const double centre = hz_of(40 + int(b)), half = std::max(centre * 0.0595, double(rate) / quick);
        for (unsigned k = 0; k < lines; ++k)
            if (const double w = 1 - std::fabs(k * double(rate) / quick - centre) / half; w > 0) shares[b].push_back({uint16_t(k), float(w)});
    }
    Spectra spectra(quick, 1.0f);
    std::vector<float> first(lines), second(lines), all(size_t(hops) * lines), levels(size_t(hops) * bands);
    for (unsigned t = 0; t < hops; t += 2) {
        spectra.run(x, size_t(t) * hop, first.data(), second.data());
        for (unsigned k = 0; k < lines; ++k) {
            all[size_t(t) * lines + k] = std::sqrt(first[k]);
            if (t + 1 < hops) all[size_t(t + 1) * lines + k] = std::sqrt(second[k]);
        }
    }
    const float loud = std::max(percentile(all, 0.999), 1e-6f);
    for (unsigned t = 0; t < hops; ++t)
        for (unsigned b = 0; b < bands; ++b) {
            float sum = 0;
            for (const auto& [k, w] : shares[b]) sum += all[size_t(t) * lines + k] * w;
            levels[size_t(t) * bands + b] = std::log10(1 + 60 * sum / loud);
        }
    std::vector<float> jump(hops, 0.0f);
    for (unsigned t = 2; t < hops; ++t) {
        const float* now = &levels[size_t(t) * bands];
        const float* was = &levels[size_t(t - 2) * bands];
        float sum = 0;
        for (unsigned b = 0; b < bands; ++b) // against the loudest of the band and its neighbours: a vibrato is no strum
            sum += std::max(0.0f, now[b] - std::max({was[b ? b - 1 : 0], was[b], was[std::min(b + 1, bands - 1)]}));
        jump[t] = sum / bands;
    }
    const float most = std::max(percentile(jump, 0.995), 1e-9f);
    for (auto& v : jump) v /= most;
    std::vector<Strum> out;
    for (long t = 0; t < long(hops); ++t) {
        float mean = 0, peak = 0;
        for (long k = t - 8; k <= t + 8; ++k) if (k >= 0 && k < long(hops)) mean += jump[size_t(k)] / 17;
        for (long k = t - 2; k <= t + 2; ++k) if (k >= 0 && k < long(hops)) peak = std::max(peak, jump[size_t(k)]);
        const float v = jump[size_t(t)];
        if (v != peak || v <= mean + 0.03f || (!out.empty() && t - long(out.back().at) < 3)) continue;
        out.push_back({unsigned(t), v});
    }
    out.erase(std::remove_if(out.begin(), out.end(), [&](const Strum& s) { return s.jump <= least; }), out.end());
    return out;
}

// `after` as at most `keep` of `before` and a sum of the rows `on` lets in, by the multiplicative updates that lower
// the Kullback-Leibler divergence. `h`: how much of each row; returns the rows' share that is keys, not hums.
void explain(const Bins& bins, const float* after, const float* before, const std::vector<bool>& on, float keep, unsigned rounds, std::vector<float>& h) {
    const unsigned rows = bins.keys + hums, n = bins.bins;
    h.assign(rows, 0.0f);
    for (unsigned r = 0; r < rows; ++r) if (on[r]) h[r] = std::max(dot(after, bins.row(r), n), tiny) * 0.2f;
    std::vector<float> ratio(n);
    float ring = keep * 0.7f, whole = tiny;
    for (unsigned b = 0; b < n; ++b) whole += before[b];
    auto compare = [&] {
        for (unsigned b = 0; b < n; ++b) ratio[b] = ring * before[b] + tiny;
        for (unsigned r = 0; r < rows; ++r) if (h[r] > 0) add_scaled(ratio.data(), bins.row(r), h[r], n);
        for (unsigned b = 0; b < n; ++b) ratio[b] = after[b] / ratio[b];
    };
    for (unsigned i = 0; i < rounds; ++i) {
        compare();
        for (unsigned r = 0; r < rows; ++r) if (h[r] > 0) h[r] *= dot(ratio.data(), bins.row(r), n) / bins.sums[r];
        if (keep <= 0) continue;
        compare();
        ring = std::min(ring * dot(ratio.data(), before, n) / whole, keep);
    }
}

bool stopped(const HearStatus* status) { return status && status->stop.load(std::memory_order_relaxed); }
void progress(HearStatus* status, float done) { if (status) status->done.store(done, std::memory_order_relaxed); }

// Mains hum and hiss: quiet, and as loud at any moment as at another. A note played softly falls away or stops.
struct Ground {
    bool all = false;   // nothing but it
    bool first = false; // the sound begins in it: its first moments are no strum
};
Ground ground(const std::vector<float>& x) {
    constexpr float quiet = -30;                  // dB; a level louder than this is played
    constexpr size_t window = size_t(rate * 0.1f); // five periods of 50 Hz
    std::vector<float> level;
    for (size_t at = size_t(lead) * hop; at + window <= x.size(); at += window) {
        double sum = 0;
        for (size_t n = at; n < at + window; ++n) sum += double(x[n]) * x[n];
        level.push_back(float(10 * std::log10(sum / window + 1e-12)));
    }
    if (level.size() < 2) return {};
    const auto [least, most] = std::minmax_element(level.begin(), level.end());
    return {*most < quiet && *most - *least < 6, level.front() < quiet && level.front() - *least < 3};
}

// The sound's spectrum in those bins, `bins` for each of its hops.
std::vector<float> folded(const std::vector<float>& x, unsigned hops, const Bins& bins, float done, float to, HearStatus* status) {
    std::vector<float> spectrum(size_t(hops) * bins.bins);
    Spectra spectra(size, 4.0f / size);
    std::vector<float> first(size / 2 + 1), second(size / 2 + 1);
    for (unsigned t = 0; t < hops; t += 2) {
        if (stopped(status)) break;
        spectra.run(x, size_t(t) * hop, first.data(), second.data());
        bins.fold(first.data(), &spectrum[size_t(t) * bins.bins]);
        if (t + 1 < hops) bins.fold(second.data(), &spectrum[size_t(t + 1) * bins.bins]);
        if (!(t & 63)) progress(status, done + (to - done) * t / hops);
    }
    return spectrum;
}

struct Struck {
    uint32_t at, strum; // where it begins, and where the strum it is of does
    unsigned key;       // of the bins' keys
    float strength;
};
// Each note, by start, until its partials fall away or its key is struck again; its level that of its strum.
std::vector<AudioNote> rung(const std::vector<float>& x, unsigned hops, const std::vector<float>& spectrum, const Bins& bins, float power,
                            const std::vector<Struck>& struck, HearStatus* status) {
    const unsigned n = bins.bins;
    std::vector<float> level(struck.size());
    float loudest = -120;
    for (size_t i = 0; i < struck.size(); ++i) {
        const size_t from = struck[i].strum, to = std::min(x.size(), from + size_t(rate * 0.06f));
        double sum = 0;
        for (size_t f = from; f < to; ++f) sum += double(x[f]) * x[f];
        level[i] = float(10 * std::log10(sum / std::max<size_t>(1, to - from) + 1e-12));
        if (struck[i].strength >= 1) loudest = std::max(loudest, level[i]);
    }
    std::vector<float> row(n);
    auto ringing = [&](unsigned t, unsigned k) {
        for (unsigned b = 0; b < n; ++b) row[b] = std::pow(spectrum[size_t(t) * n + b], power);
        return dot(row.data(), bins.row(k), n);
    };
    const float falls = std::pow(0.12f, power) * 1.6f;
    std::vector<AudioNote> out;
    for (size_t i = 0; i < struck.size(); ++i) {
        if (stopped(status)) return {};
        const unsigned t = struck[i].at / hop, k = struck[i].key;
        uint32_t again = hops * hop;
        for (size_t j = i + 1; j < struck.size(); ++j) if (struck[j].key == k && struck[j].at > struck[i].at) { again = struck[j].at; break; }
        const unsigned stop = (again + hop - 1) / hop;
        float peak = 0;
        for (unsigned a = t + 3; a < std::min(t + 9, hops); ++a) peak = std::max(peak, ringing(a, k));
        unsigned end = std::min(t + 6, stop);
        while (end < stop && ringing(end, k) > falls * peak) ++end;
        AudioNote note;
        note.start = struck[i].at; note.end = std::min(end * hop, again); note.key = uint8_t(bins.low_key + int(k)); note.strength = struck[i].strength;
        note.velocity = uint8_t(std::clamp(127 + 1.5f * (level[i] - loudest), 20.0f, 127.0f));
        out.push_back(note);
    }
    return out;
}

std::vector<AudioNote> strummed_notes(const std::vector<float>& x, const Tuning& tune, int low, int high, bool humming, HearStatus* status) {
    std::vector<AudioNote> out;
    const unsigned hops = unsigned(x.size() / hop);
    if (hops < 4) return out;
    std::vector<Strum> strums = find_strums(x, hops, tune.jump);
    if (humming) strums.erase(std::remove_if(strums.begin(), strums.end(), [](const Strum& s) { return s.at <= lead + 3; }), strums.end());
    if (strums.empty() || stopped(status)) return out;
    progress(status, 0.15f);
    Bins bins(low, high);
    bins.make_shapes(tune.fall, tune.power);
    const unsigned keys = bins.keys, n = bins.bins, count = unsigned(strums.size());
    const std::vector<float> spectrum = folded(x, hops, bins, 0.15f, 0.65f, status);
    if (stopped(status)) return out;
    // The range levelled by the recording's own mean spectrum, smoothed over 3.5 semitones: a dark guitar's high strings count.
    std::vector<float> gain(n, 1.0f);
    if (tune.level > 0) {
        std::vector<double> mean(n, 0.0);
        for (unsigned t = 0; t < hops; ++t) for (unsigned b = 0; b < n; ++b) mean[b] += double(spectrum[size_t(t) * n + b]) * spectrum[size_t(t) * n + b] / hops;
        constexpr int reach = 56;
        double loudest = 0;
        std::vector<double> smooth(n);
        for (unsigned b = 0; b < n; ++b) {
            double sum = 0, weight = 0;
            for (int d = -reach; d <= reach; ++d) {
                int at = int(b) + d;
                if (at < 0) at = -at - 1;
                if (at >= int(n)) at = 2 * int(n) - 1 - at;
                const double w = std::exp(-0.5 * (d / 14.0) * (d / 14.0));
                sum += w * mean[size_t(std::clamp(at, 0, int(n) - 1))]; weight += w;
            }
            smooth[b] = std::sqrt(sum / weight) + 1e-7;
            loudest = std::max(loudest, smooth[b]);
        }
        for (unsigned b = 0; b < n; ++b) gain[b] = float(std::pow(smooth[b] / loudest + 0.01, -double(tune.level)));
    }
    auto mean_of = [&](unsigned from, unsigned to, float* v) { // hops from..to - 1, levelled, to the power the shapes are in
        for (unsigned b = 0; b < n; ++b) {
            float sum = 0;
            for (unsigned t = from; t < to; ++t) { const float s = spectrum[size_t(t) * n + b]; sum += s * s; }
            v[b] = std::pow(std::sqrt(sum / float(to - from)) * gain[b], tune.power);
        }
    };
    std::vector<float> after(size_t(count) * n), before(size_t(count) * n), norms(count);
    for (unsigned i = 0; i < count; ++i) {
        const unsigned t = strums[i].at, start = std::min(t + unsigned(tune.after), hops - 1);
        unsigned end = std::min(hops, t + unsigned(tune.after_to));
        if (i + 1 < count) end = std::min(end, std::max(t + unsigned(tune.after) + 2, strums[i + 1].at - 2));
        mean_of(start, std::max(end, start + 1), &after[size_t(i) * n]);
        const unsigned last = t > unsigned(tune.before) ? t - unsigned(tune.before) : 0;
        mean_of(last > 2 ? last - 2 : 0, last + 1, &before[size_t(i) * n]);
        norms[i] = std::sqrt(dot(&after[size_t(i) * n], &after[size_t(i) * n], n));
    }
    const float top = std::max(percentile(norms, 0.95), 1e-6f);
    for (auto& v : after) v /= top;
    for (auto& v : before) v /= top;
    // How much of each key is new at each strum, and how much sounds at all; as shares of the strum's strongest.
    std::vector<float> fresh(size_t(count) * keys), sounding(size_t(count) * keys);
    std::vector<float> h;
    for (unsigned i = 0; i < count; ++i) {
        if (stopped(status)) return out;
        progress(status, 0.65f + 0.35f * i / count);
        for (int pass = 0; pass < 2; ++pass) {
            const float keep = pass ? 0.0f : tune.keep;
            std::vector<bool> on(keys + hums, true);
            explain(bins, &after[size_t(i) * n], &before[size_t(i) * n], on, keep, 20, h);
            std::vector<float> ranked(h.begin(), h.begin() + keys); // the eight strongest, again on their own
            std::nth_element(ranked.begin(), ranked.begin() + 8, ranked.end(), std::greater<float>());
            const float eighth = ranked[8], strongest = *std::max_element(h.begin(), h.begin() + keys);
            for (unsigned k = 0; k < keys; ++k) on[k] = h[k] > 0.15f * strongest && h[k] > eighth;
            explain(bins, &after[size_t(i) * n], &before[size_t(i) * n], on, keep, 10, h);
            std::copy(h.begin(), h.begin() + keys, (pass ? sounding : fresh).begin() + long(i) * keys);
        }
    }
    std::vector<float> scores(size_t(count) * keys, 0.0f), shares(size_t(count) * keys);
    for (unsigned i = 0; i < count; ++i) {
        const float* s = &sounding[size_t(i) * keys];
        const float most = std::max(*std::max_element(s, s + keys), least_peak);
        for (unsigned k = 0; k < keys; ++k) shares[size_t(i) * keys + k] = s[k] / most;
    }
    for (unsigned i = 0; i < count; ++i) {
        const float* f = &fresh[size_t(i) * keys];
        const float most = std::max(*std::max_element(f, f + keys), least_peak);
        std::vector<float> s(keys), marked(keys);
        for (unsigned k = 0; k < keys; ++k) {
            const float here = shares[size_t(i) * keys + k];
            s[k] = (1 - content) * f[k] / most + content * here;
            float hint = 0;
            if (i) hint += shares[size_t(i - 1) * keys + k] * std::exp(-float(strums[i].at - strums[i - 1].at) / tune.reach);
            if (i + 1 < count) hint += shares[size_t(i + 1) * keys + k] * std::exp(-float(strums[i + 1].at - strums[i].at) / tune.reach);
            s[k] += tune.hint * hint * std::min(1.0f, here * 4);
        }
        marked = s;
        for (unsigned k = 0; k + 12 < keys; ++k) if (s[k] < s[k + 12]) marked[k] -= tune.octave * s[k + 12];
        for (unsigned k = 0; k < keys; ++k) {
            const float next = std::max(k ? marked[k - 1] : 0.0f, k + 1 < keys ? marked[k + 1] : 0.0f);
            const float v = marked[k] < next ? marked[k] - beside * next : marked[k];
            const float bar = tune.bar * std::exp2(-tune.tilt * float(int(k) + low - 52) / 12);
            if (f[k] > least_peak * 0.25f) scores[size_t(i) * keys + k] = v / bar;
        }
        float* own = &scores[size_t(i) * keys]; // the most a strum can have, the strongest first
        std::vector<std::pair<float, unsigned>> order;
        for (unsigned k = 0; k < keys; ++k) {
            const float raw = own[k] * tune.bar * std::exp2(-tune.tilt * float(int(k) + low - 52) / 12);
            if (own[k] >= 0.5f) order.push_back({raw, k}); else own[k] = 0;
        }
        std::sort(order.begin(), order.end(), std::greater<>());
        for (size_t o = tune.most; o < order.size(); ++o) own[order[o].second] = 0;
    }
    std::vector<Struck> struck;
    for (unsigned i = 0; i < count; ++i)
        for (unsigned k = 0; k < keys; ++k)
            if (const float score = scores[size_t(i) * keys + k]; score > 0) struck.push_back({strums[i].at * hop, strums[i].at * hop, k, score});
    return rung(x, hops, spectrum, bins, tune.power, struck, status);
}

std::vector<AudioNote> started_notes(const std::vector<float>& x, const Tuning& tune, bool several, bool humming, const std::vector<NoteStart>& starts, HearStatus* status) {
    constexpr int low = 28, high = 96; // a seven-string's, and all the frets
    constexpr uint32_t together = uint32_t(rate * 0.05f);
    const unsigned hops = unsigned(x.size() / hop);
    if (hops < 4) return {};
    std::vector<Struck> struck;
    for (const auto& s : starts) {
        const double at = s.seconds * rate + lead * hop;
        if (!(s.seconds >= 0) || at >= hops * hop || s.key < low || s.key > high || !(s.strength > 0)) continue;
        if (humming && at <= (lead + 3) * hop) continue;
        struck.push_back({uint32_t(std::lround(at)), 0, unsigned(s.key - low), s.strength});
    }
    std::sort(struck.begin(), struck.end(), [](const Struck& a, const Struck& b) { return a.at != b.at ? a.at < b.at : a.key < b.key; });
    for (size_t i = 0; i < struck.size(); ++i) struck[i].strum = i && struck[i].at - struck[i - 1].strum < together ? struck[i - 1].strum : struck[i].at;
    if (!several) { // the surest of each strum
        std::vector<Struck> single;
        for (const auto& s : struck) {
            if (single.empty() || single.back().strum != s.strum) single.push_back(s);
            else if (s.strength > single.back().strength) single.back() = s;
        }
        struck = std::move(single);
    }
    if (struck.empty()) return {};
    Bins bins(low, high);
    bins.make_shapes(tune.fall, tune.power);
    const auto spectrum = folded(x, hops, bins, 0, 0.9f, status);
    return rung(x, hops, spectrum, bins, tune.power, struck, status);
}

// A string bent away from its key no longer rings there, so its note was ended as the bend began: it goes on for as long
// as the pitch moves on from there without a jump, up to the next note. Faint notes found along the bend are the bend.
// In Mono a string still ringing from before is no matter: the line is the last one struck.
void follow_bends(std::vector<AudioNote>& notes, const std::vector<float>& line, bool several) {
    constexpr uint32_t step = PitchLine::step;
    constexpr float jump = 1.2f, bent = 0.4f; // semitones: a value on, and away from the key
    constexpr int held = 5;                   // values that far away: 60 ms, else the end of a note that wavers
    std::vector<std::pair<AudioNote, uint32_t>> bends; // the note as it now is, and where it ended
    for (auto& note : notes) {
        if (note.strength < 1) continue;
        uint32_t limit = uint32_t(line.size()) * step;
        bool alone = true;
        for (const auto& other : notes) {
            if (&other == &note || other.strength < 1) continue;
            if (other.start > note.start) limit = std::min(limit, other.start);
            if (several && other.start <= note.end && other.end > note.end) alone = false;
        }
        if (!alone) continue;
        size_t t = note.end / step, good = t;
        float last = std::numeric_limits<float>::quiet_NaN();
        int away = 0; // values away from the key
        for (size_t back = t, n = 0; n < 4 && back > note.start / step && std::isnan(last); ++n, --back) if (back < line.size()) last = line[back];
        if (std::isnan(last) || std::fabs(last - float(note.key)) > 1.5f) continue;
        for (; t < line.size() && t * step < limit && t <= good + 2; ++t) {
            if (std::isnan(line[t]) || std::fabs(line[t] - last) > jump) continue;
            last = line[t]; good = t;
            away += std::fabs(last - float(note.key)) > bent;
        }
        if (away < held) continue;
        const uint32_t was = note.end;
        note.end = std::max(note.end, std::min(uint32_t(good + 1) * step, limit));
        bends.push_back({note, was});
    }
    notes.erase(std::remove_if(notes.begin(), notes.end(), [&](const AudioNote& note) {
        if (note.strength >= 1) return false;
        return std::any_of(bends.begin(), bends.end(), [&](const auto& b) {
            const size_t at = note.start / step + 1;
            return note.start + 4 * step >= b.second && note.start < b.first.end && at < line.size() && std::fabs(line[at] - float(note.key)) < 1.5f;
        });
    }), notes.end());
}

HeardNotes hear(const float* mono, uint32_t frames, float own_rate, NoteSound sound, bool poly, const std::vector<NoteStart>* starts, HearStatus* status) {
    HeardNotes heard;
    heard.frames = frames; heard.rate = own_rate;
    if (!mono || !frames || own_rate <= 0 || stopped(status)) return heard;
    const std::vector<float> x = to_rate(mono, frames, own_rate);
    const bool several = poly && sound != NoteSound::Voice, plucked = starts || several || sound == NoteSound::Guitar || sound == NoteSound::Bass;
    int low = 38, high = 84; // a guitar's, dropped tunings and its high frets too
    float lowest_hz = 75, highest_hz = 1400;
    if (sound == NoteSound::Bass) { low = 26; high = 67; lowest_hz = 28; highest_hz = 420; }
    if (sound == NoteSound::Other) { low = 28; high = 96; lowest_hz = 60; highest_hz = 2200; }
    if (sound == NoteSound::Voice) { lowest_hz = 70; highest_hz = 1100; }
    const Ground under = ground(x);
    if (under.all) { progress(status, 1); return heard; }
    if (starts) heard.notes = started_notes(x, several ? chords : lines, several, under.first, *starts, status);
    else if (plucked) heard.notes = strummed_notes(x, several ? chords : lines, low, high, under.first, status);
    PitchLine pitch = pitch_line(x, lowest_hz, highest_hz, status);
    if (!plucked && !stopped(status)) heard.notes = line_notes(pitch);
    if (stopped(status)) { heard.notes.clear(); return heard; }
    if (plucked) follow_bends(heard.notes, pitch.midi, several);
    if (several) { // only where one note sounds alone has the sound one pitch
        std::vector<uint8_t> ringing(pitch.midi.size(), 0);
        for (const auto& note : heard.notes)
            if (note.strength >= 1)
                for (size_t t = note.start / PitchLine::step; t < std::min<size_t>(ringing.size(), note.end / PitchLine::step + 1); ++t) if (ringing[t] < 2) ++ringing[t];
        for (size_t t = 0; t < ringing.size(); ++t) if (ringing[t] != 1) pitch.midi[t] = std::numeric_limits<float>::quiet_NaN();
    }
    const double step = own_rate / double(rate), before = double(lead) * hop; // back to the sound's own frames
    auto own = [&](uint32_t at) { return uint32_t(std::clamp(std::lround((at - before) * step), 0L, long(frames))); };
    for (auto& note : heard.notes) { note.start = own(note.start); note.end = own(note.end); }
    heard.line_step = PitchLine::step * step;
    static_assert(PitchLine::step == hop, "the silence put before is whole steps of the line");
    if (pitch.midi.size() > lead) heard.line.assign(pitch.midi.begin() + lead, pitch.midi.end());
    heard.notes.erase(std::remove_if(heard.notes.begin(), heard.notes.end(), [](const AudioNote& note) { return note.end <= note.start; }), heard.notes.end());
    std::sort(heard.notes.begin(), heard.notes.end(), [](const AudioNote& a, const AudioNote& b) { return a.start != b.start ? a.start < b.start : a.key < b.key; });
    progress(status, 1);
    return heard;
}

} // namespace

HeardNotes hear_notes(const float* mono, uint32_t frames, float own_rate, NoteSound sound, bool poly, HearStatus* status) {
    return hear(mono, frames, own_rate, sound, poly, nullptr, status);
}

HeardNotes hear_notes(const float* mono, uint32_t frames, float own_rate, NoteSound sound, bool poly, const std::vector<NoteStart>& starts, HearStatus* status) {
    return hear(mono, frames, own_rate, sound, poly, &starts, status);
}

} // namespace melodee
