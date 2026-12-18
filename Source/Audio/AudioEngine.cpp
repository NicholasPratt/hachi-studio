#include "Pedalboard.h"
#include "PluginModulation.h"
#include "AudioEngine.h"
#include "../Model/TrackPalette.h"
#include "RecordingThumbnail.h"
#include "Effects.h"
#include "Dynamics.h"
#include "DrumSampler.h"
#include "LinuxAudioDevices.h"
#include "../UI/Appliance.h"
#include "EqDeEsser.h"
#include "SpringReverb.h"

// The direct output sits after both sends. Fading this path leaves the sends and meters intact.
class MainOutputGate final : public te::Plugin
{
public:
    static constexpr auto xmlTypeName = "hachiMainOutput";
    static const char* getPluginName() { return "Main Output"; }

    explicit MainOutputGate(te::PluginCreationInfo info)
        : Plugin(info), open(static_cast<bool>(state.getProperty(openProperty, true))) {}

    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    bool canBeDisabled() override { return false; }
    bool takesMidiInput() override { return true; }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }
    int getNumOutputChannelsGivenInputs(int channels) override { return channels; }

    bool isOpen() const { return open.load(std::memory_order_relaxed); }
    /** Silences the output while a bus is soloed. Not part of the song: the engine keeps it up to date. */
    void setCutBySolo(bool cut) { cutBySolo.store(cut, std::memory_order_relaxed); }
    void setOpen(bool shouldOpen) { state.setProperty(openProperty, shouldOpen, getUndoManager()); }

    void initialise(const te::PluginInitialisationInfo& info) override
    {
        gain.reset(info.sampleRate, 0.005);
        gain.setCurrentAndTargetValue(isHeard() ? 1.0f : 0.0f);
    }

    void deinitialise() override {}

    void applyToBuffer(const te::PluginRenderContext& context) override
    {
        auto* buffer = context.destBuffer;
        if (buffer == nullptr)
            return;
        const bool shouldOpen = isHeard();
        gain.setTargetValue(shouldOpen ? 1.0f : 0.0f);
        if (!gain.isSmoothing())
        {
            if (!shouldOpen)
                buffer->clear(context.bufferStartSample, context.bufferNumSamples);
            return;
        }
        for (int i = 0; i < context.bufferNumSamples; ++i)
        {
            const auto level = gain.getNextValue();
            for (int channel = 0; channel < buffer->getNumChannels(); ++channel)
                buffer->getWritePointer(channel, context.bufferStartSample)[i] *= level;
        }
    }

private:
    bool isHeard() const { return isOpen() && !cutBySolo.load(std::memory_order_relaxed); }

    void valueTreePropertyChanged(juce::ValueTree& tree, const juce::Identifier& property) override
    {
        if (tree == state && property == openProperty)
            open.store(static_cast<bool>(state.getProperty(openProperty, true)), std::memory_order_relaxed);
        Plugin::valueTreePropertyChanged(tree, property);
    }

    static inline const juce::Identifier openProperty { "mainEnabled" };
    std::atomic<bool> open;
    std::atomic<bool> cutBySolo { false };
    juce::SmoothedValue<float> gain;
};

// Listens to a track just after its channel EQ, for the mixer's analyser. Passes the audio on untouched.
class StripAnalyser final : public te::Plugin
{
public:
    static constexpr auto xmlTypeName = "hachiStripAnalyser";
    static const char* getPluginName() { return "Analyser"; }

    explicit StripAnalyser(te::PluginCreationInfo info) : Plugin(info) {}

    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    bool canBeDisabled() override { return false; }
    bool takesMidiInput() override { return true; }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }
    int getNumOutputChannelsGivenInputs(int channels) override { return channels; }
    void initialise(const te::PluginInitialisationInfo&) override {}
    void deinitialise() override {}

    void applyToBuffer(const te::PluginRenderContext& context) override
    {
        auto* buffer = context.destBuffer;
        if (buffer == nullptr || buffer->getNumChannels() == 0 || !tap.active.load(std::memory_order_relaxed))
            return;
        const auto* left = buffer->getReadPointer(0, context.bufferStartSample);
        const auto* right = buffer->getNumChannels() > 1 ? buffer->getReadPointer(1, context.bufferStartSample) : left;
        tap.push(left, right, context.bufferNumSamples);
    }

    SpectrumTap tap;
};

namespace
{
    constexpr auto& kPalette = kTrackPalette;
    static_assert(kPalette.size() == (size_t) kNumTracks);

    const juce::Identifier kRecordCountIn { "hachiRecordCountIn" };
    const juce::Identifier kPlaybackCountIn { "hachiPlaybackCountIn" };

    const juce::Identifier kMidiTrackProperty { "hachiMidi" };   // on a track's state: it's a MIDI track

    // On a bus track's state: its mute and solo buttons. Tracktion's own mute on the track is
    // whether it's silent for either reason; Tracktion's own solo would mute the tracks feeding it.
    const juce::Identifier kBusMute { "hachiBusMute" };
    const juce::Identifier kBusSolo { "hachiBusSolo" };

    constexpr float kMinDb = -60.0f;   // the UI treats this as -inf
    constexpr float kOffDb = -100.0f;  // Tracktion's silence

    float toUiDb(float db) { return db <= kMinDb ? kMinDb : db; }
    float toEngineDb(float db) { return db <= kMinDb ? kOffDb : db; }
    constexpr float kSendOff = 0.001f;   // a send level at or below this is off
    float sendLevelOf(te::AuxSendPlugin& send) { return send.isEnabled() ? dbToGain(send.getGainDb()) : 0.0f; }
    float levelToGain(const te::DbTimePair& p) { return p.dB <= -99.0f ? 0.0f : juce::Decibels::decibelsToGain(p.dB); }

    bool differs(float a, float b) { return std::abs(a - b) > 1.0e-3f * juce::jmax(1.0f, std::abs(b)); }

    /** Keeps one value in step between the UI and the Edit. Whichever side changed since
        the last exchange wins: a UI change is pushed, otherwise an Edit change (undo,
        loading) is pulled. */
    template <typename T, typename Push>
    void twoWay(std::atomic<T>& ui, T& last, T engineValue, Push&& push)
    {
        const T uiValue = ui.load();
        if constexpr (std::is_floating_point_v<T>)
        {
            if (differs(uiValue, last)) { push(uiValue); last = uiValue; }
            else if (differs(engineValue, last)) { ui = engineValue; last = engineValue; }
        }
        else
        {
            if (uiValue != last) { push(uiValue); last = uiValue; }
            else if (engineValue != last) { ui = engineValue; last = engineValue; }
        }
    }

    template <typename PluginType>
    PluginType* insertPlugin(te::Edit& edit, te::PluginList& list, int index)
    {
        auto plugin = edit.getPluginCache().createNewPlugin(PluginType::xmlTypeName, {});
        list.insertPlugin(plugin, index, nullptr);
        return dynamic_cast<PluginType*>(plugin.get());
    }

    /** The USB drive (Linux, appliance mode) lists each sound card once, not every ALSA alias. */
    bool useSimpleAlsaList()
    {
       #if JUCE_LINUX
        return Appliance::isOn();
       #else
        return false;
       #endif
    }

    struct EngineBehaviour : te::EngineBehaviour
    {
        int getNumberOfCPUsToUseForAudio() override
        {
            // The callback participates in rendering. On SMT machines avoid
            // scheduling a competing worker on its sibling logical core.
            const int logical = juce::SystemStats::getNumCpus();
            const int physical = juce::SystemStats::getNumPhysicalCpus();
            return juce::jmax(1, physical > 0 ? juce::jmin(logical, physical) : logical);
        }

        // A plugin that crashes while being scanned takes down a helper process, not Hachi Studio.
        bool canScanPluginsOutOfProcess() override { return true; }
        // A muted track that keys a compressor or gate keeps running, but mustn't be heard through the buses.
        bool shouldProcessAuxSendWhenTrackIsMuted(te::AuxSendPlugin&) override { return false; }
        // On the USB drive the audio device list is swapped for a shorter one before the
        // device is opened (see AudioEngine's constructor).
        bool autoInitialiseDeviceManager() override { return !useSimpleAlsaList(); }

        te::EditLimits getEditLimits() override
        {
            auto limits = te::EngineBehaviour::getEditLimits();
            // Reserve space for the board in addition to the strip and user inserts.
            limits.maxPluginsOnTrack += Pedalboard::count + 3;   // the pedals, noise gate, cabinet and mix EQ
            return limits;
        }

        ControlSurfaces getDesiredControlSurfaces() override
        {
            // Hachi supplies its own MCU instance with application-specific transport controls.
            return { false, false, false, false, false, false, false, false };
        }
    };

    class MackieControl final : public te::MackieMCU
    {
    public:
        explicit MackieControl(AudioEngine& e)
            : te::MackieMCU(e.getTracktion().getExternalControllerManager()), audio(e) {}

        void initialiseDevice(bool connected) override
        {
            if (connected)
                te::MackieMCU::initialiseDevice(true);
        }

        void acceptMidiMessage(int device, const juce::MidiMessage& message) override
        {
            if (getEdit() == nullptr || message.getRawDataSize() < (message.isSysEx() ? 7 : 3))
                return;

            if (message.getChannel() == 1 && message.isNoteOnOrOff())
            {
                const int note = message.getNoteNumber();
                const bool pressed = message.isNoteOn();
                if (note >= 0x5d && note <= 0x5f)
                {
                    if (pressed)
                    {
                        if (note == 0x5d)
                            audio.stop();
                        else if (note == 0x5e)
                            audio.play();
                        else if (audio.onMackieRecord)
                            audio.onMackieRecord();
                    }
                    return;
                }

                if (note < 8)
                {
                    if (pressed && audio.getState() != AudioEngine::State::Recording)
                    {
                        const int track = trackForStrip(note);
                        if (track >= 0)
                        {
                            if (audio.isExternalTrack(track))
                            {
                                const int channel = audio.getExternalChannel(track);
                                auto part = audio.getExternalPart(track, channel);
                                part.armed = !part.armed;
                                audio.setExternalPart(track, channel, part);
                            }
                            else
                                audio.getTrack(track).armed = !audio.getTrack(track).armed.load();
                            trackRecordEnabled(note, false);
                        }
                    }
                    return;
                }
            }
            te::MackieMCU::acceptMidiMessage(device, message);
        }

        void trackRecordEnabled(int strip, bool) override
        {
            const int track = trackForStrip(strip);
            const bool armed = track >= 0 && (audio.isExternalTrack(track)
                ? audio.getExternalPart(track, audio.getExternalChannel(track)).armed
                : audio.getTrack(track).armed.load());
            te::MackieMCU::trackRecordEnabled(strip, armed);
        }

    private:
        int trackForStrip(int strip) const
        {
            if (owner != nullptr && getEdit() != nullptr)
            {
                auto* track = externalControllerManager.getChannelTrack(owner->getActiveChannels().getStart() + strip);
                if (track != nullptr)
                    for (int i = 0; i < kNumTracks; ++i)
                        if (track == audio.getAudioTrack(i))
                            return i;
            }
            return -1;
        }

        AudioEngine& audio;
    };
}

namespace
{
   #if JUCE_UNIT_TESTS
    constexpr const char* kSettingsName = "Hachi Studio Tests";   // not the user's settings
   #else
    constexpr const char* kSettingsName = "Hachi Studio";
   #endif

    /** With no UI (tests), Tracktion's long tasks (rendering) just run to the end. */
    struct HeadlessBehaviour : AudioUIBehaviour
    {
        void runTaskWithProgressBar(te::ThreadPoolJobWithProgress& task) override
        {
            while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {}
        }
    };
}

AudioEngine::AudioEngine(std::unique_ptr<te::UIBehaviour> ui)
    : engine(kSettingsName, ui != nullptr ? std::move(ui) : std::make_unique<HeadlessBehaviour>(),
             std::make_unique<EngineBehaviour>())
{
    // Tracktion spreads the mix over worker threads. Joining them to the audio device's
    // workgroup tells macOS they serve the audio deadline, so it runs them on the
    // performance cores at full speed, not on efficiency cores, where a song with many
    // plugins misses deadlines and crackles. Set before any Edit plays.
    te::EditPlaybackContext::enableAudioWorkgroup(true);
    if (useSimpleAlsaList())
    {
        LinuxAudioDevices::useSimpleAlsaList(getDeviceManager());
        engine.getDeviceManager().initialise(engine.getEngineBehaviour().shouldOpenAudioInputByDefault()
                                                 ? te::DeviceManager::defaultNumChannelsToOpen : 0,
                                             te::DeviceManager::defaultNumChannelsToOpen);
    }
    engine.getPluginManager().createBuiltInType<MidiOutPlugin>();   // before any Edit is loaded
    engine.getPluginManager().createBuiltInType<MainOutputGate>();
    engine.getPluginManager().createBuiltInType<StripAnalyser>();
    EffectPlugin::registerTypes(engine.getPluginManager());
    setUpInputLayout();
    ensureTrackMidiInputs();
    // Tracktion's start-up asks for a quick MIDI scan and then replaces it with its regular
    // 4-second check, so MIDI devices would only appear after a few seconds. Scan now.
    engine.getDeviceManager().rescanMidiDeviceList();
    auto& controllers = engine.getExternalControllerManager();
    controllers.isVisibleOnControlSurface = [this](const te::Track& track)
    {
        for (const auto& strip : strips)
            if (strip.track == &track)
                return true;
        return false;
    };
    mackie = controllers.addController(new MackieControl(*this));
    refreshMidiActivity();
    getDeviceManager().addChangeListener(this);
    engine.getDeviceManager().addChangeListener(this);   // the input layout (stereo pairs) changed
    lastSampleRate = getSampleRate();

    for (int t = 0; t < kNumTracks; ++t)
    {
        tracks[(size_t) t].name = "Track " + juce::String(t + 1);
        tracks[(size_t) t].colour = kPalette[(size_t) t];
    }

    loopWatcher.tick = [this] { checkLoopWrap(); };
    startTimerHz(30);
}

AudioEngine::~AudioEngine()
{
    stopTimer();
    engine.getExternalControllerManager().shutdown();
    loopWatcher.stopTimer();
    for (auto& a : midiActivity)
        if (auto device = a->device.lock())
            if (auto* physical = dynamic_cast<te::PhysicalMidiInputDevice*>(device.get()))
                physical->removeListener(a.get());
    midiActivity.clear();
    cancelPendingUpdate();
    getDeviceManager().removeChangeListener(this);
    engine.getDeviceManager().removeChangeListener(this);
    jassert(edit == nullptr);   // Project detaches its Edit before it is destroyed
}

double AudioEngine::getSampleRate() const
{
    const auto sr = engine.getDeviceManager().getSampleRate();
    return sr > 0.0 ? sr : 44100.0;
}

int AudioEngine::firstChannelOf(const te::WaveInputDevice& device)
{
    return (int) device.deviceDescription.getDeviceChannelRange().first;
}

namespace
{
    te::WaveInputDevice* findWaveInputForChannel(const std::vector<te::WaveInputDevice*>& devices, int channel)
    {
        for (auto* device : devices)
        {
            if (device->getDeviceType() != te::InputDevice::waveDevice || !device->isEnabled())
                continue;
            const auto range = device->deviceDescription.getDeviceChannelRange();
            if ((juce::uint32) channel >= range.first && (juce::uint32) channel < range.second)
                return device;
        }
        return nullptr;
    }

