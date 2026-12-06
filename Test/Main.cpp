// AutoDeEss offline tests (not shipped).
//   AutoDeEssTest <outdir> [only]          every test; UI snapshots go to <outdir>
//   AutoDeEssTest ui <outdir>              UI snapshots only
//   AutoDeEssTest promo3d <outdir> <vocal.wav> <bpm>   the take for the Blender 3D promo (frames + audio + layout.json)
//   AutoDeEssTest render <in.wav> <out.wav> <amount %> [wide 0/1]   render a file (A/B material; latency removed)
// Real sources: AUTODEESS_SOURCES = a folder of vocal WAVs (Splice / pack audio, never committed).
#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_audio_formats/juce_audio_formats.h>
#include "../Source/PluginProcessor.h"
#include "../Source/PluginEditor.h"
#include "LicenceTests.h"
#include "Promo3D.h"
#include <atomic>
#include <cstdio>
#include <new>

static thread_local bool countAllocs = false;
static std::atomic<int> allocCount { 0 };
void* operator new (std::size_t n)
{
    if (countAllocs) ++allocCount;
    if (void* p = std::malloc (n == 0 ? 1 : n)) return p;
    throw std::bad_alloc();
}
void* operator new[] (std::size_t n) { return operator new (n); }
void operator delete (void* p) noexcept { std::free (p); }
void operator delete[] (void* p) noexcept { std::free (p); }
void operator delete (void* p, std::size_t) noexcept { std::free (p); }
void operator delete[] (void* p, std::size_t) noexcept { std::free (p); }

using APP = AutoDeEssAudioProcessor;
using Buf = juce::AudioBuffer<float>;
static double SR = 44100.0;
static constexpr int BS = 512;
static int failures = 0;
static const double twoPi = juce::MathConstants<double>::twoPi;
static void check (bool ok, const juce::String& what)
{
    std::printf ("  [%s] %s\n", ok ? "PASS" : "FAIL", what.toRawUTF8());
    if (! ok) ++failures;
}
static juce::String f1 (double v) { return juce::String (v, 1); }
static juce::String f2 (double v) { return juce::String (v, 2); }

// ── A synthetic singer: vowels (a buzzy 140-220 Hz voice through two formants) with "s" bursts (noise around essHz) ──
// Returns the voice and a mask of which samples are esses.
struct Voice { Buf b; std::vector<char> ess; };
static Voice singer (double secs, double essHz = 7000.0, double essDb = -6.0, double gain = 0.3)
{
    Voice v; v.b.setSize (2, (int) (secs * SR)); v.ess.assign ((size_t) v.b.getNumSamples(), 0);
    juce::Random r (11);
    juce::IIRFilter f1, f2, fe1, fe2;
    f1.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, 700.0, 2.0)); f2.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, 1800.0, 3.0));
    fe1.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, essHz, 2.0)); fe2.setCoefficients (juce::IIRCoefficients::makeBandPass (SR, essHz, 2.0));
    const int syl = (int) (0.6 * SR);   // 600 ms syllables: 480 ms vowel, then a 120 ms "s"
    double ph = 0;
    for (int i = 0; i < v.b.getNumSamples(); ++i)
    {
        const int k = i % syl; const bool isEss = k > (int) (0.48 * SR);
        const double f0 = 140.0 + 80.0 * ((i / syl) % 3) / 2.0;
        ph += f0 / SR; if (ph > 1) ph -= 1;
        const float buzz = (float) (2 * ph - 1);
        const float env = (float) std::min (1.0, std::min (k / (0.02 * SR), (0.48 * SR - k) / (0.02 * SR)));
        float x = isEss ? 0.0f : env * (f1.processSingleSampleRaw (buzz) * 0.9f + f2.processSingleSampleRaw (buzz) * 0.5f + buzz * 0.03f);
        if (! isEss) { f1.processSingleSampleRaw (0); }
        if (isEss)
        {
            const float ee = (float) std::sin (juce::MathConstants<double>::pi * (k - 0.48 * SR) / (0.12 * SR));
            x += ee * (float) juce::Decibels::decibelsToGain (essDb) * 2.5f * fe2.processSingleSampleRaw (fe1.processSingleSampleRaw (r.nextFloat() * 2 - 1));
            v.ess[(size_t) i] = 1;
        }
        else fe2.processSingleSampleRaw (fe1.processSingleSampleRaw (0.001f * (r.nextFloat() * 2 - 1)));   // a breath of air in the vowels
        v.b.setSample (0, i, x * (float) gain); v.b.setSample (1, i, x * (float) gain);
    }
    return v;
}
static Buf readWav (const juce::File& f, double secs = 20.0)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (f));
    if (rd == nullptr) return {};
    const int n = (int) juce::jmin ((juce::int64) (secs * rd->sampleRate), rd->lengthInSamples);
    Buf b (2, n); rd->read (&b, 0, n, 0, true, true);
    return b;
}

