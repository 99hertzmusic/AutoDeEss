// AutoDeEss – UI (99Hertz hardware look)
#define HZ_ACCENT 0xffb58cff   // AutoDeEss: soft violet
#include "PluginEditor.h"
#include "UI/Look.h"

using namespace hzui;

static juce::String amountWord (float pct)
{
    if (pct < 0.5f)  return "OFF";
    if (pct < 20.0f) return "BARELY";
    if (pct < 45.0f) return "GENTLE";
    if (pct < 65.0f) return "FIRM";
    if (pct < 85.0f) return "STRONG";
    return "HEAVY";
}
static juce::String khz (float f) { return juce::String (f / 1000.0f, 1) + " kHz"; }

// ── EssDisplay ────────────────────────────────────────────────────────────────
EssDisplay::EssDisplay (AutoDeEssAudioProcessor& p) : proc (p)
{
    const int N = 1 << 11;
    win.resize ((size_t) N); bIn.resize ((size_t) N * 2); bOut.resize ((size_t) N * 2);
    for (int i = 0; i < N; ++i) win[(size_t) i] = 0.5f - 0.5f * std::cos (juce::MathConstants<float>::twoPi * i / N);
    sIn.fill (-100.0f); sOut.fill (-100.0f);
}

void EssDisplay::tick()
{
    const int N = 1 << 11, S = AutoDeEssAudioProcessor::scopeSize;
    const int w = proc.scopeWrite.load();
    std::fill (bIn.begin(), bIn.end(), 0.0f); std::fill (bOut.begin(), bOut.end(), 0.0f);
    for (int i = 0; i < N; ++i)
    {
        const int idx = (w - N + i + S * 2) % S;
        bIn[(size_t) i] = proc.scopeIn[(size_t) idx].load (std::memory_order_relaxed) * win[(size_t) i];
        bOut[(size_t) i] = proc.scopeOut[(size_t) idx].load (std::memory_order_relaxed) * win[(size_t) i];
    }
    fft.performFrequencyOnlyForwardTransform (bIn.data());
    fft.performFrequencyOnlyForwardTransform (bOut.data());
    const double fs = proc.getRate();
    for (int b = 0; b < bands; ++b)
    {
        const double f0 = 200.0 * std::pow (18000.0 / 200.0, (double) b / bands), f1 = 200.0 * std::pow (18000.0 / 200.0, (double) (b + 1) / bands);
        const int i0 = juce::jlimit (1, N / 2, (int) (f0 / fs * N)), i1 = juce::jlimit (i0 + 1, N / 2 + 1, (int) (f1 / fs * N) + 1);
        float a = 0, o = 0;
        for (int i = i0; i < i1; ++i) { a += bIn[(size_t) i] * bIn[(size_t) i]; o += bOut[(size_t) i] * bOut[(size_t) i]; }
        const float da = 10.0f * std::log10 (a / (float) (i1 - i0) + 1.0e-12f) - 54.0f, dout = 10.0f * std::log10 (o / (float) (i1 - i0) + 1.0e-12f) - 54.0f;
        sIn[(size_t) b] += 0.4f * (juce::jmax (-100.0f, da) - sIn[(size_t) b]);
        sOut[(size_t) b] += 0.4f * (juce::jmax (-100.0f, dout) - sOut[(size_t) b]);
    }
    const float gr = proc.mGr.load();
    grShown += (gr > grShown ? 0.6f : 0.15f) * (gr - grShown);
    fcShown += 0.2f * (proc.mFc.load() - fcShown);
    repaint();
}

juce::String EssDisplay::getTooltip()
{
    if (specArea().contains (lastMouse)) return "The spectrum. The lit band is where AutoDeEss found the esses; it dips there only while an ess is too loud.";
    return "The last few seconds. Grey is the voice, every lit bar from the top is an ess being taken down (longer = more).";
}

void EssDisplay::paint (juce::Graphics& g)
{
    auto r = getLocalBounds().toFloat();
    drawScreen (g, r, 6.0f);
    paintHistory (g, histArea().toFloat().reduced (16.0f, 14.0f));
    g.setColour (juce::Colours::white.withAlpha (0.06f));
    g.fillRect ((float) specArea().getX(), 14.0f, 1.0f, r.getHeight() - 28.0f);
    paintSpectrum (g, specArea().toFloat().reduced (16.0f, 14.0f));
}

