#pragma once
// AutoDeEss engine.
//  Detector (on the mid, L+R, undelayed): everything above ~0.75 x the ess band (esses are broadband noise) against
//  the voice's body (300 Hz - 3 kHz). The ratio is in dB, so the take's loudness doesn't matter. AUTO tracks where
//  that ratio normally sits (its median and 90th percentile while the voice plays) and puts the threshold 80 % of
//  the way up, so only the real esses cross it. Fast envelopes (5 ms release, 10 ms gain release, 5 ms lookahead)
//  keep the cut inside the ess, so the vowel after it keeps its air.
//  A bank of 8 bands finds the ess band: what it hears during the loudest 10 % of "air vs voice" moments (detected
//  independently of the band it's working on, so it can't lock onto itself) against what it hears all the time;
//  the band that rises most during esses (energy x lift^3) wins.
//  Audio: delayed by the lookahead, then a dynamic bell at the found centre (or a dynamic high shelf with WIDE),
//  the same gain on both channels. Phase-coherent: the bell is a peaking EQ, so with no reduction it is a wire.
// No allocation in process(); everything is sized in prepare().

#include "Features.h"
#include <algorithm>
#include <array>
#include <vector>

namespace ade
{
struct Svf
{
    float g = 0, k = 1.41421356f, a1 = 0, a2 = 0, a3 = 0, ic1 = 0, ic2 = 0;
    void set (double fc, double q, double fs)
    {
        g = (float) std::tan (juce::MathConstants<double>::pi * juce::jlimit (5.0, fs * 0.45, fc) / fs);
        k = (float) (1.0 / q);
        a1 = 1.0f / (1.0f + g * (g + k)); a2 = g * a1; a3 = g * a2;
    }
    void reset() { ic1 = ic2 = 0; }
    inline void tick (float x, float& lp, float& bp, float& hp)
    {
        const float v3 = x - ic2;
        const float v1 = a1 * ic1 + a2 * v3;
        const float v2 = ic2 + a2 * ic1 + a3 * v3;
        ic1 = 2.0f * v1 - ic1; ic2 = 2.0f * v2 - ic2;
        lp = v2; bp = v1; hp = x - k * v1 - v2;
    }
    inline float bpNorm (float x) { float l, b, h; tick (x, l, b, h); return k * b; }   // 0 dB at the centre
    inline float hp (float x)     { float l, b, h; tick (x, l, b, h); return h; }
    inline float lp (float x)     { float l, b, h; tick (x, l, b, h); return l; }
};

struct Settings
{
    float amount = 0.35f;
    bool  freqAuto = true;
    float manualFreq = 6500.0f;
    bool  wide = false;
};

class Engine
{
public:
    static constexpr int numBands = 8;

    void prepare (double sampleRate, int maxBlock)
    {
        fs = sampleRate;
        lookahead = juce::jmax (1, (int) std::round (lookaheadMs * 0.001 * fs));
        dlen = 1; while (dlen < lookahead + 2) dlen <<= 1;
        for (auto& d : delay) d.assign ((size_t) dlen, 0.0f);
        juce::ignoreUnused (maxBlock);
        // detector envelopes (energy): the ess band is fast, the body a little slower
        sAtt = coef (0.0003); sRel = coef (0.005); vAtt = coef (0.001); vRel = coef (0.080);
        gAtt = coef (0.0006); gRel = coef (0.010);
        levA = coef (0.050);
        bodyHp.set (300.0, 0.707, fs); bodyLp.set (3000.0, 0.707, fs);
        for (auto& f : airHp) f.set (4500.0, 0.707, fs);   // "is this an ess?" for the finder: everything above 4.5 kHz
        for (int b = 0; b < numBands; ++b)
        {
            bandHz[(size_t) b] = minFreq * std::pow (maxFreq / minFreq, (float) b / (numBands - 1));
            bank[(size_t) b].set (std::min ((double) bandHz[(size_t) b], fs * 0.42), 2.8, fs);
        }
        fcCur = startFreq; retune (fcCur, false);
        reset();
    }

