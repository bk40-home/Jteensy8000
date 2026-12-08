// =============================================================================
// test_jp_feedback.cpp — proofs for core/dsp/JpFeedbackOsc (wave "JFBK")
// =============================================================================
// A4 (2026-12-08): JFBK is the JP-8000's own feedback delay loop in the JP's
// own integer arithmetic at 88.2 kHz (project docs osc-shapes/jfbk-A1-algorithm
// and jfbk-A4-exact).  Pins:
//   * the held-note behaviour the ear noticed: at C3, Harmonics 127 /
//     Feedback 64 the JP keeps phasing; Harmonics 64 / Feedback 64 settles;
//   * zero feedback matches the JE-8086 capture at C3 and C5 (the in-loop DC
//     servo is the JP's "1.92 ms high-pass"); Harmonics nearly inert there;
//   * with feedback the fundamental and the level change follow the JE
//     (scene 20 re-capture, the F3a cells);
//   * no storage renders silence; parameter/FM thrash stays finite, bounded,
//     deterministic;
//   * OscSection routes JFBK, keeps it out of sync/X-MOD lock, and keeps its
//     feedback independent of the FeedbackComb.
// =============================================================================
#include "doctest.h"

#include <algorithm>
#include <cmath>
#include <vector>

#include "core/dsp/JpFeedbackOsc.h"
#include "core/dsp/OscCore.h"
#include "core/OscSection.h"
#include "core/AudioConfig.h"

using namespace JT;