    auto inputInstanceReferences(te::Edit& edit)
    {
        const auto inputs = edit.getAllInputDevices();
        std::vector<juce::WeakReference<te::InputDeviceInstance>> refs;
        refs.reserve((size_t) inputs.size());
        for (auto* input : inputs)
            refs.emplace_back(input);
        return refs;
    }
}

te::WaveInputDevice* AudioEngine::inputForChannel(int channel) const
{
    return findWaveInputForChannel(engine.getDeviceManager().getWaveInputDevices(), channel);
}

std::vector<AudioEngine::Input> AudioEngine::getInputs() const
{
    std::vector<Input> inputs;
    for (auto* device : engine.getDeviceManager().getWaveInputDevices())
    {
        if (device->getDeviceType() != te::InputDevice::waveDevice || !device->isEnabled())
            continue;
        Input in;
        in.channel = firstChannelOf(*device);
        in.numChannels = (int) device->deviceDescription.getNumChannels();
        in.name = "In " + juce::String(in.channel + 1);
        for (int c = 1; c < in.numChannels; ++c)
            in.name << "/" << (in.channel + c + 1);
        in.label = device->getName();
        inputs.push_back(in);
    }
    std::sort(inputs.begin(), inputs.end(), [](auto& a, auto& b) { return a.channel < b.channel; });
    return inputs;
}

std::vector<AudioEngine::ArmedInputChannel> AudioEngine::getArmedInputChannels() const
{
    std::vector<ArmedInputChannel> result;
    for (const auto& track : tracks)
    {
        if (!track.armed.load() || track.midi.load() || track.inputType.load() == (int) InputType::Mix)
            continue;
        if (auto* input = inputForChannel(track.inputChannel.load()))
            for (const auto& channel : input->getChannels())
            {
                const int index = static_cast<int>(channel.indexInDevice);
                if (std::none_of(result.begin(), result.end(), [index](const auto& entry) { return entry.channel == index; }))
                    result.push_back({ index, track.name + "  ·  In " + juce::String(index + 1) });
            }
    }
    return result;
}

bool AudioEngine::isInputPaired(int firstChannel) const
{
    auto* device = inputForChannel(firstChannel);
    return device != nullptr && firstChannelOf(*device) == firstChannel && device->deviceDescription.getNumChannels() == 2;
}

bool AudioEngine::canPairInputs(int firstChannel) const
{
    if (firstChannel % 2 != 0)
        return false;
    if (isInputPaired(firstChannel))
        return true;
    auto* left = inputForChannel(firstChannel);
    auto* right = inputForChannel(firstChannel + 1);
    return left != nullptr && right != nullptr && left != right
        && left->deviceDescription.getNumChannels() == 1 && right->deviceDescription.getNumChannels() == 1;
}

void AudioEngine::setInputPaired(int firstChannel, bool stereo)
{
    if (!canPairInputs(firstChannel) || isInputPaired(firstChannel) == stereo)
        return;
    if (auto* device = inputForChannel(firstChannel))
        engine.getDeviceManager().setDeviceNumChannels(*device, stereo ? 2u : 1u);
    // Tracktion rebuilds its inputs and tells us through changeListenerCallback.
}

void AudioEngine::setUpInputLayout()
{
    // Tracktion's default groups inputs into stereo pairs. Hachi Studio starts each audio
    // interface as mono channels the first time it's used; after that, whatever pairs
    // the user sets up in Audio Settings are kept (Tracktion saves them per device).
    auto* device = getDeviceManager().getCurrentAudioDevice();
    if (device == nullptr)
        return;
    auto& props = engine.getPropertyStorage().getPropertiesFile();
    auto seen = juce::StringArray::fromLines(props.getValue("hachiInputLayoutDevices"));
    seen.removeEmptyStrings();
    const auto key = device->getTypeName() + ":" + device->getName();
    if (seen.contains(key))
        return;
    seen.add(key);
    props.setValue("hachiInputLayoutDevices", seen.joinIntoString("\n"));
    engine.getDeviceManager().setAllWaveInputsToNumChannels(1);
}

void AudioEngine::normaliseInputChoices()
{
    // After pairing or unpairing, point each track at the first channel of the input that
    // now carries its old channel (a track on In 2 moves to In 1/2, and back to In 1).
    for (auto& p : tracks)
        if (auto* device = inputForChannel(p.inputChannel.load()))
        {
            p.inputChannel = firstChannelOf(*device);
            p.inputType = (int) (device->deviceDescription.getNumChannels() > 1 ? InputType::Stereo : InputType::Mono);
        }
}

te::AudioTrack* AudioEngine::getAudioTrack(int index) const
{
    if (edit == nullptr)
        return nullptr;
    if (juce::isPositiveAndBelow(index, kNumTracks) && strips[(size_t) index].track != nullptr)
        return strips[(size_t) index].track;
    return te::getAudioTracks(*edit)[index];
}

//==============================================================================
void AudioEngine::attachEdit(te::Edit* newEdit, bool freshEdit)
{
    chordPreview.stop();
    detachMeters();
    disarmMidiWrites();
    engine.getExternalControllerManager().detachFromEdit(edit);
    controlSurfaceSelection.deselectAll();
    edit = newEdit;
    analysedContext = nullptr;
    for (auto& s : strips)
    {
        s.track = nullptr;
        s.lowCut = s.highCut = nullptr;
        s.eq = nullptr;
        s.analyser = nullptr;
        s.volume = nullptr;
        s.sends.fill(nullptr);
        s.mainGate = nullptr;
    }
    for (auto& bus : buses)
    {
        bus.track = nullptr;
        bus.volume = nullptr;
        bus.input = nullptr;
    }
    reverb = nullptr;
    if (edit == nullptr)
        return;

    edit->playInStopEnabled = true;   // keeps monitoring and input meters running while stopped
    edit->getTransport().addListener(this);   // the Edit's transport goes with the Edit, so it's never removed
    loopRecord = LoopRecord::Off;
    loopWatcher.stopTimer();
    edit->getTransport().ensureContextAllocated();
    buildStrips();
    for (int t = 0; t < kNumTracks; ++t)
    {
        Pedalboard::upgradeGuitarReverb(*this, t);
        Pedalboard::addMissingStages(*this, t);
    }
    attachMeters();
    pullAll();
    connectMidiOutPlugins();
    for (int t = 0; t < kNumTracks; ++t)
        adoptAutomation(t);
    if (freshEdit)
    {
        for (int t = 0; t < kNumTracks; ++t)
        {
            tracks[(size_t) t].name = "Track " + juce::String(t + 1);
            tracks[(size_t) t].colour = kPalette[(size_t) t];
            tracks[(size_t) t].monitor = (int) MonitorMode::Off;
            tracks[(size_t) t].inputType = (int) InputType::Mono;
            tracks[(size_t) t].inputChannel = 0;
        }
        master.volumeDb = 0.0f;
        countInOn = true;
        playbackCountInOn = false;
        metronomeRecordOnly = false;
        punchOn = false;
        loopOn = false;
        punchIn = 0;
        punchOut = 0;

        // The last track starts as a drum machine, so the Drums button has something to open.
        constexpr int drumTrack = kNumTracks - 1;
        juce::String error;
        if (setInstrument(drumTrack, DrumSampler::xmlTypeName, error) != nullptr)
        {
            auto& drums = tracks[(size_t) drumTrack];
            drums.name = "Drums";
            drums.midi = true;   // written to the track by the sync() below
            drums.monitor = (int) MonitorMode::Auto;
        }
    }
    inputsDirty = true;
    sync();
    updateEffectTempo();
    edit->getUndoManager().clearUndoHistory();   // building the mixer isn't an undoable edit
    updateMackieConnection();
}

void AudioEngine::buildStrips()
{
    edit->ensureNumberOfAudioTracks(kNumTracks + kStereoBusCount);
    auto audioTracks = te::getAudioTracks(*edit);

    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& s = strips[(size_t) t];
        s.track = audioTracks[t];
        auto& list = s.track->pluginList;

        for (auto* p : list.getPlugins())
        {
            if (auto* lp = dynamic_cast<te::LowPassPlugin*>(p))
                (lp->isLowPass() ? s.highCut : s.lowCut) = lp;
            else if (auto* eq = dynamic_cast<te::EqualiserPlugin*>(p))
                s.eq = eq;
            else if (auto* send = dynamic_cast<te::AuxSendPlugin*>(p))
            {
                if (juce::isPositiveAndBelow(send->getBusNumber(), kStereoBusCount))
                    s.sends[(size_t) send->getBusNumber()] = send;
            }
            else if (auto* gate = dynamic_cast<MainOutputGate*>(p))
                s.mainGate = gate;
            else if (auto* analyser = dynamic_cast<StripAnalyser*>(p))
                s.analyser = analyser;
        }
        s.volume = s.track->getVolumePlugin();

        if (s.lowCut == nullptr)
        {
            s.lowCut = insertPlugin<te::LowPassPlugin>(*edit, list, list.indexOf(s.volume));
            s.lowCut->mode = "highpass";
            s.lowCut->frequency->setParameter(20.0f, juce::sendNotification);
            s.lowCut->setEnabled(false);
        }
        if (s.eq == nullptr)
        {
            s.eq = insertPlugin<te::EqualiserPlugin>(*edit, list, list.indexOf(s.volume));
            s.eq->setLowGain(0.0f);
            s.eq->setHighGain(0.0f);
            s.eq->setMidGain2(0.0f);
            s.eq->setMidGain1(0.0f);
            s.eq->setMidFreq1(1000.0f);
        }
        if (s.highCut == nullptr)
        {
            s.highCut = insertPlugin<te::LowPassPlugin>(*edit, list, list.indexOf(s.volume));
            s.highCut->mode = "lowpass";
            s.highCut->frequency->setParameter(20000.0f, juce::sendNotification);
            s.highCut->setEnabled(false);
        }
        if (s.analyser == nullptr)
            s.analyser = insertPlugin<StripAnalyser>(*edit, list, list.indexOf(s.highCut) + 1);
        for (int bus = 0; bus < kStereoBusCount; ++bus)
        {
            auto*& send = s.sends[(size_t) bus];
            if (send == nullptr)
            {
                const auto index = s.mainGate != nullptr ? list.indexOf(s.mainGate) : list.size();
                send = insertPlugin<te::AuxSendPlugin>(*edit, list, index);
                send->busNumber = bus;
                send->setGainDb(0.0f);
                send->setEnabled(false);
            }
        }
        if (s.mainGate == nullptr)
            s.mainGate = insertPlugin<MainOutputGate>(*edit, list, list.size());
    }

    for (int i = 0; i < kStereoBusCount; ++i)
    {
        auto& bus = buses[(size_t) i];
        bus.track = audioTracks[kFirstStereoBus + i];
        bus.volume = bus.track->getVolumePlugin();
        const auto name = "Bus " + juce::String(i + 1);
        bus.track->setName(name);
        edit->setAuxBusName(i, name);
        bus.track->setSoloIsolate(true);
        auto& list = bus.track->pluginList;
        te::ReverbPlugin* oldReverb = nullptr;
        for (auto* plugin : list.getPlugins())
        {
            if (auto* input = dynamic_cast<te::AuxReturnPlugin*>(plugin))
                bus.input = input;
            if (i == 0)
            {
                if (auto* spring = dynamic_cast<SpringReverb*>(plugin))
                    reverb = spring;
                else if (auto* room = dynamic_cast<te::ReverbPlugin*>(plugin))
                    oldReverb = room;
            }
        }
        if (bus.input == nullptr)
        {
            bus.input = insertPlugin<te::AuxReturnPlugin>(*edit, list, 0);
            bus.input->busNumber = i;
        }
        if (i == 0 && reverb == nullptr)
        {
            // Bus 1's reverb is a spring tank, all wet. Songs from before it had Tracktion's
            // reverb there: the spring takes its place and its settings.
            const int at = oldReverb != nullptr ? list.indexOf(oldReverb) : list.indexOf(bus.input) + 1;
            reverb = insertPlugin<SpringReverb>(*edit, list, at);
            reverb->dry->setParameter(0.0f, juce::sendNotification);
            if (oldReverb != nullptr)
            {
                reverb->decay->setParameter(oldReverb->roomSizeValue.get(), juce::sendNotification);
                reverb->tone->setParameter(1.0f - oldReverb->dampValue.get(), juce::sendNotification);
                reverb->wet->setParameter(oldReverb->wetValue.get(), juce::sendNotification);
                reverb->setEnabled(oldReverb->isEnabled());
                oldReverb->deleteFromParent();
            }
        }
    }
}

void AudioEngine::attachMeters()
{
    const auto attach = [](auto& strip)
    {
        if (strip.track != nullptr)
            if (auto* meter = strip.track->getLevelMeterPlugin())
            {
                strip.measurer = &meter->measurer;
                strip.measurer->addClient(strip.meter);
            }
    };
    for (auto& strip : strips) attach(strip);
    for (auto& bus : buses) attach(bus);

    edit->getTransport().ensureContextAllocated();
    if (auto* context = edit->getCurrentPlaybackContext())
    {
        meteredContext = context;
        masterMeasurer = &context->masterLevels;
        masterMeasurer->addClient(masterMeter);
        if (context != analysedContext)
        {
            // Put the loudness tap after everything on the Main output, and rebuild the graph with it.
            analysedContext = context;
            MasterAnalysis::tapMainOutput(*context, masterAnalysis);
            edit->restartPlayback();
        }
    }
}

void AudioEngine::detachMeters()
{
    const auto detach = [](auto& strip)
    {
        if (strip.measurer != nullptr)
            strip.measurer->removeClient(strip.meter);
        strip.measurer = nullptr;
    };
    for (auto& strip : strips) detach(strip);
    for (auto& bus : buses) detach(bus);
    // Only detach from the master meter if its playback context is still the Edit's.
    if (masterMeasurer != nullptr && edit != nullptr && edit->getCurrentPlaybackContext() == meteredContext)
        masterMeasurer->removeClient(masterMeter);
    masterMeasurer = nullptr;
    meteredContext = nullptr;

    // After a device change some of these inputs may have been deleted, so only detach
    // from the ones that still exist. Nothing refers to the clients of deleted inputs.
    const auto current = engine.getDeviceManager().getWaveInputDevices();
    for (auto& [device, client] : inputMeters)
        if (std::find(current.begin(), current.end(), device) != current.end())
            device->levelMeasurer.removeClient(*client);
    inputMeters.clear();
}

