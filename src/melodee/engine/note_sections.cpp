// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#include "melodee/engine/note_sections.h"
#include "melodee/engine/fft.h"
#include "melodee/engine/sound_rate.h"
#include <algorithm>
#include <cmath>
#include <complex>

// The spectrum is the one piano_transcription (Kong et al.) trains on, which the networks made with its code read: a Hann
// window of 2048 at 16 kHz every 160, its power in 229 mel bands from 30 Hz to 8 kHz, each of the same area, in dB.
namespace melodee {
namespace {

constexpr unsigned rate = 16000, hop = 160, size = 2048;
constexpr float silence = -100; // dB, and the least a band is given

double mel(double hz) { return hz < 1000 ? hz * 3 / 200 : 15 + std::log(hz / 1000) * 27 / std::log(6.4); }
double hz_of(double mel) { return mel < 15 ? mel * 200 / 3 : 1000 * std::exp((mel - 15) * std::log(6.4) / 27); }

struct Band { unsigned first; std::vector<float> weights; }; // of the transform's lines from `first`
std::vector<Band> make_bands() {
    std::vector<Band> out(section_bands);
    const double low = mel(30), high = mel(8000);
    auto edge = [&](unsigned n) { return hz_of(low + (high - low) * n / (section_bands + 1)); };
    for (unsigned b = 0; b < section_bands; ++b) {
        const double from = edge(b), top = edge(b + 1), to = edge(b + 2);
        for (unsigned k = 0; k <= size / 2; ++k) {
            const double hz = double(k) * rate / size, w = std::min((hz - from) / (top - from), (to - hz) / (to - top));
            if (w <= 0) continue;
            if (out[b].weights.empty()) out[b].first = k;
            out[b].weights.push_back(float(w * 2 / (to - from)));
        }
    }
    return out;
}

} // namespace

std::vector<float> sound_16k(const float* mono, uint32_t frames, float from) {
    if (!mono || !frames || from <= 0) return {};
    return at_rate(mono, frames, from, rate, 7300);
}

std::vector<float> note_spectrum(const std::vector<float>& sound) {
    const std::vector<Band> bands = make_bands();
    std::vector<std::complex<float>> twiddle(size / 2), buffer(size);
    std::vector<float> window(size);
    for (unsigned k = 0; k < size; ++k) window[k] = float(0.5 - 0.5 * std::cos(2 * M_PI * k / size));
    for (unsigned k = 0; k < size / 2; ++k) twiddle[k] = std::polar(1.0f, float(-2 * M_PI * k / size));
    const size_t frames = section_lead + sound.size() / hop + 1;
    std::vector<float> out(frames * section_bands);
    for (size_t t = 0; t < frames; ++t) {
        const long from = (long(t) - long(section_lead)) * long(hop) - long(size / 2);
        for (unsigned k = 0; k < size; ++k) {
            const long at = from + long(k);
            buffer[k] = at >= 0 && size_t(at) < sound.size() ? sound[size_t(at)] * window[k] : 0.0f;
        }
        fft(buffer, twiddle);
        for (unsigned b = 0; b < section_bands; ++b) {
            float power = 0;
            for (size_t k = 0; k < bands[b].weights.size(); ++k) power += bands[b].weights[k] * std::norm(buffer[bands[b].first + k]);
            out[t * section_bands + b] = 10 * std::log10(std::max(power, 1e-10f));
        }
    }
    return out;
}

std::vector<unsigned> section_starts(unsigned frames) {
    std::vector<unsigned> out;
    if (!frames) return out;
    for (unsigned at = 0;; at += section_frames - 1 - 2 * section_edge) {
        out.push_back(at);
        if (at + section_frames >= frames) return out;
    }
}

std::vector<float> section_input(const std::vector<float>& spectrum, unsigned start) {
    std::vector<float> out(size_t(section_frames) * section_bands, silence);
    const size_t from = std::min(size_t(start) * section_bands, spectrum.size()), count = std::min(out.size(), spectrum.size() - from);
    std::copy_n(spectrum.begin() + long(from), count, out.begin());
    return out;
}

// All but its first frames, which the one before knows better; its last ones are written over by the next.
void keep_section(const std::vector<float>& found, unsigned start, std::vector<float>& onsets) {
    const size_t frames = onsets.size() / section_keys, end = std::min<size_t>({size_t(start) + section_frames, frames, size_t(start) + found.size() / section_keys});
    for (size_t t = start + (start ? section_edge : 0); t < end; ++t)
        std::copy_n(found.begin() + long((t - start) * section_keys), section_keys, onsets.begin() + long(t * section_keys));
}

std::vector<NoteStart> start_peaks(const std::vector<float>& onsets) {
    constexpr float sure = 0.3f, least = 0.15f;
    std::vector<NoteStart> out;
    const long frames = long(onsets.size() / section_keys);
    for (long t = 2; t + 2 < frames; ++t)
        for (unsigned k = 0; k < section_keys; ++k) {
            auto at = [&](long f) { return onsets[size_t(f) * section_keys + k]; };
            const float here = at(t), left = at(t - 1), right = at(t + 1);
            if (!(here >= least && here > left && left >= at(t - 2) && here >= right && right >= at(t + 2))) continue;
            const double between = (right - left) / (2 * (here - std::min(left, right)) + 1e-9); // its top, from the slopes beside it
            out.push_back({std::max(0.0, (double(t) + between - section_lead) * hop / rate), uint8_t(21 + k), here / sure});
        }
    return out;
}

} // namespace melodee