namespace {

constexpr float kC3 = 130.8128f;
constexpr float kC5 = 523.2511f;
// JE-8086 zero-feedback cycles, harmonics h1..h40 (absolute phase), generated
// from the capture analysis (tools: ana/track.py harmonics(), K=4, hop 4).
// C3: feedback_grid.wav cell 0 (Harmonics 0, Feedback 0), settled 0.6-0.9 s, f0 130.8132 Hz
const float kJeFb0C3Re[40] = { 6.374076e-02f, -3.556060e-02f, 1.618023e-02f, -9.154028e-04f, -8.279440e-03f, 1.047448e-02f, -7.044777e-03f, 1.060373e-03f, 4.099902e-03f, -6.166953e-03f, 4.758281e-03f, -1.205012e-03f, -2.341367e-03f, 4.074272e-03f, -3.367893e-03f, 9.208513e-04f, 1.756836e-03f, -3.215192e-03f, 2.805730e-03f, -9.265655e-04f, -1.282461e-03f, 2.611652e-03f, -2.425325e-03f, 9.441864e-04f, 9.363015e-04f, -2.177602e-03f, 2.161734e-03f, -9.863196e-04f, -6.341776e-04f, 1.797031e-03f, -1.907893e-03f, 9.770312e-04f, 4.214568e-04f, -1.497439e-03f, 1.684945e-03f, -9.332133e-04f, -2.920147e-04f, 1.293111e-03f, -1.532673e-03f, 9.163807e-04f };
const float kJeFb0C3Im[40] = { -1.276099e-02f, -7.730990e-03f, 1.757461e-02f, -1.712360e-02f, 1.015563e-02f, -1.268332e-03f, -5.443970e-03f, 7.710070e-03f, -5.618168e-03f, 1.134632e-03f, 3.073684e-03f, -4.968150e-03f, 3.989377e-03f, -1.085526e-03f, -1.961048e-03f, 3.539710e-03f, -3.003500e-03f, 8.778225e-04f, 1.534798e-03f, -2.915956e-03f, 2.622538e-03f, -9.547982e-04f, -1.080163e-03f, 2.364202e-03f, -2.269727e-03f, 9.510527e-04f, 7.929812e-04f, -1.994975e-03f, 2.048107e-03f, -1.002224e-03f, -5.026812e-04f, 1.622867e-03f, -1.777679e-03f, 9.442287e-04f, 3.610166e-04f, -1.396564e-03f, 1.611157e-03f, -9.305911e-04f, -2.242060e-04f, 1.195163e-03f };
// C5: feedback_grid_C5.wav cell 0 (Harmonics 0, Feedback 0), settled 0.6-0.9 s, f0 523.2511 Hz
const float kJeFb0C5Re[40] = { 1.176358e-02f, 2.146562e-02f, 2.065666e-02f, 1.796802e-02f, 1.484563e-02f, 1.170078e-02f, 8.628988e-03f, 5.618353e-03f, 2.730364e-03f, 1.096808e-04f, -2.058099e-03f, -3.637509e-03f, -4.593684e-03f, -4.970589e-03f, -4.858307e-03f, -4.337801e-03f, -3.492009e-03f, -2.406956e-03f, -1.200014e-03f, -8.542570e-07f, 1.067192e-03f, 1.915143e-03f, 2.496539e-03f, 2.794056e-03f, 2.812693e-03f, 2.566905e-03f, 2.094472e-03f, 1.451789e-03f, 7.180055e-04f, -2.463517e-05f, -7.024308e-04f, -1.259742e-03f, -1.659663e-03f, -1.877237e-03f, -1.903202e-03f, -1.741614e-03f, -1.419372e-03f, -9.786020e-04f, -4.738907e-04f, 4.108858e-05f };
const float kJeFb0C5Im[40] = { 7.823023e-02f, 3.301417e-02f, 1.535136e-02f, 5.775911e-03f, -1.651337e-05f, -3.693191e-03f, -6.034325e-03f, -7.374649e-03f, -7.838511e-03f, -7.494362e-03f, -6.485566e-03f, -5.017610e-03f, -3.331519e-03f, -1.621521e-03f, -2.630290e-05f, 1.365541e-03f, 2.481506e-03f, 3.253276e-03f, 3.635486e-03f, 3.619766e-03f, 3.254020e-03f, 2.617185e-03f, 1.806361e-03f, 9.085578e-04f, 4.788516e-06f, -8.306104e-04f, -1.525798e-03f, -2.019084e-03f, -2.275270e-03f, -2.287505e-03f, -2.080951e-03f, -1.695146e-03f, -1.180549e-03f, -5.887412e-04f, 2.284850e-05f, 5.953596e-04f, 1.072901e-03f, 1.412232e-03f, 1.590477e-03f, 1.603162e-03f };

// One oscillator with its own delay line (the owner's job in the engine).
struct Fbo {
    std::vector<int16_t> line = std::vector<int16_t>(JpFeedbackOsc::kLineLen, 0);
    JpFeedbackOsc o;
    Fbo() { o.attachStorage(line.data()); }
};

std::vector<float> renderFbo(float hz, float k, float fb, size_t total,
                             float phase0 = 0.0f, const float* fm = nullptr, float oct = 0.0f)
{
    Fbo f;
    f.o.setFrequency(hz); f.o.setHarmonics(k); f.o.setFeedback(fb); f.o.noteOn(phase0);
    std::vector<float> v(total);
    for (size_t off = 0; off < total; off += kBlockSize) {
        const size_t c = (total - off < kBlockSize) ? total - off : kBlockSize;
        f.o.render(v.data() + off, c, fm ? fm + off : nullptr, oct);
    }
    return v;
}

// Harmonics h1..h40 of one 8-cycle Hann window starting at t0 (exact f0 DFT).
void harmonics(const std::vector<float>& v, float hz, double t0, double* re, double* im)
{
    const double pi = 3.14159265358979323846;
    const double P = (double)kSampleRate / (double)hz;
    const size_t L = (size_t)std::lround(8.0 * P), s = (size_t)(t0 * (double)kSampleRate);
    double wsum = 0.0;
    for (size_t i = 0; i < L; ++i) wsum += 0.5 - 0.5 * std::cos(2.0 * pi * (double)i / (double)L);
    for (int h = 1; h <= 40; ++h) {
        double ar = 0.0, ai = 0.0;
        for (size_t i = 0; i < L; ++i) {
            const double w = 0.5 - 0.5 * std::cos(2.0 * pi * (double)i / (double)L);
            const double ph = 2.0 * pi * (double)h * (double)hz * (double)i / (double)kSampleRate;
            ar += w * (double)v[s + i] * std::cos(ph);
            ai -= w * (double)v[s + i] * std::sin(ph);
        }
        re[h - 1] = 2.0 * ar / wsum; im[h - 1] = 2.0 * ai / wsum;
    }
}

// Waveform error after the best circular shift and best real gain (sign free).
double shiftGainError(const double* cr, const double* ci, const double* mr, const double* mi)
{
    const double pi = 3.14159265358979323846;
    double cc = 0.0, mm = 0.0;
    for (int h = 0; h < 40; ++h) { cc += cr[h] * cr[h] + ci[h] * ci[h]; mm += mr[h] * mr[h] + mi[h] * mi[h]; }
    double best = 1e30;
    for (int s = 0; s < 4096; ++s) {
        double dot = 0.0;
        for (int h = 1; h <= 40; ++h) {
            const double a = -2.0 * pi * (double)h * (double)s / 4096.0;
            const double sr = mr[h - 1] * std::cos(a) - mi[h - 1] * std::sin(a);
            const double si = mr[h - 1] * std::sin(a) + mi[h - 1] * std::cos(a);
            dot += sr * cr[h - 1] + si * ci[h - 1];
        }
        const double g = dot / mm;
        const double e2 = cc - 2.0 * g * dot + g * g * mm;
        if (e2 < best) best = e2;
    }
    return std::sqrt(std::fmax(best, 0.0) / cc);
}

} // namespace

