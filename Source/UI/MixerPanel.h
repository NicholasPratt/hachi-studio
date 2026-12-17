#pragma once

#include "Widgets.h"
#include "LoudnessPanel.h"
#include "StripEq.h"
#include "TrackIcon.h"
#include "../Project/Project.h"

/** A small labelled rotary knob. */
class Knob : public juce::Component
{
public:
    Knob(const juce::String& label, juce::Colour colour);
    juce::Slider slider;
    void resized() override;
private:
    juce::Label caption;
};

/** A track's plugin inserts: click an empty slot to add a plugin, click a plugin to
    open its editor, click its power button to bypass it (or turn it back on), drag it up or
    down to change the order, right-click it to bypass, move or remove it. */
class InsertSlots : public juce::Component
{
public:
    InsertSlots(AudioEngine&, Project&, int trackIndex);
    void refresh();
    void paint(juce::Graphics&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;

    static constexpr int kSlotHeight = 16, kGap = 2;
    static int preferredHeight() { return AudioEngine::kMaxInserts * (kSlotHeight + kGap); }

private:
    struct Slot { te::Plugin* plugin; juce::String name; bool enabled; bool operator==(const Slot&) const = default; };
    juce::Rectangle<int> slotBounds(int i) const;
    /** The bypass button at the right of a slot with a plugin in it. */
    juce::Rectangle<int> powerBounds(int i) const;
    void toggleBypass(te::Plugin&);
    void showAddMenu();
    void showPluginMenu(te::Plugin&);
    void move(int from, int to);
    void endDrag();

    AudioEngine& engine;
    Project& project;
    const int index;
    std::vector<Slot> slots, pendingSlots;
    std::vector<te::Plugin*> plugins;
    int dragFrom = -1, dragTo = -1;   // the slot being dragged and where it would go; dragTo is -1 until it's dragged
};

class ChannelStrip : public juce::Component
{
public:
    ChannelStrip(AudioEngine&, Project&, int trackIndex);
    ~ChannelStrip() override;
    void refresh();
    void setMeter(float l, float r) { meter.setPeaks(l, r); }
    /** Feeds the EQ's analyser, and switches the track's tap off while nothing shows it. */
    void tickSpectrum();
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    void openEq();

    AudioEngine& engine;
    Project& project;
    TrackParams& params;
    juce::String paintedName;
    juce::uint32 paintedColour = 0;
    TrackIcon::Kind paintedKind = TrackIcon::Kind::Audio;
    const int index;

    StripEq eq;
    juce::Component::SafePointer<StripEq> eqPopup;
    Knob send1 { "B1", Theme::monitor }, send2 { "B2", Theme::solo };
    juce::Slider pan { juce::Slider::LinearHorizontal, juce::Slider::NoTextBox };
    InsertSlots inserts;
    juce::TextButton mainRoute { "Main" };
    juce::TextButton mute { "M" }, solo { "S" };
    juce::Slider fader;
    juce::Label faderValue;
    LevelMeter meter { true };
};

class OutputStrip : public juce::Component
{
public:
    OutputStrip(AudioEngine&, Project&, int mixerIndex);
    void refresh();
    void setMeter(float l, float r) { meter.setPeaks(l, r); }
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    AudioEngine& engine;
    Project& project;
    OutputParams& params;
    const bool isBus, bus1;
    const juce::String name;
    const juce::Colour colour;
    Knob room { "DECAY", Theme::monitor }, damping { "DAMP", Theme::monitor }, wet { "WET", Theme::monitor };
    juce::TextButton reverb { "Reverb" }, toMain { "Main" }, toBus2 { "Bus 2" };
    InsertSlots inserts;
    juce::TextButton mute { "M" }, solo { "S" };   // the buses
    juce::TextButton mono { "MONO" };              // Main
    juce::Slider fader;
    juce::Label faderValue;
    LevelMeter meter { true, true };
};

class MixerPanel : public juce::Component
{
public:
    MixerPanel(AudioEngine&, Project&);
    void refresh();
    void setMeter(int track, float l, float r) { strips[(size_t) track]->setMeter(l, r); }
    void setMasterMeter(float l, float r) { master.setMeter(l, r); }
    void setBusMeter(int bus, float l, float r) { (bus == 0 ? bus1 : bus2).setMeter(l, r); }
    void tickLoudness() { loudness.tick(); }
    void tickSpectra() { for (auto& s : strips) s->tickSpectrum(); }
    void paint(juce::Graphics&) override;
    void resized() override;

    static constexpr int kHeight = 330 + 76;   // knobs, inserts, fader
    static constexpr int kMinHeight = 250;       // inserts, fader
    static constexpr int kKnobsHeight = 368;     // any shorter and the strips put their knobs away

private:
    std::array<std::unique_ptr<ChannelStrip>, kNumTracks> strips;
    OutputStrip bus1, bus2, master;
    LoudnessPanel loudness;
};
