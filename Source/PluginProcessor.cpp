#include "PluginProcessor.h"
#include "PluginEditor.h"
#include <cmath>

AutoDeEssAudioProcessor::AutoDeEssAudioProcessor()
    : AudioProcessor (BusesProperties()
          .withInput  ("Input",  juce::AudioChannelSet::stereo(), true)
          .withOutput ("Output", juce::AudioChannelSet::stereo(), true)),
      apvts (*this, nullptr, "AutoDeEssState", createParameterLayout())
{
    pAmount   = apvts.getRawParameterValue ("amount");
    pFreqAuto = apvts.getRawParameterValue ("freqAuto");
    pFreq     = apvts.getRawParameterValue ("freq");
    pWide     = apvts.getRawParameterValue ("wide");
    pListen   = apvts.getRawParameterValue ("listen");
    pOriginal = apvts.getRawParameterValue ("original");
    for (auto* a : { &histLevel, &histGr }) for (auto& x : *a) x.store (a == &histLevel ? -100.0f : 0.0f);
    for (auto* a : { &scopeIn, &scopeOut }) for (auto& x : *a) x.store (0.0f);
    setLicenceInfo (licence.check());
    licenceWatcher = std::make_unique<hz::LicenceWatcher> (licence, licenceInfo, [this] (const hz::LicenceInfo& i) { setLicenceInfo (i); });
}

juce::AudioProcessorValueTreeState::ParameterLayout AutoDeEssAudioProcessor::createParameterLayout()
{
    using namespace juce;
    AudioProcessorValueTreeState::ParameterLayout l;
    auto id = [] (const char* s) { return ParameterID { s, 1 }; };
    auto pct = AudioParameterFloatAttributes().withLabel ("%").withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); });
    l.add (std::make_unique<AudioParameterFloat> (id ("amount"), "Amount", NormalisableRange<float> (0.0f, 100.0f, 0.1f), ade::defaultAmount, pct));
    l.add (std::make_unique<AudioParameterBool> (id ("freqAuto"), "Auto band", true));
    l.add (std::make_unique<AudioParameterFloat> (id ("freq"), "Band", NormalisableRange<float> (2000.0f, 16000.0f, 1.0f, 0.4f), ade::startFreq,
               AudioParameterFloatAttributes().withLabel ("Hz").withStringFromValueFunction ([] (float v, int) { return String (roundToInt (v)); })));
    l.add (std::make_unique<AudioParameterBool> (id ("wide"), "Wide", false));
    l.add (std::make_unique<AudioParameterBool> (id ("listen"), "Hear esses", false));
    l.add (std::make_unique<AudioParameterBool> (id ("original"), "Original", false));
    return l;
}

bool AutoDeEssAudioProcessor::usesUpgradeSettings() const
{
    using namespace ade::gate;
    return (upgradeManualFreq && pFreqAuto->load() < 0.5f) || (upgradeWide && pWide->load() > 0.5f);
}

AutoDeEssAudioProcessor::Effective AutoDeEssAudioProcessor::resolve (bool up) const
{
    using namespace ade::gate;
    Effective e;
    e.amount     = juce::jlimit (0.0f, 1.0f, pAmount->load() / 100.0f);
    e.freqAuto   = ! ((up || ! upgradeManualFreq) && pFreqAuto->load() < 0.5f);
    e.manualFreq = pFreq->load();
    e.wide       = (up || ! upgradeWide) && pWide->load() > 0.5f;
    e.listen     = pListen->load() > 0.5f;
    e.original   = pOriginal->load() > 0.5f;
    return e;
}

void AutoDeEssAudioProcessor::prepareToPlay (double sampleRate, int samplesPerBlock)
{
    sr = sampleRate;
    engine.prepare (sr, samplesPerBlock);
    engine.setAutoCentre (savedCentre);
    setLatencySamples (engine.latency());
}

void AutoDeEssAudioProcessor::reset() { engine.reset(); }

