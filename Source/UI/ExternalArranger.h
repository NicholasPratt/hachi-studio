#pragma once

#include "../Project/Project.h"
#include "Shortcuts.h"

class ExternalArranger final : public juce::Component
{
public:
    ExternalArranger(AudioEngine&, Project&, std::function<void(int)> selectChannel);
    ~ExternalArranger() override;

    void refresh(int track, int channel);
    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void performShortcut(Shortcuts::Command);
    bool hasSelectedBlock() const { return selected >= 0; }
    bool canPasteBlock() const { return clipboard.isValid(); }

private:
    class Timeline;
    struct Block { int slot; juce::String name; double end; bool available; };
    enum class Action { copy, cut, paste, duplicate, remove, rest, left, right };
    void perform(Action);
    void select(int channel, int block);
    void append(int slot);
    void move(int index);
    void updateButtons();

    AudioEngine& engine;
    Project& project;
    std::function<void(int)> onSelectChannel;
    juce::ValueTree document, clipboard;
    int track = -1, channel = 1, selected = -1, rowHeight = 12;
    std::array<std::vector<Block>, AudioEngine::kExternalParts> rows;
    std::unique_ptr<Timeline> timeline;
    juce::Viewport viewport;
    std::array<juce::TextButton, Project::kExternalPatternSlots> slots;
    juce::TextButton copy { "Copy" }, cut { "Cut" }, paste { "Paste" }, duplicate { "Duplicate" },
                     remove { "Remove" }, rest { "+ Rest" }, left { "Move Left" }, right { "Move Right" },
                     exportAll { "Export All to Arrange" };
    juce::Label status;
};
