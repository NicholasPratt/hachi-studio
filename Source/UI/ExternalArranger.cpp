#include "ExternalArranger.h"
#include "Theme.h"

namespace
{
    constexpr int channelWidth = 50;
    constexpr int rulerHeight = 16;
    constexpr double pixelsPerBeat = 28.0;
}

class ExternalArranger::Timeline final : public juce::Component
{
public:
    explicit Timeline(ExternalArranger& arranger) : owner(arranger) {}

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::panel);
        const auto clip = g.getClipBounds();
        const auto font = Theme::font(static_cast<float>(juce::jlimit(7, 12, owner.rowHeight - 1)));
        for (size_t row = 0; row < owner.rows.size(); ++row)
        {
            const int y = rulerHeight + static_cast<int>(row) * owner.rowHeight;
            g.setColour(static_cast<int>(row) + 1 == owner.channel ? Theme::accent.withAlpha(0.13f)
                         : row % 2 == 0 ? Theme::panelLight : Theme::panel);
            g.fillRect(clip.getX(), y, clip.getWidth(), owner.rowHeight - 1);
        }
        g.setFont(Theme::font(10));
        for (int beat = clip.getX() / static_cast<int>(pixelsPerBeat); beat * pixelsPerBeat < clip.getRight(); ++beat)
        {
            const int x = juce::roundToInt(beat * pixelsPerBeat);
            g.setColour(Theme::outline);
            g.drawVerticalLine(x, static_cast<float>(rulerHeight), static_cast<float>(getHeight()));
            g.setColour(Theme::textDim);
            g.drawText(juce::String(beat + 1), x + 3, 0, 25, rulerHeight, juce::Justification::centredLeft);
        }
        g.setFont(font);
        for (size_t row = 0; row < owner.rows.size(); ++row)
        {
            const auto& blocks = owner.rows[row];
            for (size_t i = 0; i < blocks.size(); ++i)
            {
                const auto& block = blocks[i];
                const int x = i == 0 ? 0 : juce::roundToInt(blocks[i - 1].end * pixelsPerBeat);
                const juce::Rectangle<int> area(x + 1, rulerHeight + static_cast<int>(row) * owner.rowHeight + 1,
                    juce::jmax(2, juce::roundToInt(block.end * pixelsPerBeat) - x - 2), owner.rowHeight - 2);
                if (!clip.intersects(area))
                    continue;
                const bool isSelected = static_cast<int>(row) + 1 == owner.channel && static_cast<int>(i) == owner.selected;
                const auto colour = block.slot < 0 ? Theme::textDim
                    : Theme::accent.withRotatedHue(static_cast<float>(block.slot) * 0.083f);
                g.setColour(colour.withAlpha(block.available ? 0.37f : 0.14f));
                g.fillRoundedRectangle(area.toFloat(), 2);
                g.setColour(isSelected ? Theme::text : colour);
                g.drawRoundedRectangle(area.toFloat().reduced(0.5f), 2, 1);
                g.drawFittedText(block.name, area.reduced(3, 0), juce::Justification::centredLeft, 1);
            }
        }
        if (target >= 0)
        {
            const auto& blocks = owner.rows[static_cast<size_t>(owner.channel - 1)];
            if (target < static_cast<int>(blocks.size()))
            {
                const int edge = target > owner.selected ? target + 1 : target;
                const int x = edge == 0 ? 0 : juce::roundToInt(blocks[static_cast<size_t>(edge - 1)].end * pixelsPerBeat);
                g.setColour(Theme::text);
                g.fillRect(x, rulerHeight + (owner.channel - 1) * owner.rowHeight, 2, owner.rowHeight);
            }
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.y < rulerHeight)
            return;
        if (owner.isShowing())
            owner.grabKeyboardFocus();
        const int part = (e.y - rulerHeight) / owner.rowHeight + 1;
        if (part > AudioEngine::kExternalParts
            || (part != owner.channel && owner.engine.getState() == AudioEngine::State::Recording))
            return;
        owner.select(part, indexAt(part, e.x));
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu menu;
            const bool hasBlock = owner.selected >= 0;
            menu.addItem(1, "Copy", hasBlock);
            menu.addItem(2, "Cut", hasBlock);
            menu.addItem(3, "Paste", owner.clipboard.isValid());
            menu.addItem(4, "Duplicate", hasBlock);
            menu.addItem(5, "Remove", hasBlock);
            menu.addItem(6, "Insert One-Beat Rest");
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetScreenArea({ e.getScreenX(), e.getScreenY(), 1, 1 }),
                [safe = juce::Component::SafePointer<ExternalArranger>(&owner)](int result)
                {
                    if (safe != nullptr && result > 0)
                        safe->perform(static_cast<Action>(result - 1));
                });
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (!e.mods.isLeftButtonDown() || owner.selected < 0 || !e.mouseWasDraggedSinceMouseDown())
            return;
        const auto point = owner.viewport.getLocalPoint(this, e.getPosition());
        owner.viewport.autoScroll(point.x, point.y, 20, 10);
        const auto& blocks = owner.rows[static_cast<size_t>(owner.channel - 1)];
        const int hit = indexAt(owner.channel, getLocalPoint(&owner.viewport, point).x);
        target = hit < 0 ? static_cast<int>(blocks.size()) - 1 : hit;
        repaint();
    }

    void mouseUp(const juce::MouseEvent&) override
    {
        if (const int index = std::exchange(target, -1); index >= 0)
            owner.move(index);
        repaint();
    }

