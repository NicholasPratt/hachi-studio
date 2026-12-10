#pragma once

#include "../Audio/AudioEngine.h"
#include "../Audio/MidiControl.h"

class ExternalMidiPanel final : public juce::Component
{
public:
    enum class Page { Mixer, Patches };

    explicit ExternalMidiPanel(AudioEngine&);
    ~ExternalMidiPanel() override;
    void showPage(int track, Page);
    void refresh();
    void paint(juce::Graphics&) override;
    void resized() override;

private:
    struct PartRow;
    void choosePatchFile();
    void choosePatch();
    void refreshPatch();
    void editSelectedPart(const std::function<void(AudioEngine::ExternalPart&)>&);
    void setPatchList(const juce::String&);

    AudioEngine& engine;
    int track = -1;
    Page page = Page::Mixer;
    juce::Component mixer, patches, partRows;
    juce::Viewport scroll;
    std::array<std::unique_ptr<PartRow>, AudioEngine::kExternalParts> rows;
    juce::ToggleButton incoming { "Route by incoming MIDI channel" }, sendPatch { "Send Bank and Program" };
    juce::Label mixerLabels[9], instrument, patchLabels[3];
    juce::TextButton load { "Load Patch List..." }, clear { "Clear" }, patch;
    juce::Slider numbers[3];
    std::unique_ptr<juce::FileChooser> chooser;
    MidiControlEffect::PatchList patchList;
    juce::String patchText;
    juce::StringArray sources;
};
