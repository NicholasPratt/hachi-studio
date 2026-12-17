#pragma once
#include "Effects.h"

class AudioEngine;

namespace Pedalboard
{
    enum class Kind { None, Guitar, Bass };
    constexpr int count = 6;
    using Chain = std::array<EffectPlugin*, count>;

    void syncAutomation(te::AutomatableParameter&, juce::UndoManager*);
    Kind kind(const AudioEngine&, int track);
    bool owns(const te::Plugin&);
    Chain pedals(const AudioEngine&, int track);
    /** The noise gate in front of the pedals. Presets and preset automation leave it alone. */
    EffectPlugin* gate(const AudioEngine&, int track);
    /** The speaker cabinet after the pedals. Presets choose it. */
    EffectPlugin* cabinet(const AudioEngine&, int track);
    /** The mix EQ that finishes the board, as an engineer would EQ a mic'd amp. Presets set it. */
    EffectPlugin* mixEq(const AudioEngine&, int track);
    void upgradeGuitarReverb(AudioEngine&, int track);
    /** Boards saved before the gate, cabinet and mix EQ existed get them. The drive pedal's
        cabinet moves to the end of the chain. */
    void addMissingStages(AudioEngine&, int track);
    void remove(AudioEngine&, int track);
    bool configure(AudioEngine&, int track, Kind);
    juce::StringArray presets(Kind);
    bool recall(AudioEngine&, int track, int preset);
    te::AutomatableParameter* parameter(EffectPlugin&, const juce::String& id);
}
