#include "PatternArranger.h"
#include "Theme.h"

class PatternArranger::Content : public juce::Component
{
public:
    explicit Content(Callbacks actions)
        : callbacks(std::move(actions)), timeline(*this)
    {
        for (int slot = 0; slot < kSlots; ++slot)
        {
            auto& button = slotButtons[static_cast<size_t>(slot)];
            button.setButtonText("Pattern " + juce::String(slot + 1));
            button.onClick = [this, slot]
            {
                auto next = sequence;
                next.push_back(slot);
                editSequence(next, static_cast<int>(next.size()) - 1);
            };
            addAndMakeVisible(button);
        }

        viewport.setViewedComponent(&timeline, false);
        viewport.setScrollBarsShown(false, true);
        viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
        addAndMakeVisible(viewport);
        for (auto* button : { &earlier, &later, &duplicate, &remove, &exportButton })
            addAndMakeVisible(*button);
        earlier.onClick = [this] { moveBlock(selected - 1); };
        later.onClick = [this] { moveBlock(selected + 1); };
        duplicate.onClick = [this]
        {
            if (hasSelection())
            {
                auto next = sequence;
                next.insert(next.begin() + selected + 1, sequence[static_cast<size_t>(selected)]);
                editSequence(next, selected + 1);
            }
        };
        remove.onClick = [this]
        {
            if (hasSelection())
            {
                auto next = sequence;
                next.erase(next.begin() + selected);
                editSequence(next, juce::jmin(selected, static_cast<int>(next.size()) - 1));
            }
        };
        exportButton.onClick = [this]
        {
            const auto error = callbacks.exportSequence();
            status.setText(error.isEmpty() ? "Exported " + juce::String(sequence.size()) + " clips." : error,
                           juce::dontSendNotification);
        };
        for (auto* label : { &hint, &destination, &status })
        {
            label->setFont(Theme::font(12.0f));
            label->setColour(juce::Label::textColourId, Theme::textDim);
            addAndMakeVisible(*label);
        }
        hint.setText("Click a pattern to append it. Drag blocks to reorder them.", juce::dontSendNotification);
        refresh();
    }

    void refresh()
    {
        const auto next = callbacks.getSequence();
        if (sequence != next)
        {
            sequence = next;
            selected = -1;
            status.setText({}, juce::dontSendNotification);
        }

        std::array<double, kSlots> lengths;
        for (int slot = 0; slot < kSlots; ++slot)
        {
            const auto pattern = callbacks.getSlot(slot);
            const auto index = static_cast<size_t>(slot);
            lengths[index] = pattern.beats;
            names[index] = pattern.name;
            slotButtons[index].setTooltip(pattern.available ? "Append " + pattern.name + " to the timeline."
                                                            : juce::String("Empty pattern slot"));
            slotButtons[index].setEnabled(pattern.available);
            populated[index] = pattern.available;
        }
        edges.assign(1, 0);
        for (int slot : sequence)
            edges.push_back(edges.back() + juce::jmax(4, juce::roundToInt(lengths[static_cast<size_t>(slot)] * pixelsPerBeat)));

        earlier.setEnabled(hasSelection() && selected > 0);
        later.setEnabled(hasSelection() && selected + 1 < static_cast<int>(sequence.size()));
        duplicate.setEnabled(hasSelection());
        remove.setEnabled(hasSelection());
        const auto target = callbacks.getDestination();
        destination.setText(target, juce::dontSendNotification);
        exportButton.setEnabled(!sequence.empty() && callbacks.canExport());
        updateTimeline();
    }

    void resized() override
    {
        auto area = getLocalBounds().reduced(8, 0);
        hint.setBounds(area.removeFromTop(20));
        auto bank = area.removeFromTop(25);
        for (auto& button : slotButtons)
            button.setBounds(bank.removeFromLeft(juce::jmin(92, area.getWidth() / kSlots)).reduced(0, 1).withTrimmedRight(6));
        area.removeFromTop(4);
        viewport.setBounds(area.removeFromTop(juce::jlimit(0, 84, area.getHeight() - 49)));
        area.removeFromTop(4);
        auto controls = area.removeFromTop(24);
        for (auto* button : { &earlier, &later, &duplicate, &remove })
            button->setBounds(controls.removeFromLeft(86).withTrimmedRight(6));
        exportButton.setBounds(controls.removeFromRight(156));
        destination.setBounds(controls);
        status.setBounds(area.removeFromTop(21));
        updateTimeline();
    }

private:
    static constexpr int pixelsPerBeat = 32;
    static constexpr int blockTop = 23, blockHeight = 41;

    class Timeline : public juce::Component
    {
    public:
        explicit Timeline(Content& panel) : owner(panel) {}

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::panelLight);
            const auto clip = g.getClipBounds();
            g.setFont(Theme::font(11.0f));
            for (int beat = clip.getX() / pixelsPerBeat; beat * pixelsPerBeat < clip.getRight(); ++beat)
            {
                const int x = beat * pixelsPerBeat;
                g.setColour(Theme::textDim);
                g.drawText(juce::String(beat + 1), x + 3, 0, pixelsPerBeat - 3, 20, juce::Justification::centredLeft);
                g.setColour(Theme::textDim.withAlpha(0.20f));
                g.drawVerticalLine(x, 19.0f, static_cast<float>(getHeight()));
            }

