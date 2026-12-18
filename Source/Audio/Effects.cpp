#include "Pedalboard.h"
#include "Effects.h"
#include "PitchCorrect.h"
#include <numeric>

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wshadow", "-Wshadow-field-in-constructor", "-Wsign-conversion", "-Wconversion",
                                    "-Wfloat-conversion", "-Wimplicit-float-conversion", "-Wshorten-64-to-32",
                                    "-Wunused-parameter", "-Wfloat-equal", "-Wextra-semi", "-Wzero-as-null-pointer-constant",
                                    "-Wimplicit-int-conversion", "-Wcast-align", "-Wunused-variable", "-Wdeprecated")
#include "../../tracktion_engine/modules/tracktion_engine/3rd_party/signalsmith-stretch/signalsmith-stretch.h"
JUCE_END_IGNORE_WARNINGS_GCC_LIKE

namespace
{
    juce::String percentText(float v) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }

    juce::String hzText(float v)
    {
        return v >= 1000.0f ? juce::String(v / 1000.0f, v >= 10000.0f ? 1 : 2) + " kHz"
                            : juce::String(juce::roundToInt(v)) + " Hz";
    }

    juce::String msText(float v)
    {
        if (v >= 1000.0f) return juce::String(v / 1000.0f, 2) + " s";
        return juce::String(v, v < 10.0f ? 1 : 0) + " ms";
    }

    juce::String dbText(float v) { return juce::String(v, 1) + " dB"; }


    juce::NormalisableRange<float> skewed(float lo, float hi, float centre, float interval = 0.0f)
    {
        juce::NormalisableRange<float> r(lo, hi, interval);
        r.setSkewForCentre(centre);
        return r;
    }

    float coefficient(double ms, double sampleRate)
    {
        return (float) std::exp(-1.0 / juce::jmax(1.0, ms * 0.001 * sampleRate));
    }

    double frac(double x) { return x - std::floor(x); }

    int indexOfDivision(const char* name) { return juce::jmax(0, EffectPlugin::divisionNames().indexOf(name)); }

    // Channel pointers for a block: a mono buffer feeds both sides of a stereo effect.
    struct Channels
    {
        float* l = nullptr;
        float* r = nullptr;
        bool stereo = false;
        explicit Channels(const te::PluginRenderContext& fc)
        {
            auto& b = *fc.destBuffer;
            l = b.getWritePointer(0, fc.bufferStartSample);
            stereo = b.getNumChannels() > 1;
            r = stereo ? b.getWritePointer(1, fc.bufferStartSample) : l;
        }
    };
}

//==============================================================================
EffectPlugin::EffectPlugin(te::PluginCreationInfo info) : te::Plugin(info)
{
    if (state.hasProperty("hachiPedalSlot"))
        pedalSwitch = addToggle("pedalOn", "On / Off", true, "Pedalboard");
    if (auto* tempo = edit.tempoSequence.getTempo(0))
        setTempo(tempo->getBpm());
}

EffectPlugin::~EffectPlugin()
{
    if (!controlsDetached)   // an effect that never called notifyListenersOfDeletion
        for (auto& c : controls)
            c.param->detachFromCurrentValue();
}

void EffectPlugin::selectableAboutToBeDeleted()
{
    // The parameters are deleted below: touching them after that (as ~EffectPlugin used to)
    // read freed memory, and now and then crashed Hachi Studio while closing a song.
    if (!controlsDetached)
        for (auto& c : controls)
            c.param->detachFromCurrentValue();
    controlsDetached = true;
    te::Plugin::selectableAboutToBeDeleted();
}

te::AutomatableParameter* EffectPlugin::addKnob(const juce::String& id, const juce::String& name,
                                                juce::NormalisableRange<float> range, float defaultValue,
                                                std::function<juce::String(float)> text, const juce::String& row)
{
    Control c;
    c.value = std::make_unique<juce::CachedValue<float>>();
    c.value->referTo(state, juce::Identifier(id), getUndoManager(), defaultValue);
    c.param = addParam(id, name, range, std::move(text), [](const juce::String& s) { return s.getFloatValue(); });
    c.param->attachToCurrentValue(*c.value);
    c.row = row;
    controls.push_back(std::move(c));
    return controls.back().param;
}

te::AutomatableParameter* EffectPlugin::addChoice(const juce::String& id, const juce::String& name,
                                                  const juce::StringArray& choices, int defaultIndex, const juce::String& row, int cells)
{
    auto* p = addKnob(id, name, { 0.0f, (float) (choices.size() - 1), 1.0f }, (float) defaultIndex,
                      [choices](float v) { return choices[juce::jlimit(0, choices.size() - 1, juce::roundToInt(v))]; }, row);
    p->stringToValueFunction = [choices](const juce::String& s) { return (float) juce::jmax(0, choices.indexOf(s)); };
    controls.back().kind = Control::Kind::Choice;
    controls.back().choices = choices;
    controls.back().cells = cells;
    return p;
}

te::AutomatableParameter* EffectPlugin::addToggle(const juce::String& id, const juce::String& name, bool defaultOn,
                                                  const juce::String& row)
{
    auto* p = addChoice(id, name, { "Off", "On" }, defaultOn ? 1 : 0, row);
    controls.back().kind = Control::Kind::Toggle;
    return p;
}

void EffectPlugin::restorePluginStateFromValueTree(const juce::ValueTree& v)
{
    for (auto& c : controls)
    {
        if (auto* p = v.getPropertyPointer(c.value->getPropertyID()))
            *c.value = (float) *p;
        else
            c.value->resetToDefault();
    }
    for (auto* p : getAutomatableParameters())
        p->updateFromAttachedValue();
}

void EffectPlugin::valueTreePropertyChanged(juce::ValueTree& tree, const juce::Identifier& property)
{
    te::Plugin::valueTreePropertyChanged(tree, property);
    if (tree != state || ignoreFileChanges)
        return;
    std::vector<FileReference> refs;
    getFileReferences(refs);
    for (auto& ref : refs)
        if (ref.state == state && ref.property == property)
            fileReferenceChanged(property);
}

