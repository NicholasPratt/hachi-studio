#pragma once

#include "Widgets.h"
#include "TrackIcon.h"
#include "../Project/Project.h"

/** The controls at the left of each lane. */
class TrackHeader : public juce::Component
{
public:
    TrackHeader(AudioEngine&, Project&, int trackIndex);

    void setInputs(const std::vector<AudioEngine::Input>& inputs);
    void refresh();                      // pull values from the track (they may change elsewhere)
    void setMeter(float left, float right) { meter.setPeaks(left, right); }
    void setSelected(bool shouldBeSelected) { if (selected != shouldBeSelected) { selected = shouldBeSelected; repaint(); } }

    std::function<void()> onChanged;     // something the lanes draw (arm state) changed

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    std::function<void()> onClicked;
    /** The height of the clip row beside this header (and of its automation lane). */
    void setRowHeight(int h) { if (rowHeight != h) { rowHeight = h; resized(); } }
    /** The external sequencer's pages a header can open. */
    enum class ExternalPage { Notes, Mixer, Arranger };
    std::function<void()> onShowMidiSettings;
    std::function<void(ExternalPage)> onOpenExternal;

private:
    void edited();
    void styleMonitorButton();
    void showTrackMenu();
    /** The source button's menu: the track's type, each with its inputs (MIDI: device, then channel). */
    void showSourceMenu();
    /** Changes the track's type: the track menu's items (1 audio, 2 MIDI, 3 external, 5 guitar, 6 bass). */
    void chooseKind(int item);
    void styleSource();
    void showInstrumentMenu();
    void toggleLanes();
    void styleAutomationButton();
    void setMidi(bool);
    void leaveExternalTrack(bool midi);
    void updateKind();

    AudioEngine& engine;
    Project& project;
    const int index;
    TrackParams& params;
    bool selected = false;
    int rowHeight = 84;

    juce::Label name;
    /** Record arm: a red disc with a white centre, dim until armed. */
    struct ArmButton : juce::Button
    {
        ArmButton() : juce::Button("Arm") {}
        void paintButton(juce::Graphics&, bool highlighted, bool down) override;
    };
    /** Input monitoring: a speaker, dim when off, with sound waves when on (and an A for auto). */
    struct MonitorButton : juce::Button
    {
        MonitorButton() : juce::Button("Monitor") {}
        void paintButton(juce::Graphics&, bool highlighted, bool down) override;
        int mode = 0;   // MonitorMode
    };
    /** A tile in the track's colour with a silhouette of what the track is: a microphone, a guitar or
        bass headstock, a keyboard or a sound module. Click it for the type and input menu. */
    struct KindIcon : juce::Component, juce::SettableTooltipClient
    {
        using Kind = TrackIcon::Kind;
        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent&) override { if (onClick) onClick(); }
        Kind kind = Kind::Audio;
        juce::Colour colour;
        std::function<void()> onClick;
    };
    KindIcon kindIcon;
    ArmButton arm;
    MonitorButton monitor;
    juce::TextButton automation { "A" };   // volume, mute and solo are in the mixers
    juce::TextButton source;   // the track's type and input, e.g. "Guitar · In 1"
    std::vector<AudioEngine::Input> inputs;   // the device's: mono channels and the pairs set up in Audio Settings
    juce::TextButton boardButton { "Pedalboard" };
    std::unique_ptr<juce::DocumentWindow> boardWindow;
    void openBoard();
    juce::TextButton instrument;   // MIDI tracks show this instead of the input
    bool shownAsMidi = false, shownFrozen = false;
    int shownExternalChannel = 0;
    juce::String shownInstrument;
    AudioEngine::MidiRouting shownRouting;
    // Instrument menu items for the MIDI routing (the plugin list uses ids far above these).
    enum { kAllInputs = 1000, kFirstInput, kMissingInput = 1999, kAnyChannel = 2000, kNoOutput = 3000, kFirstOutput,
           kMissingOutput = 3998, kBothPlay = 3999, kMidiSettings = 4000, kFirstBuiltIn = 5000, kExternalPart = 6000 };
    // An external track's sound is set on the instrument: these open its pages.
    juce::TextButton midiMixer { "MIDI Mixer" }, midiArranger { "Arranger" };
    LevelMeter meter { false };

    /** A lane's tab beside the automation row: what it controls and its value now. Click to
        show the lane; click the shown one to choose its control. */
    struct LaneLabel : juce::Component
    {
        LaneLabel(TrackHeader& h, int l) : header(h), lane(l) {}
        void paint(juce::Graphics&) override;
        void mouseDown(const juce::MouseEvent&) override;
        TrackHeader& header;
        const int lane;
        juce::String shown;
    };
    std::array<std::unique_ptr<LaneLabel>, AudioEngine::kAutomationLanes> laneLabels;
};
