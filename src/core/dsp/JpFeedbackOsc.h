// =============================================================================
// JpFeedbackOsc.h — JP-8000 "FEEDBACK OSC" (wave "JFBK"), the JP's own loop,
//                   in the JP's own arithmetic and at the JP's own rate
// =============================================================================
//
// ROLE
//   A separate oscillator class (owned per unit by OscSection, like
//   SupersawOsc) that recreates the JP-8000 OSC1 FEEDBACK OSC.  Controls follow
//   the JP: Ctrl1 = HARMONICS (osc<n>.shape_dc, the shared SHAPE route),
//   Ctrl2 = FEEDBACK AMOUNT (osc<n>.jfbk_feedback).  The FeedbackComb is a
//   different effect and is untouched.
//
// PROVENANCE
//   A1/A2 (2026-12-07): the JP builds this oscillator as a short feedback delay
//   loop driven by a saw (traced in the JE-8086 running the JP firmware).
//   A4 (2026-12-08): the loop sits on a knife-edge — whether a held note
//   settles or keeps phasing depends on the exact arithmetic.  The JP does it
//   in 24-bit integers that round DOWN at every step, at 88.2 kHz, and its
//   control glides stop short when approached from below.  A float loop at
//   48 kHz landed in the wrong state at some settings (e.g. Harmonics 127,
//   Feedback 64, C3: the JP keeps phasing, the float loop locked still).  This
//   version reproduces the JP arithmetic exactly (bit-for-bit against the
//   trace over 12 000 samples) and runs the loop at 88.2 kHz, then resamples
//   to kSampleRate.  Project docs: osc-shapes/jfbk-A1-algorithm-2026-12-07,
//   jfbk-A4-exact-2026-12-08.
//
// SIGNAL FLOW (per LOOP sample at 88.2 kHz; Q23 integers, ±1.0 = ±2^23;
//              ">>" is an arithmetic shift, i.e. rounds down; sat() clips to
//              24 bits; P = one period in loop samples)
//
//   t1 = line[P]                       tap 1: one period back
//   t2 = line[P · (0.5 + h)]           tap 2: HARMONICS (h = H/254, 0 … ½),
//                                      ½ … 1 period back
//        (both: 7-bit linear interpolation, weights sum to 127/128 as on the JP)
//   b1 = sat(2·t1),  b2 = sat(2·t2)
//   s  = sat(70/128·x + 40/128·b1 + g·b2)        g = 51/64 · fb (14-bit)
//   u  = sat(0.998·s + I);  I −= u/256           in-loop DC servo
//   w  = 42/64 · u  → line (14-bit compressed, as the JP's delay RAM)
//   out = 23/64 · w
//
//   Control glides, all inside the loop and all rounding down:
//     P   += (P_target − P) >> 7               per sample (≈ 1.5 ms)
//     h   += ((h_target − h) >> 7) · 8 >> 7    per sample (≈ 23 ms)
//     fb  += ((fb_target − fb) >> 7) · 8 >> 7
//   Rounding down means a glide approached from BELOW stops just short of its
//   target (P by ~0.25 sample, h by ~2.4e-4).  Those tiny offsets are what keep
//   the JP phasing at some settings; they are reproduced on purpose.
//
//   The saw, servo, line and glides free-run across notes, as on the JP (a new
//   note only changes the targets and the saw rate).
//
// RATE CONVERSION
//   Loop at 88.2 kHz → kSampleRate by a 32-tap, 64-phase windowed-sinc
//   interpolator (flat to 18 kHz −0.13 dB, ≥ 54 dB down above 28 kHz).
//
// STORAGE
//   One delay line per unit: kLineLen int16 codes (8 KB), supplied by the
//   owner (SynthCore::attachJfbkPool).  Tracks pitch exactly down to
//   88200 / (kLineLen − 2) ≈ 21.5 Hz.  Without storage the class is silent.
//
// COST (per OUTPUT sample per unit, at 48 kHz): ≈ 1.84 loop steps (each 2
//   interpolated reads, 1 write, ~14 integer multiply-adds, 5 clips, 3 glide
//   steps) + 32 float MACs for the rate conversion.  No tables at run time
//   other than the interpolator; exp2 only under FM, as before.
//
// © 2026 Kris Bishop — MIT licensed.
// =============================================================================
#pragma once

#include <stdint.h>
#include <stddef.h>

#include "core/AudioConfig.h"

namespace JT {

class JpFeedbackOsc {
public:
    // Delay-line length per unit, in int16 codes (power of two: index by mask).
    // PUBLIC so the storage owner can size the pool.
    static constexpr size_t kLineLen = 4096;

    // Attach the owner's line (kLineLen codes).  Clears it.
    void attachStorage(int16_t* line);

    void setFrequency(float hz);      // base pitch (FM is applied per sample)
    void setHarmonics(float k01);     // JP Ctrl1, 0..1 (OscSection's SHAPE value)
    void setFeedback(float fb01);     // JP Ctrl2, 0..1 (osc<n>.jfbk_feedback)

    // New note.  The JP's loop free-runs: nothing is reset here (the start
    // phase is ignored on purpose); the new pitch arrives via setFrequency().
    void noteOn(float /*phase01*/) {}

    // Kept for OscSection's per-voice seeding call; the loop has no random part.
    void seedNoise(uint32_t) {}

    void render(float* out, size_t n, const float* fmBuf, float fmOctaves);

private:
    void    loopStep(int32_t inc);    // one 88.2 kHz loop sample → _hist

    int16_t* _line   = nullptr;       // owner's delay line (packed codes)
    uint32_t _pos    = 0;             // write position (counts DOWN, as the JP)

    // JP loop state (Q23 unless noted).
    int32_t _per     = -127;          // period glide, 1/512 sample (JP idle value)
    int32_t _h       = 0;             // Harmonics glide
    int32_t _g       = 0;             // Feedback glide
    int32_t _x       = 0;             // saw, 24-bit wrap
    int32_t _servo   = 0;             // I

    // Targets (set from the control plane).
    int32_t _perTgt  = 0;
    int32_t _hTgt    = 0;
    int32_t _gTgt    = 0;
    float   _incBase = 0.0f;          // saw step in Q23 per loop sample (float)
    float   _baseHz  = 440.0f;

    // Rate conversion 88.2 kHz → kSampleRate.
    static constexpr uint32_t kHist = 64;   // loop-sample history (power of two)
    float    _hist[kHist] = {};
    uint32_t _produced = 0;           // loop samples produced (wraps)
    uint32_t _ti       = 0;           // output time, integer loop index
    float    _tf       = 0.0f;        // output time, fraction
};

} // namespace JT
