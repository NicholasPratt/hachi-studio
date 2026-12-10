#include "ExternalMidiPanel.h"
#include "Theme.h"

namespace
{
    const juce::Identifier patchListID { "hachiExternalPatchList" };
    constexpr int partRowHeight = 28;
    constexpr std::array<int, 8> columnWidths { 42, 34, 34, 34, 100, 168, 88, 88 };

    juce::Rectangle<int> cell(juce::Rectangle<int> area, size_t index)
    {
        for (size_t i = 0; i < index; ++i)
            area.removeFromLeft(columnWidths[i]);
        return area.removeFromLeft(index < columnWidths.size() ? columnWidths[index] : 88).reduced(3, 2);
    }

    void styleLabel(juce::Label& label, const juce::String& text)
    {
        label.setText(text, juce::dontSendNotification);
        label.setFont(Theme::font(11.f, true));
        label.setJustificationType(juce::Justification::centred);
    }

    void setupNumber(juce::Slider& slider, juce::Slider::SliderStyle style, const juce::String& description)
    {
        slider.setSliderStyle(style);
        slider.setTextBoxStyle(juce::Slider::TextBoxLeft, false, 44, 22);
        slider.setRange(0, 127, 1);
        slider.setScrollWheelEnabled(false);
        slider.setTooltip(description);
    }
}

struct ExternalMidiPanel::PartRow final : juce::Component
{
    PartRow(ExternalMidiPanel& o, int ch) : owner(o), channel(ch)
    {
        styleLabel(number, juce::String(ch));
        addAndMakeVisible(number);
        for (auto* button : { &arm, &mute, &solo })
        {
            button->setClickingTogglesState(true);
            addAndMakeVisible(*button);
        }
        arm.setColour(juce::TextButton::buttonOnColourId, Theme::record);
        arm.setTooltip("Arm MIDI channel " + juce::String(ch) + " for recording");
        mute.setTooltip("Mute this part");
        solo.setTooltip("Solo this part");
        arm.onClick = [this] { edit([&](auto& p) { p.armed = arm.getToggleState(); }); };
        mute.onClick = [this] { edit([&](auto& p) { p.controls.muted = mute.getToggleState(); }); };
        solo.onClick = [this] { edit([&](auto& p) { p.solo = solo.getToggleState(); }); };

        mode.addItem("Overdub", 1);
        mode.addItem("Replace", 2);
        mode.onChange = [this] { edit([&](auto& p) { p.replace = mode.getSelectedId() == 2; }); };
        source.onChange = [this]
        {
            const int index = source.getSelectedId() - 2;
            if (index >= -1)
                edit([&](auto& p) { p.source = index == -1 ? juce::String() : sourceNames[index]; });
        };
        addAndMakeVisible(mode);
        addAndMakeVisible(source);

        setupNumber(volume, juce::Slider::LinearBar, "MIDI volume (CC 7)");
        setupNumber(pan, juce::Slider::LinearBar, "MIDI pan (CC 10), center 64");
        setupNumber(expression, juce::Slider::LinearBar, "MIDI expression (CC 11)");
        const auto connect = [this](juce::Slider& slider, int MidiOutPlugin::Part::* field)
        {
            auto commit = [this, &slider, field]
            {
                edit([&](auto& p) { p.controls.*field = (int) slider.getValue(); });
            };
            slider.onDragEnd = commit;
            slider.onValueChange = [&slider, commit] { if (!slider.isMouseButtonDown()) commit(); };
            addAndMakeVisible(slider);
        };
        connect(volume, &MidiOutPlugin::Part::volume);
        connect(pan, &MidiOutPlugin::Part::pan);
        connect(expression, &MidiOutPlugin::Part::expression);
    }

