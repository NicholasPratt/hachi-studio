#pragma once

#include "Theme.h"
#include "../Audio/MasterAnalysis.h"

/**
    The Main output's loudness and stereo image, beside the Main strip: momentary, short-term
    and integrated LUFS, the highest peak, a vectorscope and a correlation meter. Integrated
    and peak start again with each play; click the numbers to start them again by hand.
*/
class LoudnessPanel : public juce::Component, public juce::SettableTooltipClient
{
public:
    explicit LoudnessPanel(MasterAnalysis&);

    /** Repaints with the latest measurements. Call from the UI timer. */
    void tick();

    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;

    /** "-14.2", or a dash for silence. */
    static juce::String format(float db);

private:
    juce::Rectangle<int> readoutArea() const;
    void paintReadouts(juce::Graphics&, juce::Rectangle<int>) const;
    void paintLoudnessBar(juce::Graphics&, juce::Rectangle<float>) const;
    void paintScope(juce::Graphics&, juce::Rectangle<float>) const;
    void paintCorrelation(juce::Graphics&, juce::Rectangle<float>) const;

    MasterAnalysis& analysis;
    float shownCorrelation = 0.0f;
    bool correlationActive = false;
};