            for (size_t i = 0; i < owner.sequence.size(); ++i)
            {
                const auto bounds = blockBounds(i);
                if (!clip.intersects(bounds))
                    continue;
                const auto slot = static_cast<size_t>(owner.sequence[i]);
                const auto colour = Theme::accent.withRotatedHue(static_cast<float>(slot) * 0.083f);
                const bool isSelected = static_cast<int>(i) == owner.selected;
                g.setColour(owner.populated[slot] ? colour.withAlpha(isSelected ? 0.50f : 0.25f) : Theme::panel);
                g.fillRoundedRectangle(bounds.toFloat(), 4.0f);
                g.setColour(isSelected ? Theme::text : colour);
                g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 4.0f, 1.0f);
                g.drawFittedText(owner.names[slot].isNotEmpty() ? owner.names[slot] : "P" + juce::String(slot + 1) + " empty",
                                 bounds.reduced(5, 0), juce::Justification::centred, 1);
            }

            if (owner.hasSelection() && dragTarget != owner.selected
                && juce::isPositiveAndBelow(dragTarget, static_cast<int>(owner.sequence.size())))
            {
                g.setColour(Theme::text);
                const auto bounds = blockBounds(static_cast<size_t>(dragTarget));
                const int x = dragTarget > owner.selected ? bounds.getRight() : bounds.getX();
                g.fillRect(x - 1, blockTop, 3, blockHeight);
            }
            if (owner.sequence.empty())
            {
                g.setColour(Theme::textDim);
                g.drawText("Add a pattern to start", 10, blockTop, 240, blockHeight, juce::Justification::centredLeft);
            }
        }

        void mouseDown(const juce::MouseEvent& event) override
        {
            if (!event.mods.isLeftButtonDown())
                return;
            owner.selected = juce::isPositiveAndBelow(event.y - blockTop, blockHeight)
                && juce::isPositiveAndBelow(event.x, owner.edges.back()) ? blockAt(event.x) : -1;
            owner.refresh();
        }

        void mouseDrag(const juce::MouseEvent& event) override
        {
            if (!owner.hasSelection() || !event.mouseWasDraggedSinceMouseDown())
                return;
            const auto local = owner.viewport.getLocalPoint(this, event.getPosition());
            owner.viewport.autoScroll(local.x, local.y, 24, 12);
            dragTarget = blockAt(getLocalPoint(&owner.viewport, local).x);
            repaint();
        }

        void mouseUp(const juce::MouseEvent&) override
        {
            const int target = std::exchange(dragTarget, -1);
            if (target >= 0)
                owner.moveBlock(target);
            repaint();
        }

    private:
        juce::Rectangle<int> blockBounds(size_t index) const
        {
            const int x = owner.edges[index];
            return { x + 1, blockTop, owner.edges[index + 1] - x - 2, blockHeight };
        }

        int blockAt(int x) const
        {
            const auto edge = std::upper_bound(owner.edges.begin(), owner.edges.end(), x);
            return juce::jlimit(0, static_cast<int>(owner.sequence.size()) - 1,
                               static_cast<int>(edge - owner.edges.begin()) - 1);
        }

        Content& owner;
        int dragTarget = -1;
    };

    bool hasSelection() const { return juce::isPositiveAndBelow(selected, static_cast<int>(sequence.size())); }

    void moveBlock(int target)
    {
        if (!hasSelection() || target == selected || !juce::isPositiveAndBelow(target, static_cast<int>(sequence.size())))
            return;

        auto next = sequence;
        const int slot = next[static_cast<size_t>(selected)];
        next.erase(next.begin() + selected);
        next.insert(next.begin() + target, slot);
        editSequence(next, target);
    }

    void editSequence(const std::vector<int>& next, int selection)
    {
        callbacks.setSequence(next);
        sequence = next;
        selected = selection;
        status.setText({}, juce::dontSendNotification);
        refresh();
        if (hasSelection())
        {
            const auto index = static_cast<size_t>(selected);
            const int left = viewport.getViewPositionX();
            const int right = left + viewport.getMaximumVisibleWidth();
            if (edges[index] < left)
                viewport.setViewPosition(edges[index], 0);
            else if (edges[index + 1] > right)
                viewport.setViewPosition(edges[index + 1] - viewport.getMaximumVisibleWidth(), 0);
        }
    }

    void updateTimeline()
    {
        timeline.setSize(juce::jmax(viewport.getWidth(), edges.back() + 2), blockTop + blockHeight + 4);
        timeline.repaint();
    }

    Callbacks callbacks;
    std::array<juce::String, kSlots> names;
    std::vector<int> sequence, edges { 0 };
    std::array<bool, kSlots> populated {};
    int selected = -1;
    Timeline timeline;
    juce::Viewport viewport;
    std::array<juce::TextButton, kSlots> slotButtons;
    juce::TextButton earlier { "Move Left" }, later { "Move Right" }, duplicate { "Duplicate" }, remove { "Remove" };
    juce::TextButton exportButton { "Export to Arrange" };
    juce::Label hint, destination, status;
};

PatternArranger::PatternArranger(Callbacks callbacks)
    : content(std::make_unique<Content>(std::move(callbacks)))
{
    addAndMakeVisible(*content);
}

PatternArranger::~PatternArranger() = default;

void PatternArranger::refresh() { content->refresh(); }
void PatternArranger::resized() { content->setBounds(getLocalBounds()); }
