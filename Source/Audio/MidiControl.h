#pragma once

#include "Effects.h"
#include <array>

class MidiControlEffect final : public EffectPlugin
{
public:
    explicit MidiControlEffect(te::PluginCreationInfo);
    ~MidiControlEffect() override;

    static const char* getPluginName() { return "MIDI Control"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    Kind getKind() const override { return Kind::MidiEffect; }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int n) override { return n; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;

    struct PatchAddress
    {
        int msb = -1, lsb = -1, program = -1;
        bool operator==(const PatchAddress&) const = default;
    };

    struct Patch
    {
        PatchAddress address;
        juce::String name, group;
    };

    struct PatchList
    {
        juce::String instrument;
        std::vector<Patch> patches;
    };

    static juce::Result readPatchListFile(const juce::File&, juce::String& text);
    static juce::Result parsePatchList(const juce::String& json, PatchList&);
    juce::String getPatchListText() const;
    juce::Result loadPatchList(const juce::File&);
    void clearPatchList();
    PatchAddress getPatchAddress() const;
    void selectPatch(PatchAddress);
    std::vector<juce::Identifier> getPresetProperties() const override;
    void restorePluginStateFromValueTree(const juce::ValueTree&) override;

private:
    void setPatchListText(const juce::String&);
    static inline const juce::Identifier patchListProperty { "patchListJson" };

    struct Controller
    {
        te::AutomatableParameter* type = nullptr;
        te::AutomatableParameter* value = nullptr;
        int lastType = 0;
        int lastValue = -1;
    };

    struct HeldNote
    {
        int output = 0;
        int count = 0;
    };

    te::AutomatableParameter *channel, *transpose, *scale, *root;
    te::AutomatableParameter *bankEnabled, *msb, *lsb, *program, *ccEnabled;
    std::array<Controller, 5> controllers;
    std::array<std::array<HeldNote, 128>, 16> held {};
    te::MidiMessageArray prefix;
    int lastChannel = -1, lastMsb = -1, lastLsb = -1, lastProgram = -1;
    bool wasPlaying = false;
    std::atomic<unsigned> patchRevision { 0 };
};