void EssDisplay::paintHistory (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setFont (Fonts::led (11.5f, 0.14f));
    auto head = r.removeFromTop (14.0f);
    glowText (g, "ESSES TAKEN DOWN", head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.75f));
    g.setFont (Fonts::led (11.5f, 0.1f));
    glowText (g, "NOW " + dbText (-grShown), head, juce::Justification::centredRight, Pal::accent);
    r.removeFromTop (8.0f);
    const int H = AutoDeEssAudioProcessor::histSize;
    const int cols = juce::jmin (H - 1, (int) (r.getWidth() / 1.0f));
    const int w = proc.histWrite.load();
    const float colW = r.getWidth() / (float) cols;
    // dB grid for the reduction (hangs from the top: 0, -3, -6, -9, -12)
    const float grScale = (r.getHeight() * 0.5f) / 12.0f;
    g.setFont (Fonts::led (9.5f, 0.04f));
    for (int d = 3; d <= 12; d += 3)
    {
        const float y = r.getY() + d * grScale;
        g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillRect (r.getX(), y, r.getWidth(), 1.0f);
        g.setColour (Pal::silkLo); g.drawText ("-" + juce::String (d), juce::Rectangle<float> (r.getX() + 2, y - 11, 24, 10), juce::Justification::centredLeft);
    }
    // the voice: a filled level envelope from the bottom
    juce::Path voice; voice.startNewSubPath (r.getX(), r.getBottom());
    for (int c = 0; c < cols; ++c)
    {
        const int idx = (w - cols + c + H * 2) % H;
        const float db = proc.histLevel[(size_t) idx].load (std::memory_order_relaxed);
        const float h = juce::jlimit (0.0f, 1.0f, (db + 60.0f) / 60.0f) * r.getHeight() * 0.62f;
        voice.lineTo (r.getX() + c * colW, r.getBottom() - h);
    }
    voice.lineTo (r.getRight(), r.getBottom()); voice.closeSubPath();
    g.setColour (Pal::silkLo.withAlpha (0.35f)); g.fillPath (voice);
    g.setColour (Pal::silkLo.withAlpha (0.6f)); g.strokePath (voice, juce::PathStrokeType (0.8f));
    // every ess: a lit bar from the top, as long as the reduction
    for (int c = 0; c < cols; ++c)
    {
        const int idx = (w - cols + c + H * 2) % H;
        const float gr = proc.histGr[(size_t) idx].load (std::memory_order_relaxed);
        if (gr < 0.05f) continue;
        const float h = juce::jmin (12.0f, gr) * grScale;
        g.setColour (Pal::accent.withAlpha (0.25f + 0.6f * juce::jmin (1.0f, gr / 6.0f)));
        g.fillRect (r.getX() + c * colW, r.getY(), juce::jmax (1.0f, colW), h);
    }
    g.setColour (Pal::accent.withAlpha (0.5f)); g.fillRect (r.getX(), r.getY(), r.getWidth(), 1.0f);
}

