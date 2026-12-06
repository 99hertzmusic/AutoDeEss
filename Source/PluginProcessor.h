#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_dsp/juce_dsp.h>
#include <array>
#include <atomic>
#include "Features.h"
#include "DeEssEngine.h"
#include "Licence/Licence.h"

// AutoDeEss: finds the esses (where they are and how loud is too loud) by itself, and is gentle by default.
//  Free: AMOUNT + AUTO (band + threshold), HEAR ESSES, ORIGINAL.  Upgrade (key or 7-day trial): set the band
//  yourself, WIDE (the whole top dips, for harsh hats / mixes). The split lives in Features.h (ade::gate).
class AutoDeEssAudioProcessor : public juce::AudioProcessor
{
public:
    AutoDeEssAudioProcessor();
    ~AutoDeEssAudioProcessor() override = default;

    void prepareToPlay (double sampleRate, int samplesPerBlock) override;
    void releaseResources() override {}
    void reset() override;
    bool isBusesLayoutSupported (const BusesLayout& layouts) const override;
    void processBlock (juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

    juce::AudioProcessorEditor* createEditor() override;
    bool hasEditor() const override { return true; }
    const juce::String getName() const override { return "AutoDeEss"; }
    bool acceptsMidi() const override { return false; }
    bool producesMidi() const override { return false; }
    bool isMidiEffect() const override { return false; }
    double getTailLengthSeconds() const override { return 0.0; }
    int getNumPrograms() override { return 1; }
    int getCurrentProgram() override { return 0; }
    void setCurrentProgram (int) override {}
    const juce::String getProgramName (int) override { return {}; }
    void changeProgramName (int, const juce::String&) override {}
    void getStateInformation (juce::MemoryBlock& destData) override;
    void setStateInformation (const void* data, int sizeInBytes) override;

    juce::AudioProcessorValueTreeState apvts;

    hz::Licence licence { ade::licenceProduct };
    hz::LicenceInfo licenceInfo;
    std::atomic<bool> upgraded { false };
    std::atomic<int> licenceVersion { 0 };
    void setLicenceInfo (const hz::LicenceInfo& i) { licenceInfo = i; upgraded.store (i.unlocked()); ++licenceVersion; }
    std::unique_ptr<hz::LicenceWatcher> licenceWatcher;
    bool usesUpgradeSettings() const;

    struct Effective
    {
        float amount = 0.35f, manualFreq = 6500.0f;
        bool freqAuto = true, wide = false, listen = false, original = false;
    };
    Effective resolve (bool up) const;
    Effective resolve() const { return resolve (upgraded.load()); }

    // meters
    std::atomic<float> mGr { 0 }, mGrPeak { 0 }, mFc { ade::startFreq }, mThreshold { 0 }, mRatio { -100 }, mLevel { -100 };
    static constexpr int histSize = 1024, histStep = 256;      // ~6 s of history at 44.1 kHz
    std::array<std::atomic<float>, histSize> histLevel, histGr;
    std::atomic<int> histWrite { 0 };
    static constexpr int scopeSize = 4096;
    std::array<std::atomic<float>, scopeSize> scopeIn, scopeOut;
    std::atomic<int> scopeWrite { 0 };
    double getRate() const { return sr; }

private:
    juce::AudioProcessorValueTreeState::ParameterLayout createParameterLayout();
    std::atomic<float>* pAmount = nullptr; std::atomic<float>* pFreqAuto = nullptr; std::atomic<float>* pFreq = nullptr;
    std::atomic<float>* pWide = nullptr; std::atomic<float>* pListen = nullptr; std::atomic<float>* pOriginal = nullptr;
    double sr = 44100.0;
    ade::Engine engine;
    int histCount = 0; float histLev = 0, histGrMax = 0;
    float savedCentre = ade::startFreq;
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoDeEssAudioProcessor)
};
