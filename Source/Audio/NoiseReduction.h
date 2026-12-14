#pragma once

#include "Effects.h"
#include <array>
#include <juce_dsp/juce_dsp.h>

/**
    Noise reduction from a learnt profile. Turn Learn on, play a bit of the track where there's
    only the noise (the hiss, hum or room before the singer comes in), and turn it off: the
    effect now knows how loud the noise is at every frequency, and from then on turns down
    whatever isn't clearly louder than it.

    It works on the spectrum: 2048-sample frames, overlapping by three quarters. Each
    frequency bin whose level is within Threshold of the noise is turned down by up to
    Reduction; Release smooths the gains over time so the leftover noise doesn't warble. Both
    channels share one set of gains, so the stereo image stays put. Listen plays what it
    takes away, to check it isn't eating the sound.

    The profile is kept with the effect (and the project), and learning it is one undo step.
    The latency (one frame) is reported, so Tracktion lines the track up on playback.
*/
class NoiseReductionEffect : public EffectPlugin
{
public:
    explicit NoiseReductionEffect(te::PluginCreationInfo);
    ~NoiseReductionEffect() override;

    static const char* getPluginName() { return "Noise Reduction"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getLatencySeconds() override { return kFftSize / (sampleRate > 0 ? sampleRate : 48000.0); }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    void restorePluginStateFromValueTree(const juce::ValueTree&) override;
    Display getDisplay() const override;

    static constexpr int kFftOrder = 11, kFftSize = 1 << kFftOrder, kHop = kFftSize / 4, kBins = kFftSize / 2 + 1;

    te::AutomatableParameter *reduction, *threshold, *release, *listen;

    // Learning. Message thread.
    /** Starts listening for the noise. Audio passes through untouched until it stops. */
    void startLearning();
    /** Stops listening and keeps what it heard as the profile (one undo step). False, and
        the old profile kept, if it heard nothing but silence. */
    bool stopLearning();
    bool isLearning() const { return learning.load(std::memory_order_relaxed); }
    /** Seconds of noise heard since Learn started. Any thread. */
    double getSecondsLearnt() const;
    /** Removes the profile (one undo step): the effect then lets everything through. */
    void clearProfile();
    bool hasProfile() const { return profileLoaded.load(std::memory_order_relaxed); }
    /** Seconds of audio the profile was learnt from. */
    double getProfileSeconds() const { return (double) state[profileSecondsID]; }

    // For the window. Any thread.
    /** Set while a window shows the spectrum. */
    std::atomic<bool> displayActive { false };
    /** Power of each bin, as the effect measures it (windowed, unscaled). */
    float noisePower(int bin) const { return profile[(size_t) bin].load(std::memory_order_relaxed); }
    float inputPower(int bin) const { return shownInput[(size_t) bin].load(std::memory_order_relaxed); }
    float gainOf(int bin) const { return shownGain[(size_t) bin].load(std::memory_order_relaxed); }
    /** Multiplies a bin's power to make dB relative to a full-scale sine. */
    static float powerToFullScale();
    double rate() const { return sampleRate > 0 ? sampleRate : 48000.0; }

    /** The profile as stored: noise power per bin, learnt at `rate`. */
    static juce::String encodeProfile(const std::vector<float>&);
    static std::vector<float> decodeProfile(const juce::String&);

private:
    static inline const juce::Identifier profileID { "noiseProfile" }, profileRateID { "noiseProfileRate" },
                                         profileSecondsID { "noiseProfileSeconds" };
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override;
    /** Reads the stored profile into `profile`, at the current sample rate. */
    void loadProfile();
    void processFrame();

    std::unique_ptr<juce::dsp::FFT> fft;
    std::array<float, kFftSize> window {};
    std::array<std::array<float, kFftSize>, 2> input {}, overlap {};
    std::array<std::array<float, kHop>, 2> ready {};
    std::array<std::array<float, 2 * kFftSize>, 2> spectrum {};
    std::array<float, kBins> power {}, smoothedGain {};
    int hopPosition = 0;

    std::array<std::atomic<float>, kBins> profile {};
    std::atomic<bool> profileLoaded { false };

    std::atomic<bool> learning { false }, learnRestart { false };
    std::array<std::atomic<float>, kBins> learnSum {};   // written only by the audio thread
    std::atomic<int> learnFrames { 0 };

    std::array<std::atomic<float>, kBins> shownInput {}, shownGain {};
    std::atomic<float> reductionNow { 0.0f };
};