    void refresh(const juce::StringArray& inputs)
    {
        const auto part = owner.engine.getExternalPart(owner.track, channel);
        auto options = inputs;
        if (part.source.isNotEmpty() && !options.contains(part.source))
            options.add(part.source);
        if (options != sourceNames || source.getNumItems() == 0)
        {
            sourceNames = std::move(options);
            source.clear(juce::dontSendNotification);
            source.addItem("All Inputs", 1);
            for (int i = 0; i < sourceNames.size(); ++i)
                source.addItem(sourceNames[i] + (inputs.contains(sourceNames[i]) ? juce::String() : " (offline)"), i + 2);
        }
        source.setSelectedId(part.source.isEmpty() ? 1 : sourceNames.indexOf(part.source) + 2, juce::dontSendNotification);
        arm.setToggleState(part.armed, juce::dontSendNotification);
        mute.setToggleState(part.controls.muted, juce::dontSendNotification);
        solo.setToggleState(part.solo, juce::dontSendNotification);
        mode.setSelectedId(part.replace ? 2 : 1, juce::dontSendNotification);
        if (!volume.isMouseButtonDown()) volume.setValue(part.controls.volume, juce::dontSendNotification);
        if (!pan.isMouseButtonDown()) pan.setValue(part.controls.pan, juce::dontSendNotification);
        if (!expression.isMouseButtonDown()) expression.setValue(part.controls.expression, juce::dontSendNotification);
        const bool editInput = owner.engine.getState() != AudioEngine::State::Recording;
        arm.setEnabled(editInput);
        source.setEnabled(editInput);
        mode.setEnabled(editInput);
    }

    void resized() override
    {
        std::array<juce::Component*, 9> controls { &number, &arm, &mute, &solo, &mode, &source, &volume, &pan, &expression };
        for (size_t i = 0; i < controls.size(); ++i)
            controls[i]->setBounds(cell(getLocalBounds(), i));
    }

    void paint(juce::Graphics& g) override
    {
        if (channel == owner.engine.getExternalChannel(owner.track))
        {
            g.setColour(Theme::accent.withAlpha(0.15f));
            g.fillRect(getLocalBounds());
        }
    }

private:
    void edit(const std::function<void(AudioEngine::ExternalPart&)>& change)
    {
        auto part = owner.engine.getExternalPart(owner.track, channel);
        change(part);
        owner.engine.setExternalPart(owner.track, channel, part);
    }

    ExternalMidiPanel& owner;
    int channel;
    juce::Label number;
    juce::TextButton arm { "R" }, mute { "M" }, solo { "S" };
    juce::ComboBox mode, source;
    juce::Slider volume, pan, expression;
    juce::StringArray sourceNames;
};

ExternalMidiPanel::ExternalMidiPanel(AudioEngine& e) : engine(e)
{
    addChildComponent(mixer);
    addChildComponent(patches);
    mixer.addAndMakeVisible(incoming);
    incoming.setTooltip("When enabled, a part hears its matching input channel. Otherwise all incoming channels are routed to the selected part.");
    incoming.onClick = [this] { engine.setRecordsByIncomingChannel(track, incoming.getToggleState()); };
    mixer.addAndMakeVisible(scroll);
    scroll.setViewedComponent(&partRows, false);
    scroll.setScrollBarsShown(true, true);
    constexpr std::array labels { "Ch", "Arm", "Mute", "Solo", "Record Mode", "MIDI Source", "Volume", "Pan", "Expression" };
    for (size_t i = 0; i < labels.size(); ++i)
    {
        styleLabel(mixerLabels[i], labels[i]);
        mixer.addAndMakeVisible(mixerLabels[i]);
    }
    for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
    {
        auto row = std::make_unique<PartRow>(*this, ch);
        partRows.addAndMakeVisible(*row);
        rows[(size_t) ch - 1] = std::move(row);
    }

    for (auto* control : std::array<juce::Component*, 5> { &instrument, &load, &clear, &patch, &sendPatch })
        patches.addAndMakeVisible(*control);
    instrument.setFont(Theme::font(14.f, true));
    load.onClick = [this] { choosePatchFile(); };
    clear.onClick = [this] { setPatchList({}); };
    patch.onClick = [this] { choosePatch(); };
    sendPatch.onClick = [this] { editSelectedPart([&](auto& p) { p.controls.sendPatch = sendPatch.getToggleState(); }); };

    const std::array labelsForNumber { "Bank MSB", "Bank LSB", "Program" };
    const std::array fields { &MidiOutPlugin::Part::msb, &MidiOutPlugin::Part::lsb, &MidiOutPlugin::Part::program };
    for (size_t i = 0; i < fields.size(); ++i)
    {
        styleLabel(patchLabels[i], labelsForNumber[i]);
        setupNumber(numbers[i], juce::Slider::IncDecButtons, labelsForNumber[i]);
        numbers[i].onValueChange = [this, i, field = fields[i]]
        {
            editSelectedPart([&](auto& p) { p.controls.*field = (int) numbers[i].getValue(); });
        };
        patches.addAndMakeVisible(patchLabels[i]);
        patches.addAndMakeVisible(numbers[i]);
    }
}

