#pragma once

#include "Effects.h"
#include <memory>

/** Stereo modulation with the original BBD chorus algorithms and additional modulation modes.
    The saved type and first eight mode values are retained for existing sessions. */
class ChorusEffect : public EffectPlugin
{
public:
    explicit ChorusEffect(te::PluginCreationInfo);
    ~ChorusEffect() override;

    static const char* getPluginName() { return "Modulation"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    juce::String getPresetFolderName() const override { return "Chorus"; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getTailLength() const override { return 0.5; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;

    enum Mode
    {
        CE2, JunoI, JunoII, JunoI_II, Dimension1, Dimension2, Dimension3, Dimension4,
        Flanger, Phaser, Vibrato, Tremolo, AutoPan
    };
    static juce::StringArray modeNames()
    {
        return { "CE-2", "Juno I", "Juno II", "Juno I+II", "Dimension 1", "Dimension 2", "Dimension 3", "Dimension 4",
                 "BBD Flanger", "Analog Phaser", "BBD Vibrato", "Tremolo", "Auto Pan" };
    }

    te::AutomatableParameter *mode, *rate, *depth, *hiss, *mix;
    te::AutomatableParameter *wave, *stereoPhase, *feedback, *manual, *stages;

private:
    void processModulation(int modeIndex, float* left, float* right, bool stereo, int samples, float wet);
    void resetModulation();

    struct Bbd;
    struct ModChannel
    {
        std::array<float, 8> allPass {};
        float feedback = 0.0f, damping = 0.0f;

        float phaseShift(float input, float coefficient, int count);
    };
    struct Juno;
    std::unique_ptr<Bbd> lineA, lineB;
    std::unique_ptr<Juno> juno;
    std::array<ModChannel, 2> modulation;
    double lfoPhase = 0;
    float feedbackDamping = 0.0f;
    float lastWet = 0.0f;
    int junoMode = -1, previousMode = -1;
};