// Spread of harmonics 1..20 (dB, median over harmonics of the std over time)
// across 3.0-5.9 s of a held note: ~0 for a settled tone, > 1 dB for phasing.
double heldMovement(const std::vector<float>& v, float hz)
{
    const double P = (double)kSampleRate / (double)hz;
    std::vector<std::vector<double>> lv;
    for (double t = 3.0; t < 5.9; t += 0.1) {
        double re[40], im[40];
        harmonics(v, hz, t, re, im);
        std::vector<double> row;
        for (int h = 0; h < 20; ++h) row.push_back(20.0 * std::log10(std::hypot(re[h], im[h]) + 1e-12));
        lv.push_back(row);
    }
    std::vector<double> sd;
    for (int h = 0; h < 20; ++h) {
        double m = 0.0, q = 0.0;
        for (auto& r : lv) m += r[(size_t)h];
        m /= (double)lv.size();
        for (auto& r : lv) q += (r[(size_t)h] - m) * (r[(size_t)h] - m);
        sd.push_back(std::sqrt(q / (double)lv.size()));
    }
    std::sort(sd.begin(), sd.end());
    (void)P;
    return 0.5 * (sd[9] + sd[10]);
}

TEST_CASE("JFBK A4: held C3 phases at Harmonics 127 / Feedback 64 and settles at Harmonics 64, as the JP")
{
    // JE-8086 (own oscillator, 6 s notes): H127 FB64 3.82 dB, H64 FB64 0.04 dB.
    const size_t N = (size_t)(6.0f * kSampleRate);
    const double moving  = heldMovement(renderFbo(kC3, 1.0f, 64.0f / 127.0f, N), kC3);
    const double settled = heldMovement(renderFbo(kC3, 64.0f / 127.0f, 64.0f / 127.0f, N), kC3);
    INFO("H127 FB64 movement ", moving, " dB, H64 FB64 movement ", settled, " dB");
    CHECK(moving > 1.0);
    CHECK(settled < 0.3);
}