static void setParam (APP& p, const char* id, float plain) { auto* prm = p.apvts.getParameter (id); prm->setValueNotifyingHost (prm->convertTo0to1 (plain)); }
static void setLicence (APP& p, int kind)
{
    hz::LicenceInfo li; li.kind = (hz::LicenceInfo::Kind) kind; li.email = "buyer@example.com";
    li.expires = kind == hz::LicenceInfo::trial ? juce::Time::currentTimeMillis() / 1000 + 5 * 86400 - 60 : 0;
    p.setLicenceInfo (li);
}
static std::unique_ptr<APP> makeProc (int licKind, double fs = SR, int bs = BS)
{
    auto p = std::make_unique<APP>();
    p->licenceWatcher.reset();
    setLicence (*p, licKind);
    p->setRateAndBufferSizeDetails (fs, bs);
    p->prepareToPlay (fs, bs);
    return p;
}
// runs `in` (looped) for len samples, output shifted back by the latency
static Buf run (APP& p, const Buf& in, int len, int bs = BS)
{
    const int lat = p.getLatencySamples();
    Buf out (2, len), blk (2, bs); out.clear(); juce::MidiBuffer m;
    const int n = in.getNumSamples();
    for (int pos = 0; pos < len + lat; pos += bs)
    {
        const int k = juce::jmin (bs, len + lat - pos);
        blk.setSize (2, k, false, false, true);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < k; ++i) blk.setSample (c, i, in.getSample (juce::jmin (c, in.getNumChannels() - 1), (pos + i) % n));
        p.processBlock (blk, m);
        for (int c = 0; c < 2; ++c) for (int i = 0; i < k; ++i) { const int o = pos + i - lat; if (o >= 0 && o < len) out.setSample (c, o, blk.getSample (c, i)); }
    }
    return out;
}

// energy (dB) of x in [lo, hi] Hz over the samples where mask == want, from `from`
static double bandDb (const Buf& x, const std::vector<char>& mask, char want, double lo, double hi, int from)
{
    juce::IIRFilter a, b, c, d;
    a.setCoefficients (juce::IIRCoefficients::makeHighPass (SR, lo)); b.setCoefficients (juce::IIRCoefficients::makeHighPass (SR, lo));
    c.setCoefficients (juce::IIRCoefficients::makeLowPass (SR, hi)); d.setCoefficients (juce::IIRCoefficients::makeLowPass (SR, hi));
    double e = 0; long cnt = 0;
    for (int i = 0; i < x.getNumSamples(); ++i)
    {
        const float y = d.processSingleSampleRaw (c.processSingleSampleRaw (b.processSingleSampleRaw (a.processSingleSampleRaw (x.getSample (0, i)))));
        if (i >= from && mask[(size_t) i % mask.size()] == want) { e += y * y; ++cnt; }
    }
    return 10.0 * std::log10 (e / std::max (1L, cnt) + 1e-20);
}