    void reset()
    {
        for (auto& d : delay) std::fill (d.begin(), d.end(), 0.0f);
        wpos = 0;
        for (auto& f : bank) f.reset();
        bodyHp.reset(); bodyLp.reset(); for (auto& h : detHp) h.reset(); for (auto& a : apply) a.reset();
        eS = eV = 1.0e-9f; grDb = 0; lev = 0;
        bankAcc.fill (0.0f); bankAll.fill (0.0f); eventSamples = 0;
        for (auto& f : airHp) f.reset();
        eA = 1.0e-9f; qA90 = -12.0f;
        q90 = -12.0f; q50 = -20.0f; learnedSamples = 0;
        decim = 0;
    }

    // L, R in place. delta: what was taken out (HEAR ESSES). orig: the dry, delayed by the lookahead (ORIGINAL).
    // mode: 0 = normal, 1 = hear esses, 2 = original.
    void process (float* L, float* R, int n, const Settings& s, int mode)
    {
        const float a = s.amount;
        const float range = rangeDbFor (a), offs = thresholdOffsetDbFor (a), slope = slopeFor (a), knee = kneeDb;
        // where it works: AUTO's found centre (glides), or the manual one
        const float wantFc = s.freqAuto ? fcAuto : s.manualFreq;
        const float maxMove = std::pow (2.0f, (float) n / (float) fs);   // at most an octave per second
        fcCur = juce::jlimit (fcCur / maxMove, fcCur * maxMove, wantFc);
        if (std::abs (fcCur - fcTuned) > fcTuned * 0.002f || s.wide != wideTuned) retune (fcCur, s.wide);

        float grMax = 0.0f;
        for (int i = 0; i < n; ++i)
        {
            const float l = L[i], r = R[i];
            const float m = 0.5f * (l + r);
            // ── detector ──
            const float body = bodyLp.lp (bodyHp.hp (m));
            const float sib = detHp[1].hp (detHp[0].hp (m));   // everything above ~0.75 x the band: esses are broadband noise
            const float s2 = sib * sib, v2 = body * body;
            eS = s2 + (s2 > eS ? sAtt : sRel) * (eS - s2);
            eV = v2 + (v2 > eV ? vAtt : vRel) * (eV - v2);
            lev = m * m + levA * (lev - m * m);
            const bool playing = lev > 1.0e-7f;   // about -70 dBFS
            const float ratioDb = 10.0f * std::log10 ((eS + 1.0e-12f) / (eV + 1.0e-10f));
            const float air = airHp[1].hp (airHp[0].hp (m)), a2 = air * air;
            eA = a2 + (a2 > eA ? sAtt : sRel) * (eA - a2);
            // AUTO threshold: running 50th / 90th percentiles of the ratio while the voice plays (every 8 samples)
            if (playing && ++decim >= 8)
            {
                decim = 0;
                const float step = learnedSamples < (int) (fs / 8 * 2.0) ? 0.08f : 0.012f;   // fast at first, then settle
                q90 += step * (ratioDb > q90 ? 0.9f : -0.1f);
                q50 += step * (ratioDb > q50 ? 0.5f : -0.5f);
                const float airDb = 10.0f * std::log10 ((eA + 1.0e-12f) / (eV + 1.0e-10f));
                qA90 += step * (airDb > qA90 ? 0.9f : -0.1f);
                airEvent = airDb > qA90;
                ++learnedSamples;
            }
            const float thr = q50 + thresholdPosition * (q90 - q50) + offs;   // between the typical voice and its loudest esses
            float over = ratioDb - thr;
            float want = 0.0f;
            if (playing && range > 0.0f && over > -knee * 0.5f)
            {
                if (over < knee * 0.5f) { const float x = over + knee * 0.5f; want = slope * x * x / (2.0f * knee); }
                else want = slope * over;
                want = std::min (want, range);
            }
            grDb = want + (want > grDb ? gAtt : gRel) * (grDb - want);
            grMax = std::max (grMax, grDb);
            // ── where are the esses? (the bank only listens while one is happening) ──
            // the bank always runs; what it hears during esses (the loudest 10 % of the air vs the voice, found
            // independently of the band it's working on now, so it can't lock onto itself) is compared with what it
            // hears all the time: the ess band is the one that rises most, weighted by how much of the ess it holds
            if (playing)
            {
                for (int b = 0; b < numBands; ++b)
                {
                    const float y = bank[(size_t) b].bpNorm (m), y2 = y * y;
                    bankAll[(size_t) b] += y2;
                    if (airEvent) bankAcc[(size_t) b] += y2;
                }
                if (airEvent) ++eventSamples;
            }
            // ── audio: delayed by the lookahead, then the dynamic bell / shelf ──
            delay[0][(size_t) wpos] = l; delay[1][(size_t) wpos] = r;
            const int rp = (wpos - lookahead) & (dlen - 1);
            wpos = (wpos + 1) & (dlen - 1);
            const float dl = delay[0][(size_t) rp], dr = delay[1][(size_t) rp];
            const float g = grDb > 0.001f ? dbToGain (-grDb) - 1.0f : 0.0f;
            float yl, yr;
            if (wideTuned) { yl = dl + g * apply[0].hp (dl); yr = dr + g * apply[1].hp (dr); }
            else           { yl = dl + g * apply[0].bpNorm (dl); yr = dr + g * apply[1].bpNorm (dr); }
            if (mode == 1)      { L[i] = dl - yl; R[i] = dr - yr; }
            else if (mode == 2) { L[i] = dl; R[i] = dr; }
            else                { L[i] = yl; R[i] = yr; }
        }
        if (eS < 1.0e-20f) eS = 0; if (eV < 1.0e-20f) eV = 1.0e-20f;
        grNow = grDb; grPeakBlock = grMax;
        thresholdDb = q50 + thresholdPosition * (q90 - q50) + offs; ratioNowDb = 10.0f * std::log10 ((eS + 1.0e-12f) / (eV + 1.0e-10f));
        // update the found centre from what the bank heard during esses (every ~0.25 s of ess)
        if (eventSamples > (int) (0.25 * fs)) findCentre();
    }

