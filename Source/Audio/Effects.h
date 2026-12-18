#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <atomic>
#include <functional>
#include <memory>
#include <vector>

namespace te = tracktion;

/**
    Hachi Studio's own effects: Noise Gate, Delay, Auto Pan, Filter and Pitch Shifter.

    They're Tracktion plugins, so they go in the same insert slots as VST3/AU effects and
    get the same things for free: every control can be automated and MIDI-assigned, and
    their settings are saved with the project and undone like any other edit.

    Each effect lists its controls (getControls()); the UI builds the effect's window from
    that list. Effects that follow the tempo (Delay, Auto Pan and the Filter's LFO) are
    told the song tempo by the AudioEngine, and lock to the playhead while playing.
*/
class EffectPlugin : public te::Plugin
{
public:
    explicit EffectPlugin(te::PluginCreationInfo);
    ~EffectPlugin() override;
    /** Tracktion deletes the parameters here (from each effect's notifyListenersOfDeletion,
        before ~EffectPlugin runs), so the controls let go of them first. */
    void selectableAboutToBeDeleted() override;

    /** One control in the effect's window. */
    struct Control
    {
        enum class Kind { Knob, Choice, Toggle };
        te::AutomatableParameter* param = nullptr;
        Kind kind = Kind::Knob;
        juce::StringArray choices;   // Choice: the names of its values 0, 1, 2...
        juce::String row;            // controls are laid out in rows, in the order added
        juce::String label;          // its name in the window, if shorter than the parameter's
        std::unique_ptr<juce::CachedValue<float>> value;
        int cells = 1;
    };
    const std::vector<Control>& getControls() const { return controls; }

    /** False when a control does nothing in the current settings (e.g. Time while synced). */
    virtual bool isControlActive(const te::AutomatableParameter&) const { return true; }

    /** A live reading for the effect's window: the gate's gain, the pan position... */
    struct Display
    {
        juce::String name; float value = 0; bool bipolar = false;
        juce::String low = "L", high = "R";   // under the ends of a bipolar bar
    };
    virtual Display getDisplay() const { return {}; }

    /** The song tempo. The AudioEngine keeps it up to date; any thread may read it. */
    void setTempo(double bpm) { tempoBpm.store(juce::jlimit(20.0, 999.0, bpm), std::memory_order_relaxed); }
    double getTempo() const { return tempoBpm.load(std::memory_order_relaxed); }

    /** Note lengths for tempo sync, longest first. */
    static const juce::StringArray& divisionNames();
    static double divisionBeats(int index);   // in quarter notes

    /** The UI sets this to give the effects their windows. Tests leave it empty. */
    static inline std::function<std::unique_ptr<te::Plugin::EditorComponent>(EffectPlugin&)> editorFactory;
    std::unique_ptr<EditorComponent> createEditor() override { return editorFactory ? editorFactory(*this) : nullptr; }

    bool canBeDisabled() override { return true; }
    bool takesAudioInput() override { return getKind() == Kind::Effect; }
    bool takesMidiInput() override { return getKind() != Kind::Effect; }
    bool isSynth() override { return getKind() == Kind::Instrument; }
    bool producesAudioWhenNoAudioInput() override { return isSynth() || te::Plugin::producesAudioWhenNoAudioInput(); }
    void restorePluginStateFromValueTree(const juce::ValueTree&) override;

    /** MIDI panic (te::midiPanic): the next block that has MIDI is marked all-notes-off,
        which the instruments and the arpeggiator already handle. Any thread. */
    void midiPanic() override { panicPending.store(true, std::memory_order_relaxed); }

    /** Effects process audio; instruments play MIDI; MIDI effects change the notes on their
        way to the instrument, so they go first in a MIDI track's chain. */
    enum class Kind { Effect, Instrument, MidiEffect };
    virtual Kind getKind() const { return Kind::Effect; }

    /** A menu in the effect's window that isn't a parameter (e.g. the sidechain source).
        Message thread only. */
    struct Selector
    {
        juce::String name, row;
        std::function<juce::StringArray()> options;
        std::function<int()> get;              // -1 for none of them
        std::function<void(int)> set;
    };
    virtual std::vector<Selector> getSelectors() { return {}; }

    /** A file the effect loads (an impulse response, a sample). Message thread only. */
    struct FileSlot
    {
        juce::String name, row, wildcard;
        std::function<juce::File()> get;
        std::function<bool(const juce::File&, juce::String& error)> set;   // an empty file clears it
    };
    virtual std::vector<FileSlot> getFileSlots() { return {}; }