void EssDisplay::paintSpectrum (juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setFont (Fonts::led (11.5f, 0.14f));
    auto head = r.removeFromTop (14.0f);
    glowText (g, eff.freqAuto ? "FOUND THE ESSES" : "ESS BAND", head, juce::Justification::centredLeft, Pal::accent.withAlpha (0.75f));
    r.removeFromTop (8.0f);
    auto axis = r.removeFromBottom (14.0f);
    auto xOf = [&] (double f) { return r.getX() + r.getWidth() * (float) (std::log (f / 200.0) / std::log (18000.0 / 200.0)); };
    auto yOf = [&] (float db) { return r.getBottom() - r.getHeight() * juce::jlimit (0.0f, 1.0f, (db + 90.0f) / 80.0f); };
    // the band (glows with how much it's taking off)
    {
        const float x0 = xOf (fcShown / (eff.wide ? 1.4f : 1.35f)), x1 = eff.wide ? r.getRight() : xOf (fcShown * 1.35f);
        const float glow = juce::jlimit (0.0f, 1.0f, grShown / 6.0f);
        g.setColour (Pal::accent.withAlpha (0.08f + 0.22f * glow)); g.fillRect (juce::Rectangle<float> (x0, r.getY(), x1 - x0, r.getHeight()));
        g.setColour (Pal::accent.withAlpha (0.5f + 0.5f * glow)); g.fillRect (xOf (fcShown) - 0.75f, r.getY(), 1.5f, r.getHeight());
        g.setFont (Fonts::led (16.0f, 0.04f));
        glowText (g, khz (fcShown), juce::Rectangle<float> (xOf (fcShown) - 60, r.getY() + 4, 120, 18), juce::Justification::centred, Pal::accent);
    }
    g.setFont (Fonts::led (9.5f, 0.04f));
    for (double f : { 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        const float x = xOf (f);
        g.setColour (juce::Colours::white.withAlpha (0.05f)); g.fillRect (x, r.getY(), 1.0f, r.getHeight());
        g.setColour (Pal::silkLo);
        g.drawText (f >= 1000.0 ? juce::String ((int) (f / 1000.0)) + "k" : juce::String ((int) f), juce::Rectangle<float> (x - 16, axis.getY(), 32, 12), juce::Justification::centred);
    }
    auto curve = [&] (const std::array<float, bands>& v)
    {
        juce::Path p;
        for (int b = 0; b < bands; ++b)
        {
            const float x = r.getX() + r.getWidth() * (b + 0.5f) / bands, y = yOf (v[(size_t) b]);
            if (b == 0) p.startNewSubPath (x, y); else p.lineTo (x, y);
        }
        return p;
    };
    g.setColour (Pal::silkLo.withAlpha (0.8f)); g.strokePath (curve (sIn), juce::PathStrokeType (1.2f, juce::PathStrokeType::curved));
    if (! eff.original) glowPath (g, curve (sOut), Pal::accent, 1.4f);
}

// ── Editor ────────────────────────────────────────────────────────────────────
static juce::RangedAudioParameter& P (AutoDeEssAudioProcessor& p, const char* id) { return *p.apvts.getParameter (id); }
static constexpr int W = 1040, H = 600, padX = 44;

static LicenceHost hostFor (AutoDeEssAudioProcessor& p)
{
    LicenceHost h;
    h.licence = &p.licence;
    h.info = [&p] { return p.licenceInfo; };
    h.setInfo = [&p] (const hz::LicenceInfo& i) { p.setLicenceInfo (i); };
    h.title = "AUTODEESS";
    h.features = { "Set the ess band yourself (2-16 kHz)",
                   "WIDE: the whole top dips on harsh moments (hats, mixes, bright synths)",
                   "Every future upgrade feature" };
    h.buyUrl = ade::buyUrl;
    return h;
}

AutoDeEssAudioProcessorEditor::AutoDeEssAudioProcessorEditor (AutoDeEssAudioProcessor& p)
    : AudioProcessorEditor (&p), proc (p), display (p),
      autoKey (P (p, "freqAuto"), "AUTO"), wideKey (P (p, "wide"), "WIDE"), listenKey (P (p, "listen"), "HEAR ESSES"),
      originalKey (P (p, "original"), "ORIGINAL"), proPanel (hostFor (p))
{
    laf.reset (new HardwareLookAndFeel());
    setLookAndFeel (laf.get());
    addAndMakeVisible (display);
    autoKey.setTooltip ("AUTO: AutoDeEss finds where the esses are. Off = set the band yourself.");
    autoKey.onLockedClick = [this] { openPro ("SETTING THE BAND YOURSELF IS PART OF THE UPGRADE"); };
    wideKey.setTooltip ("WIDE: the whole top end dips on a harsh moment, not just the ess band.");
    wideKey.onLockedClick = [this] { openPro ("WIDE IS PART OF THE UPGRADE"); };
    listenKey.setTooltip ("HEAR ESSES: hear only what AutoDeEss takes out.");
    originalKey.setTooltip ("ORIGINAL: hear the sound without AutoDeEss (same timing).");
    for (auto* k : { &autoKey, &wideKey, &listenKey, &originalKey }) addAndMakeVisible (k);
    setupDial (amount, ade::defaultAmount, "AMOUNT: how much the esses come down. The default is gentle.");
    amount.setMouseDragSensitivity (320);
    setupDial (freq, ade::startFreq, "BAND: where the esses are, in kHz (AUTO off).");
    freq.onLockedClick = [this] { openPro ("SETTING THE BAND YOURSELF IS PART OF THE UPGRADE"); };
    for (auto* d : { &amount, &freq }) addAndMakeVisible (d);
    amountAtt = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "amount", amount);
    freqAtt   = std::make_unique<juce::AudioProcessorValueTreeState::SliderAttachment> (proc.apvts, "freq", freq);
    licenceButton.getProperties().set ("pill", true);
    licenceButton.onClick = [this] { openPro ({}); };
    licenceButton.setTooltip ("Free: AMOUNT, AUTO, HEAR ESSES and ORIGINAL. The upgrade adds the manual band and WIDE.");
    addAndMakeVisible (licenceButton);
    proPanel.onLicenceChanged = [this] { updateLocks(); repaint(); };
    addChildComponent (proPanel);
    setSize (W, H);
    updateLocks();
    timerCallback();
    startTimerHz (30);
}