juce::String EffectPlugin::signedText(float v, int decimals, const char* unit)
{
    return (v > 0.0f ? "+" : "") + juce::String(v, decimals) + unit;
}

juce::File EffectPlugin::getFileProperty(const juce::Identifier& id) const
{
    const auto path = state[id].toString();
    return path.isEmpty() ? juce::File() : te::SourceFileReference::findFileFromString(edit, path);
}

void EffectPlugin::setFileProperty(const juce::Identifier& id, const juce::File& file)
{
    // An unsaved edit has no on-disk path for Tracktion to resolve relative references against.
    const bool useRelative = edit.editFileRetriever && edit.editFileRetriever().existsAsFile();
    state.setProperty(id, file == juce::File() ? juce::String() : te::SourceFileReference::findPathFromFile(edit, file, useRelative),
                      getUndoManager());
}

juce::File EffectPlugin::adoptFile(const juce::File& file) const
{
    const auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : juce::File();
    if (editFile == juce::File() || !file.existsAsFile())
        return file;
    const auto folder = editFile.getParentDirectory();
    if (file.isAChildOf(folder))
        return file;
    auto audio = folder.getChildFile("Audio");
    audio.createDirectory();
    const auto copy = audio.getNonexistentChildFile(file.getFileNameWithoutExtension(), file.getFileExtension(), false);
    return file.copyFileTo(copy) ? copy : file;
}

std::optional<double> EffectPlugin::getBeatPosition(const te::PluginRenderContext& fc) const
{
    if (!fc.isPlaying)
        return {};
    return fc.editTime.getStart().inSeconds() * getTempo() / 60.0;
}

const juce::StringArray& EffectPlugin::divisionNames()
{
    static const juce::StringArray names { "4/1", "2/1", "1/1", "1/2 D", "1/2", "1/2 T", "1/4 D", "1/4", "1/4 T",
                                           "1/8 D", "1/8", "1/8 T", "1/16 D", "1/16", "1/16 T", "1/32" };
    return names;
}

double EffectPlugin::divisionBeats(int index)
{
    static constexpr double beats[] { 16.0, 8.0, 4.0, 3.0, 2.0, 4.0 / 3.0, 1.5, 1.0, 2.0 / 3.0,
                                      0.75, 0.5, 1.0 / 3.0, 0.375, 0.25, 1.0 / 6.0, 0.125 };
    return beats[juce::jlimit(0, (int) std::size(beats) - 1, index)];
}

//==============================================================================
double EffectLfo::startBlock(double sampleRate, bool synced, double hz, double bpm, double divisionBeats,
                             std::optional<double> beatPosition)
{
    if (!synced)
        return hz / sampleRate;

    if (beatPosition.has_value())
    {
        const double locked = frac(*beatPosition / divisionBeats);
        if (locked < phase - 0.5)
            nextHeld = random.nextFloat() * 2.0f - 1.0f, held = nextHeld;
        phase = locked;
    }
    return bpm / 60.0 / sampleRate / divisionBeats;
}

float EffectLfo::valueAt(double offset, Wave wave) const
{
    const double p = frac(phase + offset);
    switch (wave)
    {
        case Sine:     return (float) std::sin(juce::MathConstants<double>::twoPi * p);
        case Triangle: return (float) (p < 0.25 ? 4.0 * p : p < 0.75 ? 2.0 - 4.0 * p : 4.0 * p - 4.0);
        case Square:   return p < 0.5 ? 1.0f : -1.0f;
        case SawUp:    return (float) (2.0 * p - 1.0);
        case SawDown:  return (float) (1.0 - 2.0 * p);
        case Random:   return held;
    }
    return 0.0f;
}

void EffectLfo::advance(double amount)
{
    phase += amount;
    if (phase >= 1.0)
    {
        phase = frac(phase);
        held = random.nextFloat() * 2.0f - 1.0f;
    }
}

float EffectLfo::next(double increment, Wave wave, double offset)
{
    const float v = valueAt(offset, wave);
    advance(increment);
    return v;
}

//==============================================================================
void EffectSvf::set(double sampleRate, double hz, double q)
{
    const double g = std::tan(juce::MathConstants<double>::pi * juce::jlimit(5.0, sampleRate * 0.49, hz) / sampleRate);
    k = (float) (1.0 / q);
    a1 = (float) (1.0 / (1.0 + g * (g + k)));
    a2 = (float) (g * a1);
    a3 = (float) (g * a2);
}

float EffectSvf::process(float x, Mode mode)
{
    const float v3 = x - ic2;
    const float v1 = a1 * ic1 + a2 * v3;
    const float v2 = ic2 + a2 * ic1 + a3 * v3;
    ic1 = 2.0f * v1 - ic1;
    ic2 = 2.0f * v2 - ic2;
    switch (mode)
    {
        case LowPass:  return v2;
        case HighPass: return x - k * v1 - v2;
        case BandPass: return k * v1;
        case Notch:    return x - k * v1;
    }
    return x;
}

//==============================================================================
// Noise Gate
BusCrossover::BusCrossover(te::PluginCreationInfo info) : EffectPlugin(info)
{
    cutoff = addKnob("cutoff", "Crossover", { 20.0f, 18000.0f, 1.0f, 0.25f }, 1000.0f,
                     [](float hz) { return juce::String(juce::roundToInt(hz)) + " Hz"; },
                     "Bus 1 High / Bus 2 Low");
}