bool AutoDeEssAudioProcessor::isBusesLayoutSupported (const BusesLayout& layouts) const
{
    const auto in = layouts.getMainInputChannelSet(), out = layouts.getMainOutputChannelSet();
    return in == out && (out == juce::AudioChannelSet::stereo() || out == juce::AudioChannelSet::mono());
}

void AutoDeEssAudioProcessor::processBlock (juce::AudioBuffer<float>& buffer, juce::MidiBuffer&)
{
    juce::ScopedNoDenormals noDenormals;
    const int n = buffer.getNumSamples(), ch = buffer.getNumChannels();
    if (n == 0 || ch == 0) return;
    const auto e = resolve();
    ade::Settings s; s.amount = e.amount; s.freqAuto = e.freqAuto; s.manualFreq = e.manualFreq; s.wide = e.wide;
    const int mode = e.original ? 2 : e.listen ? 1 : 0;
    float* L = buffer.getWritePointer (0);
    float* R = ch > 1 ? buffer.getWritePointer (1) : buffer.getWritePointer (0);
    int w = scopeWrite.load (std::memory_order_relaxed);
    for (int i = 0; i < n; ++i) scopeIn[(size_t) ((w + i) & (scopeSize - 1))].store (ch > 1 ? 0.5f * (L[i] + R[i]) : L[i], std::memory_order_relaxed);
    const float inPeak = buffer.getMagnitude (0, n);
    engine.process (L, R, n, s, mode);   // mono: L == R (both halves see the same samples and write the same result)
    float lv = 0.0f;
    for (int i = 0; i < n; ++i)
    {
        const float o = ch > 1 ? 0.5f * (L[i] + R[i]) : L[i];
        scopeOut[(size_t) ((w + i) & (scopeSize - 1))].store (o, std::memory_order_relaxed);
        lv = std::max (lv, std::abs (o));
    }
    scopeWrite.store ((w + n) & (scopeSize - 1), std::memory_order_relaxed);
    // history: input level (peak, dB) and the most it took off, every histStep samples
    histLev = std::max (histLev, inPeak);
    histGrMax = std::max (histGrMax, engine.grPeakBlock);
    histCount += n;
    if (histCount >= histStep)
    {
        histCount = 0;
        const int hw = histWrite.load (std::memory_order_relaxed);
        histLevel[(size_t) hw].store (ade::gainToDb (histLev + 1.0e-9f), std::memory_order_relaxed);
        histGr[(size_t) hw].store (histGrMax, std::memory_order_relaxed);
        histWrite.store ((hw + 1) & (histSize - 1), std::memory_order_relaxed);
        histLev = 0; histGrMax = 0;
    }
    mGr.store (engine.grNow);
    mGrPeak.store (std::max (engine.grPeakBlock, mGrPeak.load() * 0.995f));
    mFc.store (engine.centreHz());
    mThreshold.store (engine.thresholdDb);
    mRatio.store (engine.ratioNowDb);
    mLevel.store (ade::gainToDb (lv + 1.0e-9f));
    savedCentre = engine.autoCentreHz();
}

void AutoDeEssAudioProcessor::getStateInformation (juce::MemoryBlock& destData)
{
    auto state = apvts.copyState();
    state.setProperty ("autoCentre", savedCentre, nullptr);
    if (auto xml = state.createXml()) copyXmlToBinary (*xml, destData);
}

void AutoDeEssAudioProcessor::setStateInformation (const void* data, int sizeInBytes)
{
    std::unique_ptr<juce::XmlElement> xml (getXmlFromBinary (data, sizeInBytes));
    if (! xml || ! xml->hasTagName (apvts.state.getType())) return;
    auto tree = juce::ValueTree::fromXml (*xml);
    savedCentre = juce::jlimit (ade::minFreq, ade::maxFreq, (float) (double) tree.getProperty ("autoCentre", (double) ade::startFreq));
    engine.setAutoCentre (savedCentre);
    apvts.replaceState (tree);
}

juce::AudioProcessorEditor* AutoDeEssAudioProcessor::createEditor() { return new AutoDeEssAudioProcessorEditor (*this); }
juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new AutoDeEssAudioProcessor(); }
