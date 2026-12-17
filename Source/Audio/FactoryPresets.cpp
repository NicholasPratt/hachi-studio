#include "Presets.h"

/*
    Hachi Studio's built-in presets. Each one names only the controls it changes; the rest are at
    their defaults. Values are in the control's own units (dB, Hz, ms, 0..1 for percentages),
    and a control with states takes the state's name ("Notch", "1/8 D", "On").
    Every effect also gets "Default", which puts the controls back (and keeps your sounds).
*/
namespace
{
    struct Definition
    {
        const char* type;
        const char* name;
        std::vector<std::pair<const char*, juce::var>> values;
        std::vector<std::pair<const char*, const char*>> properties {};
        bool keepSounds = false;   // for presets that shape your sound rather than replace it
        const char* category = nullptr;
    };

    struct SynthPatch
    {
        const char* category;
        const char* name;
        double saw, pulse, sub, cutoff, resonance, envelope, attack, decay, sustain, release;
        int voice, octave, chorus;
        double pwm, filterLfo, glide, noise;
    };

    constexpr SynthPatch synthPatches[] {
#include "AnalogSynthPresets.inc"
    };
    static_assert(std::size(synthPatches) == 100);

    const std::vector<Definition>& definitions()
    {
        static const auto all = []
        {
        std::vector<Definition> bank {
            // Noise Gate
            { "hachiGate", "Gentle Cleanup", { { "threshold", -50.0 }, { "hysteresis", 6.0 }, { "attack", 2.0 }, { "hold", 80.0 }, { "release", 250.0 }, { "floor", -18.0 } } },
            { "hachiGate", "Tight Drums", { { "threshold", -30.0 }, { "hysteresis", 3.0 }, { "attack", 0.2 }, { "hold", 15.0 }, { "release", 60.0 }, { "floor", -80.0 } } },
            { "hachiGate", "Kick Only", { { "threshold", -24.0 }, { "keyFilter", 20.0 }, { "attack", 0.1 }, { "hold", 40.0 }, { "release", 90.0 } } },
            { "hachiGate", "Hum Killer", { { "threshold", -55.0 }, { "keyFilter", 300.0 }, { "attack", 5.0 }, { "hold", 120.0 }, { "release", 400.0 }, { "floor", -30.0 } } },

            // Compressor
            { "hachiCompressor", "Vocal Leveller", { { "threshold", -20.0 }, { "ratio", 3.0 }, { "knee", 8.0 }, { "attack", 8.0 }, { "release", 120.0 }, { "makeup", 4.0 }, { "detect", "RMS" } } },
            { "hachiCompressor", "Drum Punch", { { "threshold", -16.0 }, { "ratio", 4.0 }, { "knee", 3.0 }, { "attack", 25.0 }, { "release", 80.0 }, { "makeup", 3.0 } } },
            { "hachiCompressor", "Bass Glue", { { "threshold", -22.0 }, { "ratio", 4.0 }, { "knee", 6.0 }, { "attack", 15.0 }, { "release", 200.0 }, { "makeup", 4.0 }, { "detect", "RMS" } } },
            { "hachiCompressor", "Bus Glue", { { "threshold", -14.0 }, { "ratio", 2.0 }, { "knee", 10.0 }, { "attack", 30.0 }, { "release", 300.0 }, { "makeup", 2.0 }, { "detect", "RMS" } } },
            { "hachiCompressor", "Parallel Smash", { { "threshold", -40.0 }, { "ratio", 20.0 }, { "knee", 0.0 }, { "attack", 1.0 }, { "release", 60.0 }, { "makeup", 14.0 }, { "mix", 0.35 } } },
            { "hachiCompressor", "Sidechain Pump", { { "threshold", -30.0 }, { "ratio", 8.0 }, { "knee", 2.0 }, { "attack", 1.0 }, { "release", 180.0 }, { "keyFilter", 120.0 } } },

            // Limiter
            { "hachiLimiter", "Safe Master", { { "gain", 0.0 }, { "ceiling", -1.0 }, { "release", 100.0 }, { "truePeak", "On" } } },
            { "hachiLimiter", "Loud Master", { { "gain", 6.0 }, { "ceiling", -1.0 }, { "release", 60.0 }, { "truePeak", "On" } } },
            { "hachiLimiter", "Transparent", { { "gain", 2.0 }, { "ceiling", -0.5 }, { "release", 250.0 }, { "truePeak", "On" } } },

            // Drive
            { "hachiDrive", "Edge of Breakup", { { "model", "Tube" }, { "drive", 10.0 }, { "tone", 0.55 }, { "cab", "2x12" }, { "level", -6.0 } } },
            { "hachiDrive", "Classic Overdrive", { { "model", "Overdrive" }, { "drive", 24.0 }, { "tone", 0.6 }, { "cab", "4x12" }, { "level", -14.0 } } },
            { "hachiDrive", "High Gain Stack", { { "model", "Distortion" }, { "drive", 38.0 }, { "tone", 0.5 }, { "cab", "4x12" }, { "level", -22.0 } } },
            { "hachiDrive", "Modern Metal", { { "model", "Distortion" }, { "drive", 43.0 }, { "tight", 190.0 }, { "tone", 0.64 }, { "bass", 2.0 }, { "mids", -3.5 }, { "treble", 2.0 }, { "cab", "4x12" }, { "level", -18.0 } } },
            { "hachiDrive", "Classic Metal", { { "model", "Rat Dist" }, { "drive", 34.0 }, { "tight", 55.0 }, { "tone", 0.62 }, { "mids", 4.0 }, { "treble", -1.0 }, { "cab", "Nave 4x12 Ceramic Cone" }, { "level", -17.0 } } },
            { "hachiDrive", "Fuzz Box", { { "model", "Fuzz" }, { "drive", 34.0 }, { "bias", 0.5 }, { "tone", 0.45 }, { "cab", "1x12 Open" }, { "level", -20.0 } } },
            { "hachiDrive", "Bass Grit", { { "model", "Tube" }, { "drive", 16.0 }, { "tone", 0.4 }, { "cab", "1x15 Bass" }, { "level", -10.0 }, { "mix", 0.6 } } },
            { "hachiDrive", "Lo-Fi Vocal", { { "model", "Overdrive" }, { "drive", 14.0 }, { "tone", 0.35 }, { "cab", "1x12 Open" }, { "level", -8.0 }, { "mix", 0.7 } } },
            { "hachiDrive", "Green Mid Boost", { { "model", "Green OD" }, { "drive", 22.0 }, { "tone", 0.58 }, { "mids", 2.0 }, { "cab", "Off" }, { "level", -7.0 } } },
            { "hachiDrive", "Gold Edge", { { "model", "Gold OD" }, { "drive", 13.0 }, { "tone", 0.62 }, { "cab", "Off" }, { "level", -3.0 } } },
            { "hachiDrive", "Rat Crunch", { { "model", "Rat Dist" }, { "drive", 26.0 }, { "tight", 85.0 }, { "tone", 0.48 }, { "cab", "Off" }, { "level", -10.0 } } },
            { "hachiDrive", "Orange Bite", { { "model", "Orange Dist" }, { "drive", 30.0 }, { "tone", 0.65 }, { "cab", "Off" }, { "level", -7.0 } } },
            { "hachiDrive", "Pi Sustain", { { "model", "Pi Fuzz" }, { "drive", 34.0 }, { "tone", 0.48 }, { "bass", 2.0 }, { "cab", "Off" }, { "level", -9.0 } } },
            { "hachiDrive", "Germanium Wool", { { "model", "Germanium Fuzz" }, { "drive", 19.0 }, { "bias", 0.45 }, { "tone", 0.42 }, { "cab", "Off" }, { "level", -9.0 } } },

            // Delay
            { "hachiDelay", "Slapback", { { "sync", "Off" }, { "time", 110.0 }, { "feedback", 0.1 }, { "lowCut", 150.0 }, { "highCut", 5000.0 }, { "mix", 0.25 } } },
            { "hachiDelay", "Quarter Echo", { { "sync", "On" }, { "division", "1/4" }, { "feedback", 0.35 }, { "mix", 0.25 } } },
            { "hachiDelay", "Dotted Eighth", { { "sync", "On" }, { "division", "1/8 D" }, { "feedback", 0.45 }, { "highCut", 6000.0 }, { "mix", 0.3 } } },
            { "hachiDelay", "Ping-Pong Eighths", { { "sync", "On" }, { "division", "1/8" }, { "feedback", 0.4 }, { "pingPong", "On" }, { "mix", 0.3 } } },
            { "hachiDelay", "Tape Space", { { "sync", "On" }, { "division", "1/4 T" }, { "feedback", 0.6 }, { "lowCut", 250.0 }, { "highCut", 2500.0 }, { "mix", 0.3 } } },
            { "hachiDelay", "Dub Throw", { { "sync", "On" }, { "division", "1/4 D" }, { "feedback", 0.8 }, { "lowCut", 300.0 }, { "highCut", 3000.0 }, { "pingPong", "On" }, { "mix", 0.45 } } },

            // Modulation
            { "hachiChorus", "Juno I", { { "mode", "Juno I" } }, {}, false, "Chorus" },
            { "hachiChorus", "Juno II", { { "mode", "Juno II" } }, {}, false, "Chorus" },
            { "hachiChorus", "Juno I+II Warble", { { "mode", "Juno I+II" } }, {}, false, "Chorus" },
            { "hachiChorus", "CE-2 Guitar", { { "mode", "CE-2" }, { "rate", 0.9 }, { "depth", 0.55 }, { "mix", 0.5 } }, {}, false, "Chorus" },
            { "hachiChorus", "CE-2 Slow Shimmer", { { "mode", "CE-2" }, { "rate", 0.3 }, { "depth", 0.8 }, { "mix", 0.5 } }, {}, false, "Chorus" },
            { "hachiChorus", "Dimension Subtle", { { "mode", "Dimension 1" } }, {}, false, "Chorus" },
            { "hachiChorus", "Dimension Wide", { { "mode", "Dimension 4" } }, {}, false, "Chorus" },

            { "hachiChorus", "Slow Jet", { { "mode", "BBD Flanger" }, { "rate", 0.22 }, { "depth", 0.94 }, { "manual", 0.35 }, { "feedback", 0.75 }, { "stereoPhase", 80.0 }, { "wave", "Triangle" } }, {}, false, "Flanger" },
            { "hachiChorus", "Inverted Comb", { { "mode", "BBD Flanger" }, { "rate", 0.37 }, { "depth", 0.78 }, { "manual", 0.22 }, { "feedback", -0.68 }, { "stereoPhase", 0.0 } }, {}, false, "Flanger" },
            { "hachiChorus", "Clean Pedal Flange", { { "mode", "BBD Flanger" }, { "rate", 0.55 }, { "depth", 0.48 }, { "manual", 0.48 }, { "feedback", 0.28 }, { "mix", 0.68 } }, {}, false, "Flanger" },
            { "hachiChorus", "Four-Stage Swirl", { { "mode", "Analog Phaser" }, { "rate", 0.42 }, { "depth", 0.76 }, { "manual", 0.38 }, { "feedback", 0.26 }, { "stereoPhase", 0.0 } }, {}, false, "Phaser" },
            { "hachiChorus", "Eight-Stage Orbit", { { "mode", "Analog Phaser" }, { "rate", 0.24 }, { "depth", 0.92 }, { "manual", 0.54 }, { "feedback", 0.58 }, { "stereoPhase", 155.0 }, { "stages", "8" } }, {}, false, "Phaser" },
            { "hachiChorus", "Electric Piano Sweep", { { "mode", "Analog Phaser" }, { "rate", 0.85 }, { "depth", 0.63 }, { "manual", 0.26 }, { "feedback", -0.29 }, { "stereoPhase", 65.0 }, { "mix", 0.76 } }, {}, false, "Phaser" },
            { "hachiChorus", "Slow Tape Drift", { { "mode", "BBD Vibrato" }, { "rate", 0.33 }, { "depth", 0.38 }, { "stereoPhase", 30.0 } }, {}, false, "Vibrato" },
            { "hachiChorus", "Pitch Wobble", { { "mode", "BBD Vibrato" }, { "rate", 3.6 }, { "depth", 0.7 }, { "stereoPhase", 110.0 } }, {}, false, "Vibrato" },
            { "hachiChorus", "Amp Tremolo", { { "mode", "Tremolo" }, { "rate", 4.8 }, { "depth", 0.72 }, { "stereoPhase", 0.0 } }, {}, false, "Tremolo" },
            { "hachiChorus", "Stereo Flutter", { { "mode", "Tremolo" }, { "rate", 6.2 }, { "depth", 0.92 }, { "stereoPhase", 155.0 }, { "wave", "Triangle" } }, {}, false, "Tremolo" },
            { "hachiChorus", "Slow Stereo Sway", { { "mode", "Auto Pan" }, { "rate", 0.31 }, { "depth", 0.56 } }, {}, false, "Auto Pan" },
            { "hachiChorus", "Hard Left Right", { { "mode", "Auto Pan" }, { "rate", 3.2 }, { "depth", 1.0 }, { "wave", "Triangle" } }, {}, false, "Auto Pan" },

            // Reverb
            { "hachiReverb", "Small Room", { { "space", "Room" }, { "preDelay", 5.0 }, { "size", 40.0 }, { "decay", 0.6 }, { "early", 0.5 }, { "mix", 0.2 } } },
            { "hachiReverb", "Vocal Plate", { { "space", "Plate" }, { "preDelay", 30.0 }, { "size", 90.0 }, { "decay", 1.8 }, { "lowCut", 200.0 }, { "highCut", 8000.0 }, { "mix", 0.25 } } },
            { "hachiReverb", "Drum Chamber", { { "space", "Chamber" }, { "preDelay", 10.0 }, { "size", 70.0 }, { "decay", 1.2 }, { "lowCut", 250.0 }, { "mix", 0.18 } } },
            { "hachiReverb", "Big Hall", { { "space", "Hall" }, { "preDelay", 40.0 }, { "size", 200.0 }, { "decay", 3.5 }, { "mix", 0.3 } } },
            { "hachiReverb", "Cathedral", { { "space", "Cathedral" }, { "preDelay", 60.0 }, { "size", 450.0 }, { "decay", 8.0 }, { "damping", 0.5 }, { "mix", 0.35 } } },
            { "hachiReverb", "Shimmer Pad", { { "space", "Hall" }, { "preDelay", 50.0 }, { "size", 300.0 }, { "decay", 9.0 }, { "shimmer", 0.5 }, { "interval", "+12 Octave" }, { "mix", 0.4 } } },
            { "hachiReverb", "Fifths Shimmer", { { "space", "Cathedral" }, { "size", 400.0 }, { "decay", 12.0 }, { "shimmer", 0.4 }, { "interval", "+7 Fifth" }, { "mix", 0.45 } } },
            { "hachiReverb", "Ambience", { { "space", "Ambience" }, { "preDelay", 0.0 }, { "size", 30.0 }, { "decay", 0.4 }, { "early", 0.7 }, { "mix", 0.15 } } },

            // Auto Pan
            { "hachiAutoPan", "Gentle Sway", { { "sync", "On" }, { "division", "1/1" }, { "wave", "Sine" }, { "depth", 0.4 } } },
            { "hachiAutoPan", "Eighth Note Bounce", { { "sync", "On" }, { "division", "1/8" }, { "wave", "Square" }, { "depth", 0.8 } } },
            { "hachiAutoPan", "Tremolo-ish Swirl", { { "sync", "On" }, { "division", "1/16" }, { "wave", "Triangle" }, { "depth", 1.0 } } },
            { "hachiAutoPan", "Random Drift", { { "sync", "On" }, { "division", "1/4" }, { "wave", "Random" }, { "depth", 0.6 } } },

            // Filter
            { "hachiEnvelopeFilter", "Rubber Pocket", { { "mode", "Low Pass" }, { "cutoff", 110 }, { "sweep", 4.2 }, { "sensitivity", 21 }, { "mix", .72 } } },
            { "hachiEnvelopeFilter", "Reverse Quack", { { "cutoff", 3400 }, { "sweep", -4.5 }, { "sensitivity", 20 }, { "release", 200 } } },
            { "hachiEnvelopeFilter", "Slow Bloom", { { "mode", "Low Pass" }, { "cutoff", 420 }, { "attack", 140 }, { "release", 610 }, { "sweep", 5 }, { "resonance", 1.3 } } },
            { "hachiEnvelopeFilter", "Glass Pick", { { "mode", "High Pass" }, { "cutoff", 95 }, { "sweep", 3 }, { "mix", .4 }, { "resonance", 1.5 } } },
            { "hachiEnvelopeFilter", "Hollow Drift", { { "mode", "Notch" }, { "cutoff", 2100 }, { "sweep", -3.8 }, { "attack", 35 }, { "release", 480 }, { "resonance", .8 } } },

            { "hachiFilter", "Warm Low Pass", { { "mode", "Low Pass" }, { "slope", "24 dB" }, { "cutoff", 2500.0 }, { "resonance", 0.15 } } },
            { "hachiFilter", "Telephone", { { "mode", "Band Pass" }, { "slope", "24 dB" }, { "cutoff", 1500.0 }, { "resonance", 0.3 }, { "drive", 6.0 } } },
            { "hachiFilter", "Thin It Out", { { "mode", "High Pass" }, { "slope", "12 dB" }, { "cutoff", 400.0 }, { "resonance", 0.1 } } },
            { "hachiFilter", "Quarter Wah", { { "mode", "Band Pass" }, { "cutoff", 800.0 }, { "resonance", 0.6 }, { "lfoDepth", 2.0 }, { "lfoSync", "On" }, { "lfoDivision", "1/4" }, { "lfoWave", "Triangle" } } },
            { "hachiFilter", "Bar Sweep", { { "mode", "Low Pass" }, { "slope", "24 dB" }, { "cutoff", 600.0 }, { "resonance", 0.45 }, { "lfoDepth", 3.0 }, { "lfoSync", "On" }, { "lfoDivision", "1/1" }, { "lfoWave", "Saw Up" } } },
            { "hachiFilter", "Stereo Swirl", { { "mode", "Notch" }, { "cutoff", 1200.0 }, { "resonance", 0.3 }, { "lfoDepth", 1.5 }, { "lfoSync", "On" }, { "lfoDivision", "1/2" }, { "lfoSpread", 90.0 } } },

            // Pitch Shifter
            { "hachiPitch", "Octave Up", { { "pitch", 12.0 }, { "mix", 0.5 } } },
            { "hachiPitch", "Octave Down", { { "pitch", -12.0 }, { "mix", 0.5 } } },
            { "hachiPitch", "Fifth Harmony", { { "pitch", 7.0 }, { "mix", 0.4 } } },
            { "hachiPitch", "Wide Detune", { { "pitch", 0.0 }, { "fine", 12.0 }, { "mix", 0.4 } } },
            { "hachiPitch", "Chipmunk", { { "pitch", 7.0 }, { "keepFormants", "Off" }, { "formant", 6.0 } } },
            { "hachiPitch", "Deep Voice", { { "pitch", -5.0 }, { "keepFormants", "On" }, { "formant", -4.0 } } },
            // Pitch Correct
            { "hachiPitchCorrect", "Natural", { { "speed", 80.0 }, { "amount", 0.8 } } },
            { "hachiPitchCorrect", "Tight Pop", { { "speed", 20.0 }, { "amount", 1.0 } } },
            { "hachiPitchCorrect", "Hard Tune", { { "speed", 0.0 }, { "amount", 1.0 } } },

            // Doubler
            { "hachiDoubler", "Tight Double", { { "voices", "1 (Centre)" }, { "delay", 15.0 }, { "detune", 5.0 }, { "mix", 0.4 } } },
            { "hachiDoubler", "Stereo Double", { { "voices", "2 (Left & Right)" }, { "delay", 22.0 }, { "detune", 9.0 }, { "width", 0.9 }, { "mix", 0.5 } } },
            { "hachiDoubler", "Gang Vocals", { { "voices", "4 (Wide)" }, { "delay", 35.0 }, { "detune", 16.0 }, { "variation", 0.8 }, { "width", 1.0 }, { "mix", 0.55 } } },
            { "hachiDoubler", "Guitar Wall", { { "voices", "2 (Left & Right)" }, { "delay", 28.0 }, { "detune", 7.0 }, { "variation", 0.6 }, { "width", 1.0 }, { "lowCut", 100.0 }, { "highCut", 12000.0 }, { "mix", 0.6 } } },

            // EQ
            { "hachiEq", "Vocal Presence", { { "band1On", "On" }, { "band1Freq", 100.0 }, { "band2Gain", -2.0 }, { "band2Freq", 250.0 },
                                                  { "band3Gain", -2.0 }, { "band3Freq", 500.0 }, { "band4Gain", 3.0 }, { "band4Freq", 3500.0 }, { "band5Gain", 2.5 } } },
            { "hachiEq", "Kick Weight", { { "band2Gain", 4.0 }, { "band2Freq", 60.0 }, { "band3Gain", -5.0 }, { "band3Freq", 350.0 }, { "band3Q", 1.5 },
                                               { "band4Gain", 3.0 }, { "band4Freq", 3000.0 } } },
            { "hachiEq", "Bright Acoustic", { { "band1On", "On" }, { "band1Freq", 90.0 }, { "band3Gain", -3.0 }, { "band3Freq", 300.0 }, { "band5Gain", 3.0 }, { "band5Freq", 8000.0 } } },
            { "hachiEq", "Bass Clarity", { { "band2Gain", 2.0 }, { "band2Freq", 80.0 }, { "band3Gain", -3.0 }, { "band3Freq", 250.0 }, { "band4Gain", 3.0 }, { "band4Freq", 1500.0 } } },
            { "hachiEq", "Low Cut Only", { { "band1On", "On" }, { "band1Freq", 100.0 } } },
            // Mastering, for Main. Dynamic bands (a Bell with Max Cut) only cut when their range
            // gets loud, so the mix keeps its body and sparkle until a note or a hit pokes out.
            { "hachiEq", "Master: Gentle Polish", { { "band1On", "On" }, { "band1Freq", 25.0 },
                                                    { "band2Gain", 1.0 }, { "band2Freq", 80.0 },
                                                    { "band3Freq", 300.0 }, { "band3Q", 1.0 }, { "band3MaxCut", 3.0 }, { "band3Threshold", -20.0 },
                                                    { "band4Freq", 3200.0 }, { "band4Q", 1.5 }, { "band4MaxCut", 3.0 }, { "band4Threshold", -26.0 },
                                                    { "band5Gain", 1.5 }, { "band5Freq", 12000.0 } } },
            { "hachiEq", "Master: Tame Harshness", { { "band1On", "On" }, { "band1Freq", 25.0 },
                                                     { "band2On", "Off" },
                                                     { "band3Freq", 1800.0 }, { "band3Q", 1.5 }, { "band3MaxCut", 3.0 }, { "band3Threshold", -26.0 },
                                                     { "band4Freq", 3500.0 }, { "band4Q", 2.0 }, { "band4MaxCut", 5.0 }, { "band4Threshold", -30.0 },
                                                     { "band5On", "Off" } } },
            { "hachiEq", "Master: Control Low End", { { "band1On", "On" }, { "band1Freq", 25.0 },
                                                      { "band2Type", "Bell" }, { "band2Freq", 60.0 }, { "band2Q", 1.2 }, { "band2Gain", 1.0 },
                                                      { "band2MaxCut", 4.0 }, { "band2Threshold", -14.0 },
                                                      { "band3Freq", 180.0 }, { "band3Q", 1.4 }, { "band3MaxCut", 4.0 }, { "band3Threshold", -18.0 },
                                                      { "band4On", "Off" }, { "band5On", "Off" } } },
            { "hachiEq", "Master: De-Ess Mix", { { "band2On", "Off" }, { "band3On", "Off" },
                                                 { "band4Freq", 7000.0 }, { "band4Q", 2.5 }, { "band4MaxCut", 6.0 }, { "band4Threshold", -32.0 },
                                                 { "band5Gain", 1.0 }, { "band5Freq", 12000.0 } } },
            { "hachiEq", "Master: Loud & Bright", { { "band1On", "On" }, { "band1Freq", 28.0 },
                                                    { "band2Gain", 1.5 }, { "band2Freq", 70.0 },
                                                    { "band3Freq", 250.0 }, { "band3Q", 1.2 }, { "band3MaxCut", 3.0 }, { "band3Threshold", -20.0 },
                                                    { "band4Freq", 4000.0 }, { "band4Q", 1.5 }, { "band4Gain", 1.0 }, { "band4MaxCut", 4.0 }, { "band4Threshold", -24.0 },
                                                    { "band5Gain", 2.0 }, { "band5Freq", 10000.0 } } },
            { "hachiEq", "Master: Vocal Forward", { { "band1On", "On" }, { "band1Freq", 25.0 },
                                                    { "band2Gain", -1.0 }, { "band2Freq", 150.0 },
                                                    { "band3Freq", 2500.0 }, { "band3Q", 0.8 }, { "band3Gain", 1.5 },
                                                    { "band4Freq", 6500.0 }, { "band4Q", 2.0 }, { "band4MaxCut", 4.0 }, { "band4Threshold", -30.0 },
                                                    { "band5Gain", 1.0 }, { "band5Freq", 12000.0 } } },

            // De-Esser
            { "hachiDeEsser", "Gentle", { { "frequency", 6500.0 }, { "threshold", -28.0 }, { "range", 6.0 } } },
            { "hachiDeEsser", "Strong", { { "frequency", 6000.0 }, { "threshold", -36.0 }, { "range", 14.0 } } },
            { "hachiDeEsser", "Deep Voice", { { "frequency", 4500.0 }, { "threshold", -30.0 }, { "range", 8.0 } } },
            { "hachiDeEsser", "Bright Voice", { { "frequency", 8000.0 }, { "threshold", -30.0 }, { "range", 10.0 }, { "detect", "Band Pass" } } },

            // Analog Synth
            { "hachiAnalogSynth", "Juno Strings", { { "voiceMode", "Poly I" }, { "saw", 1.0 }, { "pulse", 0.0 }, { "sub", 0.15 }, { "cutoff", 0.62 }, { "resonance", 0.1 },
                                                         { "envAmount", 0.12 }, { "attack", 0.4 }, { "decay", 0.6 }, { "sustain", 0.85 }, { "release", 0.55 }, { "chorus", "I+II" } }, {}, false, "Strings" },
            { "hachiAnalogSynth", "Warm Pad", { { "voiceMode", "Poly II" }, { "saw", 1.0 }, { "pulse", 1.0 }, { "pwmSource", "LFO" }, { "pwm", 0.5 }, { "sub", 0.3 },
                                                     { "cutoff", 0.45 }, { "resonance", 0.15 }, { "envAmount", 0.2 }, { "attack", 0.55 }, { "decay", 0.7 }, { "sustain", 0.8 },
                                                     { "release", 0.7 }, { "lfoRate", 0.25 }, { "chorus", "II" } }, {}, false, "Pads" },
            { "hachiAnalogSynth", "Poly Brass", { { "voiceMode", "Poly I" }, { "saw", 1.0 }, { "sub", 0.2 }, { "cutoff", 0.35 }, { "resonance", 0.1 }, { "envAmount", 0.55 },
                                                       { "attack", 0.15 }, { "decay", 0.45 }, { "sustain", 0.65 }, { "release", 0.3 }, { "chorus", "I" } }, {}, false, "Brass" },
            { "hachiAnalogSynth", "Pluck", { { "voiceMode", "Poly I" }, { "saw", 1.0 }, { "pulse", 1.0 }, { "pwmSource", "Manual" }, { "pwm", 0.3 }, { "cutoff", 0.3 },
                                                  { "resonance", 0.25 }, { "envAmount", 0.6 }, { "attack", 0.0 }, { "decay", 0.35 }, { "sustain", 0.0 }, { "release", 0.3 },
                                                  { "chorus", "I" } }, {}, false, "Plucks" },
            { "hachiAnalogSynth", "Mono Bass", { { "voiceMode", "Mono" }, { "saw", 0.0 }, { "pulse", 1.0 }, { "pwmSource", "Manual" }, { "pwm", 0.0 }, { "sub", 0.8 },
                                                      { "range", "16'" }, { "cutoff", 0.25 }, { "resonance", 0.35 }, { "envAmount", 0.45 }, { "attack", 0.0 }, { "decay", 0.35 },
                                                      { "sustain", 0.3 }, { "release", 0.12 }, { "chorus", "Off" }, { "glide", 0.05 } }, {}, false, "Bass" },
            { "hachiAnalogSynth", "Acid Lead", { { "voiceMode", "Mono" }, { "saw", 1.0 }, { "sub", 0.0 }, { "cutoff", 0.28 }, { "resonance", 0.8 }, { "envAmount", 0.7 },
                                                      { "attack", 0.0 }, { "decay", 0.3 }, { "sustain", 0.1 }, { "release", 0.1 }, { "envModel", "Analog" }, { "chorus", "Off" },
                                                      { "glide", 0.15 } }, {}, false, "Leads" },
            { "hachiAnalogSynth", "Vibrato Lead", { { "voiceMode", "Mono" }, { "saw", 1.0 }, { "pulse", 1.0 }, { "pwmSource", "Manual" }, { "pwm", 0.5 }, { "cutoff", 0.55 },
                                                         { "resonance", 0.2 }, { "envAmount", 0.25 }, { "attack", 0.05 }, { "sustain", 0.8 }, { "release", 0.25 },
                                                         { "lfoRate", 0.5 }, { "lfoDelay", 0.4 }, { "lfoPitch", 0.2 }, { "chorus", "I" }, { "glide", 0.1 } }, {}, false, "Leads" },

            // Arpeggiator
            { "hachiArpeggiator", "Sixteenths Up", { { "mode", "Up" }, { "rate", "1/16" }, { "octaves", 1.0 }, { "gate", 0.5 } } },
            { "hachiArpeggiator", "Two Octave Climb", { { "mode", "Up" }, { "rate", "1/16" }, { "octaves", 2.0 }, { "gate", 0.6 } } },
            { "hachiArpeggiator", "Up and Down Eighths", { { "mode", "Up/Down" }, { "rate", "1/8" }, { "octaves", 2.0 }, { "gate", 0.7 } } },
            { "hachiArpeggiator", "Swung Groove", { { "mode", "Up" }, { "rate", "1/16" }, { "octaves", 1.0 }, { "gate", 0.4 }, { "swing", 0.3 } } },
            { "hachiArpeggiator", "Random Sparkle", { { "mode", "Random" }, { "rate", "1/16" }, { "octaves", 3.0 }, { "gate", 0.3 } } },
            { "hachiArpeggiator", "Chord Stabs", { { "mode", "Chord" }, { "rate", "1/8" }, { "gate", 0.25 }, { "latch", "On" } } },
            { "hachiArpeggiator", "Triplet Run", { { "mode", "Up & Down" }, { "rate", "1/8 T" }, { "octaves", 2.0 }, { "gate", 0.5 } } },

            // Sampler: these shape the sound you've loaded, and keep it
            { "hachiSampler", "Upright Piano", { { "soundBank", "Upright Piano" }, { "release", 0.6 } }, {}, true },
            { "hachiSampler", "FM Electric Piano", { { "soundBank", "FM Electric Piano" }, { "release", 0.4 } }, {}, true },
            { "hachiSampler", "Harpsichord", { { "soundBank", "Harpsichord" }, { "release", 0.3 }, { "velocity", 0.3 } }, {}, true },
            { "hachiSampler", "Strings", { { "soundBank", "Strings" }, { "attack", 0.08 }, { "release", 0.8 }, { "loop", "On" }, { "loopStart", 0.5 } }, {}, true },
            { "hachiSampler", "Finger Bass", { { "soundBank", "Finger Bass" }, { "release", 0.15 } }, {}, true },
            { "hachiSampler", "Pad (Slow and Looped)", { { "loop", "On" }, { "loopStart", 0.3 }, { "attack", 0.6 }, { "decay", 1.0 }, { "sustain", 1.0 }, { "release", 1.5 },
                                                              { "tone", -0.2 } }, {}, true },
            { "hachiSampler", "Pluck", { { "loop", "Off" }, { "attack", 0.001 }, { "decay", 0.4 }, { "sustain", 0.0 }, { "release", 0.2 } }, {}, true },
            { "hachiSampler", "One Shot", { { "loop", "Off" }, { "attack", 0.001 }, { "decay", 10.0 }, { "sustain", 1.0 }, { "release", 10.0 } }, {}, true },
            { "hachiSampler", "Soft Keys", { { "attack", 0.01 }, { "decay", 1.5 }, { "sustain", 0.5 }, { "release", 0.6 }, { "velocity", 0.9 }, { "tone", -0.3 } }, {}, true },

            // Drum Sampler: the factory kits
            { "hachiDrumSampler", "Acoustic Kit", {}, { { "factoryKit", "acoustic" } } },
            { "hachiDrumSampler", "Electronic Kit", {}, { { "factoryKit", "electronic" } } },
        };
        bank.reserve(bank.size() + std::size(synthPatches));
        for (const auto& patch : synthPatches)
            bank.push_back({ "hachiAnalogSynth", patch.name,
                { { "saw", patch.saw }, { "pulse", patch.pulse }, { "sub", patch.sub },
                  { "cutoff", patch.cutoff }, { "resonance", patch.resonance }, { "envAmount", patch.envelope },
                  { "attack", patch.attack }, { "decay", patch.decay }, { "sustain", patch.sustain },
                  { "release", patch.release }, { "voiceMode", patch.voice }, { "range", patch.octave },
                  { "chorus", patch.chorus }, { "pwmSource", patch.filterLfo > 0.1 ? 0 : 1 },
                  { "pwm", patch.pwm }, { "lfoAmount", patch.filterLfo }, { "glide", patch.glide },
                  { "noise", patch.noise }, { "volume", patch.voice == 0 ? -16.0 : -10.0 } },
                {}, false, patch.category });
        return bank;
        }();
        return all;
    }