void BusCrossover::observeCrossoverOutput(int output, choc::buffer::ChannelArrayView<float> audio)
{
    if (!meterActive.load(std::memory_order_relaxed) || audio.getNumFrames() == 0 || audio.getNumChannels() == 0)
        return;

    for (int ch = 0; ch < 2; ++ch)
    {
        const auto channel = (choc::buffer::ChannelCount) ch % audio.getNumChannels();
        const auto* samples = audio.getChannel(channel).data.data;
        const auto range = juce::FloatVectorOperations::findMinAndMax(samples, (int) audio.getNumFrames());
        const auto peak = juce::jmax(std::abs(range.getStart()), std::abs(range.getEnd()));
        auto& pending = peaks[(size_t) output][(size_t) ch];
        auto current = pending.load(std::memory_order_relaxed);
        while (peak > current && !pending.compare_exchange_weak(current, peak, std::memory_order_relaxed)) {}
    }
}

std::array<float, 2> BusCrossover::takePeaks(int output)
{
    auto& meter = peaks[(size_t) output];
    return { meter[0].exchange(0.f, std::memory_order_relaxed), meter[1].exchange(0.f, std::memory_order_relaxed) };
}

const char* GateEffect::xmlTypeName = "hachiGate";

GateEffect::GateEffect(te::PluginCreationInfo info) : KeyedEffect(info)
{
    threshold  = addKnob("threshold", "Threshold", { -80.0f, 0.0f, 0.5f }, -40.0f, dbText, "Detect");
    hysteresis = addKnob("hysteresis", "Hysteresis", { 0.0f, 12.0f, 0.5f }, 4.0f, dbText, "Detect");
    keyFilter  = addKnob("keyFilter", "Key Filter", skewed(20.0f, 2000.0f, 200.0f, 1.0f), 20.0f,
                         [](float v) { return v < 20.5f ? juce::String("Off") : hzText(v); }, "Detect");
    attack     = addKnob("attack", "Attack", skewed(0.1f, 50.0f, 5.0f), 0.5f, msText, "Shape");
    hold       = addKnob("hold", "Hold", skewed(0.0f, 500.0f, 60.0f, 1.0f), 30.0f, msText, "Shape");
    release    = addKnob("release", "Release", skewed(5.0f, 2000.0f, 200.0f, 1.0f), 120.0f, msText, "Shape");
    range      = addKnob("floor", "Floor", { -80.0f, 0.0f, 0.5f }, -80.0f,
                         [](float v) { return v <= -79.9f ? juce::String("-inf") : dbText(v); }, "Shape");
}

GateEffect::~GateEffect() { notifyListenersOfDeletion(); }

void GateEffect::initialise(const te::PluginInitialisationInfo&) { reset(); }

void GateEffect::reset()
{
    for (auto& f : key)
        f.reset();
    envelope = 0.0f;
    gain = 0.0f;   // starts closed, so playback doesn't begin with a burst of noise
    open = false;
    holdLeft = 0;
}

void GateEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (restingAtZeroMix(pedalOn() ? 1.f : 0.f)) return;
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0)
        return;
    juce::ScopedNoDenormals noDenormals;

    auto& b = *fc.destBuffer;
    const bool keyed = hasExternalKey(b.getNumChannels());
    const int detectorStart = keyed ? 2 : 0;
    const int detectorChannels = juce::jmin(2, b.getNumChannels());
    const int outputChannels = keyed ? 2 : b.getNumChannels();
    const float openLevel = juce::Decibels::decibelsToGain(threshold->getCurrentValue());
    const float closeLevel = juce::Decibels::decibelsToGain(threshold->getCurrentValue() - hysteresis->getCurrentValue());
    const float floorGain = range->getCurrentValue() <= -79.9f ? 0.0f : juce::Decibels::decibelsToGain(range->getCurrentValue());
    const bool filtered = keyFilter->getCurrentValue() > 20.5f;
    for (auto& f : key)
        f.set(sampleRate, keyFilter->getCurrentValue(), 0.707);

    const float envelopeFall = coefficient(10.0, sampleRate);
    const float attackCoef = coefficient(attack->getCurrentValue(), sampleRate);
    const float releaseCoef = coefficient(release->getCurrentValue() * 0.5, sampleRate);
    const int holdSamples = (int) (hold->getCurrentValue() * 0.001 * sampleRate);

    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        float level = 0.0f;
        for (int ch = 0; ch < detectorChannels; ++ch)
        {
            float x = b.getSample(detectorStart + ch, fc.bufferStartSample + i);
            if (filtered)
                x = key[ch].process(x, EffectSvf::HighPass);
            level = juce::jmax(level, std::abs(x));
        }
        envelope = level > envelope ? level : level + (envelope - level) * envelopeFall;

        if (envelope >= openLevel)
        {
            open = true;
            holdLeft = holdSamples;
        }
        else if (open)
        {
            if (envelope >= closeLevel)
                holdLeft = holdSamples;
            else if (holdLeft > 0)
                --holdLeft;
            else
                open = false;
        }

        const float target = open ? 1.0f : floorGain;
        gain = target + (gain - target) * (target > gain ? attackCoef : releaseCoef);
        for (int ch = 0; ch < outputChannels; ++ch)
            b.getWritePointer(ch, fc.bufferStartSample)[i] *= gain;
    }
    gainNow.store(gain, std::memory_order_relaxed);
}

//==============================================================================
// Delay
namespace
{
    constexpr double delayPitchWindow = 0.080;
    constexpr double delayPitchHop = 0.020;
}

struct DelayEffect::ShiftedRepeats
{
    static constexpr int chunkSize = 512, detectionWindow = 512;

    signalsmith::stretch::SignalsmithStretch<float> shifter;
    juce::AudioBuffer<float> input { 2, chunkSize }, output { 2, chunkSize };
    std::array<float, chunkSize> gain {};
    juce::SmoothedValue<float> blend;
    EffectSvf low[2], high[2];
    int latency = 0;
    bool running = false;
    float appliedShift = 0.0f;

    std::array<float, 2 * detectionWindow> detection {};
    int decimation = 1, decimationCount = 0, write = 0, filled = 0, newSamples = 0;
    float sampleSum = 0;
    double detectedPitch = 0.0;
    int scaleNote = -1;