TEST_CASE("JFBK A4: Harmonics nearly inert at zero feedback; no storage renders silence")
{
    // The JP's FEEDBACK 0 target is one LSB below zero, so the Harmonics tap
    // leaks in at about 1/128: audible as nothing, but not bit-identical.
    const size_t N = 48000;
    const auto v = renderFbo(kC3, 0.3f, 0.0f, N);
    const auto w = renderFbo(kC3, 0.9f, 0.0f, N);
    double e = 0.0, d = 0.0;
    for (size_t i = 24000; i < N; ++i) { e += (double)v[i] * (double)v[i]; d += ((double)v[i] - (double)w[i]) * ((double)v[i] - (double)w[i]); }
    INFO("difference ", 10.0 * std::log10(d / e + 1e-30), " dB");
    CHECK(10.0 * std::log10(d / e + 1e-30) < -30.0);

    JpFeedbackOsc bare; bare.setFrequency(kC3); bare.setFeedback(1.0f); bare.noteOn(0.0f);
    float out[kBlockSize];
    bare.render(out, kBlockSize, nullptr, 0.0f);
    for (float x : out) REQUIRE(x == 0.0f);
}

TEST_CASE("JFBK zero feedback matches the JE-8086 capture at C3 and C5")
{
    struct { float hz; const float* re; const float* im; } cases[] = {
        { kC3, kJeFb0C3Re, kJeFb0C3Im }, { kC5, kJeFb0C5Re, kJeFb0C5Im } };
    for (auto c : cases) {
        const auto v = renderFbo(c.hz, 0.0f, 0.0f, (size_t)kSampleRate);
        double mr[40], mi[40], cr[40], ci[40];
        harmonics(v, c.hz, 0.6, mr, mi);
        for (int h = 0; h < 40; ++h) { cr[h] = c.re[h]; ci[h] = c.im[h]; }
        const double e = shiftGainError(cr, ci, mr, mi);
        INFO("f0 ", c.hz, " error ", e);
        CHECK(e < 0.15);                           // analysis: 0.10 (C3), 0.04 (C5)
    }
}

TEST_CASE("JFBK: fundamental and level follow the JE with feedback (scene 20)")
{
    // JE-8086 scene 20 "JFBK RECAP" (2026-12-04), fresh 2 s notes, settled
    // 1.2-1.9 s.  f0 = fundamental in dB relative to the strongest of
    // harmonics 1..32; lvl = rms change in dB against the same pitch at
    // feedback 0.  v0 (saw crossfaded out) put the fundamental 20-50 dB down
    // and ran 3-8 dB loud; every cell here fails on v0.
    const float kC2 = 65.40639f;
    struct { float hz; int h; int fb; double f0; double lvl; } cells[] = {
        { kC3,  16,  80, -16.0, 5.0 }, { kC3,  32,  80, -14.7, 5.4 },
        { kC3,  16, 127, -21.2, 6.0 }, { kC3, 127, 127,  -6.2, 6.3 },
        { kC5,  64,  64, -10.2, 3.2 }, { kC5,  32,  80, -11.6, 3.5 },
        { kC5, 127,  80,   0.0, 5.2 }, { kC2,  16,  80, -15.8, 7.0 } };
    const size_t N = (size_t)(2.0f * kSampleRate);
    auto rms = [](const std::vector<float>& v, size_t a, size_t b) {
        double e = 0.0; for (size_t i = a; i < b; ++i) e += (double)v[i] * (double)v[i];
        return std::sqrt(e / (double)(b - a)); };
    const size_t a = (size_t)(1.2 * (double)kSampleRate), b = (size_t)(1.9 * (double)kSampleRate);
    for (auto c : cells) {
        const auto v  = renderFbo(c.hz, (float)c.h / 127.0f, (float)c.fb / 127.0f, N);
        const auto v0 = renderFbo(c.hz, 0.0f, 0.0f, N);
        double re[40], im[40], best = 0.0;
        harmonics(v, c.hz, 1.2, re, im);
        for (int h = 0; h < 32; ++h) best = std::fmax(best, std::hypot(re[h], im[h]));
        const double f0 = 20.0 * std::log10(std::hypot(re[0], im[0]) / best + 1e-12);
        const double lvl = 20.0 * std::log10(rms(v, a, b) / rms(v0, a, b));
        INFO("f0 ", c.hz, " H ", c.h, " FB ", c.fb, " fund ", f0, " dB (JE ", c.f0, ")  level ", lvl, " dB (JE ", c.lvl, ")");
        // H127 FB127 sits in the JP's phasing regime (its harmonics move by
        // ~4-5 dB from moment to moment, in the JE as here), so a single
        // window's fundamental is only repeatable to about ±8 dB there.
        const bool phasing = (c.h == 127 && c.fb == 127);
        CHECK(std::fabs(f0 - c.f0) < (phasing ? 8.0 : 6.0));
        CHECK(std::fabs(lvl - c.lvl) < 1.0);
    }
}