private:
    int indexAt(int part, int x) const
    {
        const auto& blocks = owner.rows[static_cast<size_t>(part - 1)];
        const auto it = std::find_if(blocks.begin(), blocks.end(), [x](const Block& block)
        {
            return x < juce::roundToInt(block.end * pixelsPerBeat);
        });
        return it == blocks.end() ? -1 : static_cast<int>(it - blocks.begin());
    }

    ExternalArranger& owner;
    int target = -1;
};

ExternalArranger::ExternalArranger(AudioEngine& e, Project& p, std::function<void(int)> selectChannel)
    : engine(e), project(p), onSelectChannel(std::move(selectChannel)), timeline(std::make_unique<Timeline>(*this))
{
    setWantsKeyboardFocus(true);
    viewport.setViewedComponent(timeline.get(), false);
    viewport.setScrollBarsShown(false, true);
    viewport.setScrollOnDragMode(juce::Viewport::ScrollOnDragMode::never);
    addAndMakeVisible(viewport);
    for (int slot = 0; slot < Project::kExternalPatternSlots; ++slot)
    {
        auto& button = slots[static_cast<size_t>(slot)];
        button.setButtonText("P" + juce::String(slot + 1));
        button.onClick = [this, slot] { append(slot); };
        addAndMakeVisible(button);
    }
    const std::array actions { std::pair { &copy, Action::copy }, std::pair { &cut, Action::cut },
        std::pair { &paste, Action::paste }, std::pair { &duplicate, Action::duplicate },
        std::pair { &remove, Action::remove }, std::pair { &rest, Action::rest },
        std::pair { &left, Action::left }, std::pair { &right, Action::right } };
    for (auto [button, action] : actions)
    {
        button->onClick = [this, action] { perform(action); };
        addAndMakeVisible(*button);
    }
    exportAll.onClick = [this]
    {
        auto& edit = project.getEdit();
        const auto error = project.exportAllExternalArrangements(track,
            edit.tempoSequence.toBeats(edit.getTransport().getPosition()));
        status.setText(error.isEmpty() ? "Exported to Arrange at the playhead." : error, juce::dontSendNotification);
        refresh(track, channel);
    };
    addAndMakeVisible(exportAll);
    status.setFont(Theme::font(11));
    status.setColour(juce::Label::textColourId, Theme::textDim);
    status.setText("Select a channel row to work on its blocks.", juce::dontSendNotification);
    addAndMakeVisible(status);
}

ExternalArranger::~ExternalArranger() = default;

