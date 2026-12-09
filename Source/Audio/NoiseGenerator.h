#pragma once

#include "Effects.h"

class NoiseGenerator final : public EffectPlugin
{
public:
    explicit NoiseGenerator(te::PluginCreationInfo);
    ~NoiseGenerator() override { notifyListenersOfDeletion(); }

    static constexpr auto xmlTypeName = "hachiNoiseGenerator";
    static const char* getPluginName() { return "Noise Generator"; }
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getName(); }
    Kind getKind() const override { return Kind::Instrument; }
    bool producesAudioWhenNoAudioInput() override { return true; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    Display getDisplay() const override;

    enum Flavour { White, Pink, Brown, Blue, Digi };
    te::AutomatableParameter *flavour, *level, *midiGate;

private:
    struct Channel
    {
        uint32_t random = 1;
        std::array<float, 3> pink {};
        float brown = 0.f, previous = 0.f;
        std::array<float, 32> digi {};
    };
    std::array<Channel, 2> channels;
    std::array<uint64_t, 16 * 128> held {};
    std::array<float, 3> pinkCoefficients {};
    float brownCoefficient = 0.f;
    uint64_t noteOrder = 0;
    int currentKey = -1;
    double rate = 48000.0, phase = 0.0, increment = 440.0 / 48000.0;
    juce::SmoothedValue<float> amplitude;
    std::atomic<bool> gateOpen { false };

    static float white(Channel&);
    float tick(Channel&, Flavour);
    void handleMidi(const juce::MidiMessage&);
    void changePitch(int);
    void clearNotes();
};