ExternalMidiPanel::~ExternalMidiPanel() = default;

void ExternalMidiPanel::showPage(int ownerTrack, Page next)
{
    track = ownerTrack;
    page = next;
    mixer.setVisible(page == Page::Mixer);
    patches.setVisible(page == Page::Patches);
    refresh();
}

void ExternalMidiPanel::refresh()
{
    if (!engine.isExternalTrack(track))
        return;

    if (page == Page::Mixer)
    {
        sources.clear();
        for (const auto& input : engine.getMidiInputs())
            sources.addIfNotAlreadyThere(input.name);
        incoming.setToggleState(engine.recordsByIncomingChannel(track), juce::dontSendNotification);
        incoming.setEnabled(engine.getState() != AudioEngine::State::Recording);
        for (auto& row : rows)
        {
            row->refresh(sources);
            row->repaint();
        }
    }
    else
        refreshPatch();
}

void ExternalMidiPanel::refreshPatch()
{
    const auto text = engine.getAudioTrack(track)->state[patchListID].toString();
    if (text != patchText)
    {
        patchText = text;
        patchList = {};
        if (text.isNotEmpty())
            MidiControlEffect::parsePatchList(text, patchList);
    }

    const int channel = engine.getExternalChannel(track);
    const auto part = engine.getExternalPart(track, channel).controls;
    instrument.setText("MIDI " + juce::String(channel) + "  /  "
                        + (patchList.instrument.isNotEmpty() ? patchList.instrument : "No patch list loaded"),
                       juce::dontSendNotification);
    const MidiControlEffect::PatchAddress address { part.msb, part.lsb, part.program };
    const auto entry = std::find_if(patchList.patches.begin(), patchList.patches.end(),
                                    [&](const auto& item) { return item.address == address; });
    patch.setButtonText(entry != patchList.patches.end() ? entry->name : "Choose Patch...");
    patch.setEnabled(!patchList.patches.empty());
    clear.setEnabled(patchText.isNotEmpty());
    sendPatch.setToggleState(part.sendPatch, juce::dontSendNotification);
    const std::array values { part.msb, part.lsb, part.program };
    for (size_t i = 0; i < values.size(); ++i)
        if (!numbers[i].hasKeyboardFocus(true))
            numbers[i].setValue(values[i], juce::dontSendNotification);
}

void ExternalMidiPanel::editSelectedPart(const std::function<void(AudioEngine::ExternalPart&)>& change)
{
    if (!engine.isExternalTrack(track))
        return;
    const int channel = engine.getExternalChannel(track);
    auto part = engine.getExternalPart(track, channel);
    change(part);
    engine.setExternalPart(track, channel, part);
    refreshPatch();
}

void ExternalMidiPanel::setPatchList(const juce::String& text)
{
    if (!engine.isExternalTrack(track))
        return;
    auto& undo = engine.getEdit()->getUndoManager();
    undo.beginNewTransaction("Edit external MIDI patch list");
    engine.getAudioTrack(track)->state.setProperty(patchListID, text, &undo);
    undo.beginNewTransaction();
    refreshPatch();
}