AutoDeEssAudioProcessorEditor::~AutoDeEssAudioProcessorEditor() { setLookAndFeel (nullptr); }

void AutoDeEssAudioProcessorEditor::resized()
{
    ledArea = { 330, 30, W - padX - 330, 66 };
    display.setBounds (padX, 116, W - 2 * padX, 250);
    secAmount = { padX, 384, 250, 200 };
    secBand   = { padX + 276, 384, 330, 200 };
    secTop    = { padX + 632, 384, 140, 200 };
    secListen = { padX + 798, 384, W - padX - (padX + 798), 200 };
    amount.setBounds (secAmount.getCentreX() - 66, 414, 132, 132);
    autoKey.setBounds (secBand.getX(), 418, 150, 46);
    freq.setBounds (secBand.getX() + 190, 420, 96, 96);
    wideKey.setBounds (secTop.getX(), 418, secTop.getWidth(), 46);
    listenKey.setBounds (secListen.getX(), 418, secListen.getWidth(), 46);
    originalKey.setBounds (secListen.getX(), 476, secListen.getWidth(), 46);
    proPanel.setBounds (getLocalBounds());
    const float sc = 2.0f;
    background = juce::Image (juce::Image::ARGB, (int) (W * sc), (int) (H * sc), true);
    juce::Graphics g (background);
    g.addTransform (juce::AffineTransform::scale (sc));
    paintPanel (g, W, H, padX, "DEESS");
    g.setColour (juce::Colours::white.withAlpha (0.16f));
    g.fillRect ((float) padX, 108.0f, (float) (W - 2 * padX), 1.0f);
    g.fillRect ((float) padX, 376.0f, (float) (W - 2 * padX), 1.0f);
    g.setColour (juce::Colours::white.withAlpha (0.10f));
    for (auto x : { secBand.getX() - 13, secTop.getX() - 13, secListen.getX() - 13 })
        g.fillRect ((float) x - 0.5f, 392.0f, 1.0f, 176.0f);
    updateLocks();
}

void AutoDeEssAudioProcessorEditor::updateLocks()
{
    using namespace ade::gate;
    const bool up = proc.upgraded.load();
    autoKey.setLocked (upgradeManualFreq && ! up);
    wideKey.setLocked (upgradeWide && ! up);
    freq.setLockedShown (upgradeManualFreq && ! up);
    const auto& li = proc.licenceInfo;
    const auto t = li.buttonText();
    const bool warnCol = li.kind == hz::LicenceInfo::trialExpired || li.kind == hz::LicenceInfo::needsActivation;
    if (licenceButton.getButtonText() != t || (bool) licenceButton.getProperties()["warn"] != warnCol || licenceButton.getWidth() == 0)
    {
        licenceButton.setButtonText (t);
        licenceButton.getProperties().set ("warn", warnCol);
        const int w = (int) std::ceil (textWidth (Fonts::led (11.5f, 0.1f), t)) + 24;
        licenceButton.setBounds (padX, 88, w, 20);
        licenceButton.repaint();
    }
}