//==============================================================================
void AudioEngine::pullAll()
{
    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& s = strips[(size_t) t];
        auto& p = tracks[(size_t) t];
        auto& last = synced[(size_t) t];

        p.name = last.name = s.track->getName().isNotEmpty() ? s.track->getName() : "Track " + juce::String(t + 1);
        const auto colour = s.track->getColour();
        p.colour = last.colour = colour.isTransparent() ? kPalette[(size_t) t] : colour.getARGB();
        p.volumeDb = last.volumeDb = toUiDb(s.volume->getVolumeDb());
        p.pan = last.pan = s.volume->getPan();
        p.mute = last.mute = s.track->isMuted(false);
        p.midi = last.midi = (bool) s.track->state.getProperty(kMidiTrackProperty, false);
        p.solo = last.solo = s.track->isSolo(false);
        p.lowCut = last.lowCut = s.lowCut->isEnabled() ? s.lowCut->frequency->getCurrentValue() : 20.0f;
        p.highCut = last.highCut = s.highCut->isEnabled() ? s.highCut->frequency->getCurrentValue() : 20000.0f;
        p.midFreq = last.midFreq = s.eq->midFreq1->getCurrentValue();
        p.midGainDb = last.midGainDb = s.eq->midGain1->getCurrentValue();
        p.midQ = last.midQ = s.eq->midQ1->getCurrentValue();
        for (size_t bus = 0; bus < s.sends.size(); ++bus)
            p.sendLevels[bus] = last.sendLevels[bus] = sendLevelOf(*s.sends[bus]);
        p.armed = false;

        // The input this track records from, if the Edit already has one assigned.
        for (const auto& ref : inputInstanceReferences(*edit))
            if (auto* instance = ref.get(); instance != nullptr && instance->getTargets().contains(s.track->itemID) && ref != nullptr)
                if (auto* device = dynamic_cast<te::WaveInputDevice*>(&instance->getInputDevice()))
                {
                    p.inputType = (int) (device->deviceDescription.getNumChannels() > 1 ? InputType::Stereo : InputType::Mono);
                    p.inputChannel = firstChannelOf(*device);
                }
    }

    master.volumeDb = syncedMasterVolumeDb = toUiDb(edit->getMasterVolumePlugin()->getVolumeDb());
    for (auto& bus : buses)
    {
        bus.params.volumeDb = bus.syncedVolumeDb = toUiDb(bus.volume->getVolumeDb());
        bus.params.mute = bus.syncedMute = (bool) bus.track->state[kBusMute];
        bus.params.solo = bus.syncedSolo = (bool) bus.track->state[kBusSolo];
    }
    busReverb.room = syncedReverb.room = reverb->decay->getCurrentValue();
    busReverb.damping = syncedReverb.damping = 1.0f - reverb->tone->getCurrentValue();
    busReverb.wet = syncedReverb.wet = reverb->wet->getCurrentValue();

    bpm = syncedBpm = edit->tempoSequence.getTempo(0)->getBpm();
    beatsPerBar = syncedBeatsPerBar = edit->tempoSequence.getTimeSig(0)->numerator.get();
    metronomeOn = syncedClick = edit->clickTrackEnabled.get();
    countInOn = static_cast<bool>(edit->state.getProperty(kRecordCountIn, edit->getCountInMode() != te::Edit::CountIn::none));
    playbackCountInOn = static_cast<bool>(edit->state.getProperty(kPlaybackCountIn, false));
    metronomeRecordOnly = edit->clickTrackRecordingOnly.get();
    punchOn = syncedPunchOn = edit->recordingPunchInOut.get();
    loopOn = syncedLoopOn = edit->getTransport().looping.get() && !punchOn.load();
    const auto loop = edit->getTransport().getLoopRange();
    punchIn = syncedPunchIn = toSamples(loop.getStart());
    punchOut = syncedPunchOut = toSamples(loop.getEnd());
}

void AudioEngine::sync()
{
    if (edit == nullptr || bouncing)
        return;

    updateMidiWrites();
    for (int t = 0; t < kNumTracks; ++t)
        syncTrack(t);
    syncMaster();
    syncTransportSettings();

    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& p = tracks[(size_t) t];
        auto& last = syncedInputs[(size_t) t];
        const InputState now { p.armed.load(), p.monitor.load(), p.inputType.load(), p.inputChannel.load() };
        auto* track = strips[(size_t) t].track;
        if ((now.armed || now.monitor == (int) MonitorMode::On) && track->isFrozen(te::Track::individualFreeze))
        {
            track->unfreeze(te::Track::individualFreeze);
            track->removeFreezePoint();
        }
        if (now.armed != last.armed || now.monitor != last.monitor || now.type != last.type || now.channel != last.channel)
        {
            last = now;
            inputsDirty = true;
        }
    }
    if (inputsDirty)
        applyInputs();
}

void AudioEngine::setTrackMidi(int index, bool midi)
{
    auto& params = getTrack(index);
    if (getState() == State::Recording || params.midi.load() == midi)
        return;
    if (isExternalTrack(index))
    {
        convertExternalTrack(index, midi, false);
        return;
    }
    if (midi && Pedalboard::kind(*this, index) != Pedalboard::Kind::None)
    {
        edit->getUndoManager().beginNewTransaction("Make MIDI track");
        Pedalboard::remove(*this, index);
    }
    if (!midi)
        removeInstrument(index);
    params.armed = false;
    params.midi = midi;
    params.monitor = (int) (midi ? MonitorMode::Auto : MonitorMode::Off);
    sync();
}

void AudioEngine::syncTrack(int t)
{
    auto& s = strips[(size_t) t];
    auto& p = tracks[(size_t) t];
    auto& last = synced[(size_t) t];

    twoWay(p.volumeDb, last.volumeDb, toUiDb(s.volume->getVolumeDb()), [&](float v) { s.volume->setVolumeDb(toEngineDb(v)); });
    twoWay(p.pan, last.pan, s.volume->getPan(), [&](float v) { s.volume->setPan(v); });
    twoWay(p.mute, last.mute, s.track->isMuted(false), [&](bool v) { s.track->setMute(v); });
    twoWay(p.solo, last.solo, s.track->isSolo(false), [&](bool v) { s.track->setSolo(v); });
    const bool wasMidi = last.midi;
    twoWay(p.midi, last.midi, (bool) s.track->state.getProperty(kMidiTrackProperty, false), [&](bool v)
    {
        s.track->state.setProperty(kMidiTrackProperty, v, &edit->getUndoManager());
    });
    if (wasMidi != last.midi)
        inputsDirty = true;

    // A filter only runs while it's switched on, so automating it switches it on.
    if (s.lowCut->frequency->hasAutomationPoints() && !s.lowCut->isEnabled())
        s.lowCut->setEnabled(true);
    if (s.highCut->frequency->hasAutomationPoints() && !s.highCut->isEnabled())
        s.highCut->setEnabled(true);

    const float lowCut = s.lowCut->isEnabled() ? s.lowCut->frequency->getCurrentValue() : 20.0f;
    twoWay(p.lowCut, last.lowCut, lowCut, [&](float v)
    {
        s.lowCut->setEnabled(v > 20.5f);
        s.lowCut->frequency->setParameter(v, juce::sendNotification);
    });
    const float highCut = s.highCut->isEnabled() ? s.highCut->frequency->getCurrentValue() : 20000.0f;
    twoWay(p.highCut, last.highCut, highCut, [&](float v)
    {
        s.highCut->setEnabled(v < 19999.0f);
        s.highCut->frequency->setParameter(v, juce::sendNotification);
    });
    twoWay(p.midFreq, last.midFreq, s.eq->midFreq1->getCurrentValue(), [&](float v) { s.eq->setMidFreq1(v); });
    twoWay(p.midGainDb, last.midGainDb, s.eq->midGain1->getCurrentValue(), [&](float v) { s.eq->setMidGain1(v); });
    twoWay(p.midQ, last.midQ, s.eq->midQ1->getCurrentValue(), [&](float v) { s.eq->setMidQ1(v); });

    // A send is on while its level is above zero. Switching one on or off changes the routing,
    // which can't happen while recording: then the knob goes back.
    for (size_t bus = 0; bus < s.sends.size(); ++bus)
    {
        auto& send = *s.sends[bus];
        if (send.gain->hasAutomationPoints() && !send.isEnabled())
            send.setEnabled(true);
        const float engineLevel = sendLevelOf(send);
        const float uiLevel = p.sendLevels[bus].load();
        auto& lastLevel = last.sendLevels[bus];
        if (differs(uiLevel, lastLevel))
        {
            const bool on = uiLevel > kSendOff;
            if (on != send.isEnabled() && getState() == State::Recording)
            {
                p.sendLevels[bus] = lastLevel = engineLevel;
                continue;
            }
            if (on)
                send.setGainDb(juce::Decibels::gainToDecibels(uiLevel));
            if (on != send.isEnabled())
            {
                send.setEnabled(on);
                KeyedEffect::removeLoopingKeys(*edit);
            }
            lastLevel = uiLevel;
        }
        else if (differs(engineLevel, lastLevel))
        {
            p.sendLevels[bus] = lastLevel = engineLevel;
        }
    }

    // Name and colour are plain members, only ever changed by the UI.
    if (p.name != last.name)
    {
        s.track->setName(p.name);
        last.name = p.name;
    }
    if (p.colour != last.colour)
    {
        s.track->setColour(juce::Colour(p.colour));
        last.colour = p.colour;
    }
}

void AudioEngine::syncMaster()
{
    auto vol = edit->getMasterVolumePlugin();
    twoWay(master.volumeDb, syncedMasterVolumeDb, toUiDb(vol->getVolumeDb()), [&](float v) { vol->setVolumeDb(toEngineDb(v)); });
    for (auto& bus : buses)
    {
        twoWay(bus.params.volumeDb, bus.syncedVolumeDb, toUiDb(bus.volume->getVolumeDb()), [&](float v) { bus.volume->setVolumeDb(toEngineDb(v)); });
        auto& state = bus.track->state;
        twoWay(bus.params.mute, bus.syncedMute, (bool) state[kBusMute], [&](bool v) { state.setProperty(kBusMute, v, nullptr); });
        twoWay(bus.params.solo, bus.syncedSolo, (bool) state[kBusSolo], [&](bool v) { state.setProperty(kBusSolo, v, nullptr); });
    }
    applyBusMuteSolo();
    // The bus's knobs: Decay, Damp (the spring's tone, the other way up) and Wet.
    twoWay(busReverb.room, syncedReverb.room, reverb->decay->getCurrentValue(),
           [&](float v) { reverb->decay->setParameter(v, juce::sendNotification); });
    twoWay(busReverb.damping, syncedReverb.damping, 1.0f - reverb->tone->getCurrentValue(),
           [&](float v) { reverb->tone->setParameter(1.0f - v, juce::sendNotification); });
    twoWay(busReverb.wet, syncedReverb.wet, reverb->wet->getCurrentValue(),
           [&](float v) { reverb->wet->setParameter(v, juce::sendNotification); });
}

void AudioEngine::applyBusMuteSolo()
{
    const bool solo1 = buses[0].syncedSolo, solo2 = buses[1].syncedSolo;
    const bool cascaded = bus1FeedsBus2();

    // A soloed bus keeps its feeds and its way to Main: Bus 1 carries on into a soloed Bus 2,
    // and a soloed Bus 1 is heard through Bus 2, without what else is sent there.
    const std::array cut { solo2 && !solo1 && !cascaded, solo1 && !solo2 && !cascaded };
    for (size_t i = 0; i < buses.size(); ++i)
        if (const bool silent = buses[i].syncedMute || cut[i]; buses[i].track->isMuted(false) != silent)
            buses[i].track->setMute(silent);

    // Switching a return rebuilds the playback graph, so that waits until recording ends.
    const bool bus2TakesSends = !(solo1 && !solo2 && cascaded);
    if (buses[1].input->isEnabled() != bus2TakesSends && getState() != State::Recording)
        buses[1].input->state.setProperty(te::IDs::enabled, bus2TakesSends, nullptr);

    // Tracks are heard only through the soloed bus, unless they're soloed too.
    for (int t = 0; t < kNumTracks; ++t)
        strips[(size_t) t].mainGate->setCutBySolo((solo1 || solo2) && !synced[(size_t) t].solo);
}

AudioEngine::BounceScope::BounceScope(AudioEngine& e, const std::set<int>& sources) : engine(e)
{
    engine.sync();
    engine.bouncing = true;

    auto set = [this](juce::ValueTree tree, const juce::Identifier& property, const juce::var& value)
    {
        const bool had = tree.hasProperty(property);
        restore.push_back([tree, property, had, old = tree[property]]() mutable
        {
            if (had)
                tree.setProperty(property, old, nullptr);
            else
                tree.removeProperty(property, nullptr);
        });
        tree.setProperty(property, value, nullptr);
    };

    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& s = engine.strips[(size_t) t];
        const bool heard = sources.count(t) != 0;
        set(s.track->state, te::IDs::mute, !heard);
        set(s.track->state, te::IDs::solo, false);
        s.mainGate->setCutBySolo(false);
        if (!heard)   // a muted track that keys something would still reach the buses
            for (auto* send : s.sends)
                set(send->state, te::IDs::enabled, false);
    }
    for (auto& bus : engine.buses)
        set(bus.track->state, te::IDs::mute, bus.syncedMute);   // not cut by the other bus's solo
    set(engine.buses[1].input->state, te::IDs::enabled, true);
}

AudioEngine::BounceScope::~BounceScope()
{
    for (auto r = restore.rbegin(); r != restore.rend(); ++r)
        (*r)();
    engine.bouncing = false;
    engine.applyBusMuteSolo();
}

namespace
{
    /** Tracktion's parameters don't go through the undo manager by themselves. */
    class SetParameter : public juce::UndoableAction
    {
    public:
        SetParameter(AudioEngine& e, te::AutomatableParameter& param, float value)
            : engine(e), key(AudioEngine::parameterKey(param)), before(param.getCurrentExplicitValue()), after(value) {}
        bool perform() override { return set(after); }
        bool undo() override { return set(before); }

    private:
        bool set(float value)
        {
            if (auto* param = engine.findParameter(key))
                param->setParameter(value, juce::sendNotification);
            return true;
        }
        AudioEngine& engine;
        const juce::String key;
        const float before, after;
    };
}

void AudioEngine::flattenTrack(int track)
{
    if (edit == nullptr || !juce::isPositiveAndBelow(track, kNumTracks))
        return;
    auto& um = edit->getUndoManager();
    auto& s = strips[(size_t) track];
    auto& p = tracks[(size_t) track];

    clearLanes(track, um);
    Pedalboard::remove(*this, track);
    auto unwanted = getInserts(track);
    if (auto* instrument = getInstrument(track))
        unwanted.push_back(instrument);
    if (auto* out = getMidiOutPlugin(track))
        unwanted.push_back(out);
    for (auto* plugin : unwanted)
    {
        edit->flushPluginStateIfNeeded(*plugin);   // so undo brings it back as it was
        plugin->deleteFromParent();
    }

    if (p.midi.load())
    {
        p.armed = false;
        p.monitor = (int) MonitorMode::Off;
        s.track->state.setProperty(kMidiTrackProperty, false, &um);
    }
    const auto set = [&](te::AutomatableParameter& param, float value)
    {
        um.perform(new SetParameter(*this, param, value));
    };
    s.lowCut->setEnabled(false);
    set(*s.lowCut->frequency, 20.0f);
    s.highCut->setEnabled(false);
    set(*s.highCut->frequency, 20000.0f);
    set(*s.eq->midGain1, 0.0f);
    set(*s.eq->midQ1, 0.5f);
    set(*s.volume->volParam, te::decibelsToVolumeFaderPosition(0.0f));
    set(*s.volume->panParam, 0.0f);
    for (auto* send : s.sends)
        send->setEnabled(false);
    s.mainGate->setOpen(true);
    setMuteUndoably(track, false);
    inputsDirty = true;
}

void AudioEngine::setMuteUndoably(int track, bool muted)
{
    auto* t = getAudioTrack(track);
    if (t == nullptr)
        return;
    // Tracktion's setters don't go through the undo manager.
    auto& um = edit->getUndoManager();
    t->state.setProperty(te::IDs::mute, muted, &um);
    t->state.setProperty(te::IDs::solo, false, &um);
}

bool AudioEngine::hasTrackRoute(int track, Route route) const
{
    if (edit == nullptr || !juce::isPositiveAndBelow(track, kNumTracks))
        return false;
    const auto& strip = strips[(size_t) track];
    if (route == Route::Main)
        return strip.mainGate->isOpen();
    return strip.sends[(size_t) route - 1]->isEnabled();
}

