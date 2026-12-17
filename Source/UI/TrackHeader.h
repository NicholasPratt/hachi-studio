#pragma once

#include "Widgets.h"
#include "../Project/Project.h"

/** Fills an input selector with the device's inputs: mono channels and the stereo pairs set up in Audio Settings. */
void fillInputSelector(juce::ComboBox& box, const std::vector<AudioEngine::Input>& inputs);
/** Selects the item that matches the track's current input setting. */
void showTrackInput(juce::ComboBox& box, const TrackParams& p);
/** Writes the selected item back to the track. */
void applyInputSelection(const juce::ComboBox& box, TrackParams& p);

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
    juce::TextButton arm { "R" }, mute { "M" }, solo { "S" }, monitor { "I" }, automation { "A" };
    juce::ComboBox input;
    juce::TextButton boardButton;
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
    juce::Slider volume, pan;
    // An external track shows these instead of the volume and pan: its sound is set on the instrument.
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