    int latency() const { return lookahead; }
    float centreHz() const { return fcCur; }
    float autoCentreHz() const { return fcAuto; }
    float grNow = 0, grPeakBlock = 0, thresholdDb = 0, ratioNowDb = -100;
    void setAutoCentre (float f) { fcAuto = juce::jlimit (minFreq, maxFreq, f); }

private:
    float coef (double seconds) const { return (float) std::exp (-1.0 / (seconds * fs)); }

    void retune (float fc, bool wide)
    {
        fcTuned = fc; wideTuned = wide;
        for (auto& h : detHp) h.set (fc * 0.75, 0.707, fs);
        for (auto& a : apply) { if (wide) a.set (fc * 0.72, 0.707, fs); else a.set (fc, 0.9, fs); }
    }

    void findCentre()
    {
        std::array<double, numBands> score {};
        int best = 0;
        for (int b = 0; b < numBands; ++b)
        {
            { const double lift = bankAll[(size_t) b] > 0 ? (double) bankAcc[(size_t) b] / bankAll[(size_t) b] : 0.0; score[(size_t) b] = bankAcc[(size_t) b] * lift * lift * lift; }   // energy x lift^3: what rises during esses wins over what is merely loud
            if (score[(size_t) b] > score[(size_t) best]) best = b;
        }
        // log-weighted centre of the peak band and its neighbours
        double num = 0, den = 0;
        for (int b = std::max (0, best - 1); b <= std::min (numBands - 1, best + 1); ++b)
        {
            const double w = score[(size_t) b];
            num += w * std::log (bandHz[(size_t) b]); den += w;
        }
        const float found = den > 0 ? (float) std::exp (num / den) : fcAuto;
        fcAuto = juce::jlimit (minFreq, maxFreq, fcAuto * 0.5f + found * 0.5f);   // settle over a few esses
        bankAcc.fill (0.0f); bankAll.fill (0.0f); eventSamples = 0;
    }

    double fs = 44100.0;
    int lookahead = 66, dlen = 128, wpos = 0;
    std::array<std::vector<float>, 2> delay;
    Svf bodyHp, bodyLp;
    std::array<Svf, 2> detHp;
    std::array<Svf, 2> apply;
    std::array<Svf, numBands> bank;
    std::array<float, numBands> bandHz {}, bankAcc {}, bankAll {};
    std::array<Svf, 2> airHp;
    float eA = 0, qA90 = -12; bool airEvent = false;
    int eventSamples = 0, learnedSamples = 0, decim = 0;
    float sAtt = 0, sRel = 0, vAtt = 0, vRel = 0, gAtt = 0, gRel = 0, levA = 0;
    float eS = 0, eV = 0, lev = 0, grDb = 0, q90 = -12, q50 = -20;
    float fcCur = startFreq, fcAuto = startFreq, fcTuned = -1; bool wideTuned = false;
};
} // namespace ade