    /** Properties in the effect's state that name audio files, so that Save As can copy them
        into the project like recordings. Resolve them with te::SourceFileReference. */
    struct FileReference { juce::ValueTree state; juce::Identifier property; };
    virtual void getFileReferences(std::vector<FileReference>&) {}
    /** Every file reference of Hachi Studio's effects in an Edit. */
    static std::vector<FileReference> findFileReferences(te::Edit&);

    /** The on-disk preset folder can retain its original name after an effect is renamed. */
    virtual juce::String getPresetFolderName() const { return getName(); }

    // Presets (see Presets.h). A preset keeps every control, the properties named by
    // getPresetProperties(), and copies of the files named by getFileReferences().

    /** The settings as a preset tree. Copies of the effect's files go into soundsFolder
        (made only if there are any), and the tree names them relative to it. */
    juce::ValueTree createPreset(const juce::String& name, const juce::File& soundsFolder);
    /** Applies a preset as one undo step, and remembers its name. Controls it doesn't
        mention go to their defaults. Its files are found in soundsFolder and copied into the
        project. False, with an error, for another effect's preset; a missing file is
        reported in error but the rest is still applied. */
    bool applyPreset(const juce::ValueTree& preset, const juce::File& soundsFolder, juce::String& error);
    /** True if the settings are still the preset's. */
    bool matchesPreset(const juce::ValueTree& preset, const juce::File& soundsFolder);
    /** The last preset applied or saved, kept with the effect. */
    juce::String getPresetName() const { return state[presetNameProperty].toString(); }
    bool isFactoryPreset() const { return state[presetFactoryProperty]; }
    void setPresetName(const juce::String& name, bool factory);   // not an undo step
    /** State properties, besides controls and files, that a preset keeps (the factory kit). */
    virtual std::vector<juce::Identifier> getPresetProperties() const { return {}; }

    /** The built-in effects, for the insert and instrument menus. */
    struct Type { juce::String name, xmlType, description; Kind kind = Kind::Effect; };
    static std::vector<Type> getTypes();
    static std::optional<Type> findType(const juce::String& xmlType);
    /** Registers the effects with Tracktion. Call once, before any Edit is loaded. */
    static void registerTypes(te::PluginManager&);

    bool pedalOn() const { return !pedalSwitch || pedalSwitch->getCurrentValue() >= .5f; }

protected:
    te::AutomatableParameter* addKnob(const juce::String& id, const juce::String& name, juce::NormalisableRange<float>,
                                      float defaultValue, std::function<juce::String(float)> text, const juce::String& row);
    te::AutomatableParameter* addChoice(const juce::String& id, const juce::String& name, const juce::StringArray& choices,
                                        int defaultIndex, const juce::String& row, int cells = 1);
    te::AutomatableParameter* addToggle(const juce::String& id, const juce::String& name, bool defaultOn, const juce::String& row);

    /** A shorter name for a control in its window (the parameter keeps its full name, for
        automation lists): "Tune" under "Pad 3" rather than "3 Tune". */
    void setLabel(const te::AutomatableParameter* p, const juce::String& label)
    {
        for (auto& c : controls)
            if (c.param == p)
                c.label = label;
    }

    static int choiceOf(const te::AutomatableParameter& p) { return juce::roundToInt(p.getCurrentValue()); }
    static bool isOn(const te::AutomatableParameter& p) { return p.getCurrentValue() >= 0.5f; }

    /** "+3.0 st", "-12 ct": a value with its sign. */
    static juce::String signedText(float v, int decimals, const char* unit);

    /** A file named by a property of the state, resolved like clips' audio files. */
    juce::File getFileProperty(const juce::Identifier&) const;
    void setFileProperty(const juce::Identifier&, const juce::File&);
    /** Copies a file from outside the project into its Audio folder, so the project keeps
        working if the original moves. Returns the copy (or the file, if already inside). */
    juce::File adoptFile(const juce::File&) const;

    /** A file property named by getFileReferences() changed from outside the effect's own
        loader (undo, a preset): load it. Not called while ignoreFileChanges is set. */
    virtual void fileReferenceChanged(const juce::Identifier&) {}
    bool ignoreFileChanges = false;   // set while a loader sets the property and loads the file itself
    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override;

    /** Position in quarter notes at the start of this block, if the transport is playing. */
    std::optional<double> getBeatPosition(const te::PluginRenderContext&) const;

    /** Audio thread, first thing in applyToBuffer: passes on a panic asked for since the last block. */
    bool applyPanic(const te::PluginRenderContext& fc)
    {
        if (fc.bufferForMidiMessages == nullptr || !panicPending.exchange(false, std::memory_order_relaxed))
            return false;
        fc.bufferForMidiMessages->isAllNotesOff = true;
        return true;
    }

