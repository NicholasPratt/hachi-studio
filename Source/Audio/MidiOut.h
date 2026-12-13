#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <3rd_party/rigtorp/MPMCQueue.h>
#include <array>
#include <atomic>
#include <mutex>

namespace te = tracktion;

/**
    Sends tracks' MIDI to hardware MIDI outputs, on time.

    Tracktion gives each track one output, so a MIDI track that plays its instrument (audio
    to the master) can't also send its notes to a hardware synth that way. MidiOutPlugin sits
    first in such a track's chain and copies the notes it sees (from clips and from the live
    input) to this sender, which plays them out of the chosen MIDI port at the moment they'll
    be heard: the audio output latency later, plus the port's own delay setting.

    The audio threads only push into a fixed-size queue; a timer thread sends the messages.
*/
class MidiOutSender : private juce::HighResolutionTimer
{
public:
    MidiOutSender();
    ~MidiOutSender() override;

    static constexpr int kMaxPorts = 32;

    /** Opens (or finds) a MIDI output by its device identifier; returns its port number, or -1. Message thread. */
    int openPort(const juce::String& identifier);
    /** Extra delay for a port, e.g. to line a slow synth up with the audio. Message thread. */
    void setPortDelayMs(int port, double ms);
    /** Time from now until audio being rendered now is heard. Message thread. */
    void setOutputLatencyMs(double ms) { latencyMs = ms; }

    /** Queues a message to go out `offsetSeconds` after the current block starts. Audio thread. */
    void send(int port, const juce::MidiMessage&, double offsetSeconds);
    /** Note-offs and sustain-off on every channel, straight away. Message thread. */
    void allNotesOff(int port);
    /** The same, queued to go out next, for the audio thread. */
    void queueAllNotesOff(int port);

private:
    void hiResTimerCallback() override;

    struct Event { double timeMs = 0; unsigned generation = 0; int port = -1; juce::uint8 data[3] {}; int size = 0; };
    static constexpr int kQueueSize = 8192;
    rigtorp::MPMCQueue<Event> queue { kQueueSize };
    // A reset must reach the port even when the event queue is full.
    std::array<std::atomic<unsigned>, kMaxPorts> generation {};
    std::array<unsigned, kMaxPorts> appliedGeneration {};   // protected by portLock
    void resetPortLocked(int port);
    std::vector<Event> pending;   // timer thread only

    std::mutex portLock;
    std::array<std::unique_ptr<juce::MidiOutput>, kMaxPorts> ports;
    std::array<juce::String, kMaxPorts> portIds;
    std::array<std::atomic<double>, kMaxPorts> portDelayMs {};
    std::atomic<double> latencyMs { 0.0 };
};

/**
    First plugin on a MIDI track that sends to hardware: copies the track's MIDI to a port of
    the MidiOutSender. With replaceInstrument on, the notes go only to the hardware: the
    plugin clears them so the instrument after it stays quiet.
*/
class MidiOutPlugin : public te::Plugin
{
public:
    explicit MidiOutPlugin(te::PluginCreationInfo);
    ~MidiOutPlugin() override;

    static const char* getPluginName() { return "MIDI Out"; }
    static const char* xmlTypeName;
    static juce::ValueTree create();

    juce::String getName() const override { return "MIDI Out"; }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return "MIDI Out"; }
    bool takesMidiInput() override { return true; }
    bool takesAudioInput() override { return true; }
    bool producesAudioWhenNoAudioInput() override { return parts[0].load(std::memory_order_relaxed) != 0; }
    bool canBeDisabled() override { return false; }
    int getNumOutputChannelsGivenInputs(int numInputs) override { return numInputs; }
    BusLayout getBusses() const override { return BusLayout::singlePassThrough(); }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override;
    void applyToBuffer(const te::PluginRenderContext&) override;

    /** The MIDI output's name (as Tracktion lists it), saved with the project. */
    juce::CachedValue<juce::String> deviceName;
    /** True: the hardware plays instead of the instrument. False: both play. */
    juce::CachedValue<bool> replaceInstrument;

    /** Points the plugin at the sender port for deviceName. Message thread. */
    void connect(MidiOutSender&, int port);

    /** Controllers a part can send besides volume, pan and expression, in the mixer's order. */
    struct ExtraControl { int cc; const char* caption; const char* name; };
    static constexpr std::array<ExtraControl, 7> extraControls { {
        { 91, "REV", "Reverb send" }, { 93, "CHO", "Chorus send" }, { 94, "VAR", "Variation (DSP) send" },
        { 74, "CUT", "Filter cutoff" }, { 71, "RES", "Filter resonance" },
        { 73, "ATK", "Attack time" }, { 72, "REL", "Release time" } } };

    struct Part
    {
        int msb = 0, lsb = 0, program = 0;
        int volume = 100, pan = 64, expression = 127;
        bool sendPatch = false, muted = false;
        /** Values for extraControls, 0..127, or -1 to leave the instrument's own setting alone. */
        std::array<int, extraControls.size()> extras { -1, -1, -1, -1, -1, -1, -1 };
    };
    void setParts(const std::array<Part, 16>*);
    void releasePart(int channel);
    /** The loudest note-on velocity (0..1) a part (channel 1..16) played since the last call, then 0. Any thread. */
    float takeActivity(int channel) { return activity[(size_t) channel - 1].exchange(0.0f, std::memory_order_relaxed); }

private:
    std::atomic<MidiOutSender*> sender { nullptr };
    std::atomic<int> port { -1 };
    std::atomic<bool> replace { false };
    bool wasPlaying = false;
    std::array<std::atomic<uint64_t>, 16> parts {};
    std::array<uint64_t, 16> sentParts {};
    // Each part's extras, 8 bits apiece: value + 1, or 0 when not sent.
    std::array<std::atomic<uint64_t>, 16> extraParts {};
    std::array<uint64_t, 16> sentExtras {};
    std::array<std::atomic<float>, 16> activity {};
    std::atomic<unsigned> connectionRevision { 0 };
    unsigned sentRevision = 0;
};