void ExternalMidiPanel::choosePatchFile()
{
    auto* edit = engine.getEdit();
    chooser = std::make_unique<juce::FileChooser>("Load a MIDI Control patch list", juce::File(), "*.json");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                         [safe = SafePointer<ExternalMidiPanel>(this), owner = track, edit](const juce::FileChooser& dialog)
    {
        if (safe == nullptr || safe->track != owner || safe->engine.getEdit() != edit || dialog.getResult() == juce::File())
            return;
        juce::String text;
        const auto result = MidiControlEffect::readPatchListFile(dialog.getResult(), text);
        if (result.wasOk())
            safe->setPatchList(text);
        else
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                  "Couldn't load MIDI patch list", result.getErrorMessage());
    });
}

void ExternalMidiPanel::choosePatch()
{
    juce::PopupMenu menu;
    juce::StringArray names;
    std::vector<juce::PopupMenu> groups;
    for (size_t i = 0; i < patchList.patches.size(); ++i)
    {
        const auto& item = patchList.patches[i];
        auto* destination = &menu;
        if (item.group.isNotEmpty())
        {
            int index = names.indexOf(item.group);
            if (index < 0)
            {
                index = names.size();
                names.add(item.group);
                groups.emplace_back();
            }
            destination = &groups[(size_t) index];
        }
        destination->addItem((int) i + 1, item.name);
    }
    for (int i = 0; i < names.size(); ++i)
        menu.addSubMenu(names[i], groups[(size_t) i]);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&patch),
                       [safe = SafePointer<ExternalMidiPanel>(this), owner = track, text = patchText,
                        edit = engine.getEdit(), channel = engine.getExternalChannel(track)](int result)
    {
        if (safe == nullptr || safe->track != owner || safe->engine.getEdit() != edit
            || safe->engine.getExternalChannel(owner) != channel || safe->patchText != text
            || result <= 0 || (size_t) result > safe->patchList.patches.size())
            return;
        const auto address = safe->patchList.patches[(size_t) result - 1].address;
        safe->editSelectedPart([&](auto& part)
        {
            part.controls.sendPatch = true;
            part.controls.msb = address.msb;
            part.controls.lsb = address.lsb;
            part.controls.program = address.program;
        });
    });
}

void ExternalMidiPanel::paint(juce::Graphics& g) { g.fillAll(Theme::panel); }

void ExternalMidiPanel::resized()
{
    mixer.setBounds(getLocalBounds());
    patches.setBounds(getLocalBounds());
    auto area = getLocalBounds().reduced(10, 4);
    incoming.setBounds(area.removeFromTop(26).removeFromLeft(268));
    const auto labels = area.removeFromTop(22);
    for (size_t i = 0; i < std::size(mixerLabels); ++i)
        mixerLabels[i].setBounds(cell(labels, i));
    scroll.setBounds(area);
    constexpr int minWidth = 676;
    partRows.setSize(juce::jmax(minWidth, scroll.getMaximumVisibleWidth()), partRowHeight * AudioEngine::kExternalParts);
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i]->setBounds(0, (int) i * partRowHeight, partRows.getWidth(), partRowHeight);

    area = getLocalBounds().reduced(14, 8);
    auto header = area.removeFromTop(28);
    clear.setBounds(header.removeFromRight(64).reduced(3, 2));
    load.setBounds(header.removeFromRight(132).reduced(3, 2));
    instrument.setBounds(header);
    patch.setBounds(area.removeFromTop(30).removeFromLeft(320).reduced(0, 2));
    sendPatch.setBounds(area.removeFromTop(28).removeFromLeft(200));
    auto bank = area.removeFromTop(48);
    for (size_t i = 0; i < std::size(numbers); ++i)
    {
        auto column = bank.removeFromLeft(100).reduced(2, 0);
        patchLabels[i].setBounds(column.removeFromTop(20));
        numbers[i].setBounds(column);
    }
}