void AudioEngine::setTrackRoute(int track, Route route, bool enabled)
{
    if (edit == nullptr || !juce::isPositiveAndBelow(track, kNumTracks)
        || getState() == State::Recording || hasTrackRoute(track, route) == enabled)
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Change channel routing");
    auto& strip = strips[(size_t) track];
    if (route == Route::Main)
        strip.mainGate->setOpen(enabled);
    else
        strip.sends[(size_t) route - 1]->setEnabled(enabled);
    KeyedEffect::removeLoopingKeys(*edit);
    undo.beginNewTransaction();
}

bool AudioEngine::bus1FeedsBus2() const
{
    return edit != nullptr && buses[0].track->getOutput().getDestinationTrack() == buses[1].track;
}

void AudioEngine::setBus1FeedsBus2(bool toBus2)
{
    if (edit == nullptr || getState() == State::Recording || bus1FeedsBus2() == toBus2)
        return;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Route Bus 1");
    auto& output = buses[0].track->getOutput();
    if (toBus2)
        output.setOutputToTrack(buses[1].track);
    else
        output.setOutputToDefaultDevice(false);
    KeyedEffect::removeLoopingKeys(*edit);
    undo.beginNewTransaction();
}

bool AudioEngine::isBusReverbEnabled() const
{
    return reverb != nullptr && reverb->isEnabled();
}

void AudioEngine::setBusReverbEnabled(bool enabled)
{
    if (reverb == nullptr || isBusReverbEnabled() == enabled)
        return;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(enabled ? "Enable Bus 1 reverb" : "Bypass Bus 1 reverb");
    reverb->setEnabled(enabled);
    undo.beginNewTransaction();
}

void AudioEngine::syncTransportSettings()
{
    auto* tempo = edit->tempoSequence.getTempo(0);
    if (std::abs(bpm.load() - syncedBpm) > 1.0e-6)
    {
        syncedBpm = bpm.load();
        tempo->setBpm(syncedBpm);
        updateEffectTempo();
    }
    else if (std::abs(tempo->getBpm() - syncedBpm) > 1.0e-6)
    {
        bpm = syncedBpm = tempo->getBpm();
        updateEffectTempo();
    }

    auto* sig = edit->tempoSequence.getTimeSig(0);
    if (beatsPerBar.load() != syncedBeatsPerBar)
    {
        syncedBeatsPerBar = beatsPerBar.load();
        sig->numerator = syncedBeatsPerBar;
    }
    else if (sig->numerator.get() != syncedBeatsPerBar)
    {
        beatsPerBar = syncedBeatsPerBar = sig->numerator.get();
    }

    if (!edit->state.hasProperty(kRecordCountIn) || static_cast<bool>(edit->state[kRecordCountIn]) != countInOn.load())
        edit->state.setProperty(kRecordCountIn, countInOn.load(), nullptr);
    if (static_cast<bool>(edit->state.getProperty(kPlaybackCountIn, false)) != playbackCountInOn.load())
        edit->state.setProperty(kPlaybackCountIn, playbackCountInOn.load(), nullptr);
    if (edit->clickTrackRecordingOnly.get() != metronomeRecordOnly.load())
        edit->clickTrackRecordingOnly = metronomeRecordOnly.load();

    if (metronomeOn.load() != syncedClick)
    {
        syncedClick = metronomeOn.load();
        edit->clickTrackEnabled = syncedClick;
        edit->clickTrackEmphasiseBars = true;
    }
    if (punchOn.load() != syncedPunchOn)
    {
        syncedPunchOn = punchOn.load();
        edit->recordingPunchInOut = syncedPunchOn;
    }
    auto& transport = edit->getTransport();
    if (loopOn.load() != syncedLoopOn)
    {
        syncedLoopOn = loopOn.load();
        transport.looping = syncedLoopOn && hasRange();
    }
    else if (transport.looping.get() != syncedLoopOn)
    {
        loopOn = syncedLoopOn = transport.looping.get();
    }
    if (punchIn.load() != syncedPunchIn || punchOut.load() != syncedPunchOut)
    {
        syncedPunchIn = punchIn.load();
        syncedPunchOut = punchOut.load();
        if (syncedPunchOut > syncedPunchIn)
            edit->getTransport().setLoopRange({ toTime(syncedPunchIn), toTime(syncedPunchOut) });
    }
}

namespace
{
    const juce::Identifier kMidiInProperty { "hachiMidiIn" };
    const juce::Identifier kMidiChannelProperty { "hachiMidiChannel" };
    const juce::Identifier externalTrackID { "hachiExternalMidi" }, externalChannelID { "hachiExternalChannel" };
    const juce::Identifier externalOwnerID { "hachiExternalOwner" }, incomingChannelID { "hachiExternalIncomingChannel" };

    juce::String externalMidiInputName(int track, int channel)
    {
        return "Hachi Studio External " + juce::String(track + 1) + " Channel " + juce::String(channel);
    }


    /** Each MIDI track records from its own virtual input, which picks the device and channel. */
    juce::String trackMidiInputName(int track) { return "Hachi Studio Track " + juce::String(track + 1); }
}

void AudioEngine::applyInputs()
{
    inputsDirty = false;
    // This getter dispatches pending hardware updates, which can replace the playback
    // context and destroy all of its input instances. Call it before taking any instance refs.
    const auto waveInputs = engine.getDeviceManager().getWaveInputDevices();
    edit->getTransport().ensureContextAllocated();

    struct Destination { te::AudioTrack* lane; bool armed; MonitorMode monitor; };
    std::map<te::InputDevice*, Destination> externalInputs;
    auto& dm = engine.getDeviceManager();
    juce::StringArray newDevices;
    const auto devices = dm.getMidiInDevices();
    for (int t = 0; t < kNumTracks; ++t)
    {
        if (!isExternalTrack(t))
        {
            if (isTrackMidi(t))
                configureTrackMidiInput(t);
            continue;
        }

        for (int ch = 1; ch <= kExternalParts; ++ch)
            if (externalPartReceivesInput(t, ch))
            {
                const auto name = externalMidiInputName(t, ch);
                if (std::none_of(devices.begin(), devices.end(), [&](const auto& d) { return d->getName() == name; }))
                {
                    if (dm.createVirtualMidiDevice(name).wasOk())
                        newDevices.add(name);
                }
            }
    }

    if (!newDevices.isEmpty())
    {
        dm.dispatchPendingUpdates();
        edit->getTransport().ensureContextAllocated();
    }

    const auto midiDevices = dm.getMidiInDevices();
    for (int t = 0; t < kNumTracks; ++t)
        if (isExternalTrack(t))
        {
            const auto monitor = (MonitorMode) tracks[(size_t) t].monitor.load();
            const bool byChannel = recordsByIncomingChannel(t);
            for (int ch = 1; ch <= kExternalParts; ++ch)
            {
                if (!externalPartReceivesInput(t, ch))
                    continue;
                auto* lane = getExternalPartTrack(t, ch);
                if (lane == nullptr)
                    continue;
                const auto name = externalMidiInputName(t, ch);
                const auto entry = std::find_if(midiDevices.begin(), midiDevices.end(),
                                                [&](const auto& device) { return device->getName() == name; });
                if (entry == midiDevices.end())
                    continue;
                auto* device = dynamic_cast<te::VirtualMidiInputDevice*>(entry->get());
                if (device == nullptr)
                    continue;
                if (!device->isEnabled())
                    device->setEnabled(true);
                const auto settings = getExternalPart(t, ch);
                juce::StringArray sources;
                for (const auto& source : midiDevices)
                    if (source->getDeviceType() == te::InputDevice::physicalMidiDevice
                        && (settings.source.isEmpty() || source->getName() == settings.source))
                        sources.add(source->getDeviceID());
                if (device->getMIDIInputSourceDevices() != sources)
                    device->setMIDIInputSourceDevices(sources);
                device->setChannelToUse(ch);
                device->recordToNoteAutomation = false;
                for (int inputChannel = 1; inputChannel <= kExternalParts; ++inputChannel)
                    device->setChannelAllowed(inputChannel, !byChannel || inputChannel == ch);
                device->mergeRecordings = !settings.replace;
                device->replaceExistingClips = settings.replace;
                externalInputs.emplace(device, Destination { lane, settings.armed, monitor });
            }
        }

    for (const auto& ref : inputInstanceReferences(*edit))
    {
        auto* instance = ref.get();
        if (instance == nullptr)
            continue;
        auto& device = instance->getInputDevice();
        const bool isWave = device.getDeviceType() == te::InputDevice::waveDevice;
        const bool isMidi = device.isMidi();
        if (!isWave && !isMidi)
            continue;

        std::vector<Destination> wanted;
        if (auto it = externalInputs.find(&device); it != externalInputs.end())
            wanted.push_back(it->second);

        for (int t = 0; t < kNumTracks; ++t)
        {
            auto& p = tracks[(size_t) t];
            if (isExternalTrack(t))
                continue;
            auto* own = p.midi.load() ? trackMidiInput(t) : nullptr;
            const bool wants = p.midi.load()
                                   ? (own != nullptr ? &device == own
                                                     : device.getDeviceType() == te::InputDevice::physicalMidiDevice)
                                   : isWave && p.inputType.load() != (int) InputType::Mix
                                         && findWaveInputForChannel(waveInputs, p.inputChannel.load()) == &device;
            if (wants)
                wanted.push_back({ strips[(size_t) t].track, p.armed.load(), (MonitorMode) p.monitor.load() });
        }

        const auto targets = instance->getTargets();
        for (auto id : targets)
        {
            if (ref == nullptr)
                break;
            if (std::none_of(wanted.begin(), wanted.end(), [&](const Destination& d) { return d.lane->itemID == id; }))
                [[maybe_unused]] auto r = instance->removeTarget(id, nullptr);
        }

        bool anyOn = false, anyAuto = false;
        for (const auto& destination : wanted)
        {
            if (ref == nullptr)
                break;
            anyOn = anyOn || destination.monitor == MonitorMode::On;
            anyAuto = anyAuto || destination.monitor == MonitorMode::Auto;
            const auto id = destination.lane->itemID;
            if (!targets.contains(id))
                [[maybe_unused]] auto r = instance->setTarget(id, false, nullptr);
            if (ref != nullptr)
                instance->setRecordingEnabled(id, destination.armed);
        }

        if (ref != nullptr)
            device.setMonitorMode(anyOn ? te::InputDevice::MonitorMode::on
                                  : anyAuto ? te::InputDevice::MonitorMode::automatic
                                            : te::InputDevice::MonitorMode::off);
    }
}

//==============================================================================
std::vector<te::Plugin*> AudioEngine::getInserts(int track) const
{
    std::vector<te::Plugin*> inserts;
    getInserts(track, inserts);
    return inserts;
}

void AudioEngine::getInserts(int track, std::vector<te::Plugin*>& inserts) const
{
    inserts.clear();
    if (edit == nullptr)
        return;
    if (track == kMasterBus)
    {
        auto volume = edit->getMasterVolumePlugin();
        for (auto* p : edit->getMasterPluginList())
            if (p != volume.get() && dynamic_cast<te::LevelMeterPlugin*>(p) == nullptr)
                inserts.push_back(p);
        return;
    }
    if (juce::isPositiveAndBelow(track - kFirstStereoBus, kStereoBusCount))
    {
        const auto& bus = buses[(size_t) (track - kFirstStereoBus)];
        for (auto* p : bus.track->pluginList)
            if (p != bus.input && p != reverb && p != bus.volume && dynamic_cast<te::LevelMeterPlugin*>(p) == nullptr)
                inserts.push_back(p);
        return;
    }
    auto& s = strips[(size_t) track];
    if (s.track == nullptr)
        return;

    auto* instrument = getInstrument(track);
    for (auto* p : s.track->pluginList)
        if (!Pedalboard::owns(*p) && p != s.lowCut && p != s.eq && p != s.highCut && p != s.analyser && p != s.volume && p != s.mainGate && p != instrument
            && std::find(s.sends.begin(), s.sends.end(), p) == s.sends.end()
            && dynamic_cast<te::LevelMeterPlugin*>(p) == nullptr && dynamic_cast<MidiOutPlugin*>(p) == nullptr
            && dynamic_cast<te::FreezePointPlugin*>(p) == nullptr)
            inserts.push_back(p);
}

te::Plugin::Ptr AudioEngine::loadPlugin(const juce::PluginDescription& description, juce::String& error)
{
    // Tracktion finds a plugin's binary through the scanned list, so make sure it's there.
    if (getKnownPlugins().getTypeForIdentifierString(description.createIdentifierString()) == nullptr)
        getKnownPlugins().addType(description);

    auto plugin = edit->getPluginCache().createNewPlugin(te::ExternalPlugin::xmlTypeName, description);
    auto* external = dynamic_cast<te::ExternalPlugin*>(plugin.get());
    if (external == nullptr || (external->getAudioPluginInstance() == nullptr && !external->isInitialisingAsync()))
    {
        error = description.name + " couldn't be loaded";
        if (external != nullptr && external->getLoadError().isNotEmpty())
            error << ": " << external->getLoadError();
        return {};
    }
    return plugin;
}

SpectrumTap* AudioEngine::getTrackSpectrum(int index) const
{
    if (edit == nullptr || !juce::isPositiveAndBelow(index, kNumTracks) || strips[(size_t) index].analyser == nullptr)
        return nullptr;
    return &strips[(size_t) index].analyser->tap;
}

te::Plugin* AudioEngine::getInstrument(int track) const
{
    auto& s = strips[(size_t) track];
    if (s.track == nullptr)
        return nullptr;
    for (auto* p : s.track->pluginList)
        if (p->isSynth())
            return p;
    return nullptr;
}

int AudioEngine::midiEffectsEnd(int track) const
{
    auto& list = strips[(size_t) track].track->pluginList;
    int i = 0;
    while (i < list.size())
        if (auto* e = dynamic_cast<EffectPlugin*>(list[i]); e != nullptr && e->getKind() == EffectPlugin::Kind::MidiEffect)
            ++i;
        else
            break;
    return i;
}

te::Plugin* AudioEngine::setInstrument(int track, const juce::String& instrumentType, juce::String& error)
{
    if (edit == nullptr)
    {
        error = "There's no project open.";
        return nullptr;
    }
    auto type = EffectPlugin::findType(instrumentType);
    if (!type || type->kind != EffectPlugin::Kind::Instrument)
    {
        error = "Hachi Studio doesn't have an instrument called " + instrumentType.quoted() + ".";
        return nullptr;
    }
    auto plugin = edit->getPluginCache().createNewPlugin(instrumentType, {});
    if (auto* effect = dynamic_cast<EffectPlugin*>(plugin.get()))
        effect->setTempo(bpm.load());
    if (auto* drums = dynamic_cast<DrumSampler*>(plugin.get()))
        drums->loadFactoryKit(DrumSampler::FactoryKit::acoustic);
    return placeInstrument(track, plugin);
}

te::Plugin* AudioEngine::setInstrument(int track, const juce::PluginDescription& description, juce::String& error)
{
    if (edit == nullptr)
    {
        error = "There's no project open.";
        return nullptr;
    }
    auto plugin = loadPlugin(description, error);
    if (plugin == nullptr)
        return nullptr;
    return placeInstrument(track, plugin);
}

