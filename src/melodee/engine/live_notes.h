// SPDX-License-Identifier: MIT
// Copyright (C) 2026 Kerem Kilic (Ellic Studio)
#pragma once
// LIVE: one played line to notes as it sounds, looking at nothing ahead (engine/audio_notes.h finds those of a take).
// Not for the audio thread: fed by a thread of its own; frames are the input's.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>
namespace melodee::live {

struct Tune {                  // in 22 kHz hops of 64 frames (2.9 ms) where it says hops
    float low = 80, high = 1200; // Hz
    float least = 0.006f;      // s: the shortest stretch compared, whatever the period
    float first = 0.9f;        // the shortest period within this share of the best is the pitch
    float clear = 0.88f;       // how alike two periods are for a note to start
    float keep = 0.6f;         // and to go on
    float hold = 3;            // hops the pitch stands still before a note starts
    float turn = 8;            // and before a sounding note becomes another
    float stray = 0.35f;       // semitones it may move in that
    float leave = 0.65f;       // semitones from the sounding key before another is thought of
    float rise = 5;            // dB over the last moments: struck again
    float gate = -50;          // dB: THRESHOLD, where a note may start
    float fall = 30;           // dB under the note's loudest: over
    float lost = 14;           // hops without a pitch: over
    float apart = 20;          // hops between two strikes
    float edge = 12;            // dB the same of the sound's high end: struck, if the level hardly moved
    float broken = 0.6f;       // the wave as unlike itself as this: what follows may be a new note at once
    float nearby = 0;          // extra likeness asked of a jump of exactly an octave or a twelfth
};
struct Out { uint64_t frame; int key; int velocity; float cents; }; // velocity 0: let go

class LiveNotes {
public:
    LiveNotes(double rate, const Tune& t) : t(t) {
        every = std::max(1, int(std::lround(rate / 22050)));
        sr = rate / every;
        longest = int(sr / t.low) + 2;
        shortest = std::max(4, int(sr / t.high));
        room = std::max(2 * longest, longest + int(t.least * sr)) + hop;
        x.assign(size_t(room) * 8, 0.0f);
        at = room;
        like.assign(size_t(longest) + 2, 0.0f);
        sum.assign(size_t(room) + 1, 0.0);
        // Two poles twice, under half the rate it reads at.
        const double w = std::tan(M_PI * 0.2 / every * 1.6), q[2] {0.5412, 1.3066};
        for (int k = 0; k < 2; ++k) {
            const double n = 1 / (1 + w / q[k] + w * w);
            b[k] = w * w * n; a1[k] = 2 * (w * w - 1) * n; a2[k] = (1 - w / q[k] + w * w) * n;
        }
    }
    float pitch = 0, clarity = 0, level = -120; // the last hop's, for a picture
    int sounding() const { return key; }
    void feed(const float* in, size_t n, std::vector<Out>& out) {
        for (size_t f = 0; f < n; ++f, ++frames) {
            double v = in[f];
            if (every > 1)
                for (int k = 0; k < 2; ++k) {
                    const double y = b[k] * v + z1[k];
                    z1[k] = 2 * b[k] * v - a1[k] * y + z2[k];
                    z2[k] = b[k] * v - a2[k] * y;
                    v = y;
                }
            if (++phase < every) continue;
            phase = 0;
            if (at == int(x.size())) { std::memmove(x.data(), x.data() + at - room, size_t(room) * sizeof(float)); at = room; }
            x[size_t(at++)] = float(v);
            if (++pending == hop) { pending = 0; step(out); }
        }
    }
    void stop(std::vector<Out>& out) { end(out); }
private:
    static constexpr int hop = 64;
    Tune t;
    int every = 1, longest = 0, shortest = 0, room = 0, at = 0, phase = 0, pending = 0;
    double sr = 22050, b[2] {}, a1[2] {}, a2[2] {}, z1[2] {}, z2[2] {};
    uint64_t frames = 0;
    std::vector<float> x, like;
    std::vector<double> sum;
    static constexpr int past = 16;
    float levels[past] {}, edges[past] {}; int seen = 0;
    int key = -1, standing = 0, away = 0, gone = 0, since = 1000; // hops
    bool struck = false, torn = false;
    float still = 0, loudest = -120;