// ── 1. The esses come down, gently by default, and nothing else moves ──────
static void essTests()
{
    std::printf ("\n== Esses: found, taken down, the rest untouched ==\n");
    for (double essHz : { 5000.0, 7000.0, 9000.0 })
    {
        auto v = singer (12, essHz);
        auto p = makeProc (hz::LicenceInfo::pro);
        const int len = v.b.getNumSamples();
        auto y = run (*p, v.b, len);
        const int from = len / 2;
        const double essCut = bandDb (y, v.ess, 1, 3000, 16000, from) - bandDb (v.b, v.ess, 1, 3000, 16000, from);
        const double vowelTop = bandDb (y, v.ess, 0, 3000, 16000, from) - bandDb (v.b, v.ess, 0, 3000, 16000, from);
        const double vowelBody = bandDb (y, v.ess, 0, 200, 3000, from) - bandDb (v.b, v.ess, 0, 200, 3000, from);
        const float fc = p->mFc.load();
        check (std::abs (std::log2 (fc / essHz)) < 0.35, "esses at " + f1 (essHz / 1000) + " kHz: found " + f1 (fc / 1000) + " kHz");
        check (essCut < -2.0 && essCut > -7.5, "  default AMOUNT: the esses come down " + f1 (essCut) + " dB (gentle: 2-7.5)");
        check (std::abs (vowelTop) < 0.5 && std::abs (vowelBody) < 0.1, "  between the esses: top " + f2 (vowelTop) + " dB, body " + f2 (vowelBody) + " dB (no dulling, no lisp)");
    }
    {   // the same take 12 dB quieter: about the same work (relative detection)
        auto loud = singer (12, 7000.0, -6.0, 0.3), quiet = singer (12, 7000.0, -6.0, 0.075);
        auto a = makeProc (hz::LicenceInfo::pro), b = makeProc (hz::LicenceInfo::pro);
        const int len = loud.b.getNumSamples();
        auto ya = run (*a, loud.b, len), yb = run (*b, quiet.b, len);
        const double ca = bandDb (ya, loud.ess, 1, 3000, 16000, len / 2) - bandDb (loud.b, loud.ess, 1, 3000, 16000, len / 2);
        const double cb = bandDb (yb, quiet.ess, 1, 3000, 16000, len / 2) - bandDb (quiet.b, quiet.ess, 1, 3000, 16000, len / 2);
        check (std::abs (ca - cb) < 1.0, "the same take 12 dB quieter: " + f1 (ca) + " vs " + f1 (cb) + " dB (doesn't care how loud the take is)");
    }
    {   // AMOUNT scales: 0 = nothing, 100 = heavy
        auto v = singer (10, 7000.0);
        const int len = v.b.getNumSamples();
        double cut[3] = {};
        const float amts[3] = { 0.0f, 35.0f, 100.0f };
        for (int k = 0; k < 3; ++k)
        {
            auto p = makeProc (hz::LicenceInfo::pro); setParam (*p, "amount", amts[k]);
            auto y = run (*p, v.b, len);
            cut[k] = bandDb (y, v.ess, 1, 3000, 16000, len / 2) - bandDb (v.b, v.ess, 1, 3000, 16000, len / 2);
        }
        check (std::abs (cut[0]) < 0.01 && cut[2] < cut[1] - 3.0, "AMOUNT 0 / 35 / 100: " + f2 (cut[0]) + " / " + f1 (cut[1]) + " / " + f1 (cut[2]) + " dB");
    }
    {   // a sound with no esses (a pad): nothing happens at the default
        Buf pad (2, (int) (8 * SR));
        for (int i = 0; i < pad.getNumSamples(); ++i)
        {
            const double t = i / SR;
            const float x = (float) (0.1 * std::sin (twoPi * 220 * t) + 0.08 * std::sin (twoPi * 330 * t) + 0.02 * std::sin (twoPi * 4400 * t));
            pad.setSample (0, i, x); pad.setSample (1, i, x);
        }
        auto p = makeProc (hz::LicenceInfo::pro);
        run (*p, pad, pad.getNumSamples());
        check (p->mGrPeak.load() < 1.0f, "a steady pad: at most " + f2 (p->mGrPeak.load()) + " dB taken (no esses, nothing to do)");
    }
}

