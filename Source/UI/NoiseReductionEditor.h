#pragma once

#include "EffectEditor.h"
#include "../Audio/NoiseReduction.h"

/**
    Noise Reduction's window: the learnt noise profile (red) under the live spectrum of what
    comes in (dim) and what goes out (blue). Learn starts and stops listening for the noise;
    Clear forgets it. The knobs sit below.
*/
class NoiseReductionEditor : public te::Plugin::EditorComponent, private juce::Timer
{
public:
    explicit NoiseReductionEditor(NoiseReductionEffect&);
    ~NoiseReductionEditor() override;

    bool allowWindowResizing() override { return false; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }
    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int kGraphHeight = 220, kMargin = 14, kButtons = 26, kWidth = 560;

private:
    class Graph;
    void timerCallback() override;
    void toggleLearning();
    void updateStatus();

    NoiseReductionEffect& effect;
    std::unique_ptr<Graph> graph;
    juce::TextButton learnButton { "Learn" }, clearButton { "Clear" };
    juce::Label status;
    EffectControls controls;
    juce::String problem;   // why the last Learn didn't take, until the next one
};