te::Plugin* AudioEngine::placeInstrument(int track, te::Plugin::Ptr plugin)
{
    edit->getUndoManager().beginNewTransaction("Set instrument " + plugin->getName());
    if (auto* old = getInstrument(track))
    {
        PluginModulation::remove(*old);
        old->deleteFromParent();
    }
    // After the MIDI effects and the MIDI Out plugin, if there is one: they see the notes first.
    auto& list = strips[(size_t) track].track->pluginList;
    auto* midiOut = getMidiOutPlugin(track);
    list.insertPlugin(plugin, midiOut != nullptr ? list.indexOf(midiOut) + 1 : midiEffectsEnd(track), nullptr);
    return plugin.get();
}

void AudioEngine::removeInstrument(int track)
{
    if (auto* instrument = getInstrument(track))
        removeInsert(*instrument);
}

std::vector<AudioEngine::AutomationTarget> AudioEngine::getAutomationTargets(int track) const
{
    std::vector<AutomationTarget> targets;
    auto& s = strips[(size_t) track];
    if (s.track == nullptr)
        return targets;

    auto add = [&targets](te::AutomatableParameter* param, const juce::String& name, const juce::String& group)
    {
        if (param == nullptr)
            return;
        targets.push_back({ param, name, group,
                            juce::String((juce::int64) param->getOwnerID().getRawID()) + "/" + param->paramID });
    };

    add(s.volume->volParam.get(), "Volume", "Mixer");
    add(s.volume->panParam.get(), "Pan", "Mixer");
    add(s.sends[0]->gain.get(), "Bus 1 Send", "Mixer");
    add(s.sends[1]->gain.get(), "Bus 2 Send", "Mixer");
    add(s.lowCut->frequency.get(), "Low Cut", "Mixer");
    add(s.highCut->frequency.get(), "High Cut", "Mixer");
    add(s.eq->midFreq1.get(), "EQ Freq", "Mixer");
    add(s.eq->midGain1.get(), "EQ Gain", "Mixer");
    add(s.eq->midQ1.get(), "EQ Q", "Mixer");
    if (Pedalboard::kind(*this, track) != Pedalboard::Kind::None)
    {
        const auto pedals = Pedalboard::pedals(*this, track);
        if (auto* filter = pedals[0])
            add(Pedalboard::parameter(*filter, "boardPreset"), "Preset", "Pedalboard");
        auto addStage = [&](EffectPlugin* stage, const juce::String& name)
        {
            if (stage)
                for (const auto& control : stage->getControls())
                    if (control.param->paramID != "boardPreset")
                        add(control.param, control.param->getParameterName(), name);
        };
        addStage(Pedalboard::gate(*this, track), "Noise Gate");
        const char* names[] = { "QUACK", "SQUEEZE", "VOLT", "TIDAL", "ORBIT",
                                Pedalboard::kind(*this, track) == Pedalboard::Kind::Bass ? "BRICK" : "HALL" };
        for (size_t i = 0; i < pedals.size(); ++i)
            addStage(pedals[i], names[i]);
        addStage(Pedalboard::cabinet(*this, track), "Cabinet");
        addStage(Pedalboard::mixEq(*this, track), "Mix EQ");
    }

    std::vector<te::Plugin*> plugins;
    if (auto* instrument = getInstrument(track))
        plugins.push_back(instrument);
    for (auto* p : getInserts(track))
        plugins.push_back(p);
    for (auto* plugin : plugins)
        for (auto* param : plugin->getAutomatableParameters())
            add(param, param->getParameterName(), plugin->getName());
    return targets;
}

te::AutomatableParameter* AudioEngine::findAutomationTarget(int track, const juce::String& key) const
{
    if (key.isEmpty())
        return nullptr;
    for (auto& target : getAutomationTargets(track))
        if (target.key == key)
            return target.param;
    return nullptr;
}

//==============================================================================
// MIDI assign
namespace
{
    const juce::Identifier kAssignments { "HACHI_MIDI_ASSIGN" }, kAssignment { "ASSIGN" },
                           kParamProp { "param" }, kChannelProp { "channel" }, kControllerProp { "cc" };
}

juce::String AudioEngine::parameterKey(te::AutomatableParameter& param)
{
    return juce::String((juce::int64) param.getOwnerID().getRawID()) + "/" + param.paramID;
}

te::AutomatableParameter* AudioEngine::findParameter(const juce::String& key) const
{
    if (edit == nullptr || key.isEmpty())
        return nullptr;
    for (int t = 0; t < kNumTracks; ++t)
        if (auto* param = findAutomationTarget(t, key))
            return param;
    for (auto* plugin : getInserts(kMasterBus))
        for (auto* param : plugin->getAutomatableParameters())
            if (parameterKey(*param) == key)
                return param;
    return nullptr;
}

std::vector<AudioEngine::MidiAssignment> AudioEngine::getMidiAssignments() const
{
    std::vector<MidiAssignment> out;
    if (edit == nullptr)
        return out;
    for (const auto& v : edit->state.getChildWithName(kAssignments))
        out.push_back({ v[kParamProp].toString(), juce::jlimit(1, 16, (int) v[kChannelProp]),
                        juce::jlimit(0, 127, (int) v[kControllerProp]),
                        (bool) v.getProperty("touchWrite", false) ? MidiWriteMode::Touch : MidiWriteMode::Latch });
    return out;
}

std::optional<AudioEngine::MidiAssignment> AudioEngine::getMidiAssignment(const juce::String& key) const
{
    if (edit != nullptr && key.isNotEmpty())
        for (const auto& v : edit->state.getChildWithName(kAssignments))
            if (v[kParamProp].toString() == key)
                return MidiAssignment { key, juce::jlimit(1, 16, (int) v[kChannelProp]),
                    juce::jlimit(0, 127, (int) v[kControllerProp]),
                    (bool) v.getProperty("touchWrite", false) ? MidiWriteMode::Touch : MidiWriteMode::Latch };
    return std::nullopt;
}

void AudioEngine::assignMidi(const juce::String& key, int channel, int controller, MidiWriteMode writeMode)
{
    if (edit == nullptr || key.isEmpty())
        return;
    auto* um = &edit->getUndoManager();
    um->beginNewTransaction("MIDI assign");
    auto list = edit->state.getOrCreateChildWithName(kAssignments, um);
    // One controller per parameter, one parameter per controller.
    for (int i = list.getNumChildren(); --i >= 0;)
    {
        auto v = list.getChild(i);
        if (v[kParamProp].toString() == key || ((int) v[kChannelProp] == channel && (int) v[kControllerProp] == controller))
            list.removeChild(i, um);
    }
    juce::ValueTree v(kAssignment);
    v.setProperty(kParamProp, key, nullptr);
    v.setProperty(kChannelProp, channel, nullptr);
    v.setProperty(kControllerProp, controller, nullptr);
    v.setProperty("touchWrite", writeMode == MidiWriteMode::Touch, nullptr);
    list.appendChild(v, um);
    um->beginNewTransaction();
}

void AudioEngine::removeMidiAssignment(const juce::String& key)
{
    if (edit == nullptr)
        return;
    auto list = edit->state.getChildWithName(kAssignments);
    auto* um = &edit->getUndoManager();
    um->beginNewTransaction("Remove MIDI assign");
    for (int i = list.getNumChildren(); --i >= 0;)
        if (list.getChild(i)[kParamProp].toString() == key)
            list.removeChild(i, um);
    um->beginNewTransaction();
}

void AudioEngine::queueController(int channel, int controller, int value)
{
    if (controllerQueue.try_push(std::array<int, 3> { channel, controller, value }))
        triggerAsyncUpdate();
}

void AudioEngine::handleAsyncUpdate()
{
    std::array<int, 3> event;
    for (int i = 0; i < 4096 && controllerQueue.try_pop(event); ++i)
    {
        const auto [channel, controller, value] = event;
        if (onMidiLearn)
            onMidiLearn(channel, controller);
        else
            handleController(channel, controller, value);
    }
    if (!controllerQueue.empty())
        triggerAsyncUpdate();
}

std::optional<AudioEngine::MidiWritePreview> AudioEngine::getMidiWritePreview(const juce::String& key) const
{
    const auto it = midiWrites.find(key);
    if (it == midiWrites.end() || it->second.points.empty())
        return std::nullopt;
    const auto& write = it->second;
    return MidiWritePreview { write.start, write.lastPosition, write.points };
}

bool AudioEngine::isMidiLaneArmed(const juce::String& key) const
{
    return midiWrites.contains(key);
}

void AudioEngine::setMidiLaneArmed(int track, int lane, bool armed)
{
    const auto key = getLaneKey(track, lane);
    if (const auto existing = midiWrites.find(key); existing != midiWrites.end())
    {
        if (!armed)
        {
            updateMidiWrites();
            if (const auto current = midiWrites.find(key); current != midiWrites.end())
            {
                finishMidiWrite(current->second);
                midiWrites.erase(current);
            }
        }
        return;
    }
    if (armed)
        if (const auto assignment = getMidiAssignment(key))
        {
            MidiWrite write;
            write.track = track;
            write.lane = lane;
            write.assignment = *assignment;
            midiWrites.emplace(key, std::move(write));
            midiWriteWasRolling = getState() != State::Stopped;
        }
}

void AudioEngine::finishMidiWrite(MidiWrite& write)
{
    if (write.param == nullptr)
        return;
    auto& param = *write.param;
    param.resetRecordingStatus();
    if (edit != nullptr && getLaneTarget(write.track, write.lane) == &param && !write.points.empty())
    {
        // Retain the last received value through the end of the pass.
        const double end = std::max(write.start + 0.00002, write.lastPosition + 0.00001);
        write.points.push_back({ end - write.start, write.points.back().value, 0.f });
        auto& undo = edit->getUndoManager();
        undo.beginNewTransaction("Record MIDI automation");
        Automation::replaceRange(param, write.start, end, write.points, write.original, undo);
        undo.beginNewTransaction();
        edit->markAsChanged();
    }
    write.param = nullptr;
    write.points.clear();
}

void AudioEngine::disarmMidiWrites()
{
    for (auto& [key, write] : midiWrites)
        finishMidiWrite(write);
    midiWrites.clear();
    midiWriteWasRolling = false;
}

bool AudioEngine::updateMidiWrites()
{
    const bool rolling = getState() != State::Stopped;
    if (!rolling && midiWriteWasRolling)
        disarmMidiWrites();
    midiWriteWasRolling = rolling;
    if (edit == nullptr || midiWrites.empty())
        return rolling;

    const double position = std::max(0.0, edit->getTransport().getPosition().inSeconds());
    const double now = juce::Time::getMillisecondCounterHiRes();
    for (auto it = midiWrites.begin(); it != midiWrites.end();)
    {
        auto& write = it->second;
        const auto assigned = getMidiAssignment(it->first);
        if (getLaneKey(write.track, write.lane) != it->first || !assigned
            || (write.param != nullptr && getLaneTarget(write.track, write.lane) != write.param.get())
            || assigned->channel != write.assignment.channel || assigned->controller != write.assignment.controller
            || assigned->writeMode != write.assignment.writeMode)
        {
            finishMidiWrite(write);
            it = midiWrites.erase(it);
            continue;
        }
        if (rolling && write.param != nullptr)
        {
            if (position < write.lastPosition)
            {
                // End this pass at the wrap, then keep writing from the loop start.
                const bool wraps = loopOn.load() && hasRange();
                const auto param = write.param;
                const float value = write.points.back().value;
                if (wraps)
                    write.lastPosition = toTime(punchOut.load()).inSeconds();
                finishMidiWrite(write);
                if (wraps && write.assignment.writeMode == MidiWriteMode::Latch)
                {
                    write.param = param;
                    write.original = param->getCurrentBaseValue();
                    write.start = toTime(punchIn.load()).inSeconds();
                    write.lastPosition = position;
                    write.points.push_back({ 0.0, value, 0.f });
                    param->startRecordingStatus();
                }
            }
            else
            {
                write.lastPosition = position;
                if (write.assignment.writeMode == MidiWriteMode::Touch && now - write.lastMessageMs >= 350.0)
                    finishMidiWrite(write);
            }
        }
        ++it;
    }
    return rolling;
}

void AudioEngine::handleController(int channel, int controller, int value)
{
    const bool rolling = updateMidiWrites();
    const float normalised = juce::jlimit(0.0f, 1.0f, (float) value / 127.0f);
    for (const auto& assignment : getMidiAssignments())
    {
        if (assignment.channel != channel || assignment.controller != controller)
            continue;
        auto* param = findParameter(assignment.key);
        if (param == nullptr)
            continue;
        if (const auto it = midiWrites.find(assignment.key); rolling && it != midiWrites.end())
        {
            auto& write = it->second;
            const double position = std::max(0.0, edit->getTransport().getPosition().inSeconds());
            if (write.param == nullptr)
            {
                write.param = param;
                write.original = param->getCurrentBaseValue();
                write.start = position;
                param->startRecordingStatus();
            }
            write.lastPosition = position;
            write.lastMessageMs = juce::Time::getMillisecondCounterHiRes();
            param->setNormalisedParameter(normalised, juce::sendNotification);
            const auto point = Automation::RangePoint { position - write.start, param->getCurrentBaseValue(), 0.f };
            if (!write.points.empty())
            {
                const auto previous = write.points.back();
                if (point.offset <= previous.offset + 0.000001)
                {
                    write.points.back().value = point.value;
                    continue;
                }
                if (point.value == previous.value)
                    continue;
                // Preserve the held value across pauses between gestures.
                if (point.offset - previous.offset > 0.05)
                    write.points.push_back({ point.offset - 0.01, previous.value, 0.f });
            }
            write.points.push_back(point);
        }
        else
        {
            // During Read, the lane's existing automation owns the control.
            if (rolling && param->hasAutomationPoints())
            {
                bool hasLane = false;
                for (int track = 0; track < kNumTracks && !hasLane; ++track)
                    hasLane = findLane(track, assignment.key) >= 0;
                if (hasLane)
                    continue;
            }
            param->setNormalisedParameter(normalised, juce::sendNotification);
        }
    }
}

//==============================================================================
// MIDI devices

juce::String AudioEngine::getMackiePort(bool input) const
{
    return engine.getPropertyStorage().getPropertyItem(
        input ? te::SettingID::externControlIn : te::SettingID::externControlOut, mackie->getName()).toString();
}

void AudioEngine::setMackiePort(bool input, const juce::String& name)
{
    if (input)
        mackie->setMidiInputDevice(0, name);
    else
        mackie->setBackChannelDevice(0, name);
    updateMackieConnection();
}

void AudioEngine::updateMackieConnection()
{
    auto& controllers = engine.getExternalControllerManager();
    const bool inputAvailable = mackie->getMidiInputDevice(0).isNotEmpty();
    // Tracktion caches input availability. Refresh it when the configured port reappears or disappears.
    if (inputAvailable != mackie->isEnabled())
        mackie->setMidiInputDevice(0, getMackiePort(true));

    if (edit != nullptr && inputAvailable)
    {
        if (!controllers.isAttachedToEdit(edit))
        {
            controllers.setCurrentEdit(edit, &controlSurfaceSelection);
            controllers.updateAllDevices();
        }
    }
    else
    {
        controllers.setCurrentEdit(nullptr, nullptr);
        // The manager only notifies active controllers, so clear a disconnected surface explicitly.
        mackie->currentEditChanged(nullptr);
        mackie->currentSelectionManagerChanged(nullptr);
    }
}

