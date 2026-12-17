#pragma once

#include "Widgets.h"
#include "TrackIcon.h"
#include "../Project/Project.h"

/** A slim mixer under the arrange view, shown while no bottom panel is open: each track's
    volume, mute and solo, and its level. The full Mixer has everything else. */
class MiniMixer : public juce::Component
{
public:
    MiniMixer(AudioEngine&, Project&);

    void refresh();   // pull values from the tracks (they may change elsewhere)
    void setMeter(int track, float left, float right) { strips[(size_t) track]->meter.setPeaks(left, right); }
    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int kHeight = 40;

private:
    struct Strip : juce::Component
    {
        Strip(AudioEngine&, Project&, int track);
        void refresh();
        void paint(juce::Graphics&) override;
        void resized() override;

        AudioEngine& engine;
        Project& project;
        TrackParams& params;
        const int index;
        TrackIcon::Kind shownKind = TrackIcon::Kind::Audio;
        juce::String shownName;
        juce::uint32 shownColour = 0;
        bool shownMute = false;
        juce::Slider volume { juce::Slider::RotaryHorizontalVerticalDrag, juce::Slider::NoTextBox };
        juce::TextButton mute { "M" }, solo { "S" };
        LevelMeter meter { false };
    };

    std::array<std::unique_ptr<Strip>, kNumTracks> strips;
};