    void resetTracking()
    {
        decimationCount = write = filled = newSamples = 0;
        sampleSum = 0;
        detectedPitch = 0.0;
        scaleNote = -1;
    }

    void track(float sample)
    {
        sampleSum += sample;
        if (++decimationCount < decimation)
            return;

        detection[(size_t) write] = detection[(size_t) (write + detectionWindow)] = sampleSum / (float) decimation;
        write = (write + 1) % detectionWindow;
        filled = juce::jmin(detectionWindow, filled + 1);
        ++newSamples;
        decimationCount = 0;
        sampleSum = 0;
    }

    float shiftForScale(float interval, const std::array<bool, 12>& notes, double sampleRate)
    {
        if (newSamples >= 64 && filled == detectionWindow)
        {
            newSamples = 0;
            const auto* samples = detection.data() + write;
            const float sum = std::inner_product(samples, samples + detectionWindow, samples, 0.0f);
            detectedPitch = sum > detectionWindow * 1.0e-6f
                ? PitchCorrectEffect::detectPitch(samples, detectionWindow, sampleRate / decimation, 60.0, 1200.0)
                : 0.0;
        }
        if (detectedPitch <= 0.0)
        {
            scaleNote = -1;
            return interval;
        }
        const double midi = 69.0 + 12.0 * std::log2(detectedPitch / 440.0);
        scaleNote = PitchCorrectEffect::nearestNote(midi + interval, notes, scaleNote);
        return scaleNote >= 0 ? (float) (scaleNote - midi) : interval;
    }

    void reset()
    {
        shifter.reset();
        running = false;
        appliedShift = 0.0f;
        resetTracking();
        for (int ch = 0; ch < 2; ++ch)
        {
            low[ch].reset();
            high[ch].reset();
        }
    }
};

const char* DelayEffect::xmlTypeName = "hachiDelay";

DelayEffect::DelayEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    sync     = addToggle("sync", "Sync", true, "Time");
    time     = addKnob("time", "Time", skewed(1.0f, 2000.0f, 250.0f, 1.0f), 350.0f, msText, "Time");
    division = addChoice("division", "Division", divisionNames(), indexOfDivision("1/4"), "Time");
    feedback = addKnob("feedback", "Feedback", { 0.0f, 0.95f, 0.01f }, 0.35f, percentText, "Repeats");
    lowCut   = addKnob("lowCut", "Low Cut", skewed(20.0f, 2000.0f, 200.0f, 1.0f), 100.0f,
                       [](float v) { return v < 20.5f ? juce::String("Off") : hzText(v); }, "Repeats");
    highCut  = addKnob("highCut", "High Cut", skewed(1000.0f, 20000.0f, 5000.0f, 10.0f), 8000.0f,
                       [](float v) { return v > 19990.0f ? juce::String("Off") : hzText(v); }, "Repeats");
    pingPong = addToggle("pingPong", "Ping-Pong", false, "Repeats");
    pitchUnit = addChoice("pitchUnit", "Range", { "Cents", "Semitones" }, 1, "Pitch Shift");
    pitchCents = addKnob("pitchCents", "Cents", { -100.f, 100.f, 1.f }, 10.f,
                        [](float v) { return signedText(v, 0, " ct"); }, "Pitch Shift");
    pitchSemitones = addKnob("pitchSemitones", "Semitones", { -12.f, 12.f, 1.f }, 12.f,
                            [](float v) { return signedText(v, 0, " st"); }, "Pitch Shift");
    pitchMix = addKnob("pitchMix", "Pitch Mix", { 0.f, 1.f, 0.01f }, 0.f, percentText, "Pitch Shift");

    scaleSnap = addToggle("scaleSnap", "Scale Snap", false, "Pitch Scale");
    pitchKey = addChoice("pitchKey", "Key", { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" },
                         0, "Pitch Scale");
    pitchScale = addChoice("pitchScale", "Scale", PitchCorrectEffect::scaleNames(), 1, "Pitch Scale", 2);
    mix      = addKnob("mix", "Mix", { 0.0f, 1.0f, 0.01f }, 0.3f, percentText, "Output");
}

DelayEffect::~DelayEffect() { notifyListenersOfDeletion(); }

bool DelayEffect::isControlActive(const te::AutomatableParameter& p) const
{
    if (&p == time) return !isOn(*sync);
    if (&p == division) return isOn(*sync);
    if (&p == pitchCents) return choiceOf(*pitchUnit) == 0;
    if (&p == pitchSemitones) return choiceOf(*pitchUnit) == 1;
    if (&p == pitchKey || &p == pitchScale) return isOn(*scaleSnap);
    return true;
}

float DelayEffect::getPitchShift() const
{
    return choiceOf(*pitchUnit) == 0 ? pitchCents->getCurrentValue() / 100.f : pitchSemitones->getCurrentValue();
}

double DelayEffect::getDelaySeconds() const
{
    const double seconds = isOn(*sync) ? divisionBeats(choiceOf(*division)) * 60.0 / getTempo()
                                       : time->getCurrentValue() / 1000.0;
    return juce::jlimit(0.001, kMaxSeconds, seconds);
}

double DelayEffect::getTailLength() const
{
    const double delay = getDelaySeconds();
    const double fb = feedback->getCurrentValue();
    const double repeats = fb < 0.01 ? 0.0 : std::log(0.001) / std::log(fb);   // until the echoes are 60 dB down
    const double pitchTail = pitchMix->getCurrentValue() > 0.f && (getPitchShift() != 0.f || isOn(*scaleSnap))
        ? 2.0 * (delayPitchWindow + delayPitchHop) : 0.0;
    return juce::jmin(30.0, delay * (repeats + 1.0) + pitchTail);
}