std::vector<std::shared_ptr<te::MidiInputDevice>> AudioEngine::physicalMidiInputs() const
{
    std::vector<std::shared_ptr<te::MidiInputDevice>> inputs;
    for (auto& device : engine.getDeviceManager().getMidiInDevices())
        if (device->getDeviceType() == te::InputDevice::physicalMidiDevice)
            inputs.push_back(device);
    return inputs;
}

std::vector<AudioEngine::MidiInput> AudioEngine::getMidiInputs() const
{
    std::vector<MidiInput> inputs;
    for (auto& device : physicalMidiInputs())
    {
        MidiInput in { device->getName(), device->isEnabled(), 0.0 };
        for (auto& a : midiActivity)
            if (a->name == device->getName())
                in.lastActivityMs = a->lastMs.load();
        inputs.push_back(in);
    }
    return inputs;
}

void AudioEngine::setMidiInputEnabled(int inputIndex, bool enabled)
{
    const auto inputs = physicalMidiInputs();
    if (inputIndex >= 0 && inputIndex < (int) inputs.size())
        inputs[(size_t) inputIndex]->setEnabled(enabled);   // Tracktion rescans and tells us
}

void AudioEngine::refreshMidiActivity()
{
    std::vector<std::unique_ptr<MidiActivity>> next;
    for (auto& device : physicalMidiInputs())
    {
        auto* physical = dynamic_cast<te::PhysicalMidiInputDevice*>(device.get());
        if (physical == nullptr)
            continue;
        auto a = std::make_unique<MidiActivity>();
        a->owner = this;
        a->device = device;
        a->name = device->getName();
        for (auto& old : midiActivity)
            if (old->name == a->name)
                a->lastMs = old->lastMs.load();
        physical->addListener(a.get());
        next.push_back(std::move(a));
    }
    for (auto& old : midiActivity)
        if (auto device = old->device.lock())
            if (auto* physical = dynamic_cast<te::PhysicalMidiInputDevice*>(device.get()))
                physical->removeListener(old.get());
    midiActivity = std::move(next);
}

te::MidiOutputDevice* AudioEngine::midiOutput(int index) const
{
    return engine.getDeviceManager().getMidiOutDevice(index);
}

std::vector<AudioEngine::MidiOutput> AudioEngine::getMidiOutputs()
{
    std::vector<MidiOutput> outputs;
    auto& dm = engine.getDeviceManager();
    for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
        if (auto* d = dm.getMidiOutDevice(i))
            outputs.push_back({ d->getName(), d->isEnabled(), d->isEnabled() && d->isSendingClock(),
                                d->isSendingMMC(), d->isSendingTimecode(), d->getPreDelayMs() });
    return outputs;
}

void AudioEngine::setMidiOutputEnabled(int outputIndex, bool enabled)
{
    if (auto* d = midiOutput(outputIndex))
    {
        d->setEnabled(enabled);   // Tracktion rescans its MIDI devices and reallocates playback
        if (edit != nullptr)
            edit->restartPlayback();
    }
}

void AudioEngine::setSendingMidiClock(int outputIndex, bool shouldSend)
{
    auto* device = midiOutput(outputIndex);
    if (device == nullptr)
        return;
    if (shouldSend && !device->isEnabled())
        device->setEnabled(true);
    device->setSendingClock(shouldSend);
    // The playback graph only includes MIDI outputs that are in use, so rebuild it.
    if (edit != nullptr)
        edit->restartPlayback();
}

void AudioEngine::setSendingMMC(int outputIndex, bool shouldSend)
{
    if (auto* d = midiOutput(outputIndex))
    {
        if (shouldSend && !d->isEnabled())
            d->setEnabled(true);
        d->setSendingMMC(shouldSend);
    }
}

void AudioEngine::setSendingTimecode(int outputIndex, bool shouldSend)
{
    if (auto* d = midiOutput(outputIndex); d != nullptr && d->isSendingTimecode() != shouldSend)
    {
        if (shouldSend && !d->isEnabled())
            d->setEnabled(true);
        d->flipSendingTimecode();
        if (edit != nullptr)
            edit->restartPlayback();
    }
}

void AudioEngine::setMidiOutputDelayMs(int outputIndex, int ms)
{
    if (auto* d = midiOutput(outputIndex))
    {
        d->setPreDelayMs(ms);
        connectMidiOutPlugins();   // the notes tracks send there take the same delay
    }
}

//==============================================================================
// MIDI tracks' routing
te::MidiInputDevice* AudioEngine::trackMidiInput(int track) const
{
    const auto name = trackMidiInputName(track);
    for (auto& device : engine.getDeviceManager().getMidiInDevices())
        if (device->getDeviceType() == te::InputDevice::virtualMidiDevice && device->getName() == name)
            return device.get();
    return nullptr;
}

void AudioEngine::ensureTrackMidiInputs()
{
    // Created once per machine (Tracktion keeps them); they appear after its next device scan.
    for (int t = 0; t < kNumTracks; ++t)
        if (trackMidiInput(t) == nullptr)
            [[maybe_unused]] auto r = engine.getDeviceManager().createVirtualMidiDevice(trackMidiInputName(t));
}

void AudioEngine::configureTrackMidiInput(int track)
{
    auto* input = dynamic_cast<te::VirtualMidiInputDevice*>(trackMidiInput(track));
    if (input == nullptr)
        return;
    if (!input->isEnabled())
        input->setEnabled(true);

    const auto routing = getMidiRouting(track);
    juce::StringArray sources;
    for (auto& device : physicalMidiInputs())
        if (routing.input.isEmpty() || device->getName() == routing.input)
            sources.add(device->getDeviceID());
    if (input->getMIDIInputSourceDevices() != sources)
        input->setMIDIInputSourceDevices(sources);
    for (int ch = 1; ch <= 16; ++ch)
        input->setChannelAllowed(ch, routing.channel == 0 || routing.channel == ch);
}

MidiOutPlugin* AudioEngine::getMidiOutPlugin(int track) const
{
    auto& s = strips[(size_t) track];
    if (s.track == nullptr)
        return nullptr;
    for (auto* p : s.track->pluginList.getPlugins())
        if (auto* out = dynamic_cast<MidiOutPlugin*>(p))
            return out;
    return nullptr;
}

bool AudioEngine::isExternalTrack(int track) const
{
    auto* lane = juce::isPositiveAndBelow(track, kNumTracks) ? getAudioTrack(track) : nullptr;
    return lane != nullptr && (bool) lane->state.getProperty(externalTrackID, false);
}

te::AudioTrack* AudioEngine::getExternalPartTrack(int track, int channel) const
{
    if (edit != nullptr)
        for (auto* lane : te::getAudioTracks(*edit))
            if ((int) lane->state.getProperty(externalOwnerID, -1) == track
                && (int) lane->state.getProperty(externalChannelID, 0) == channel)
                return lane;
    return nullptr;
}

float AudioEngine::takeExternalActivity(int track, int channel)
{
    auto* out = juce::isPositiveAndBelow(track, kNumTracks) ? getMidiOutPlugin(track) : nullptr;
    return out != nullptr && channel >= 1 && channel <= kExternalParts ? out->takeActivity(channel) : 0.0f;
}

te::AudioTrack* AudioEngine::getSequenceTrack(int track) const
{
    if (isExternalTrack(track))
        return getExternalPartTrack(track, getExternalChannel(track));
    return getAudioTrack(track);
}

bool AudioEngine::canSetExternalTrack(int track, bool external) const
{
    if (edit == nullptr || !juce::isPositiveAndBelow(track, kNumTracks) || getState() != State::Stopped)
        return false;
    if (external)
    {
        const auto clips = getAudioTrack(track)->getClips();
        return std::all_of(clips.begin(), clips.end(), [](te::Clip* clip)
        {
            return dynamic_cast<te::MidiClip*>(clip) != nullptr;
        });
    }
    return isExternalTrack(track);
}

void AudioEngine::setExternalTrack(int track, bool external)
{
    if (isExternalTrack(track) == external || !canSetExternalTrack(track, external))
        return;

    if (!external)
    {
        convertExternalTrack(track, true, false);
        return;
    }

    auto* lane = getAudioTrack(track);
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Make External Instrument track");
    Pedalboard::remove(*this, track);
    for (int ch = 1; ch <= kExternalParts; ++ch)
    {
        if (getExternalPartTrack(track, ch) != nullptr)
            continue;
        auto part = edit->insertNewAudioTrack(te::TrackInsertPoint::getEndOfTracks(*edit), nullptr, false);
        if (part == nullptr)
        {
            undo.undoCurrentTransactionOnly();
            return;
        }
        part->state.setProperty(externalOwnerID, track, &undo);
        part->state.setProperty(externalChannelID, ch, &undo);
        part->setName("External " + juce::String(track + 1) + " / MIDI " + juce::String(ch));
        part->getOutput().setOutputToTrack(lane);
    }
    const auto clips = lane->getClips();
    for (auto* clip : clips)
        if (auto* midi = dynamic_cast<te::MidiClip*>(clip))
        {
            const int channel = juce::jlimit(1, kExternalParts, midi->getMidiChannel().getChannelNumber());
            midi->moveTo(*getExternalPartTrack(track, channel));
            midi->setMidiChannel(te::MidiChannel::fromChannelOrZero(channel));
            midi->setMPEMode(false);
        }
    auto& params = getTrack(track);
    params.armed = false;
    params.monitor = (int) MonitorMode::On;
    params.midi = true;
    lane->state.setProperty(kMidiTrackProperty, true, &undo);
    lane->state.setProperty(externalTrackID, true, &undo);
    if (getMidiOutPlugin(track) == nullptr)
    {
        auto out = edit->getPluginCache().createNewPlugin(MidiOutPlugin::create());
        lane->pluginList.insertPlugin(out, midiEffectsEnd(track), nullptr);
    }
    undo.beginNewTransaction();
    refreshExternalRouting();
    sendChangeMessage();
}

AudioEngine::ExternalConversion AudioEngine::planExternalConversion(int track, bool midi) const
{
    ExternalConversion plan;
    if (!isExternalTrack(track))
        return plan;

    const int selected = getExternalChannel(track);
    int occupiedParts = 0, soleChannel = 0, selectedClips = 0;
    for (int ch = 1; ch <= kExternalParts; ++ch)
        if (auto* part = getExternalPartTrack(track, ch))
        {
            const int count = part->getClips().size();
            if (count > 0)
            {
                ++occupiedParts;
                soleChannel = ch;
                plan.discardedClips += count;
            }
            if (ch == selected)
                selectedClips = count;
        }

    if (midi && occupiedParts > 0)
    {
        plan.keepChannel = occupiedParts == 1 ? soleChannel : selected;
        plan.keptClips = occupiedParts == 1 ? plan.discardedClips : selectedClips;
        plan.discardedClips -= plan.keptClips;
    }
    return plan;
}

bool AudioEngine::convertExternalTrack(int track, bool midi, bool allowDiscard)
{
    if (!canSetExternalTrack(track, false))
        return false;
    const auto plan = planExternalConversion(track, midi);
    if (plan.discardedClips > 0 && !allowDiscard)
        return false;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(midi ? "Make MIDI track" : "Make audio track");
    auto* lane = getAudioTrack(track);
    for (int ch = 1; ch <= kExternalParts; ++ch)
        if (auto* part = getExternalPartTrack(track, ch))
        {
            const auto clips = part->getClips();
            for (auto* clip : clips)
            {
                if (ch != plan.keepChannel)
                    clip->removeFromParent();
                else if (!clip->moveTo(*lane))
                {
                    undo.undoCurrentTransactionOnly();
                    return false;
                }
            }
        }

    if (!midi)
    {
        if (auto* instrument = getInstrument(track))
        {
            PluginModulation::remove(*instrument);
            instrument->deleteFromParent();
        }
        if (auto* out = getMidiOutPlugin(track))
            out->deleteFromParent();
    }

    auto& params = getTrack(track);
    params.armed = false;
    params.monitor = (int) (midi ? MonitorMode::Auto : MonitorMode::Off);
    params.midi = midi;
    lane->state.setProperty(kMidiTrackProperty, midi, &undo);
    lane->state.setProperty(externalTrackID, false, &undo);
    undo.beginNewTransaction();
    refreshExternalRouting();
    sendChangeMessage();
    return true;
}

int AudioEngine::getExternalChannel(int track) const
{
    auto* lane = getAudioTrack(track);
    return lane != nullptr ? juce::jlimit(1, kExternalParts, (int) lane->state.getProperty(externalChannelID, 1)) : 1;
}

void AudioEngine::setExternalChannel(int track, int channel)
{
    if (!isExternalTrack(track) || !juce::isPositiveAndBelow(channel - 1, kExternalParts)
        || getExternalChannel(track) == channel || getState() == State::Recording)
        return;
    const int previous = getExternalChannel(track);
    getAudioTrack(track)->state.setProperty(externalChannelID, channel, nullptr);
    if (!recordsByIncomingChannel(track))
    {
        if (auto* out = getMidiOutPlugin(track))
            out->releasePart(previous);
        inputsDirty = true;
        sync();
    }
    sendChangeMessage();
}

bool AudioEngine::recordsByIncomingChannel(int track) const
{
    auto* lane = getAudioTrack(track);
    return lane != nullptr && (bool) lane->state.getProperty(incomingChannelID, false);
}

void AudioEngine::setRecordsByIncomingChannel(int track, bool enabled)
{
    if (!isExternalTrack(track) || getState() == State::Recording || recordsByIncomingChannel(track) == enabled)
        return;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Change external MIDI routing");
    getAudioTrack(track)->state.setProperty(incomingChannelID, enabled, &undo);
    undo.beginNewTransaction();
    if (auto* out = getMidiOutPlugin(track))
        for (int ch = 1; ch <= kExternalParts; ++ch)
            out->releasePart(ch);
    inputsDirty = true;
    sync();
}

namespace
{
    /** Where a part saves an extra controller: by CC number, so the mixer's order can change. */
    juce::Identifier extraControlKey(size_t control)
    {
        return "partCC" + juce::String(MidiOutPlugin::extraControls[control].cc);
    }
}

AudioEngine::ExternalPart AudioEngine::getExternalPart(int track, int channel) const
{
    ExternalPart part;
    if (auto* lane = getExternalPartTrack(track, channel))
    {
        const auto& state = lane->state;
        const auto byte = [&](const char* name, int fallback) { return juce::jlimit(0, 127, (int) state.getProperty(name, fallback)); };
        part.source = state["inputSource"].toString();
        part.armed = (bool) state["recordArm"];
        part.replace = (bool) state["replacePart"];
        part.solo = (bool) state["soloPart"];
        part.controls.muted = (bool) state["mutePart"];
        part.controls.sendPatch = (bool) state["sendPartPatch"];
        part.controls.msb = byte("partMsb", 0);
        part.controls.lsb = byte("partLsb", 0);
        part.controls.program = byte("partProgram", 0);
        part.controls.volume = byte("partVolume", 100);
        part.controls.pan = byte("partPan", 64);
        part.controls.expression = byte("partExpression", 127);
        for (size_t c = 0; c < part.controls.extras.size(); ++c)
            part.controls.extras[c] = juce::jlimit(-1, 127, (int) state.getProperty(extraControlKey(c), -1));
    }
    return part;
}

