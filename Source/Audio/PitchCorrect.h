#pragma once

#include "Effects.h"
#include <array>

/**
    Vocal pitch correction. It follows the pitch of a single voice, finds the nearest note of
    the chosen key and scale, and moves the voice towards it: at once for the hard, stepped
    effect, or gliding over Speed milliseconds to keep it natural. Amount sets how much of
    the way it goes.

    The voice is re-pitched by reading it back from a short delay line slightly faster or
    slower, which tunes exactly; corrections are a semitone or so, too small to change its
    character. The 25 ms latency is reported, so Tracktion lines the track up on playback.
*/
class PitchCorrectEffect : public EffectPlugin
{
public:
    explicit PitchCorrectEffect(te::PluginCreationInfo);
    ~PitchCorrectEffect() override;

    static const char* getPluginName() { return "Pitch Correct"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getLatencySeconds() override;

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    Display getDisplay() const override;

    te::AutomatableParameter *key, *scale, *speed, *amount;

    static const juce::StringArray& scaleNames();
    /** The notes of a scale, as a mask of the 12 pitch classes from C. */
    static std::array<bool, 12> scaleNotes(int key, int scale);
    /** The nearest note (a MIDI number) of the scale to a pitch (a fractional MIDI number).
        current, if there is one, is kept until the pitch is clearly nearer another note. */
    static int nearestNote(double midi, const std::array<bool, 12>& notes, int current = -1);

    /** The pitch of one voice in a window of samples, or 0 if it isn't clearly pitched.
        YIN, between minHz and maxHz. */
    static double detectPitch(const float* samples, int count, double sampleRate, double minHz, double maxHz);

private:
    struct State;
    std::unique_ptr<State> st;
    int latencySamples = 0;
    std::atomic<int> shownNote { -1 };
    std::atomic<float> shownCorrection { 0.0f };
};