void DelayEffect::initialise(const te::PluginInitialisationInfo& info)
{
    buffer.setSize(2, (int) std::ceil(kMaxSeconds * info.sampleRate) + 8);
    if (shifted == nullptr)
        shifted = std::make_unique<ShiftedRepeats>();
    shifted->shifter.configure(2, (int) (info.sampleRate * delayPitchWindow),
                               (int) (info.sampleRate * delayPitchHop), true);
    shifted->latency = shifted->shifter.inputLatency() + shifted->shifter.outputLatency();
    shifted->decimation = juce::jmax(1, juce::roundToInt(info.sampleRate / 12000.0));
    shifted->blend.reset(info.sampleRate, 0.01);
    // Initialise the shared scale tables before processing on the audio thread.
    PitchCorrectEffect::scaleNotes(0, 0);
    reset();
}

void DelayEffect::deinitialise()
{
    buffer.setSize(0, 0);
    shifted.reset();
}

void DelayEffect::reset()
{
    buffer.clear();
    writePos = 0;
    smoothedDelay = -1;
    if (shifted != nullptr)
    {
        shifted->reset();
        shifted->appliedShift = getPitchShift();
        shifted->blend.setCurrentAndTargetValue(getPitchShift() != 0.f || isOn(*scaleSnap)
                                                ? pitchMix->getCurrentValue() : 0.f);
    }
    for (auto* filters : { lowCutFilter, highCutFilter })
        for (int ch = 0; ch < 2; ++ch)
            filters[ch].reset();
}

void DelayEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || buffer.getNumSamples() == 0
        || restingAtZeroMix(pedalOn() ? mix->getCurrentValue() : 0.f))
        return;
    juce::ScopedNoDenormals noDenormals;

    const int length = buffer.getNumSamples();
    const double target = juce::jmin((double) length - 4.0, getDelaySeconds() * sampleRate);
    if (smoothedDelay < 0)
        smoothedDelay = target;
    const double glide = std::exp(-1.0 / (0.08 * sampleRate));   // time changes glide, like tape

    const float fb = feedback->getCurrentValue();
    const bool useLowCut = lowCut->getCurrentValue() > 20.5f, useHighCut = highCut->getCurrentValue() < 19990.0f;
    for (int ch = 0; ch < 2; ++ch)
    {
        lowCutFilter[ch].set(sampleRate, lowCut->getCurrentValue(), 0.707);
        highCutFilter[ch].set(sampleRate, highCut->getCurrentValue(), 0.707);
    }
    const auto [dry, wet] = mixGains(mix->getCurrentValue());

    Channels io(fc);
    const bool cross = isOn(*pingPong) && io.stereo;
    float* lines[2] = { buffer.getWritePointer(0), buffer.getWritePointer(1) };

    auto read = [&](int ch, double pos)
    {
        // 4-point Hermite interpolation
        const int i1 = (int) std::floor(pos);
        const float t = (float) (pos - i1);
        auto at = [&](int i) { return lines[ch][((i % length) + length) % length]; };
        const float y0 = at(i1 - 1), y1 = at(i1), y2 = at(i1 + 1), y3 = at(i1 + 2);
        const float c1 = 0.5f * (y2 - y0);
        const float c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    };

    auto& pitch = *shifted;
    const float interval = getPitchShift();
    const bool snap = isOn(*scaleSnap);
    const float pitchAmount = interval != 0.f || snap ? pitchMix->getCurrentValue() : 0.f;
    pitch.blend.setTargetValue(pitchAmount);
    const bool processPitch = pitchAmount > 0.f || pitch.blend.isSmoothing();
    if (!processPitch && pitch.running)
        pitch.reset();
    pitch.running = processPitch;
    if (!snap && pitch.filled != 0)
        pitch.resetTracking();
    const auto notes = snap ? PitchCorrectEffect::scaleNotes(choiceOf(*pitchKey), choiceOf(*pitchScale))
                            : std::array<bool, 12> {};
    const int chunkSize = processPitch ? ShiftedRepeats::chunkSize : fc.bufferNumSamples;
    for (int start = 0; start < fc.bufferNumSamples; start += chunkSize)
    {
        const int count = juce::jmin(chunkSize, fc.bufferNumSamples - start);
        auto* shiftL = pitch.input.getWritePointer(0);
        auto* shiftR = pitch.input.getWritePointer(1);
        for (int i = 0; i < count; ++i)
        {
            smoothedDelay = target + (smoothedDelay - target) * glide;
            const double pos = writePos - smoothedDelay;

            float echo[2];
            for (int ch = 0; ch < 2; ++ch)
            {
                float e = read(ch, pos);
                if (useLowCut) e = lowCutFilter[ch].process(e, EffectSvf::HighPass);
                if (useHighCut) e = highCutFilter[ch].process(e, EffectSvf::LowPass);
                echo[ch] = e;
            }

            float normal = 1.0f;
            if (processPitch)
            {
                // Read ahead by the shifter's latency. At very short times, keep the tap behind the write head.
                const double pitchPos = writePos - juce::jmax(3.0, smoothedDelay - pitch.latency);
                shiftL[i] = read(0, pitchPos);
                shiftR[i] = read(1, pitchPos);
                if (snap)
                    pitch.track(0.5f * (shiftL[i] + shiftR[i]));
                pitch.gain[(size_t) i] = pitch.blend.getNextValue();
                normal -= pitch.gain[(size_t) i];
            }

            const int sample = start + i;
            const float inL = io.l[sample], inR = io.r[sample];
            if (cross)
            {
                lines[0][writePos] = 0.5f * (inL + inR) + fb * echo[1];
                lines[1][writePos] = fb * echo[0];
            }
            else
            {
                lines[0][writePos] = inL + fb * echo[0];
                lines[1][writePos] = inR + fb * echo[1];
            }
            if (++writePos >= length)
                writePos = 0;

            io.l[sample] = dry * inL + wet * normal * echo[0];
            if (io.stereo)
                io.r[sample] = dry * inR + wet * normal * echo[1];
        }

        if (!processPitch)
            continue;

        if (pitchAmount > 0.f)
            pitch.appliedShift = snap ? pitch.shiftForScale(interval, notes, sampleRate) : interval;
        pitch.shifter.setTransposeSemitones(pitch.appliedShift, (float) (8000.0 / sampleRate));
        float* in[] = { shiftL, shiftR };
        float* out[] = { pitch.output.getWritePointer(0), pitch.output.getWritePointer(1) };
        pitch.shifter.process(in, count, out, count);
        for (int ch = 0; ch < (io.stereo ? 2 : 1); ++ch)
        {
            pitch.low[ch].set(sampleRate, lowCut->getCurrentValue(), 0.707);
            pitch.high[ch].set(sampleRate, highCut->getCurrentValue(), 0.707);
            auto* channel = ch == 0 ? io.l : io.r;
            for (int i = 0; i < count; ++i)
            {
                float sample = out[ch][i];
                if (useLowCut) sample = pitch.low[ch].process(sample, EffectSvf::HighPass);
                if (useHighCut) sample = pitch.high[ch].process(sample, EffectSvf::LowPass);
                channel[start + i] += wet * pitch.gain[(size_t) i] * sample;
            }
        }
    }
}