void AudioEngine::setExternalPart(int track, int channel, const ExternalPart& part)
{
    auto* lane = getExternalPartTrack(track, channel);
    if (!isExternalTrack(track) || lane == nullptr)
        return;
    const auto before = getExternalPart(track, channel);
    const bool inputChanged = part.source != before.source || part.armed != before.armed || part.replace != before.replace;
    if (inputChanged && getState() == State::Recording)
        return;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Edit MIDI part " + juce::String(channel));
    auto state = lane->state;
    const auto set = [&](const char* key, const juce::var& value, const juce::var& fallback)
    {
        if (state.getProperty(key, fallback) != value)
            state.setProperty(key, value, &undo);
    };
    set("inputSource", part.source, juce::String());
    set("recordArm", part.armed, false);
    set("replacePart", part.replace, false);
    set("soloPart", part.solo, false);
    set("mutePart", part.controls.muted, false);
    set("sendPartPatch", part.controls.sendPatch, false);
    set("partMsb", part.controls.msb, 0);
    set("partLsb", part.controls.lsb, 0);
    set("partProgram", part.controls.program, 0);
    set("partVolume", part.controls.volume, 100);
    set("partPan", part.controls.pan, 64);
    set("partExpression", part.controls.expression, 127);
    for (size_t c = 0; c < part.controls.extras.size(); ++c)
        set(extraControlKey(c).toString().toRawUTF8(), part.controls.extras[c], -1);
    undo.beginNewTransaction();
    if (inputChanged)
    {
        if (part.source != before.source)
            if (auto* out = getMidiOutPlugin(track))
                out->releasePart(channel);
        inputsDirty = true;
        sync();
    }
    if (part.controls.sendPatch != before.controls.sendPatch || part.controls.msb != before.controls.msb
        || part.controls.lsb != before.controls.lsb || part.controls.program != before.controls.program
        || part.controls.volume != before.controls.volume || part.controls.pan != before.controls.pan
        || part.controls.expression != before.controls.expression || part.controls.muted != before.controls.muted
        || part.controls.extras != before.controls.extras
        || part.solo != before.solo)
        updateExternalOutput(track);
}

bool AudioEngine::externalPartReceivesInput(int track, int channel) const
{
    // The selected channel always listens; so does every armed one, so several channels can
    // record at once (each from its own source, or with incoming-channel routing, its own channel).
    if (getExternalChannel(track) == channel || recordsByIncomingChannel(track))
        return true;
    auto* lane = getExternalPartTrack(track, channel);
    return lane != nullptr && (bool) lane->state["recordArm"];
}

void AudioEngine::updateExternalOutput(int track)
{
    if (auto* out = getMidiOutPlugin(track))
    {
        if (!isExternalTrack(track))
        {
            out->setParts(nullptr);
            return;
        }
        std::array<MidiOutPlugin::Part, kExternalParts> controls;
        std::array<bool, kExternalParts> solos {};
        for (int ch = 1; ch <= kExternalParts; ++ch)
        {
            const auto part = getExternalPart(track, ch);
            controls[(size_t) ch - 1] = part.controls;
            solos[(size_t) ch - 1] = part.solo;
        }
        if (std::any_of(solos.begin(), solos.end(), [](bool solo) { return solo; }))
            for (size_t i = 0; i < solos.size(); ++i)
                controls[i].muted = controls[i].muted || !solos[i];
        out->setParts(&controls);
    }
}

void AudioEngine::refreshExternalRouting()
{
    if (edit == nullptr)
        return;
    connectMidiOutPlugins();
    inputsDirty = true;
    sync();
}

AudioEngine::MidiRouting AudioEngine::getMidiRouting(int track) const
{
    MidiRouting r;
    auto& s = strips[(size_t) track];
    if (s.track == nullptr)
        return r;
    r.input = s.track->state.getProperty(kMidiInProperty).toString();
    r.channel = juce::jlimit(0, 16, (int) s.track->state.getProperty(kMidiChannelProperty, 0));
    if (auto* out = getMidiOutPlugin(track))
    {
        r.output = out->deviceName.get();
        r.replaceInstrument = isExternalTrack(track) || out->replaceInstrument.get();
    }
    return r;
}

void AudioEngine::setMidiRouting(int track, const MidiRouting& r)
{
    auto& s = strips[(size_t) track];
    if (edit == nullptr || s.track == nullptr || getMidiRouting(track) == r)
        return;

    auto* um = &edit->getUndoManager();
    um->beginNewTransaction("MIDI routing");
    s.track->state.setProperty(kMidiInProperty, r.input, um);
    s.track->state.setProperty(kMidiChannelProperty, juce::jlimit(0, 16, r.channel), um);

    auto* out = getMidiOutPlugin(track);
    if (r.output.isEmpty() && !isExternalTrack(track))
    {
        if (out != nullptr)
            out->deleteFromParent();
    }
    else
    {
        if (out == nullptr)
        {
            // After the MIDI effects and before the instrument, so it sees the track's notes
            // as the instrument will play them.
            auto plugin = edit->getPluginCache().createNewPlugin(MidiOutPlugin::create());
            s.track->pluginList.insertPlugin(plugin, midiEffectsEnd(track), nullptr);
            out = dynamic_cast<MidiOutPlugin*>(plugin.get());
        }
        if (out != nullptr)
        {
            out->deviceName = r.output;
            if (!isExternalTrack(track))
                out->replaceInstrument = r.replaceInstrument;
        }
    }
    um->beginNewTransaction();

    connectMidiOutPlugins();
    applyInputs();
}

void AudioEngine::connectMidiOutPlugins()
{
    updateMidiOutLatency();
    if (edit == nullptr)
        return;
    const auto available = juce::MidiOutput::getAvailableDevices();
    for (int t = 0; t < kNumTracks; ++t)
    {
        auto* out = getMidiOutPlugin(t);
        if (out == nullptr)
            continue;
        int port = -1;
        for (auto& info : available)
            if (info.name == out->deviceName.get())
                port = midiOutSender.openPort(info.identifier);

        // The port's delay setting (also used for its clock) applies to the notes too.
        auto& dm = engine.getDeviceManager();
        for (int i = 0; i < dm.getNumMidiOutDevices(); ++i)
            if (auto* d = dm.getMidiOutDevice(i); d != nullptr && d->getName() == out->deviceName.get())
                midiOutSender.setPortDelayMs(port, d->getPreDelayMs());
        out->connect(midiOutSender, port);
        updateExternalOutput(t);
    }
}

void AudioEngine::updateMidiOutLatency()
{
    // CoreAudio's reported output latency already includes its I/O buffer.
    if (auto* device = getDeviceManager().getCurrentAudioDevice())
    {
        const double rate = device->getCurrentSampleRate();
        if (rate > 0)
            midiOutSender.setOutputLatencyMs(1000.0 * device->getOutputLatencyInSamples() / rate);
    }
}

juce::StringArray AudioEngine::getMidiInputNames() const
{
    juce::StringArray names;
    for (auto& device : engine.getDeviceManager().getMidiInDevices())
        if (device->isEnabled())
            names.add(device->getName());
    return names;
}

bool AudioEngine::canAddInsert(int track, juce::String& error) const
{
    if (edit == nullptr)
    {
        error = "There's no project open.";
        return false;
    }
    if ((int) getInserts(track).size() >= kMaxInserts)
    {
        error = (track == kMasterBus ? "The master" : "A track") + juce::String(" can have up to ")
                + juce::String(kMaxInserts) + " plugins.";
        return false;
    }
    return true;
}

te::Plugin* AudioEngine::addInsert(int track, const juce::PluginDescription& description, juce::String& error)
{
    if (!canAddInsert(track, error))
        return nullptr;
    auto plugin = loadPlugin(description, error);
    if (plugin == nullptr)
        return nullptr;
    return placeInsert(track, plugin);
}

te::Plugin* AudioEngine::addEffect(int track, const juce::String& effectType, juce::String& error)
{
    if (!canAddInsert(track, error))
        return nullptr;
    const auto type = EffectPlugin::findType(effectType);
    if (!type || type->kind == EffectPlugin::Kind::Instrument)
    {
        error = "Hachi Studio doesn't have an effect called " + effectType.quoted() + ".";
        return nullptr;
    }
    if (effectType == BusCrossover::xmlTypeName)
    {
        if (!juce::isPositiveAndBelow(track, kNumTracks))
        {
            error = "Bus Crossover works on channel strips with Bus 1 and Bus 2 sends.";
            return nullptr;
        }
        for (auto* insert : getInserts(track))
            if (insert->getPluginType() == effectType)
            {
                error = "This channel already has a Bus Crossover.";
                return nullptr;
            }
    }
    const bool midiEffect = type->kind == EffectPlugin::Kind::MidiEffect;
    if (midiEffect && (!juce::isPositiveAndBelow(track, kNumTracks) || !tracks[(size_t) track].midi.load()))
    {
        error = type->name + " works on MIDI tracks.";
        return nullptr;
    }
    auto plugin = edit->getPluginCache().createNewPlugin(effectType, {});
    auto* effect = dynamic_cast<EffectPlugin*>(plugin.get());
    if (effect == nullptr)
    {
        error = type->name + " couldn't be created.";
        return nullptr;
    }
    effect->setTempo(bpm.load());
    if (midiEffect)
    {
        // First in the chain, after any other MIDI effects: before MIDI Out and the instrument.
        edit->getUndoManager().beginNewTransaction("Add " + plugin->getName());
        strips[(size_t) track].track->pluginList.insertPlugin(plugin, midiEffectsEnd(track), nullptr);
        return plugin.get();
    }
    return placeInsert(track, plugin);
}

void AudioEngine::updateEffectTempo()
{
    if (edit == nullptr)
        return;
    for (auto* p : te::getAllPlugins(*edit, false))
        if (auto* effect = dynamic_cast<EffectPlugin*>(p))
            effect->setTempo(syncedBpm);
}

te::Plugin* AudioEngine::placeInsert(int track, te::Plugin::Ptr plugin)
{
    edit->getUndoManager().beginNewTransaction("Add " + plugin->getName());
    if (track == kMasterBus)
    {
        auto& list = edit->getMasterPluginList();
        list.insertPlugin(plugin, list.size(), nullptr);   // the master fader isn't in this list: it comes after
        return plugin.get();
    }
    if (juce::isPositiveAndBelow(track - kFirstStereoBus, kStereoBusCount))
    {
        auto& bus = buses[(size_t) (track - kFirstStereoBus)];
        bus.track->pluginList.insertPlugin(plugin, bus.track->pluginList.indexOf(bus.volume), nullptr);
        return plugin.get();
    }
    auto& s = strips[(size_t) track];
    s.track->pluginList.insertPlugin(plugin, s.track->pluginList.indexOf(s.volume), nullptr);
    return plugin.get();
}

void AudioEngine::removeInsert(te::Plugin& plugin)
{
    if (edit == nullptr)
        return;
    edit->getUndoManager().beginNewTransaction("Remove " + plugin.getName());
    PluginModulation::remove(plugin);
    plugin.deleteFromParent();
}

bool AudioEngine::canMoveInsert(int track, int from, int to) const
{
    const auto inserts = getInserts(track);
    if (from == to || !juce::isPositiveAndBelow(from, (int) inserts.size()) || !juce::isPositiveAndBelow(to, (int) inserts.size()))
        return false;
    const auto isMidiEffect = [&](int i)
    {
        auto* effect = dynamic_cast<EffectPlugin*>(inserts[(size_t) i]);
        return effect != nullptr && effect->getKind() == EffectPlugin::Kind::MidiEffect;
    };
    return isMidiEffect(from) == isMidiEffect(to);
}

bool AudioEngine::moveInsert(int track, int from, int to)
{
    if (!canMoveInsert(track, from, to))
        return false;
    const auto inserts = getInserts(track);
    const te::Plugin::Ptr plugin = inserts[(size_t) from];
    auto& list = track == kMasterBus ? edit->getMasterPluginList() : getAudioTrack(track)->pluginList;
    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Move " + plugin->getName());
    // It takes the place of the insert that's there now. Tracktion works out the place before
    // taking the plugin out, so going down the chain lands it just after that insert.
    list.insertPlugin(plugin, list.indexOf(inserts[(size_t) to]), nullptr);
    um.beginNewTransaction();
    return true;
}

//==============================================================================
void AudioEngine::drainMeters()
{
    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& s = strips[(size_t) t];
        auto& p = tracks[(size_t) t];
        if (s.measurer == nullptr)
            continue;
        atomicMax(p.peakL, levelToGain(s.meter.getAndClearAudioLevel(0)));
        atomicMax(p.peakR, levelToGain(s.meter.getAndClearAudioLevel(1)));

        // An armed track shows its input level even when it isn't monitored.
        if (p.armed.load() && !p.midi.load() && p.inputType.load() != (int) InputType::Mix)
        {
            if (auto* device = inputForChannel(p.inputChannel.load()))
            {
                auto& client = inputMeters[device];
                if (client == nullptr)
                {
                    client = std::make_unique<te::LevelMeasurer::Client>();
                    device->levelMeasurer.addClient(*client);
                }
                const float left = levelToGain(client->getAndClearAudioLevel(0));
                const float right = device->deviceDescription.getNumChannels() > 1
                                        ? levelToGain(client->getAndClearAudioLevel(1)) : left;
                atomicMax(p.peakL, left);
                atomicMax(p.peakR, right);
            }
        }
    }

    // Integrated loudness measures one pass of the song: it starts again with each play.
    const bool playing = getState() != State::Stopped;
    if (playing && !analysisWasPlaying)
        masterAnalysis->reset();
    analysisWasPlaying = playing;
    masterAnalysis->update(playing);

    if (masterMeasurer != nullptr)
    {
        atomicMax(master.peakL, levelToGain(masterMeter.getAndClearAudioLevel(0)));
        atomicMax(master.peakR, levelToGain(masterMeter.getAndClearAudioLevel(1)));
    }
    for (auto& bus : buses)
        if (bus.measurer != nullptr)
        {
            // The meter comes before the mute, and a silent bus shouldn't look like it's playing.
            const float left = levelToGain(bus.meter.getAndClearAudioLevel(0)), right = levelToGain(bus.meter.getAndClearAudioLevel(1));
            if (bus.track->isMuted(false))
                continue;
            atomicMax(bus.params.peakL, left);
            atomicMax(bus.params.peakR, right);
        }
}

void AudioEngine::timerCallback()
{
    if (edit == nullptr)
        return;
    if (edit->getCurrentPlaybackContext() != meteredContext)
    {
        // Tracktion made a new playback context (after rendering, or a device change).
        detachMeters();
        attachMeters();
        inputsDirty = true;
    }
    sync();
    drainMeters();

    // The looper ends when the transport stops, however that happens.
    if (loopRecord != LoopRecord::Off && !edit->getTransport().isPlaying())
    {
        loopRecord = LoopRecord::Off;
        loopWatcher.stopTimer();
    }
}

void AudioEngine::changeListenerCallback(juce::ChangeBroadcaster*)
{
    // The audio device or the input layout changed: inputs and the playback context may
    // be new objects.
    setUpInputLayout();
    normaliseInputChoices();
    ensureTrackMidiInputs();   // MIDI devices were plugged in, unplugged, or switched on or off
    refreshMidiActivity();
    updateMackieConnection();
    if (edit != nullptr)
    {
        detachMeters();
        attachMeters();
        connectMidiOutPlugins();
        inputsDirty = true;
    }
    const auto rate = getSampleRate();
    if (lastSampleRate > 0 && !juce::approximatelyEqual(rate, lastSampleRate))
    {
        auto rescale = [&](juce::int64 samples)
        {
            return (juce::int64) std::llround((double) samples * rate / lastSampleRate);
        };
        punchIn = rescale(punchIn.load());
        punchOut = rescale(punchOut.load());
        syncedPunchIn = rescale(syncedPunchIn);
        syncedPunchOut = rescale(syncedPunchOut);
        returnPosition = rescale(returnPosition);
        armedLoopOffset = rescale(armedLoopOffset);
    }
    lastSampleRate = rate;
    sendChangeMessage();
}