// ── 2. Transparency, latency, HEAR ESSES ────────────────────────────────────
static void transparencyTests()
{
    std::printf ("\n== Transparency + latency ==\n");
    auto v = singer (6, 7000.0);
    const int len = v.b.getNumSamples();
    auto p = makeProc (hz::LicenceInfo::pro);
    setParam (*p, "amount", 0.0f);
    auto y = run (*p, v.b, len);
    double d = 0; for (int i = 0; i < len; ++i) d = std::max (d, (double) std::abs (y.getSample (0, i) - v.b.getSample (0, i)));
    check (d < 1.0e-6, "AMOUNT 0 is a wire (after the " + juce::String (p->getLatencySamples()) + "-sample lookahead): max diff " + juce::String (d, 9));
    check (p->getLatencySamples() == (int) std::round (ade::lookaheadMs * 0.001 * SR), "latency reported: " + juce::String (p->getLatencySamples()) + " samples (" + f1 (ade::lookaheadMs) + " ms)");
    auto q = makeProc (hz::LicenceInfo::pro); auto r = makeProc (hz::LicenceInfo::pro);
    setParam (*r, "listen", 1.0f);
    auto a = run (*q, v.b, len), b = run (*r, v.b, len);
    double e = 0; for (int i = 0; i < len; ++i) e = std::max (e, (double) std::abs (a.getSample (0, i) + b.getSample (0, i) - v.b.getSample (0, i)));
    check (e < 1.0e-5, "HEAR ESSES is exactly what's taken out (processed + esses = original, max diff " + juce::String (e, 7) + ")");
    auto o = makeProc (hz::LicenceInfo::pro); setParam (*o, "original", 1.0f);
    auto c = run (*o, v.b, len);
    double f = 0; for (int i = 0; i < len; ++i) f = std::max (f, (double) std::abs (c.getSample (0, i) - v.b.getSample (0, i)));
    check (f < 1.0e-6, "ORIGINAL = the input, same timing");
}

static void stateTests()
{
    std::printf ("\n== State ==\n");
    auto p = makeProc (hz::LicenceInfo::pro);
    setParam (*p, "amount", 62.0f); setParam (*p, "freqAuto", 0.0f); setParam (*p, "freq", 5200.0f); setParam (*p, "wide", 1.0f);
    auto v = singer (6, 8500.0);
    setParam (*p, "freqAuto", 1.0f); run (*p, v.b, v.b.getNumSamples()); setParam (*p, "freqAuto", 0.0f);
    juce::MemoryBlock mb; p->getStateInformation (mb);
    auto q = makeProc (hz::LicenceInfo::pro);
    q->setStateInformation (mb.getData(), (int) mb.getSize());
    check (std::abs (q->apvts.getRawParameterValue ("amount")->load() - 62.0f) < 0.01f && q->apvts.getRawParameterValue ("freqAuto")->load() < 0.5f
           && std::abs (q->apvts.getRawParameterValue ("freq")->load() - 5200.0f) < 1.0f && q->apvts.getRawParameterValue ("wide")->load() > 0.5f, "settings come back");
    setParam (*q, "freqAuto", 1.0f);
    Buf silence (2, BS); silence.clear(); juce::MidiBuffer m;
    for (int i = 0; i < 200; ++i) q->processBlock (silence, m);
    check (std::abs (q->mFc.load() - p->mFc.load()) < 50.0f, "the found band comes back (" + f1 (q->mFc.load()) + " Hz)");
}

static void gateTests()
{
    std::printf ("\n== Free / upgrade gate ==\n");
    auto v = singer (5, 7000.0);
    auto render = [&] (int lic, std::function<void (APP&)> set) { auto p = makeProc (lic); if (set) set (*p); return run (*p, v.b, v.b.getNumSamples()); };
    auto same = [] (const Buf& a, const Buf& b)
    {
        double d = 0; for (int c = 0; c < 2; ++c) for (int i = 0; i < a.getNumSamples(); ++i) d = std::max (d, (double) std::abs (a.getSample (c, i) - b.getSample (c, i)));
        return d < 1.0e-6;
    };
    const auto base = render (hz::LicenceInfo::none, nullptr);
    check (same (base, render (hz::LicenceInfo::none, [] (APP& p) { setParam (p, "freqAuto", 0.0f); setParam (p, "freq", 3000.0f); })), "free: a manual band plays as AUTO");
    check (same (base, render (hz::LicenceInfo::trialExpired, [] (APP& p) { setParam (p, "wide", 1.0f); })), "trial ended: WIDE plays as off");
    check (! same (base, render (hz::LicenceInfo::trial, [] (APP& p) { setParam (p, "wide", 1.0f); })), "trial: WIDE plays");
    auto p = makeProc (hz::LicenceInfo::none); setParam (*p, "wide", 1.0f);
    check (p->usesUpgradeSettings(), "free: a WIDE session is flagged as using upgrade settings");
}