    /** Mix 0..1 to dry and wet gains: both are at full level in the middle. */
    static std::pair<float, float> mixGains(float mix) { return { juce::jmin(1.0f, 2.0f * (1.0f - mix)), juce::jmin(1.0f, 2.0f * mix) }; }

    /** For effects that pass the signal through untouched at zero mix: true while the mix is
        there, so the block can be skipped. Pedalboard presets turn pedals off this way under
        preset automation. Coming back, the effect resets so nothing stale plays from its buffers. */
    bool restingAtZeroMix(float wet)
    {
        if (wet > 0.0f)
        {
            if (resting)
            {
                resting = false;
                reset();
            }
            return false;
        }
        resting = true;
        return true;
    }

private:
    bool resting = false;
    static inline const juce::Identifier presetNameProperty { "presetName" }, presetFactoryProperty { "presetFactory" };
    te::AutomatableParameter* pedalSwitch = nullptr;
    std::vector<Control> controls;
    bool controlsDetached = false;
    std::atomic<double> tempoBpm { 120.0 };
    std::atomic<bool> panicPending { false };
};

//==============================================================================
/** A sine/triangle/square/saw/random LFO that can lock to the song position. */
class EffectLfo
{
public:
    enum Wave { Sine, Triangle, Square, SawUp, SawDown, Random };
    static juce::StringArray waveNames() { return { "Sine", "Triangle", "Square", "Saw Up", "Saw Down", "Random" }; }

    /** Sets the phase for this block: locked to the song position when given (and synced),
        otherwise it carries on from where it was. Returns the phase increment per sample. */
    double startBlock(double sampleRate, bool synced, double hz, double bpm, double divisionBeats,
                      std::optional<double> beatPosition);
    /** The LFO's value, -1..1, at the current phase plus offset (0..1); then moves on one sample. */
    float next(double increment, Wave, double offset = 0.0);
    /** The value at the current phase plus offset (0..1), without moving on. */
    float valueAt(double offset, Wave) const;
    void advance(double amount);
    void reset() { phase = 0.0; held = 0.0f; nextHeld = 0.0f; }

private:
    double phase = 0.0;
    float held = 0.0f, nextHeld = 0.0f;
    juce::Random random;
};

/** A state-variable filter (Simper's): low, high, band and notch from one structure, and
    smooth when its cutoff moves every few samples. */
struct EffectSvf
{
    enum Mode { LowPass, HighPass, BandPass, Notch };
    void set(double sampleRate, double hz, double q);
    float process(float x, Mode);
    void reset() { ic1 = ic2 = 0.0f; }

    float a1 = 1, a2 = 0, a3 = 0, k = 1.4142f;
    float ic1 = 0, ic2 = 0;
};

/** Two main inputs plus a stereo detector fed by a track or bus. */
class KeyedEffect : public EffectPlugin
{
public:
    explicit KeyedEffect(te::PluginCreationInfo info) : EffectPlugin(info) {}

    void getChannelNames(juce::StringArray* ins, juce::StringArray* outs) override;
    std::vector<Selector> getSelectors() override;
    std::vector<te::AudioTrack*> getKeySources();
    te::AudioTrack* getKeySource();
    void setKeySource(te::AudioTrack*); // nullptr selects the main input

    /** Call inside the routing change's undo transaction. */
    static void removeLoopingKeys(te::Edit&);

protected:
    bool hasExternalKey(int channels) const { return channels >= 4 && getSidechainSourceID().isValid(); }

private:
    static bool feeds(te::Track& from, te::Track& to);
};

//==============================================================================
class BusCrossover final : public EffectPlugin
{
public:
    explicit BusCrossover(te::PluginCreationInfo);
    ~BusCrossover() override { notifyListenersOfDeletion(); }

    static constexpr auto xmlTypeName = "hachiBusCrossover";
    static const char* getPluginName() { return "Bus Crossover"; }
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getName(); }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }
    int getNumOutputChannelsGivenInputs(int channels) override { return channels; }
    te::AutomatableParameter* getAuxSendCrossover() const override { return cutoff; }
    void observeCrossoverOutput(int, choc::buffer::ChannelArrayView<float>) override;
    std::array<float, 2> takePeaks(int output);
    std::atomic<bool> meterActive { false };

    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override {}
    void applyToBuffer(const te::PluginRenderContext&) override {}

private:
    te::AutomatableParameter* cutoff;
    std::array<std::array<std::atomic<float>, 2>, 3> peaks {};
};