//==============================================================================
// Auto Pan
const char* AutoPanEffect::xmlTypeName = "hachiAutoPan";

AutoPanEffect::AutoPanEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    sync     = addToggle("sync", "Sync", true, "Rate");
    rate     = addKnob("rate", "Rate", skewed(0.05f, 20.0f, 1.0f, 0.01f), 1.0f,
                       [](float v) { return juce::String(v, v < 1.0f ? 2 : 1) + " Hz"; }, "Rate");
    division = addChoice("division", "Division", divisionNames(), indexOfDivision("1/2"), "Rate");
    wave     = addChoice("wave", "Wave", EffectLfo::waveNames(), EffectLfo::Sine, "Shape");
    depth    = addKnob("depth", "Depth", { 0.0f, 1.0f, 0.01f }, 1.0f, percentText, "Shape");
    phase    = addKnob("phase", "Phase", { 0.0f, 360.0f, 1.0f }, 0.0f,
                       [](float v) { return juce::String(juce::roundToInt(v)) + juce::String::fromUTF8("°"); }, "Shape");
}

AutoPanEffect::~AutoPanEffect() { notifyListenersOfDeletion(); }

bool AutoPanEffect::isControlActive(const te::AutomatableParameter& p) const
{
    if (&p == rate) return !isOn(*sync);
    if (&p == division) return isOn(*sync);
    return true;
}

void AutoPanEffect::initialise(const te::PluginInitialisationInfo&) { reset(); }

void AutoPanEffect::reset()
{
    lfo.reset();
    smoothedPan = 0.0f;
}

void AutoPanEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0)
        return;

    const double inc = lfo.startBlock(sampleRate, isOn(*sync), rate->getCurrentValue(), getTempo(),
                                      divisionBeats(choiceOf(*division)), getBeatPosition(fc));
    const auto shape = (EffectLfo::Wave) choiceOf(*wave);
    const float amount = depth->getCurrentValue();
    const double offset = phase->getCurrentValue() / 360.0;
    const float smoothing = 1.0f - coefficient(2.0, sampleRate);   // softens the square wave's jumps

    Channels io(fc);
    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        const float target = amount * lfo.next(inc, shape, offset);
        smoothedPan += (target - smoothedPan) * smoothing;
        if (!io.stereo)
            continue;
        // Constant power: centred, both sides are untouched.
        const float angle = (smoothedPan + 1.0f) * juce::MathConstants<float>::pi * 0.25f;
        io.l[i] *= std::cos(angle) * juce::MathConstants<float>::sqrt2;
        io.r[i] *= std::sin(angle) * juce::MathConstants<float>::sqrt2;
    }
    panNow.store(smoothedPan, std::memory_order_relaxed);
}

//==============================================================================
// Filter
EnvelopeFilter::EnvelopeFilter(te::PluginCreationInfo info) : EffectPlugin(info)
{
    mode = addChoice("mode", "Mode", { "Low Pass", "High Pass", "Band Pass", "Notch" }, 2, "Filter");
    cutoff = addKnob("cutoff", "Start", skewed(35, 12000, 600, 1), 320, hzText, "Filter");
    resonance = addKnob("resonance", "Q", { .5f, 8.f, .01f }, 2.5f,
                        [](float v) { return juce::String(v, 2); }, "Filter");
    mix = addKnob("mix", "Mix", { 0.f, 1.f, .01f }, .75f, percentText, "Filter");
    sensitivity = addKnob("sensitivity", "Sensitivity", { -12.f, 42.f, .1f }, 16, dbText, "Envelope");
    attack = addKnob("attack", "Attack", skewed(.2f, 350, 12, .1f), 5, msText, "Envelope");
    release = addKnob("release", "Release", skewed(10, 2000, 180, 1), 150, msText, "Envelope");
    sweep = addKnob("sweep", "Sweep", { -6.f, 6.f, .01f }, 3.5f,
                    [](float v) { return signedText(v, 2, " oct"); }, "Envelope");
    if (state.hasProperty("hachiBoardBank"))
        addChoice("boardPreset", "Preset", Pedalboard::presets(state["hachiBoardBank"].toString() == "bass"
            ? Pedalboard::Kind::Bass : Pedalboard::Kind::Guitar), 0, "Pedalboard");
}

void EnvelopeFilter::reset()
{
    for (auto& filter : filters)
        filter.reset();
    envelope = 0;
    meter.store(0);
}

