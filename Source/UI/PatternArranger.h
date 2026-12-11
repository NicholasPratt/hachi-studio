#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

class PatternArranger final : public juce::Component
{
public:
    static constexpr int kSlots = 8;
    static constexpr int kHeight = 214;

    struct Slot
    {
        juce::String name;
        double beats = 0;
        bool available = false;
    };

    struct Callbacks
    {
        std::function<std::vector<int>()> getSequence;
        std::function<void(const std::vector<int>&)> setSequence;
        std::function<Slot(int)> getSlot;
        std::function<juce::String()> getDestination;
        std::function<bool()> canExport;
        std::function<juce::String()> exportSequence;
    };

    explicit PatternArranger(Callbacks);
    ~PatternArranger() override;
    void refresh();
    void resized() override;

private:
    class Content;
    std::unique_ptr<Content> content;
};
