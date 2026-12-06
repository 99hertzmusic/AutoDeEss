#pragma once

#include <juce_audio_processors/juce_audio_processors.h>
#include <juce_gui_basics/juce_gui_basics.h>
#include <juce_dsp/juce_dsp.h>
#include "PluginProcessor.h"
#include "UI/Widgets.h"

namespace hzui { class HardwareLookAndFeel; }

// The one big screen: the last few seconds scrolling (the voice in grey, every ess it takes down hanging from the
// top, lit) | the spectrum with the band AUTO found glowing, and how much is coming off now.
class EssDisplay : public juce::Component, public juce::TooltipClient
{
public:
    explicit EssDisplay (AutoDeEssAudioProcessor& p);
    void paint (juce::Graphics&) override;
    juce::String getTooltip() override;
    void mouseMove (const juce::MouseEvent&) override { lastMouse = getMouseXYRelative(); }
    void tick();
    juce::Rectangle<int> specArea() const { return { getWidth() - 330, 0, 330, getHeight() }; }
    juce::Rectangle<int> histArea() const { return { 0, 0, getWidth() - 330, getHeight() }; }
    AutoDeEssAudioProcessor::Effective eff;
private:
    void paintHistory (juce::Graphics&, juce::Rectangle<float>);
    void paintSpectrum (juce::Graphics&, juce::Rectangle<float>);
    AutoDeEssAudioProcessor& proc;
    juce::dsp::FFT fft { 11 };
    std::vector<float> win, bIn, bOut;
    static constexpr int bands = 64;
    std::array<float, bands> sIn {}, sOut {};
    float grShown = 0, fcShown = ade::startFreq;
    juce::Point<int> lastMouse;
};

class AutoDeEssAudioProcessorEditor : public juce::AudioProcessorEditor, public juce::Timer
{
public:
    explicit AutoDeEssAudioProcessorEditor (AutoDeEssAudioProcessor&);
    ~AutoDeEssAudioProcessorEditor() override;
    void paint (juce::Graphics&) override;
    void resized() override;
    void timerCallback() override;
    void openPro (const juce::String& reason) { proPanel.show (reason); }
private:
    void updateLocks();
    AutoDeEssAudioProcessor& proc;
    std::unique_ptr<hzui::HardwareLookAndFeel> laf;
    juce::TooltipWindow tooltips { this, 500 };
    EssDisplay display;
    hzui::ParamKey autoKey, wideKey, listenKey, originalKey;
    hzui::Dial amount, freq;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> amountAtt, freqAtt;
    juce::TextButton licenceButton;
    hzui::ProPanel proPanel;
    juce::Image background;
    juce::Rectangle<int> ledArea, secAmount, secBand, secTop, secListen;
    juce::String ledLabel, ledText, ledRightLabel, ledRightText;
    int seenLicenceVersion = -1;
    float heardEss = 0.0f;   // seconds since the last ess (for the LED)
    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR (AutoDeEssAudioProcessorEditor)
};