void ExternalArranger::refresh(int nextTrack, int nextChannel)
{
    if (document != project.getEdit().state)
    {
        document = project.getEdit().state;
        clipboard = {};
        selected = -1;
    }
    if (track != nextTrack || channel != nextChannel)
        selected = -1;
    track = nextTrack;
    channel = juce::jlimit(1, AudioEngine::kExternalParts, nextChannel);

    for (int part = 1; part <= AudioEngine::kExternalParts; ++part)
    {
        auto& blocks = rows[static_cast<size_t>(part - 1)];
        blocks.clear();
        double end = 0;
        for (int slot : project.getExternalArrangement(track, part))
        {
            const auto pattern = project.getExternalPattern(track, slot, part);
            const bool isRest = slot == Project::kExternalRest;
            end += isRest ? 1.0 : pattern.beats > 0 ? pattern.beats : 4.0;
            blocks.push_back({ slot, isRest ? "Rest" : pattern.name.isNotEmpty() ? pattern.name
                : "P" + juce::String(slot + 1), end, isRest || pattern.beats > 0 });
        }
    }
    if (selected >= static_cast<int>(rows[static_cast<size_t>(channel - 1)].size()))
        selected = -1;
    updateButtons();
    resized();
    repaint();
    timeline->repaint();
}

void ExternalArranger::updateButtons()
{
    const bool editable = track >= 0 && engine.getState() != AudioEngine::State::Recording;
    const auto& blocks = rows[static_cast<size_t>(channel - 1)];
    const bool hasBlock = juce::isPositiveAndBelow(selected, static_cast<int>(blocks.size()));
    for (int slot = 0; slot < Project::kExternalPatternSlots; ++slot)
    {
        const auto pattern = project.getExternalPattern(track, slot, channel);
        auto& button = slots[static_cast<size_t>(slot)];
        button.setEnabled(editable && pattern.beats > 0);
        button.setTooltip(pattern.beats > 0 ? "Append " + pattern.name : juce::String("Empty slot"));
    }
    copy.setEnabled(hasBlock);
    for (auto* button : { &cut, &duplicate, &remove })
        button->setEnabled(editable && hasBlock);
    paste.setEnabled(editable && clipboard.isValid());
    rest.setEnabled(editable);
    left.setEnabled(editable && hasBlock && selected > 0);
    right.setEnabled(editable && hasBlock && selected + 1 < static_cast<int>(blocks.size()));
    exportAll.setEnabled(editable && std::any_of(rows.begin(), rows.end(), [](const auto& row)
    {
        return std::any_of(row.begin(), row.end(), [](const Block& block) { return block.slot >= 0; });
    }));
}

void ExternalArranger::resized()
{
    auto area = getLocalBounds().reduced(5, 0);
    auto controls = area.removeFromTop(24);
    exportAll.setBounds(controls.removeFromRight(145).reduced(1, 1));
    for (auto* button : { &copy, &cut, &paste, &duplicate, &remove, &left, &right, &rest })
        button->setBounds(controls.removeFromLeft(juce::jmin(71, juce::jmax(29, (getWidth() - 155) / 8))).reduced(1, 1));
    auto bank = area.removeFromTop(23);
    bank.removeFromLeft(channelWidth);
    for (auto& button : slots)
        button.setBounds(bank.removeFromLeft(34).reduced(1, 1));
    status.setBounds(bank.reduced(5, 0));
    area.removeFromLeft(channelWidth);
    viewport.setBounds(area);
    rowHeight = juce::jmax(5, (area.getHeight() - rulerHeight - viewport.getScrollBarThickness()) / AudioEngine::kExternalParts);
    double end = 0;
    for (const auto& row : rows)
        if (!row.empty())
            end = std::max(end, row.back().end);
    timeline->setSize(juce::jmax(area.getWidth(), juce::roundToInt(end * pixelsPerBeat) + 36),
                      rulerHeight + rowHeight * AudioEngine::kExternalParts);
}

void ExternalArranger::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    g.setFont(Theme::font(10));
    g.setColour(Theme::textDim);
    g.drawText("MIDI", 8, viewport.getY(), channelWidth - 4, rulerHeight, juce::Justification::centredLeft);
    g.setFont(Theme::font(static_cast<float>(juce::jlimit(7, 12, rowHeight - 1))));
    for (int part = 1; part <= AudioEngine::kExternalParts; ++part)
    {
        const juce::Rectangle<int> bounds(5, viewport.getY() + rulerHeight + (part - 1) * rowHeight, channelWidth, rowHeight);
        g.setColour(part == channel ? Theme::accent.withAlpha(0.25f) : Theme::panelLight);
        g.fillRect(bounds.withTrimmedBottom(1));
        g.setColour(part == channel ? Theme::text : Theme::textDim);
        g.drawText(juce::String(part), bounds.reduced(5, 0), juce::Justification::centredLeft);
    }
}