static void allocationTests()
{
    std::printf ("\n== No allocations in processBlock + CPU ==\n");
    auto p = makeProc (hz::LicenceInfo::pro);
    auto v = singer (8, 7000.0);
    Buf b (2, BS); juce::MidiBuffer m;
    allocCount = 0;
    for (int k = 0; k < 600; ++k)
    {
        if (k == 100) setParam (*p, "wide", 1.0f);
        if (k == 200) { setParam (*p, "freqAuto", 0.0f); setParam (*p, "freq", 4000.0f); }
        if (k == 300) setParam (*p, "listen", 1.0f);
        if (k == 400) { setParam (*p, "listen", 0.0f); setParam (*p, "original", 1.0f); }
        if (k == 500) { setParam (*p, "original", 0.0f); setParam (*p, "amount", 100.0f); }
        for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, v.b, c, (k * BS) % (v.b.getNumSamples() - BS), BS);
        countAllocs = true; p->processBlock (b, m); countAllocs = false;
    }
    check (allocCount.load() == 0, "every setting change: " + juce::String (allocCount.load()) + " allocations");
    auto q = makeProc (hz::LicenceInfo::pro);
    run (*q, v.b, (int) (2 * SR));
    double ms = 0; const int blocks = (int) (10 * SR / BS);
    for (int k = 0; k < blocks; ++k)
    {
        for (int c = 0; c < 2; ++c) b.copyFrom (c, 0, v.b, c, (k * BS) % (v.b.getNumSamples() - BS), BS);
        const double t0 = juce::Time::getMillisecondCounterHiRes();
        q->processBlock (b, m);
        ms += juce::Time::getMillisecondCounterHiRes() - t0;
    }
    const double cpu = 100.0 * ms / 10000.0;
    std::printf ("  %.3f %% of one core (44.1 kHz, 512, stereo)\n", cpu);
    check (cpu < 1.0, "CPU under 1 % of one core (" + f2 (cpu) + " %)");
}

static juce::Button* findButton (juce::Component& c, const juce::String& t)
{
    for (auto* ch : c.getChildren())
    {
        if (auto* b = dynamic_cast<juce::Button*> (ch)) if (b->getButtonText() == t && b->isVisible()) return b;
        if (auto* r = findButton (*ch, t)) return r;
    }
    return nullptr;
}
static void editorTests()
{
    std::printf ("\n== Editor ==\n");
    auto p = makeProc (hz::LicenceInfo::none);
    std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
    int tips = 0, items = 0;
    std::function<void (juce::Component&)> walk = [&] (juce::Component& c)
    {
        for (auto* ch : c.getChildren())
        {
            const bool inPanel = dynamic_cast<hzui::ProPanel*> (ch->getParentComponent()) != nullptr;
            if (auto* b = dynamic_cast<juce::Button*> (ch)) { ++items; if (b->getTooltip().isNotEmpty() || ! b->isVisible() || inPanel) ++tips; }
            if (auto* s = dynamic_cast<juce::Slider*> (ch)) { ++items; if (s->getTooltip().isNotEmpty()) ++tips; }
            walk (*ch);
        }
    };
    walk (*ed);
    check (tips == items, "every key and dial has a tooltip (" + juce::String (tips) + " / " + juce::String (items) + ")");
    if (auto* b = findButton (*ed, "WIDE")) { b->triggerClick(); hztest::pump (200); }
    bool panelUp = false;
    for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<hzui::ProPanel*> (c)) panelUp = pp->isVisible();
    check (panelUp && p->apvts.getRawParameterValue ("wide")->load() < 0.5f, "free: the locked WIDE key opens the upgrade card");
    if (auto* b = findButton (*ed, "HEAR ESSES")) { b->triggerClick(); hztest::pump (50); }
    check (p->apvts.getRawParameterValue ("listen")->load() > 0.5f, "free: HEAR ESSES works");
}