    void end(std::vector<Out>& out) { if (key >= 0) out.push_back({frames, key, 0, 0}); key = -1; gone = 0; }
    void begin(std::vector<Out>& out, int k, float midi) {
        end(out);
        key = k; struck = torn = false; loudest = level;
        out.push_back({frames, k, int(std::clamp(127 + 1.8f * (level + 10), 20.0f, 127.0f)), (midi - float(k)) * 100});
    }
    static float dot(const float* p, const float* q, int n) {
        using Four = float __attribute__((vector_size(16)));
        auto four = [](const float* a) { Four v; std::memcpy(&v, a, sizeof v); return v; };
        Four s {}, u {}; int i = 0;
        for (; i + 8 <= n; i += 8) { s += four(p + i) * four(q + i); u += four(p + i + 4) * four(q + i + 4); }
        s += u;
        float r = s[0] + s[1] + s[2] + s[3];
        for (; i < n; ++i) r += p[i] * q[i];
        return r;
    }
    void listen() {
        const float* now = &x[size_t(at)];
        sum[0] = 0;
        for (int n = 0; n < room; ++n) sum[size_t(n) + 1] = sum[size_t(n)] + double(now[-1 - n]) * now[-1 - n];
        pitch = clarity = 0;
        const int least = int(t.least * sr);
        float best = 0;
        int widest = least;
        for (int k = shortest - 1; k <= longest; ++k) {
            const int w = std::max(k, least);
            const double e = sum[size_t(w)] + sum[size_t(w + k)] - sum[size_t(k)];
            like[size_t(k)] = e > 1e-9 ? float(2 * dot(now - w, now - w - k, w) / e) : 0;
            if (k >= shortest && k < longest && like[size_t(k)] > best) { best = like[size_t(k)]; widest = std::max(k, least); }
        }
        if (best <= 0) return;
        for (int k = shortest; k < longest; ++k) {
            const float v = like[size_t(k)], p = like[size_t(k) - 1], q = like[size_t(k) + 1];
            if (v < p || v < q || v < best * t.first) continue;
            if (k < widest) { // a part of a low note's wave may repeat by chance: over the whole of it, it does not
                const int w = std::min(widest, room - k - 1);
                const double e = sum[size_t(w)] + sum[size_t(w + k)] - sum[size_t(k)];
                if (e <= 1e-9 || 2 * dot(now - w, now - w - k, w) / e < best * t.first) continue;
            }
            const float c = p - 2 * v + q, d = c < 0 ? std::clamp(0.5f * (p - q) / c, -0.5f, 0.5f) : 0;
            pitch = float(69 + 12 * std::log2(sr / (k + d) / 440));
            clarity = v;
            return;
        }
    }
    void step(std::vector<Out>& out) {
        double e = 0, g = 0;
        int w = int(sr * 0.006);
        if (key >= 0) w = std::max(w, int(sr / (440 * std::exp2((key - 69) / 12.0)) + 0.5));
        w = std::min(w, longest);
        for (int n = 1; n <= w; ++n) {
            const double v = x[size_t(at - n)], d = v - x[size_t(at - n - 1)];
            e += v * v; g += d * d;
        }
        level = float(10 * std::log10(e / w + 1e-12));
        const float edge = float(10 * std::log10(g / w + 1e-12));
        float dull = edge;
        for (int n = 1; n <= std::min(seen, 8); ++n) dull = std::min(dull, edges[(seen - n) % past]);
        edges[seen % past] = edge;
        // Struck: the level well over its lowest of the last moments.
        float lowest = level;
        for (int n = 1; n <= std::min(seen, 8); ++n) lowest = std::min(lowest, levels[(seen - n) % past]);
        levels[seen++ % past] = level;
        ++since;
        if ((level - lowest > t.rise || edge - dull > t.edge) && level > t.gate && since > int(t.apart)) { struck = true; since = 0; standing = 0; }
        if (key >= 0) {
            loudest = std::max(loudest, level);
            if (level < loudest - t.fall || level < t.gate - 10) { end(out); standing = away = 0; }
        }
        if (level < t.gate - 10) { standing = 0; return; }
        listen();
        if (key >= 0 && clarity < t.broken) torn = true;
        if (clarity < (key >= 0 && !struck ? t.keep : t.clear)) {
            standing = 0;
            if (key >= 0 && ++gone > int(t.lost)) end(out);
            return;
        }
        gone = 0;
        if (standing && std::fabs(pitch - still) < t.stray) { ++standing; still += (pitch - still) / float(std::min(standing, 8)); }
        else { standing = 1; still = pitch; }
        const int k = int(std::lround(still));
        if (k == key && standing > 12) torn = false;
        if (key < 0) {
            if (standing >= int(t.hold) && level > t.gate && clarity >= t.clear) begin(out, k, still);
        } else if (struck) {
            if (standing >= int(t.hold) && since >= int(t.hold)) begin(out, k, still);
            else if (since > 60) struck = false;
        } else if (std::fabs(still - float(key)) > t.leave && clarity >= t.clear) {
            const float far = std::fabs(still - float(key)), odd = std::min(std::fabs(far - 12), std::fabs(far - 19));
            if (standing >= int((torn ? std::min(t.turn, t.hold + 1) : t.turn) + (odd < 0.5f ? t.nearby : 0))) begin(out, k, still);
        }
    }
};
} // namespace melodee::live