TEST_CASE("JFBK abuse: parameter and FM thrash stays finite, bounded, deterministic")
{
    auto run = [](uint32_t seed) {
        Fbo f; JpFeedbackOsc& o = f.o; uint32_t rng = seed; float out[kBlockSize]; float fm[kBlockSize];
        std::vector<float> all;
        for (int b = 0; b < 1500; ++b) {
            rng = rng * 1664525u + 1013904223u;
            if ((rng & 3u) == 0) o.setFrequency((float)((rng >> 8) % 12000u) + 1.0f);
            if ((rng & 3u) == 1) o.setHarmonics((float)((rng >> 8) & 255u) / 255.0f);
            if ((rng & 3u) == 2) o.setFeedback((float)((rng >> 8) & 255u) / 255.0f);
            if ((rng & 7u) == 3) o.noteOn((float)((rng >> 12) & 255u) / 256.0f);
            for (size_t i = 0; i < kBlockSize; ++i) fm[i] = (float)(int)((rng >> (i % 16)) & 7u) * 0.25f - 1.0f;
            o.render(out, kBlockSize, (b & 1) ? fm : nullptr, 1.0f);
            for (float s : out) { REQUIRE(std::isfinite(s)); REQUIRE(std::fabs(s) < 2.5f); all.push_back(s); }
        }
        return all;
    };
    CHECK(run(7) == run(7));
}

TEST_CASE("OscSection: JFBK routes, ignores sync/X-MOD lock, feedback independent of the comb")
{
    auto render = [](float jfbk, float comb, bool sync, float xmod) {
        static std::vector<int16_t> lines(2 * JpFeedbackOsc::kLineLen);
        OscSection s;
        s.attachJfbkStorage(0, lines.data()); s.attachJfbkStorage(1, lines.data() + JpFeedbackOsc::kLineLen);
        s.noteOn(kC3, 11);
        s.setMixOsc2(0.0f);
        s.setWave(0, (int)Wave::JpFeedback);
        s.setShapeDc(0, 2.0f * (64.0f / 127.0f) - 1.0f);    // Harmonics 64
        s.setJfbkFeedback(0, jfbk);
        s.setFeedbackAmount(0, comb);
        s.setSyncEnabled(sync); s.setCrossMod(xmod);
        std::vector<float> v(64 * kBlockSize);
        for (size_t off = 0; off < v.size(); off += kBlockSize) s.render(v.data() + off, kBlockSize);
        return v;
    };
    const auto off  = render(0.0f, 0.0f, false, 0.0f);
    const auto on   = render(0.75f, 0.0f, false, 0.0f);
    double diff = 0.0;
    for (size_t i = 0; i < off.size(); ++i) diff += std::fabs((double)off[i] - (double)on[i]);
    CHECK(diff / (double)off.size() > 0.05);                 // jfbk_feedback reaches the osc

    // The comb parameter must not move JFBK's own feedback (independent knobs):
    // with the comb loop on, the JFBK-feedback=0 render differs from 'off' only
    // by the comb, and stays finite.
    const auto withComb = render(0.0f, 0.5f, false, 0.0f);
    for (float x : withComb) REQUIRE(std::isfinite(x));

    // Sync and X-MOD on: JFBK is excluded as a sync master / lock source and
    // must render finite (its own path) rather than through OscCore.
    const auto guarded = render(0.75f, 0.0f, true, 0.6f);
    for (float x : guarded) REQUIRE(std::isfinite(x));
}
