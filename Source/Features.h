#pragma once
// AutoDeEss: how hard AUTO works at each AMOUNT, and THE FREE / UPGRADE SPLIT.
// Everything about what is free and what needs the upgrade lives in this file. To move a feature, flip its flag
// below: the processor (audio), the editor (padlocks) and the tests all read it.
//
// Parameter order is saved in sessions and automation: never reorder or insert, only append.

#include <juce_core/juce_core.h>
#include <cmath>

namespace ade
{
inline float dbToGain (float db) { return std::pow (10.0f, db * 0.05f); }
inline float gainToDb (float g)  { return 20.0f * std::log10 (std::max (g, 1.0e-12f)); }

inline constexpr float defaultAmount = 35.0f;   // %
inline constexpr float lookaheadMs   = 5.0f;    // the audio is delayed this much so the first "s" is caught (latency)

// ── What AMOUNT means (a = 0..1) ────────────────────────────────────────────────
// Detection is relative: the sibilance band against the voice's own body (300 Hz - 3 kHz), so it doesn't care how
// loud the take is. AUTO learns the voice's normal top-to-body balance (where 90 % of the moments sit) and only
// works on what pokes out above it. Rule (Sam, 2 Dec): gentle by default. At 35 % the loudest esses come down about
// 3-5 dB, nothing else moves, no lisp. Heavy only at the top of AMOUNT.
inline float thresholdOffsetDbFor (float a) { a = juce::jlimit (0.0f, 1.0f, a); return 2.0f - 7.0f * a; }  // added to the AUTO threshold (see thresholdPosition)
inline float rangeDbFor (float a)            { a = juce::jlimit (0.0f, 1.0f, a); return a <= 0.0f ? 0.0f : 2.0f + 10.0f * a; }  // most it takes off
inline float slopeFor (float a) { a = juce::jlimit (0.0f, 1.0f, a); return 0.5f + 0.45f * a; }   // dB off per dB over (soft at the default, firmer up high)
inline constexpr float kneeDb = 4.0f;
inline constexpr float thresholdPosition = 0.8f;   // the AUTO threshold sits this far from the voice's median ratio up to its 90th percentile

// Where AUTO looks for the esses (the "s" / "sh" / "t" band): a bank of half-octave bands, the found centre glides.
inline constexpr float minFreq = 3200.0f, maxFreq = 13000.0f, startFreq = 6500.0f;

// ── THE FREE / UPGRADE SPLIT ──────────────────────────────────────────────────
// true = needs the upgrade (licence key or 7-day trial). false = free.
// Always free: AMOUNT, AUTO (finds the band + the threshold), HEAR ESSES (what's taken out), ORIGINAL (A/B), the display.
namespace gate
{
    inline constexpr bool upgradeManualFreq = true;   // free: the band is AUTO
    inline constexpr bool upgradeWide       = true;   // free: off (only the ess band dips)
}

inline constexpr const char* licenceProduct = "autodeess";   // NOT on the server's product allowlist yet
inline constexpr const char* buyUrl = "https://99hertz.com/autodeess?utm_source=plugin&utm_medium=autodeess&utm_campaign=upgrade";
} // namespace ade