void EnvelopeFilter::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (!fc.destBuffer || fc.bufferNumSamples <= 0 || fc.destBuffer->getNumChannels() == 0)
        return;
    if (restingAtZeroMix(pedalOn() ? mix->getCurrentValue() : 0.f))
    {
        meter.store(0);
        return;
    }
    juce::ScopedNoDenormals guard;
    Channels io(fc);
    const float rise = coefficient(attack->getCurrentValue(), sampleRate);
    const float fall = coefficient(release->getCurrentValue(), sampleRate);
    const float gain = juce::Decibels::decibelsToGain(sensitivity->getCurrentValue());
    const float start = cutoff->getCurrentValue(), depth = sweep->getCurrentValue();
    const float q = resonance->getCurrentValue(), wet = mix->getCurrentValue();
    const auto type = (EffectSvf::Mode) choiceOf(*mode);
    // The SVF already normalises the band-pass peak. Compensate for its narrowing
    // bandwidth and retain more fundamental at intermediate mix settings.
    const bool bandPass = type == EffectSvf::BandPass;
    const float dryGain = bandPass ? std::sqrt(1.f - wet) : 1.f - wet;
    const float wetGain = bandPass ? wet * juce::jmin(3.f, 1.55f * std::sqrt(q)) : wet;
    const auto process = [&](int channel, float input)
    {
        const float filtered = filters[channel].process(input, type);
        return dryGain * input + wetGain * filtered;
    };
    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        const float peak = juce::jmax(std::abs(io.l[i]), std::abs(io.r[i])) * gain;
        const float target = peak / (.65f + peak);
        envelope = target + (envelope - target) * (target > envelope ? rise : fall);
        if (i % 4 == 0)
        {
            const auto hz = juce::jlimit(20.0, sampleRate * .45, (double) start * std::exp2(depth * envelope));
            for (auto& filter : filters)
                filter.set(sampleRate, hz, q);
        }
        io.l[i] = process(0, io.l[i]);
        if (io.stereo)
            io.r[i] = process(1, io.r[i]);
    }
    meter.store(envelope, std::memory_order_relaxed);
}

const char* FilterEffect::xmlTypeName = "hachiFilter";

FilterEffect::FilterEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    mode      = addChoice("mode", "Type", { "Low Pass", "High Pass", "Band Pass", "Notch" }, 0, "Filter");
    slope     = addChoice("slope", "Slope", { "12 dB", "24 dB" }, 0, "Filter");
    cutoff    = addKnob("cutoff", "Cutoff", skewed(kMinHz, kMaxHz, 632.0f, 1.0f), 1000.0f, hzText, "Filter");
    resonance = addKnob("resonance", "Resonance", { 0.0f, 1.0f, 0.01f }, 0.1f, percentText, "Filter");
    drive     = addKnob("drive", "Drive", { 0.0f, 24.0f, 0.1f }, 0.0f, dbText, "Filter");
    mix       = addKnob("mix", "Mix", { 0.0f, 1.0f, 0.01f }, 1.0f, percentText, "Filter");

    lfoDepth    = addKnob("lfoDepth", "LFO Depth", { -4.0f, 4.0f, 0.01f }, 0.0f,
                          [](float v) { return signedText(v, 2, " oct"); }, "LFO");
    lfoSync     = addToggle("lfoSync", "LFO Sync", true, "LFO");
    lfoRate     = addKnob("lfoRate", "LFO Rate", skewed(0.05f, 20.0f, 1.0f, 0.01f), 1.0f,
                          [](float v) { return juce::String(v, v < 1.0f ? 2 : 1) + " Hz"; }, "LFO");
    lfoDivision = addChoice("lfoDivision", "LFO Division", divisionNames(), indexOfDivision("1/4"), "LFO");
    lfoWave     = addChoice("lfoWave", "LFO Wave", EffectLfo::waveNames(), EffectLfo::Sine, "LFO");
    lfoSpread   = addKnob("lfoSpread", "Stereo Spread", { 0.0f, 180.0f, 1.0f }, 0.0f,
                          [](float v) { return juce::String(juce::roundToInt(v)) + juce::String::fromUTF8("°"); }, "LFO");
}

FilterEffect::~FilterEffect() { notifyListenersOfDeletion(); }

bool FilterEffect::isControlActive(const te::AutomatableParameter& p) const
{
    const bool modulating = std::abs(lfoDepth->getCurrentValue()) > 0.001f;
    if (&p == lfoRate) return modulating && !isOn(*lfoSync);
    if (&p == lfoDivision) return modulating && isOn(*lfoSync);
    if (&p == lfoSync || &p == lfoWave || &p == lfoSpread) return modulating;
    return true;
}

EffectPlugin::Display FilterEffect::getDisplay() const
{
    const float hz = cutoffNow.load(std::memory_order_relaxed);
    return { "Cutoff", (float) (std::log(hz / kMinHz) / std::log(kMaxHz / kMinHz)) };
}

void FilterEffect::initialise(const te::PluginInitialisationInfo&) { reset(); }

void FilterEffect::reset()
{
    for (auto& channel : stages)
        for (auto& s : channel)
            s.reset();
    lfo.reset();
    smoothedLogHz = -1;
}

void FilterEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0)
        return;
    juce::ScopedNoDenormals noDenormals;

    constexpr int kChunk = 8;   // the cutoff moves every few samples
    const auto type = (EffectSvf::Mode) choiceOf(*mode);
    const bool steep = choiceOf(*slope) == 1;
    const double q = 0.5 * std::pow(40.0, (double) resonance->getCurrentValue());
    // A 24 dB low or high pass resonates in its first stage only: the second is a flat Butterworth half.
    const double q2 = type == EffectSvf::LowPass || type == EffectSvf::HighPass ? 0.54 : q;
    const float driveGain = juce::Decibels::decibelsToGain(drive->getCurrentValue());
    const bool driving = driveGain > 1.001f;
    const float driveTrim = 1.0f / std::sqrt(driveGain);
    const float wet = mix->getCurrentValue(), dry = 1.0f - wet;

    const double inc = lfo.startBlock(sampleRate, isOn(*lfoSync), lfoRate->getCurrentValue(), getTempo(),
                                      divisionBeats(choiceOf(*lfoDivision)), getBeatPosition(fc));
    const auto shape = (EffectLfo::Wave) choiceOf(*lfoWave);
    const double octaves = lfoDepth->getCurrentValue();
    const double spread = lfoSpread->getCurrentValue() / 360.0;

    const double targetLogHz = std::log((double) cutoff->getCurrentValue());
    if (smoothedLogHz < 0)
        smoothedLogHz = targetLogHz;
    const double smoothing = 1.0 - std::exp(-kChunk / (0.02 * sampleRate));
    const double topHz = juce::jmin((double) kMaxHz, sampleRate * 0.45);

    Channels io(fc);
    float* channels[2] = { io.l, io.r };
    const int numChannels = io.stereo ? 2 : 1;
    double hzNow = 0;

    for (int start = 0; start < fc.bufferNumSamples; start += kChunk)
    {
        const int n = juce::jmin(kChunk, fc.bufferNumSamples - start);
        smoothedLogHz += (targetLogHz - smoothedLogHz) * smoothing;
        for (int ch = 0; ch < numChannels; ++ch)
        {
            const double mod = octaves * lfo.valueAt(ch == 0 ? 0.0 : spread, shape);
            const double hz = juce::jlimit((double) kMinHz, topHz, std::exp(smoothedLogHz) * std::exp2(mod));
            if (ch == 0)
                hzNow = hz;
            stages[ch][0].set(sampleRate, hz, q);
            stages[ch][1].set(sampleRate, hz, q2);

            float* d = channels[ch] + start;
            for (int i = 0; i < n; ++i)
            {
                const float in = d[i];
                float x = driving ? std::tanh(in * driveGain) * driveTrim : in;
                x = stages[ch][0].process(x, type);
                if (steep)
                    x = stages[ch][1].process(x, type);
                d[i] = dry * in + wet * x;
            }
        }
        lfo.advance(inc * n);
    }
    cutoffNow.store((float) hzNow, std::memory_order_relaxed);
}

//==============================================================================
// Pitch Shifter: Signalsmith Stretch (MIT licence, shipped with Tracktion) does the shifting.
struct PitchEffect::Stretcher
{
    signalsmith::stretch::SignalsmithStretch<float> stretch;
    juce::AudioBuffer<float> wet;   // the stretcher's output, one chunk at a time
    juce::AudioBuffer<float> dry;   // the input, delayed to line up with the shifted sound
    int dryPos = 0;
};

const char* PitchEffect::xmlTypeName = "hachiPitch";

PitchEffect::PitchEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    pitch        = addKnob("pitch", "Pitch", { -24.0f, 24.0f, 1.0f }, 0.0f,
                           [](float v) { return signedText(v, 0, " st"); }, "Pitch");
    fine         = addKnob("fine", "Fine", { -100.0f, 100.0f, 1.0f }, 0.0f,
                           [](float v) { return signedText(v, 0, " ct"); }, "Pitch");
    formant      = addKnob("formant", "Formant", { -12.0f, 12.0f, 0.1f }, 0.0f,
                           [](float v) { return signedText(v, 1, " st"); }, "Formant");
    keepFormants = addToggle("keepFormants", "Keep Formants", true, "Formant");
    mix          = addKnob("mix", "Mix", { 0.0f, 1.0f, 0.01f }, 1.0f, percentText, "Output");
}

PitchEffect::~PitchEffect() { notifyListenersOfDeletion(); }

double PitchEffect::getLatencySeconds() { return latencySamples / sampleRate; }

void PitchEffect::initialise(const te::PluginInitialisationInfo& info)
{
    if (stretcher == nullptr)
        stretcher = std::make_unique<Stretcher>();
    auto& s = *stretcher;
    // 80 ms blocks: good on voices and most instruments, with about 100 ms of latency, which
    // Tracktion makes up for on playback.
    s.stretch.configure(2, (int) (info.sampleRate * 0.08), (int) (info.sampleRate * 0.02), true);
    latencySamples = s.stretch.inputLatency() + s.stretch.outputLatency();
    s.wet.setSize(2, juce::jmax(512, info.blockSizeSamples));
    s.dry.setSize(2, juce::jmax(1, latencySamples));   // read-then-write: delays by exactly its length
    reset();
}

void PitchEffect::deinitialise() {}

void PitchEffect::reset()
{
    if (stretcher == nullptr)
        return;
    stretcher->stretch.reset();
    stretcher->dry.clear();
    stretcher->dryPos = 0;
}

void PitchEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || stretcher == nullptr)
        return;
    juce::ScopedNoDenormals noDenormals;
    auto& s = *stretcher;

    s.stretch.setTransposeSemitones(pitch->getCurrentValue() + fine->getCurrentValue() / 100.0f,
                                    (float) (8000.0 / sampleRate));
    s.stretch.setFormantSemitones(formant->getCurrentValue(), isOn(*keepFormants));
    const auto [dryGain, wetGain] = mixGains(mix->getCurrentValue());

    Channels io(fc);
    const int dryLength = s.dry.getNumSamples();
    for (int start = 0; start < fc.bufferNumSamples; start += s.wet.getNumSamples())
    {
        const int n = juce::jmin(s.wet.getNumSamples(), fc.bufferNumSamples - start);
        float* in[2] = { io.l + start, io.r + start };
        float* out[2] = { s.wet.getWritePointer(0), s.wet.getWritePointer(1) };
        s.stretch.process(in, n, out, n);

        for (int i = 0; i < n; ++i)
        {
            float* d[2] = { s.dry.getWritePointer(0), s.dry.getWritePointer(1) };
            const float delayedL = d[0][s.dryPos], delayedR = d[1][s.dryPos];
            d[0][s.dryPos] = in[0][i];
            d[1][s.dryPos] = in[1][i];
            if (++s.dryPos >= dryLength)
                s.dryPos = 0;

            in[0][i] = dryGain * delayedL + wetGain * out[0][i];
            if (io.stereo)
                in[1][i] = dryGain * delayedR + wetGain * out[1][i];
        }
    }
}