//==============================================================================
AudioEngine::State AudioEngine::getState() const
{
    if (edit == nullptr)
        return State::Stopped;
    auto& transport = edit->getTransport();
    if (transport.isRecording())
        return State::Recording;
    return transport.isPlaying() ? State::Playing : State::Stopped;
}

juce::int64 AudioEngine::getPosition() const
{
    return edit == nullptr ? 0 : toSamples(edit->getTransport().getPosition());
}

void AudioEngine::setPosition(juce::int64 newPosition)
{
    if (edit != nullptr)
    {
        updateMidiWrites();
        for (auto& [key, write] : midiWrites)
            finishMidiWrite(write);
        edit->getTransport().setPosition(toTime(std::max<juce::int64>(0, newPosition)));
    }
}

void AudioEngine::setRangeMode(RangeMode mode)
{
    punchOn = mode == RangeMode::Punch;
    loopOn = mode == RangeMode::Loop;
}

void AudioEngine::play()
{
    if (edit == nullptr || getState() != State::Stopped)
        return;
    syncTransportSettings();
    returnPosition = getPosition();
    if (loopOn.load() && hasRange() && (getPosition() < punchIn.load() || getPosition() >= punchOut.load()))
        setPosition(punchIn.load());   // looping starts at the loop
    edit->getTransport().play(false, playbackCountInOn.load() ? beatsPerBar.load() : 0);
}

void AudioEngine::stop()
{
    if (edit == nullptr)
        return;
    const bool wasRolling = getState() != State::Stopped;
    if (wasRolling)
        updateMidiWrites();
    disarmMidiWrites();
    loopRecord = LoopRecord::Off;
    loopWatcher.stopTimer();
    edit->getTransport().stop(false, false);
    if (wasRolling)
        setPosition(returnPosition);
}

void AudioEngine::allNotesOff()
{
    chordPreview.stop();
    if (edit != nullptr)
        te::midiPanic(*edit, false);   // Hachi Studio's instruments take it on their next block; plugins send CC 123
    for (int port = 0; port < MidiOutSender::kMaxPorts; ++port)
        midiOutSender.allNotesOff(port);   // unopened ports are skipped
}

juce::StringArray AudioEngine::audioTracksArmedWithMidi() const
{
    juce::StringArray audio;
    bool midi = false;
    for (int t = 0; t < kNumTracks; ++t)
    {
        const auto& track = tracks[(size_t) t];
        if (isExternalTrack(t))
        {
            // External channels have independent arm buttons, including unselected channels.
            for (int ch = 1; !midi && ch <= kExternalParts; ++ch)
                midi = externalPartReceivesInput(t, ch) && getExternalPart(t, ch).armed;
        }
        else if (track.armed.load())
        {
            if (isTrackMidi(t))
                midi = true;
            else
                audio.add(juce::String(t + 1) + " (" + track.name + ")");
        }
    }
    return midi ? audio : juce::StringArray{};
}

bool AudioEngine::record(const juce::File& takeFolder, juce::String& error)
{
    chordPreview.stop();
    if (edit == nullptr)
    {
        error = "There's no project open.";
        return false;
    }

    auto& transport = edit->getTransport();
    if (auto* context = transport.getCurrentPlaybackContext())
        if (transport.isPlaying() && context->getUnloopedPosition().inSeconds() < transport.getPlaybackCountInEndSeconds())
        {
            error = "Wait for the playback count-in to finish before recording.";
            return false;
        }
    const bool looper = loopOn.load() && hasRange();

    // A looper that's already going: record toggles finishing at the end of this pass,
    // and cancels a start that hasn't happened yet.
    switch (loopRecord)
    {
        case LoopRecord::Recording: loopRecord = LoopRecord::Finishing; armedLoopOffset = loopPassOffset(); loopWatcher.startTimer(1); return true;
        case LoopRecord::Finishing: loopRecord = LoopRecord::Recording; loopWatcher.stopTimer(); return true;
        case LoopRecord::Waiting:   loopRecord = LoopRecord::Off; loopWatcher.stopTimer(); return true;
        case LoopRecord::Off:       break;
    }
    if (looper && toTime(punchOut.load() - punchIn.load()).inSeconds() < kMinLoopSeconds)
    {
        error = "To record in a loop, make the loop at least " + juce::String(kMinLoopSeconds, 0) + " seconds long.";
        return false;
    }

    bool anyArmed = false;
    juce::Array<te::EditItemID> armedParts;
    for (int t = 0; t < kNumTracks; ++t)
    {
        if (isExternalTrack(t))
        {
            for (int ch = 1; ch <= kExternalParts; ++ch)
                if (externalPartReceivesInput(t, ch) && getExternalPart(t, ch).armed)
                    if (auto* part = getExternalPartTrack(t, ch))
                        armedParts.add(part->itemID);
        }
        else
            anyArmed = anyArmed || tracks[(size_t) t].armed.load();
    }
    if (!armedParts.isEmpty())
    {
        sync();
        for (auto* input : edit->getAllInputDevices())
            if (input->getInputDevice().isMidi())
                for (auto id : input->getTargets())
                    if (input->isRecordingEnabled(id))
                        armedParts.removeFirstMatchingValue(id);
        if (!armedParts.isEmpty())
        {
            error = "Wait for the armed external MIDI parts to connect before recording.";
            return false;
        }
        anyArmed = true;
    }
    if (!anyArmed)
    {
        error = "Arm a track (R) before recording.";
        return false;
    }
    if (!takeFolder.createDirectory())
    {
        error = "Couldn't create " + takeFolder.getFullPathName();
        return false;
    }

    // Takes go in the project's Audio folder, and replace (non-destructively trim) whatever
    // they're recorded over, like the rest of Hachi Studio's editing.
    const auto replaceMode = te::WaveInputDevice::getMergeModes()[1];
    for (auto* device : engine.getDeviceManager().getWaveInputDevices())
    {
        device->setFilenameMask(takeFolder.getChildFile("%track%_%date%_%time%").getFullPathName());
        device->setMergeMode(replaceMode);
    }
    for (auto& midiIn : engine.getDeviceManager().getMidiInDevices())
    {
        if (midiIn->getName().startsWith("Hachi Studio External "))
            continue;
        // Looping MIDI overdubs: each pass is merged into what's there.
        midiIn->mergeRecordings = looper;
        midiIn->replaceExistingClips = !looper;
    }
    sync();

    if (looper)
    {
        if (transport.isPlaying())
        {
            // Wait for the next pass, so the takes line up with the loop.
            loopRecord = LoopRecord::Waiting;
            armedLoopOffset = loopPassOffset();
            loopWatcher.startTimer(1);
            return true;
        }
        returnPosition = getPosition();
        setPosition(punchIn.load());
        edit->setCountInMode(countInOn.load() ? te::Edit::CountIn::oneBar : te::Edit::CountIn::none);
        transport.record(false);
        loopRecord = LoopRecord::Recording;
        return true;
    }

    if (!transport.isPlaying())
    {
        returnPosition = getPosition();
        const bool punch = punchOn.load() && punchOut.load() > punchIn.load();
        if (punch)
            setPosition(punchIn.load() - getSamplesPerBar());   // one bar of pre-roll
        edit->setCountInMode(countInOn.load() && !punch ? te::Edit::CountIn::oneBar : te::Edit::CountIn::none);
    }
    transport.record(false);
    return true;
}

juce::int64 AudioEngine::loopPassOffset() const
{
    if (auto* context = edit->getCurrentPlaybackContext())
        if (auto point = context->getSyncPoint())
            return toSamples(point->unloopedTime - point->time);
    return 0;
}

void AudioEngine::checkLoopWrap()
{
    if (edit == nullptr || loopRecord == LoopRecord::Off || loopRecord == LoopRecord::Recording)
    {
        loopWatcher.stopTimer();
        return;
    }
    auto& transport = edit->getTransport();
    if (!transport.isPlaying())
    {
        loopRecord = LoopRecord::Off;
        loopWatcher.stopTimer();
        return;
    }

    // Both positions come from one audio block. A busy message thread can
    // observe the crossing even after playback has passed its previous position.
    if (loopPassOffset() <= armedLoopOffset)
        return;

    loopWatcher.stopTimer();
    if (loopRecord == LoopRecord::Waiting)
    {
        transport.record(false);
        loopRecord = LoopRecord::Recording;
    }
    else
    {
        // A few milliseconds of the next pass get recorded too: Tracktion drops a take that
        // short, and ends the clip at the loop end.
        transport.stopRecording(false);
        loopRecord = LoopRecord::Off;
    }
}

void AudioEngine::readTakes(te::WaveAudioClip& wave, Clip& c) const
{
    c.file = wave.getOriginalFile();
    auto list = wave.state.getChildWithName(takeListID);
    for (auto take : list)
    {
        c.takes.add(te::SourceFileReference(*edit, take, takePathID).getFile());
        c.takeOffsets.add((double) take["sourceDelta"]);
    }
    c.activeTake = (int) list.getProperty("activeIndex", c.takes.indexOf(c.file));
    if (!juce::isPositiveAndBelow(c.activeTake, c.takes.size()) || c.takes[c.activeTake] != c.file)
        c.activeTake = juce::jmax(0, c.takes.indexOf(c.file));
}

// Tracktion calls these listeners immediately either side of applying each input's
// recording. Capture the source positions before replace mode trims the old clips.
void AudioEngine::recordingAboutToStop(te::InputDeviceInstance&, te::EditItemID target)
{
    previousTakes.clear();
    if (auto* track = dynamic_cast<te::AudioTrack*>(te::findTrackForID(*edit, target)))
        capturePreviousTakes(*track);
}

void AudioEngine::capturePreviousTakes(te::AudioTrack& track)
{
    previousTakes.clear();
    for (auto* item : track.getClips())
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(item))
        {
            Clip c;
            readTakes(*wave, c);
            const auto pos = wave->getPosition();
            c.start = toSamples(pos.getStart());
            c.length = toSamples(pos.getEnd()) - c.start;
            c.sourceOffset = toSamples(pos.getOffset());
            if (c.takes.isEmpty())
            {
                c.takes.add(c.file);
                c.takeOffsets.add(0);
            }
            previousTakes.push_back(std::move(c));
        }
    std::sort(previousTakes.begin(), previousTakes.end(), [](const Clip& x, const Clip& y) { return x.start < y.start; });
}

void AudioEngine::preservePreviousTakes(te::WaveAudioClip& recording)
{
    auto* part = &recording;
    for (const auto& old : previousTakes)
    {
        const auto end = toSamples(part->getPosition().getEnd());
        if (old.start >= end)
            break;
        const auto start = toSamples(part->getPosition().getStart());
        if (old.end() <= start)
            continue;

        // Split only the new recording at old clip boundaries. Gaps keep playing
        // the new file and every overlap can be switched independently.
        if (old.start > start)
            if (auto* right = dynamic_cast<te::WaveAudioClip*>(te::split(*part, toTime(old.start))))
                part = right;
        auto* next = old.end() < end ? dynamic_cast<te::WaveAudioClip*>(te::split(*part, toTime(old.end()))) : nullptr;
        Clip current;
        readTakes(*part, current);
        if (current.takes.isEmpty())
        {
            current.takes.add(current.file);
            current.takeOffsets.add(0);
        }
        const auto pos = part->getPosition();
        const double delta = toDuration(old.sourceOffset + toSamples(pos.getStart()) - old.start).inSeconds()
                           - pos.getOffset().inSeconds() + current.takeOffsets[current.activeTake]
                           - old.takeOffsets[old.activeTake];
        for (int i = 0; i < old.takes.size(); ++i)
        {
            current.takes.add(old.takes[i]);
            current.takeOffsets.add(old.takeOffsets[i] + delta);
        }
        storeTakes(*part, current.takes, current.takeOffsets, current.activeTake);
        if (next == nullptr)
            break;
        part = next;
    }
}

void AudioEngine::recordingFinished(te::InputDeviceInstance&, te::EditItemID, const juce::ReferenceCountedArray<te::Clip>& clips)
{
    for (auto& clip : clips)
        if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip))
        {
            keepLastFullPass(*wave);
            preservePreviousTakes(*wave);
        }
    previousTakes.clear();
}

void AudioEngine::storeTakes(te::WaveAudioClip& clip, const juce::Array<juce::File>& passes,
                             const juce::Array<double>& offsets, int active)
{
    if (passes.size() < 2)
        return;
    juce::ValueTree alternatives(takeListID);
    if (active >= 0)
        alternatives.setProperty("activeIndex", active, nullptr);
    for (const auto& file : passes)
    {
        juce::ValueTree take(te::IDs::TAKE);
        take.setProperty("sourceDelta", offsets[alternatives.getNumChildren()], nullptr);
        te::SourceFileReference(*edit, take, takePathID).setToFile(file, te::SourceFileReference::PathStyle::chooseBest, false);
        alternatives.appendChild(take, nullptr);
    }
    if (auto prior = clip.state.getChildWithName(takeListID); prior.isValid())
        clip.state.removeChild(prior, &edit->getUndoManager());
    clip.state.appendChild(alternatives, &edit->getUndoManager());
}

void AudioEngine::keepLastFullPass(te::WaveAudioClip& clip)
{
    auto takes = clip.state.getChildWithName(te::IDs::TAKES);
    if (!takes.isValid() || edit == nullptr)
        return;

    // Tracktion lists the first pass, the later passes in order, then the first pass again.
    juce::Array<juce::File> passes;
    for (auto take : takes)
    {
        const auto file = te::SourceFileReference(*edit, take, te::IDs::source).getFile();
        if (file.existsAsFile())
            passes.addIfNotAlreadyThere(file);
    }

    const double loopLength = edit->getTransport().getLoopRange().getLength().inSeconds();
    juce::File keep = passes.isEmpty() ? juce::File() : passes.getFirst();
    for (auto& file : passes)
    {
        const te::AudioFile recording(engine, file);
        const double rate = recording.getSampleRate();
        // Rounding the two loop boundaries to file samples can cost one frame.
        if (rate > 0 && recording.getLengthInSamples() + 1 >= std::llround(loopLength * rate))
            keep = file;
    }

    auto* um = &edit->getUndoManager();
    storeTakes(clip, passes);
    clip.state.removeChild(takes, um);
    if (keep != juce::File() && keep != clip.getSourceFileReference().getFile())
        clip.getSourceFileReference().setToFile(keep, te::SourceFileReference::PathStyle::chooseBest, false);
}

std::vector<AudioEngine::LiveTake> AudioEngine::getLiveTakes() const
{
    std::vector<LiveTake> takes;
    if (edit == nullptr || !edit->getTransport().isRecording())
        return takes;

    for (auto* instance : edit->getAllInputDevices())
        for (int t = 0; t < kNumTracks; ++t)
        {
            const auto id = strips[(size_t) t].track->itemID;
            if (instance->isRecording(id) && instance->getInputDevice().getDeviceType() == te::InputDevice::waveDevice)
                takes.push_back({ t, instance->getRecordingFile(id), toSamples(instance->getPunchInTime(id)) });
        }
    return takes;
}
