// The list of Hachi Studio's own effects and instruments. A new one is added here, once.
#include "Effects.h"
#include "Dynamics.h"
#include "NoiseGenerator.h"
#include "EqDeEsser.h"
#include "Drive.h"
#include "ChorusEffect.h"
#include "DoublerEffect.h"
#include "ReverbEffect.h"
#include "SpringReverb.h"
#include "Arpeggiator.h"
#include "MidiControl.h"
#include "AnalogSynth.h"
#include "DrumSampler.h"
#include "KeySampler.h"
#include "PitchCorrect.h"
#include "NoiseReduction.h"

namespace
{
    using Kind = EffectPlugin::Kind;

    template <typename T>
    EffectPlugin::Type type(const char* description, Kind kind = Kind::Effect)
    {
        return { T::getPluginName(), T::xmlTypeName, description, kind };
    }
}

std::vector<EffectPlugin::Type> EffectPlugin::getTypes()
{
    return {
        type<NoiseGenerator>("White, coloured and note-pitched Digi noise with a MIDI gate", Kind::Instrument),
        type<BusCrossover>("Splits channel sends by frequency: highs to Bus 1, lows to Bus 2"),
        type<StereoUtility>("Trim, route, invert and adjust stereo width"),
        type<TransientShaper>("Shape the attack and sustain of percussion and instruments"),
        type<GateEffect>("Opens above the threshold, keyed from this track or another track or bus"),
        type<NoiseReductionEffect>("Learns the hiss and hum from a quiet bit, then takes it out"),
        type<CompressorEffect>("Evens out the level, keyed from any track or bus"),
        type<LimiterEffect>("Stops peaks going over a ceiling: for the master"),
        type<EqEffect>("Five bands of parametric EQ, over a spectrum analyser"),
        type<DeEsserEffect>("Tames sibilance: the S and T sounds of a voice"),
        type<DriveEffect>("Pedal and tube drive with tone shaping, EQ and optional speaker cabinets"),
        type<CabinetEffect>("A speaker cabinet on its own: Drive's modelled cabinets and impulse responses"),
        type<DelayEffect>("Echoes, free or in time with the song"),
        type<ChorusEffect>("Bucket-brigade chorus, flanger and vibrato, analog phaser, tremolo and auto pan"),
        type<DoublerEffect>("Double-tracks a voice: late, detuned, drifting copies, spread wide"),
        type<ReverbEffect>("Rooms, halls, plates and cathedrals, with shimmer"),
        type<SpringReverb>("A vintage spring tank: the boing, drip and dub of an amp's reverb"),
        type<AutoPanEffect>("Moves the sound between left and right"),
        type<EnvelopeFilter>("A touch-sensitive wah with rising and falling sweeps"),
        type<FilterEffect>("Low, high, band pass or notch, with an LFO"),
        type<PitchEffect>("Shifts pitch and formants"),
        type<PitchCorrectEffect>("Tunes a voice to the notes of a key and scale, gently or hard"),
        type<AnalogSynth>("Juno-style poly and SH-101-style mono synth", Kind::Instrument),
        type<DrumSampler>("Sixteen pads of samples, Sitala-style", Kind::Instrument),
        type<KeySampler>("Plays one sound up the keyboard: load it or record it", Kind::Instrument),
        type<MidiControlEffect>("Transpose notes, snap to a scale, and send MIDI bank, program, and controller messages", Kind::MidiEffect),
        type<ArpeggiatorEffect>("Plays held notes one at a time, in time with the song", Kind::MidiEffect),
    };
}

void EffectPlugin::registerTypes(te::PluginManager& pm)
{
    pm.createBuiltInType<BusCrossover>();
    pm.createBuiltInType<NoiseGenerator>();
    pm.createBuiltInType<StereoUtility>();
    pm.createBuiltInType<TransientShaper>();
    pm.createBuiltInType<GateEffect>();
    pm.createBuiltInType<NoiseReductionEffect>();
    pm.createBuiltInType<CompressorEffect>();
    pm.createBuiltInType<LimiterEffect>();
    pm.createBuiltInType<EqEffect>();
    pm.createBuiltInType<DeEsserEffect>();
    pm.createBuiltInType<DriveEffect>();
    pm.createBuiltInType<CabinetEffect>();
    pm.createBuiltInType<DelayEffect>();
    pm.createBuiltInType<ChorusEffect>();
    pm.createBuiltInType<DoublerEffect>();
    pm.createBuiltInType<ReverbEffect>();
    pm.createBuiltInType<SpringReverb>();
    pm.createBuiltInType<AutoPanEffect>();
    pm.createBuiltInType<EnvelopeFilter>();
    pm.createBuiltInType<FilterEffect>();
    pm.createBuiltInType<PitchEffect>();
    pm.createBuiltInType<PitchCorrectEffect>();
    pm.createBuiltInType<ArpeggiatorEffect>();
    pm.createBuiltInType<MidiControlEffect>();
    pm.createBuiltInType<AnalogSynth>();
    pm.createBuiltInType<DrumSampler>();
    pm.createBuiltInType<KeySampler>();
}

std::optional<EffectPlugin::Type> EffectPlugin::findType(const juce::String& xmlType)
{
    for (auto& t : getTypes())
        if (t.xmlType == xmlType)
            return t;
    return {};
}

std::vector<EffectPlugin::FileReference> EffectPlugin::findFileReferences(te::Edit& e)
{
    std::vector<FileReference> refs;
    for (auto* p : te::getAllPlugins(e, false))
        if (auto* effect = dynamic_cast<EffectPlugin*>(p))
            effect->getFileReferences(refs);
    return refs;
}