static void snapshots (const juce::File& outDir, const juce::File& srcDir)
{
    std::printf ("\n== UI snapshots ==\n");
    Buf vocal = singer (10, 7000.0).b;
    for (auto& f : srcDir.findChildFiles (juce::File::findFiles, false, "*.wav")) { vocal = readWav (f, 14.0); break; }
    auto snap = [&] (const char* name, int licKind, std::function<void (APP&)> setup, const Buf& src, bool play = true, const char* panel = nullptr)
    {
        auto p = makeProc (licKind);
        if (setup) setup (*p);
        if (play) run (*p, src, (int) (4.0 * SR));
        std::unique_ptr<juce::AudioProcessorEditor> ed (p->createEditor());
        for (int i = 0; i < 90; ++i)
        {
            if (auto* t = dynamic_cast<juce::Timer*> (ed.get())) t->timerCallback();
            if (play)
            {
                const int seg = (int) (SR / 30);
                Buf part (2, seg); for (int c = 0; c < 2; ++c) part.copyFrom (c, 0, src, c, ((int) (4.0 * SR) + i * seg) % (src.getNumSamples() - seg), seg);
                juce::MidiBuffer mm; p->processBlock (part, mm);
            }
        }
        if (panel != nullptr) for (auto* c : ed->getChildren()) if (auto* pp = dynamic_cast<hzui::ProPanel*> (c)) pp->show (panel);
        auto img = ed->createComponentSnapshot (ed->getLocalBounds(), true, 2.0f);
        juce::FileOutputStream fo (outDir.getChildFile (name)); fo.setPosition (0); fo.truncate();
        juce::PNGImageFormat().writeImageToStream (img, fo);
        std::printf ("  %s\n", name);
    };
    snap ("ui-1-new-press-play.png", hz::LicenceInfo::none, nullptr, vocal, false);
    snap ("ui-2-free-vocal-default.png", hz::LicenceInfo::none, nullptr, vocal);
    snap ("ui-3-strong.png", hz::LicenceInfo::pro, [] (APP& p) { setParam (p, "amount", 80.0f); }, vocal);
    snap ("ui-4-upgrade-wide-manual-band.png", hz::LicenceInfo::pro, [] (APP& p) { setParam (p, "wide", 1.0f); setParam (p, "freqAuto", 0.0f); setParam (p, "freq", 5500.0f); }, vocal);
    snap ("ui-5-hear-esses.png", hz::LicenceInfo::pro, [] (APP& p) { setParam (p, "listen", 1.0f); }, vocal);
    snap ("ui-6-upgrade-card.png", hz::LicenceInfo::none, nullptr, vocal, true, "WIDE IS PART OF THE UPGRADE");
    snap ("ui-7-trial-ended.png", hz::LicenceInfo::trialExpired, nullptr, vocal);
}

static int renderFile (const juce::File& in, const juce::File& out, float amount, bool wide)
{
    juce::AudioFormatManager fm; fm.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> rd (fm.createReaderFor (in));
    if (rd == nullptr) return 1;
    SR = rd->sampleRate;
    Buf src (2, (int) rd->lengthInSamples); rd->read (&src, 0, src.getNumSamples(), 0, true, true);
    auto p = makeProc (hz::LicenceInfo::pro, SR);
    setParam (*p, "amount", amount); setParam (*p, "wide", wide ? 1.0f : 0.0f);
    run (*p, src, juce::jmin (src.getNumSamples(), (int) (6.0 * SR)));   // it has heard the take before the bounce (like a host)
    auto y = run (*p, src, src.getNumSamples());
    out.deleteFile();
    juce::WavAudioFormat wav;
    std::unique_ptr<juce::AudioFormatWriter> w (wav.createWriterFor (new juce::FileOutputStream (out), SR, 2, 32, {}, 0));
    w->writeFromAudioSampleBuffer (y, 0, y.getNumSamples());
    std::printf ("band %.0f Hz threshold %.1f peak GR %.1f\n", p->mFc.load(), p->mThreshold.load(), p->mGrPeak.load());
    return 0;
}