class GateEffect : public KeyedEffect
{
public:
    explicit GateEffect(te::PluginCreationInfo);
    ~GateEffect() override;

    static const char* getPluginName() { return "Noise Gate"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override
    {
        return getSidechainSourceID().isValid() ? BusLayout::singleStereoInOut() : BusLayout::singlePassThrough();
    }
    int getNumOutputChannelsGivenInputs(int numInputs) override
    {
        return getSidechainSourceID().isValid() ? juce::jmin(2, numInputs) : numInputs;
    }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    Display getDisplay() const override { return { "Gate", gainNow.load(std::memory_order_relaxed) }; }

    te::AutomatableParameter *threshold, *range, *attack, *hold, *release, *hysteresis, *keyFilter;

private:
    EffectSvf key[2];
    float envelope = 0, gain = 1;
    bool open = false;
    int holdLeft = 0;
    std::atomic<float> gainNow { 1.0f };
};

//==============================================================================
class DelayEffect : public EffectPlugin
{
public:
    explicit DelayEffect(te::PluginCreationInfo);
    ~DelayEffect() override;

    static const char* getPluginName() { return "Delay"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getTailLength() const override;

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;

    /** The delay time the settings ask for now, in seconds. */
    double getDelaySeconds() const;
    static constexpr double kMaxSeconds = 4.0;

    te::AutomatableParameter *sync, *time, *division, *feedback, *pingPong, *lowCut, *highCut, *mix;
    te::AutomatableParameter *pitchUnit, *pitchSemitones, *pitchCents, *pitchMix;
    te::AutomatableParameter *scaleSnap, *pitchKey, *pitchScale;

private:
    float getPitchShift() const;

    struct ShiftedRepeats;
    std::unique_ptr<ShiftedRepeats> shifted;
    juce::AudioBuffer<float> buffer;
    int writePos = 0;
    double smoothedDelay = -1;   // in samples
    EffectSvf lowCutFilter[2], highCutFilter[2];
};

//==============================================================================
class AutoPanEffect : public EffectPlugin
{
public:
    explicit AutoPanEffect(te::PluginCreationInfo);
    ~AutoPanEffect() override;

    static const char* getPluginName() { return "Auto Pan"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;
    Display getDisplay() const override { return { "Pan", panNow.load(std::memory_order_relaxed), true }; }

    te::AutomatableParameter *sync, *rate, *division, *depth, *wave, *phase;

private:
    EffectLfo lfo;
    float smoothedPan = 0;
    std::atomic<float> panNow { 0.0f };
};

//==============================================================================
class EnvelopeFilter final : public EffectPlugin
{
public:
    explicit EnvelopeFilter(te::PluginCreationInfo);
    ~EnvelopeFilter() override { notifyListenersOfDeletion(); }
    static const char* getPluginName() { return "Envelope Filter"; }
    static constexpr auto xmlTypeName = "hachiEnvelopeFilter";
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int channels) override { return juce::jmin(2, channels); }
    void initialise(const te::PluginInitialisationInfo&) override { reset(); }
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    Display getDisplay() const override { return { "Envelope", meter.load() }; }
    te::AutomatableParameter *mode, *cutoff, *resonance, *mix, *sensitivity, *attack, *release, *sweep;

private:
    EffectSvf filters[2];
    float envelope = 0;
    std::atomic<float> meter { 0 };
};

class FilterEffect : public EffectPlugin
{
public:
    explicit FilterEffect(te::PluginCreationInfo);
    ~FilterEffect() override;

    static const char* getPluginName() { return "Filter"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;
    Display getDisplay() const override;

    static constexpr float kMinHz = 20.0f, kMaxHz = 20000.0f;

    te::AutomatableParameter *mode, *slope, *cutoff, *resonance, *drive, *mix;
    te::AutomatableParameter *lfoDepth, *lfoSync, *lfoRate, *lfoDivision, *lfoWave, *lfoSpread;

private:
    EffectSvf stages[2][2];   // [channel][stage]
    EffectLfo lfo;
    double smoothedLogHz = -1;
    std::atomic<float> cutoffNow { 1000.0f };
};

//==============================================================================
class PitchEffect : public EffectPlugin
{
public:
    explicit PitchEffect(te::PluginCreationInfo);
    ~PitchEffect() override;

    static const char* getPluginName() { return "Pitch Shifter"; }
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

    te::AutomatableParameter *pitch, *fine, *formant, *keepFormants, *mix;

private:
    struct Stretcher;
    std::unique_ptr<Stretcher> stretcher;
    int latencySamples = 0;
};
