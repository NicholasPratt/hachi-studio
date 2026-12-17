#pragma once

#include "Theme.h"
#include "../Audio/AudioEngine.h"

/** A tile in a track's colour with a silhouette of what the track is: a microphone, a Strat or
    bass headstock, a keyboard (a synth or other instrument), a drum kit, a sampled waveform, a burst
    of noise or a sound module. The track headers and the mixers show it. */
namespace TrackIcon
{
    enum class Kind { Audio, Guitar, Bass, Midi, External, Drums, Sampler, Noise };   // Midi: a synth or any other instrument

    Kind kindOf(AudioEngine&, int track);
    void draw(juce::Graphics&, juce::Rectangle<float> square, Kind, juce::Colour);
}