void AutoDeEssAudioProcessorEditor::timerCallback()
{
    if (const int v = proc.licenceVersion.load(); v != seenLicenceVersion)
    {
        seenLicenceVersion = v; proPanel.licenceChanged(); updateLocks(); repaint();
    }
    const auto e = proc.resolve();
    display.eff = e;
    display.tick();
    autoKey.showValue (e.freqAuto);
    wideKey.showValue (e.wide);
    listenKey.showValue (e.listen);
    originalKey.showValue (e.original);
    freq.setEnabled (! e.freqAuto || freq.locked);
    freq.getProperties().set ("displayPos", (float) proc.apvts.getParameter ("freq")->convertTo0to1 (proc.mFc.load()));

    const bool playing = proc.mLevel.load() > -70.0f;
    const float pct = proc.apvts.getRawParameterValue ("amount")->load();
    const float gr = proc.mGr.load(), peak = proc.mGrPeak.load();
    heardEss = gr > 0.5f ? 0.0f : heardEss + 1.0f / 30.0f;
    ledRightLabel = "ESS BAND";
    ledRightText = khz (proc.mFc.load());
    const juce::String mode = e.freqAuto ? "AUTO" : "YOUR BAND";
    if (e.original)       { ledLabel = "ORIGINAL"; ledText = "THE SOUND WITHOUT AUTODEESS"; }
    else if (e.listen)    { ledLabel = "HEAR ESSES"; ledText = "ONLY WHAT AUTODEESS TAKES OUT"; }
    else if (! playing)   { ledLabel = mode + dot + amountWord (pct); ledText = "PRESS PLAY"; }
    else if (pct < 0.5f)  { ledLabel = mode; ledText = "AMOUNT IS AT 0: NOTHING TAKEN OUT"; }
    else
    {
        ledLabel = mode + dot + amountWord (pct) + (e.wide ? dot + "WIDE" : juce::String());
        ledText = heardEss < 1.5f ? "TAKING DOWN AN ESS " + dbText (-juce::jmax (gr, peak * 0.9f))
                                  : "LISTENING" + dot + "LOUDEST ESS LATELY " + dbText (-peak);
    }
    repaint (ledArea.expanded (12));
    repaint (secAmount); repaint (secBand);
}

void AutoDeEssAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.drawImage (background, getLocalBounds().toFloat());
    paintLed (g, ledArea.toFloat(), ledLabel, ledText, ledRightLabel, ledRightText, false, 130.0f);
    const auto e = proc.resolve();
    const bool up = proc.upgraded.load();
    sectionTitle (g, secAmount, "AMOUNT", proc.mGr.load() > 0.3f && ! e.original, false);
    sectionTitle (g, secBand, "BAND", true, false);
    sectionTitle (g, secTop, "TOP", e.wide, ! up && ade::gate::upgradeWide);
    sectionTitle (g, secListen, "LISTEN", e.listen || e.original, false);
    auto under = [&] (const juce::Slider& s, const juce::String& name, const juce::String& value, float size)
    {
        const auto sb = s.getBounds();
        auto cell = juce::Rectangle<float> ((float) sb.getCentreX() - 80.0f, (float) sb.getBottom() + 4.0f, 160.0f, 16.0f);
        g.setFont (Fonts::silkSemi (size, 0.16f)); g.setColour (Pal::silk);
        g.drawText (name, cell, juce::Justification::centred);
        g.setFont (Fonts::led (size, 0.04f)); g.setColour (Pal::accent);
        g.drawText (value, cell.translated (0, size + 4.0f), juce::Justification::centred);
    };
    const float pct = proc.apvts.getRawParameterValue ("amount")->load();
    under (amount, amountWord (pct), juce::String (juce::roundToInt (pct)) + " %", 14.0f);
    under (freq, e.freqAuto ? "BAND (AUTO)" : "BAND", khz (proc.mFc.load()), 12.5f);
}
