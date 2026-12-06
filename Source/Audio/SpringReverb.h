#pragma once

#include "Effects.h"
#include <array>
#include <vector>

/**
    A vintage spring tank: each side has two springs of different lengths. A spring is a
    feedback loop through a long chain of stretched allpass filters, which spread every
    echo into the falling "boing" chirp springs make; a low-pass, darker with each trip
    round; and a delay that wobbles a little, as a real spring sways. The input is driven
    slightly, as into a tank's transducer, and the bass is kept out, as springs can't carry it.

    Decay sets how long it rings, Tone how bright it is (lower is darker and more dub), Wet
    and Dry the mix. On Bus 1 it's the bus's own reverb, all wet.
*/
class SpringReverb : public EffectPlugin
{
public:
    explicit SpringReverb(te::PluginCreationInfo);
    ~SpringReverb() override;

    static const char* getPluginName() { return "Spring Reverb"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getTailLength() const override { return 6.0; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;

    te::AutomatableParameter *decay, *tone, *wet, *dry;

    /** How long a decay setting (0 .. 1) rings, to -60 dB, in seconds. */
    static double decaySeconds(float decay) { return 0.8 + 5.2 * (double) decay * (double) decay; }

    /** Runs the tank on its own, for tests. */
    struct Tank;
    struct TankDeleter { void operator()(Tank*) const; };
    using TankPtr = std::unique_ptr<Tank, TankDeleter>;
    static TankPtr makeTank(double rate);
    static void process(Tank&, float* left, float* right, int numSamples, float decay, float tone, float wet, float dry);

private:
    TankPtr tank;
};
