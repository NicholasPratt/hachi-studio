#pragma once

#include "Theme.h"
#include "../Audio/AudioEngine.h"
#include "../Project/Project.h"
#include <juce_dsp/juce_dsp.h>

/**
    A channel strip's EQ, drawn: the curve of its low cut, its bell and its high cut over a
    coarse spectrum of what the track plays after them.

    Drag a cut's handle across to move it (all the way to its edge switches it off), drag the
    bell's handle across for frequency and up or down for gain, and turn the mouse wheel for
    its width (Q). Double-click a handle to reset it: a cut goes off, the bell goes flat.

    The strip shows a small one; clicking it away from the handles calls onOpen, which shows
    a large one with a scale and a readout.
*/
class StripEq : public juce::Component, public juce::SettableTooltipClient
{
public:
    StripEq(AudioEngine&, Project&, int trackIndex, bool large);

    /** Takes in the latest audio and repaints. Call regularly while it's showing. */
    void tick();

    std::function<void()> onOpen;

    void paint(juce::Graphics&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    // The ranges the handles cover. A cut at its outer end is off.
    static constexpr float kMinHz = 20.0f, kMaxHz = 20000.0f;
    static constexpr float kLowCutOff = 20.0f, kLowCutMax = 1000.0f;
    static constexpr float kHighCutMin = 1000.0f, kHighCutOff = 20000.0f;
    static constexpr float kBandMinHz = 30.0f, kBandMaxHz = 16000.0f, kMaxGainDb = 12.0f;
    static constexpr float kMinQ = 0.1f, kMaxQ = 4.0f;

    /** The strip's filters as they'd play at a sample rate, worked out once for a whole curve. */
    struct Response
    {
        Response(const TrackParams&, double sampleRate);
        /** The level, in dB, they give a frequency. */
        double db(double hz) const;

    private:
        std::vector<juce::IIRCoefficients> filters;
        double rate;
    };

    /** The level, in dB, the strip's filters give a frequency, as they'd play at sampleRate. */
    static double responseDb(const TrackParams& p, double hz, double sampleRate) { return Response(p, sampleRate).db(hz); }

private:
    enum Handle { none = -1, lowCut, band, highCut };

    float xForHz(double hz) const;
    double hzForX(float x) const;
    float yForDb(double db) const;
    double dbForY(float y) const;
    juce::Rectangle<float> plot() const;
    juce::Point<float> handlePosition(int handle) const;
    int hit(juce::Point<float>) const;
    void moveHandle(int handle, juce::Point<float>);
    juce::String describe(int handle) const;
    void paintGrid(juce::Graphics&, juce::Rectangle<float>);

    AudioEngine& engine;
    Project& project;
    TrackParams& params;
    const int index;
    const bool large;

    static constexpr int kFftOrder = 11, kFftSize = 1 << kFftOrder;
    juce::dsp::FFT fft { kFftOrder };
    juce::dsp::WindowingFunction<float> window { (size_t) kFftSize, juce::dsp::WindowingFunction<float>::hann, false };
    std::vector<float> data = std::vector<float>((size_t) kFftSize * 2);
    std::vector<float> bars;   // dB, smoothed

    int hovered = none, dragging = none;
    bool moved = false;
    juce::Point<float> grabOffset;
    juce::uint32 lastWheel = 0;
};