void ExternalArranger::select(int nextChannel, int block)
{
    if (channel != nextChannel && engine.getState() == AudioEngine::State::Recording)
        return;
    if (channel != nextChannel)
        onSelectChannel(nextChannel);
    selected = block;
    refresh(track, channel);
}

void ExternalArranger::mouseDown(const juce::MouseEvent& e)
{
    const int y = e.y - viewport.getY() - rulerHeight;
    if (e.x < viewport.getX() && y >= 0 && y < rowHeight * AudioEngine::kExternalParts)
    {
        if (isShowing())
            grabKeyboardFocus();
        select(y / rowHeight + 1, -1);
    }
}

void ExternalArranger::append(int slot)
{
    auto blocks = project.getExternalArrangement(track, channel);
    blocks.push_back(slot);
    project.setExternalArrangement(track, blocks, channel);
    selected = static_cast<int>(blocks.size()) - 1;
    refresh(track, channel);
    if (!rows[static_cast<size_t>(channel - 1)].empty())
    {
        const auto end = rows[static_cast<size_t>(channel - 1)].back().end;
        const int x = juce::roundToInt(end * pixelsPerBeat) + 4;
        if (x > viewport.getViewPositionX() + viewport.getWidth())
            viewport.setViewPosition(x - viewport.getWidth(), 0);
    }
}

void ExternalArranger::move(int index)
{
    auto blocks = project.getExternalArrangement(track, channel);
    const int size = static_cast<int>(blocks.size());
    if (engine.getState() == AudioEngine::State::Recording || index == selected
        || !juce::isPositiveAndBelow(index, size) || !juce::isPositiveAndBelow(selected, size))
        return;
    const int slot = blocks[static_cast<size_t>(selected)];
    blocks.erase(blocks.begin() + selected);
    blocks.insert(blocks.begin() + index, slot);
    project.setExternalArrangement(track, blocks, channel);
    selected = index;
    refresh(track, channel);
}

void ExternalArranger::perform(Action action)
{
    auto blocks = project.getExternalArrangement(track, channel);
    const bool hasBlock = juce::isPositiveAndBelow(selected, static_cast<int>(blocks.size()));
    if (action != Action::copy && engine.getState() == AudioEngine::State::Recording)
        return;
    if (action == Action::copy || action == Action::cut)
    {
        if (!hasBlock)
            return;
        clipboard = project.copyExternalBlock(track, channel, selected);
        if (!clipboard.isValid())
            return;
        status.setText("Copied from MIDI " + juce::String(channel) + ".", juce::dontSendNotification);
    }
    if (action == Action::cut || action == Action::remove)
    {
        if (!hasBlock)
            return;
        blocks.erase(blocks.begin() + selected);
        project.setExternalArrangement(track, blocks, channel);
        selected = juce::jmin(selected, static_cast<int>(blocks.size()) - 1);
    }
    else if (action == Action::paste || action == Action::duplicate || action == Action::rest)
    {
        const int index = hasBlock ? selected + 1 : static_cast<int>(blocks.size());
        if (action == Action::paste)
        {
            const auto error = project.pasteExternalBlock(track, channel, index, clipboard);
            status.setText(error.isEmpty() ? "Pasted to MIDI " + juce::String(channel) + "." : error,
                           juce::dontSendNotification);
            if (error.isNotEmpty())
                return;
        }
        else
        {
            if (action == Action::duplicate && !hasBlock)
                return;
            blocks.insert(blocks.begin() + index, action == Action::rest ? Project::kExternalRest
                                                                        : blocks[static_cast<size_t>(selected)]);
            project.setExternalArrangement(track, blocks, channel);
        }
        selected = index;
    }
    else if (action == Action::left || action == Action::right)
    {
        move(selected + (action == Action::left ? -1 : 1));
        return;
    }
    refresh(track, channel);
}

void ExternalArranger::performShortcut(Shortcuts::Command command)
{
    using namespace Shortcuts;
    switch (command)
    {
        case cmdCopy: perform(Action::copy); break;
        case cmdCut: perform(Action::cut); break;
        case cmdPaste: perform(Action::paste); break;
        case cmdDuplicate: perform(Action::duplicate); break;
        case cmdDelete: perform(Action::remove); break;
        default: break;
    }
}