    const EffectPlugin::Control* findControl(EffectPlugin& effect, const juce::String& id)
    {
        for (auto& c : effect.getControls())
            if (c.param->paramID == id)
                return &c;
        return nullptr;
    }
}

std::vector<juce::ValueTree> Presets::factoryPresets(EffectPlugin& effect)
{
    std::vector<juce::ValueTree> out;
    auto make = [&](const char* name)
    {
        juce::ValueTree tree("PRESET");
        tree.setProperty("type", effect.getPluginType(), nullptr);
        tree.setProperty("name", name, nullptr);
        tree.setProperty("factory", true, nullptr);
        tree.setProperty("version", 1, nullptr);
        return tree;
    };

    auto defaults = make("Default");   // resets the controls, keeps your sounds and kit
    defaults.setProperty("keepSounds", true, nullptr);
    out.push_back(defaults);
    const auto type = effect.getPluginType();
    for (auto& d : definitions())
    {
        if (type != d.type)
            continue;
        auto tree = make(d.name);
        if (d.category != nullptr)
            tree.setProperty("category", d.category, nullptr);
        if (d.keepSounds)
            tree.setProperty("keepSounds", true, nullptr);
        for (auto& [id, value] : d.values)
        {
            const auto* c = findControl(effect, id);
            if (c == nullptr)
            {
                jassertfalse;   // a control that doesn't exist (the tests catch this)
                continue;
            }
            float v = 0;
            if (value.isString())
            {
                const int index = c->choices.indexOf(value.toString());
                jassert(index >= 0);   // a state name that doesn't exist (the tests catch this)
                if (index < 0)
                    continue;
                v = (float) index;
            }
            else
            {
                v = (float) (double) value;
            }
            juce::ValueTree entry("VALUE");
            entry.setProperty("id", juce::String(id), nullptr);
            entry.setProperty("value", v, nullptr);
            tree.appendChild(entry, nullptr);
        }
        for (auto& [id, value] : d.properties)
        {
            juce::ValueTree entry("PROPERTY");
            entry.setProperty("id", juce::String(id), nullptr);
            entry.setProperty("value", juce::String(value), nullptr);
            tree.appendChild(entry, nullptr);
        }
        out.push_back(tree);
    }
    return out;
}

juce::StringArray Presets::factoryPresetProblems(EffectPlugin& effect)
{
    juce::StringArray problems;
    const auto type = effect.getPluginType();
    for (auto& d : definitions())
    {
        if (type != d.type)
            continue;
        for (auto& [id, value] : d.values)
        {
            const auto* c = findControl(effect, id);
            if (c == nullptr)
                problems.add(juce::String(d.name) + ": no control " + id);
            else if (value.isString() && !c->choices.contains(value.toString()))
                problems.add(juce::String(d.name) + ": " + id + " has no state " + value.toString());
            else if (const auto range = c->param->getValueRange(); !value.isString()
                     && ((float) (double) value < range.getStart() - 1.0e-6f || (float) (double) value > range.getEnd() + 1.0e-6f))
                problems.add(juce::String(d.name) + ": " + id + " = " + value.toString() + " is out of range");
        }
    }
    return problems;
}