// ── 3D promo take (Blender): every change a real press or dial turn on the real editor ──
//   AutoDeEssTest promo3d <outdir> <vocal.wav> <bpm>
// A bright vocal at AMOUNT 0; AMOUNT up (AUTO finds the band); HEAR ESSES on/off; ORIGINAL A/B; tail.
static int promo3dTake (char** argv)
{
    const juce::File od { juce::String (argv[2]) };
    double rate = 48000.0;
    auto src = promo3d::load (juce::File (juce::String::fromUTF8 (argv[3])), rate);
    const double bpm = juce::String (argv[4]).getDoubleValue();
    if (src.getNumSamples() == 0 || bpm <= 0.0) return 1;
    SR = rate;
    const double bar = 240.0 / bpm;
    const double amtAt = 1.0 * bar, hearAt = 3.0 * bar, hearOffAt = 4.0 * bar, origAt = 5.0 * bar, withAt = 6.0 * bar;
    const double stopAt = 6.5 * bar, seconds = stopAt + 3.4;
    const int len = (int) std::ceil ((seconds + 1.0) * rate);
    auto input = promo3d::loopTo (src, len);

    auto pp = makeProc (hz::LicenceInfo::pro, rate, 256);
    auto& p = *pp;
    setParam (p, "amount", 0.0f);
    promo3d::Head head; head.bpm = bpm;
    p.setPlayHead (&head);
    run (p, src, juce::jmin (src.getNumSamples(), (int) (6.0 * rate)), 256);   // it has heard the take once (like a host)
    std::unique_ptr<juce::AudioProcessorEditor> ed (p.createEditor());

    promo3d::Job job;
    job.proc = &p; job.editor = ed.get(); job.input = &input; job.sr = rate; job.block = 256; job.bpm = bpm;
    job.seconds = seconds; job.stopAt = stopAt;
    job.accent = juce::Colour (0xffb58cff);
    job.outDir = od;
    auto* amount = promo3d::findKnob (*ed, p, "amount");
    auto* hear = promo3d::find (*ed, "HEAR ESSES");
    auto* orig = promo3d::find (*ed, "ORIGINAL");
    if (amount == nullptr || hear == nullptr || orig == nullptr) { std::printf ("promo3d: AMOUNT / HEAR ESSES / ORIGINAL not found\n"); return 1; }
    job.events.push_back ({ 0.0, nullptr, 0, 0, "A bright vocal. AMOUNT at 0." });
    job.events.push_back ({ amtAt, amount, 50.0, 1.4, "AMOUNT up. It finds the esses by itself." });
    job.events.push_back ({ hearAt, hear, 0, 0, "HEAR ESSES: only what it takes out." });
    job.events.push_back ({ hearOffAt, hear, 0, 0, "Back to the vocal. Softer esses." });
    job.events.push_back ({ origAt, orig, 0, 0, "ORIGINAL: without it. Sharp." });
    job.events.push_back ({ withAt, orig, 0, 0, "With it. The rest is untouched." });
    job.atBlock = [&] (juce::int64 pos) { head.ppq = (double) pos / rate * bpm / 60.0; head.samples = pos; };
    return promo3d::run (job) ? 0 : 1;
}

int main (int argc, char** argv)
{
    juce::ScopedJuceInitialiser_GUI init;
    const juce::String mode = argc > 1 ? juce::String (argv[1]) : juce::String();
    const juce::File srcDir (hztest::env ("AUTODEESS_SOURCES").isNotEmpty() ? hztest::env ("AUTODEESS_SOURCES") : juce::String ("/nonexistent"));
    if (mode == "promo3d" && argc > 4) return promo3dTake (argv);
    if (mode == "render" && argc > 4)
        return renderFile (juce::File (juce::String::fromUTF8 (argv[2])), juce::File (juce::String::fromUTF8 (argv[3])), (float) juce::String (argv[4]).getDoubleValue(),
                           argc > 5 && juce::String (argv[5]) == "1");
    if (mode == "ui" && argc > 2) { const juce::File d { juce::String (argv[2]) }; d.createDirectory(); snapshots (d, srcDir); return 0; }
    const juce::File outDir (argc > 1 ? juce::String (argv[1]) : juce::File::getCurrentWorkingDirectory().getFullPathName());
    outDir.createDirectory();
    const juce::String only = argc > 2 ? juce::String (argv[2]) : juce::String();
    auto want = [&] (const char* n) { return only.isEmpty() || only.contains (n); };
    if (want ("ess"))    essTests();
    if (want ("trans"))  transparencyTests();
    if (want ("state"))  stateTests();
    if (want ("gate"))   gateTests();
    if (want ("alloc"))  allocationTests();
    if (want ("editor")) editorTests();
    if (want ("ui"))     snapshots (outDir, srcDir);
    std::printf ("\n== Licence keys ==\n");
    if (hztest::env ("HZ_KEY_PRO").isNotEmpty() && hztest::env ("HZ_TEST_SERVER").isNotEmpty())
    {
        hztest::runLicenceTests<APP> (ade::licenceProduct, [] (APP& p) { return p.upgraded.load(); });
        failures += hztest::failures;
    }
    else std::printf ("  (skipped: the test keys + activation test server aren't in the environment)\n");
    std::printf ("\n%s: %d failure(s)\n", failures == 0 ? "ALL PASS" : "FAILURES", failures);
    return failures == 0 ? 0 : 1;
}
