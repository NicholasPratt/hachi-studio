#include "ExternalMidiPanel.h"
#include "Theme.h"

namespace
{
    const juce::Identifier patchListID { "hachiExternalPatchList" };
    constexpr int stripWidth = 78, stripMinHeight = 400;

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

    void styleToggle(juce::TextButton& button, juce::Colour colour, const juce::String& tooltip)
    {
        button.setClickingTogglesState(true);
        button.setColour(juce::TextButton::buttonOnColourId, colour);
        button.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
        button.setTooltip(tooltip);
    }

    /** A small rotary knob with a caption under it. */
    class PartKnob final : public juce::Component
    {
    public:
        PartKnob(const juce::String& label, juce::Colour colour)
        {
            slider.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setColour(juce::Slider::rotarySliderFillColourId, colour);
            slider.setPopupDisplayEnabled(true, true, nullptr);
            slider.setScrollWheelEnabled(false);
            addAndMakeVisible(slider);
            caption.setText(label, juce::dontSendNotification);
            caption.setFont(Theme::font(9.0f, true));
            caption.setJustificationType(juce::Justification::centred);
            caption.setColour(juce::Label::textColourId, Theme::textDim);
            caption.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(caption);
        }

        void resized() override
        {
            auto r = getLocalBounds();
            caption.setBounds(r.removeFromBottom(11));
            slider.setBounds(r);
        }

        juce::Slider slider;

    private:
        juce::Label caption;
    };

    /** Note velocity meter: jumps to each note's velocity, falls back, holds the peak a moment. */
    class MidiMeter final : public juce::Component
    {
    public:
        void push(float velocity)
        {
            const double now = juce::Time::getMillisecondCounterHiRes();
            const float dt = lastTime > 0.0 ? (float) ((now - lastTime) / 1000.0) : 0.0f;
            lastTime = now;
            const float oldLevel = level, oldHold = hold;
            level = juce::jmax(velocity, level - kFallPerSecond * dt);
            if (velocity > 0.0f && velocity >= hold) { hold = velocity; holdTime = now; }
            else if (now - holdTime > 1200.0) hold = juce::jmax(level, hold - kFallPerSecond * dt);
            if (level != oldLevel || hold != oldHold)
                repaint();
        }

        void paint(juce::Graphics& g) override
        {
            auto area = getLocalBounds().toFloat();
            g.setColour(Theme::bg);
            g.fillRoundedRectangle(area, 2.0f);
            area.reduce(1.0f, 1.0f);
            const float length = area.getHeight();
            for (float offset = 0; offset < length; offset += 4.0f)
            {
                const float size = juce::jmin(3.0f, length - offset);
                const float position = (offset + size) / length;
                const auto colour = position > 0.9f ? Theme::record : position > 0.7f ? Theme::mute : Theme::monitor;
                g.setColour(offset < level * length ? colour : Theme::control);
                g.fillRect(area.withY(area.getBottom() - offset - size).withHeight(size));
            }
            if (hold > 0.01f)
            {
                g.setColour(Theme::text.withAlpha(0.8f));
                g.fillRect(area.getX(), area.getBottom() - hold * length, area.getWidth(), 1.5f);
            }
        }

    private:
        static constexpr float kFallPerSecond = 1.2f;
        float level = 0.0f, hold = 0.0f;
        double holdTime = 0.0, lastTime = 0.0;
    };
}

/** One MIDI channel's part, laid out like a mixer channel strip. */
struct ExternalMidiPanel::PartRow final : juce::Component
{
    PartRow(ExternalMidiPanel& o, int ch) : owner(o), channel(ch)
    {
        patch.setTooltip("Patch for MIDI channel " + juce::String(ch) + ". Click to choose one from the patch list");
        patch.onClick = [this] { owner.choosePatch(channel, patch); };
        addAndMakeVisible(patch);

        styleToggle(arm, Theme::record, "Arm MIDI channel " + juce::String(ch) + " for recording");
        styleToggle(mute, Theme::mute, "Mute this part");
        styleToggle(solo, Theme::solo, "Solo this part");
        arm.onClick = [this] { edit([&](auto& p) { p.armed = arm.getToggleState(); }); };
        mute.onClick = [this] { edit([&](auto& p) { p.controls.muted = mute.getToggleState(); }); };
        solo.onClick = [this] { edit([&](auto& p) { p.solo = solo.getToggleState(); }); };
        for (auto* button : { &arm, &mute, &solo })
            addAndMakeVisible(*button);

        mode.addItem("Overdub", 1);
        mode.addItem("Replace", 2);
        mode.setTooltip("Record mode: add to the part's notes, or replace them");
        mode.onChange = [this] { edit([&](auto& p) { p.replace = mode.getSelectedId() == 2; }); };
        source.onChange = [this]
        {
            const int index = source.getSelectedId() - 2;
            if (index >= -1)
                edit([&](auto& p) { p.source = index == -1 ? juce::String() : sourceNames[index]; });
        };
        addAndMakeVisible(mode);
        addAndMakeVisible(source);

        volume.setSliderStyle(juce::Slider::LinearVertical);
        volume.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        volume.setRange(0, 127, 1);
        volume.setDoubleClickReturnValue(true, 100);
        volume.setScrollWheelEnabled(false);
        volume.setTooltip("MIDI volume (CC 7)");
        volumeValue.setJustificationType(juce::Justification::centred);
        volumeValue.setFont(Theme::font(10.0f));
        volumeValue.setColour(juce::Label::textColourId, Theme::textDim);
        volumeValue.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(volumeValue);

        pan.slider.setRange(0, 127, 1);
        pan.slider.setDoubleClickReturnValue(true, 64);
        pan.slider.setTooltip("MIDI pan (CC 10), double-click to centre");
        pan.slider.textFromValueFunction = [](double v)
        {
            const int amount = juce::roundToInt(v) - 64;
            return amount == 0 ? juce::String("C") : (amount < 0 ? "L " : "R ") + juce::String(std::abs(amount));
        };
        expression.slider.setRange(0, 127, 1);
        expression.slider.setDoubleClickReturnValue(true, 127);
        expression.slider.setTooltip("MIDI expression (CC 11)");
        addAndMakeVisible(pan);
        addAndMakeVisible(expression);

        const auto connect = [this](juce::Slider& slider, int MidiOutPlugin::Part::* field)
        {
            auto commit = [this, &slider, field]
            {
                edit([&](auto& p) { p.controls.*field = (int) slider.getValue(); });
            };
            slider.onDragEnd = commit;
            slider.onValueChange = [this, &slider, commit]
            {
                if (&slider == &volume)
                    volumeValue.setText(juce::String((int) volume.getValue()), juce::dontSendNotification);
                if (!slider.isMouseButtonDown())
                    commit();
            };
        };
        for (size_t c = 0; c < extras.size(); ++c)
        {
            const auto& control = MidiOutPlugin::extraControls[c];
            auto knob = std::make_unique<PartKnob>(control.caption, Theme::accent);
            auto& slider = knob->slider;
            slider.setRange(-1, 127, 1);   // -1: not sent
            slider.setDoubleClickReturnValue(true, -1);
            slider.textFromValueFunction = [](double v) { return v < 0 ? juce::String("Off") : juce::String(juce::roundToInt(v)); };
            slider.setTooltip(juce::String(control.name) + " (CC " + juce::String(control.cc) + "). Off until you move it, "
                              "so the patch keeps its own setting; double-click to turn it off again");
            auto commit = [this, &slider, c]
            {
                edit([&](auto& p) { p.controls.extras[c] = (int) slider.getValue(); });
            };
            slider.onDragEnd = commit;
            slider.onValueChange = [this, &slider, c, commit]
            {
                styleExtra(c);
                if (!slider.isMouseButtonDown())
                    commit();
            };
            addChildComponent(*knob);
            extras[c] = std::move(knob);
            styleExtra(c);
        }

        connect(volume, &MidiOutPlugin::Part::volume);
        connect(pan.slider, &MidiOutPlugin::Part::pan);
        connect(expression.slider, &MidiOutPlugin::Part::expression);
        addAndMakeVisible(volume);
        meter.setName("MIDI velocity");
        addAndMakeVisible(meter);
    }

    void showControllers(bool show)
    {
        for (auto* control : std::array<juce::Component*, 10> { &patch, &source, &mode, &pan, &expression,
                                                               &arm, &mute, &solo, &volume, &volumeValue })
            control->setVisible(!show);
        for (auto& knob : extras)
            knob->setVisible(show);
        resized();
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
        source.setTooltip("MIDI source: " + (part.source.isEmpty() ? juce::String("All Inputs") : part.source));
        const auto name = owner.patchName(part.controls);
        patch.setButtonText(name.isNotEmpty() ? name : "No Patch");
        arm.setToggleState(part.armed, juce::dontSendNotification);
        mute.setToggleState(part.controls.muted, juce::dontSendNotification);
        solo.setToggleState(part.solo, juce::dontSendNotification);
        mode.setSelectedId(part.replace ? 2 : 1, juce::dontSendNotification);
        if (!volume.isMouseButtonDown()) volume.setValue(part.controls.volume, juce::dontSendNotification);
        if (!pan.slider.isMouseButtonDown()) pan.slider.setValue(part.controls.pan, juce::dontSendNotification);
        if (!expression.slider.isMouseButtonDown()) expression.slider.setValue(part.controls.expression, juce::dontSendNotification);
        for (size_t c = 0; c < extras.size(); ++c)
            if (auto& slider = extras[c]->slider; !slider.isMouseButtonDown())
            {
                slider.setValue(part.controls.extras[c], juce::dontSendNotification);
                styleExtra(c);
            }
        volumeValue.setText(juce::String((int) volume.getValue()), juce::dontSendNotification);
        const bool editInput = owner.engine.getState() != AudioEngine::State::Recording;
        arm.setEnabled(editInput);
        source.setEnabled(editInput);
        mode.setEnabled(editInput);
    }

    void resized() override
    {
        auto r = getLocalBounds().reduced(5, 0).withTrimmedTop(24).withTrimmedBottom(6);
        if (owner.ccView.getToggleState())
        {
            meter.setBounds(r.removeFromRight(8));
            r.removeFromRight(4);
            const int rowHeight = juce::jmin(70, r.getHeight() / (int) extras.size());
            for (auto& knob : extras)
                knob->setBounds(r.removeFromTop(rowHeight).reduced(0, 2));
            return;
        }

        patch.setBounds(r.removeFromTop(20));
        r.removeFromTop(4);
        source.setBounds(r.removeFromTop(20));
        r.removeFromTop(2);
        mode.setBounds(r.removeFromTop(20));
        r.removeFromTop(4);
        auto knobs = r.removeFromTop(48);
        pan.setBounds(knobs.removeFromLeft(knobs.getWidth() / 2));
        expression.setBounds(knobs);
        r.removeFromTop(6);
        arm.setBounds(r.removeFromTop(20));
        r.removeFromTop(2);
        auto buttons = r.removeFromTop(20);
        mute.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2).withTrimmedRight(1));
        solo.setBounds(buttons.withTrimmedLeft(1));
        r.removeFromTop(8);
        volumeValue.setBounds(r.removeFromBottom(14));
        meter.setBounds(r.removeFromRight(8));
        r.removeFromRight(4);
        volume.setBounds(r);
    }

    void paint(juce::Graphics& g) override
    {
        const bool selected = channel == owner.engine.getExternalChannel(owner.track);
        g.setColour(selected ? Theme::panelLight.brighter(0.04f) : Theme::panelLight);
        g.fillRect(getLocalBounds().reduced(1, 0));
        g.setColour(Theme::control);
        g.drawVerticalLine(getWidth() - 1, 0.0f, (float) getHeight());
        g.setColour(selected ? Theme::accent : Theme::outline);
        g.fillRect(2, 0, getWidth() - 4, 3);
        g.setColour(selected ? Theme::accent : Theme::text);
        g.setFont(Theme::heading(12.0f));
        g.drawText("CH " + juce::String(channel), getLocalBounds().withHeight(22).withTrimmedTop(4).reduced(4, 0),
                   juce::Justification::centred, true);
    }

    MidiMeter meter;

private:
    void edit(const std::function<void(AudioEngine::ExternalPart&)>& change) { owner.editPart(channel, change); }
    /** An extra controller that isn't sent shows as an empty, dim knob. */
    void styleExtra(size_t c)
    {
        auto& slider = extras[c]->slider;
        const bool sent = slider.getValue() >= 0;
        slider.setColour(juce::Slider::rotarySliderFillColourId, sent ? Theme::accent : Theme::control);
        extras[c]->setAlpha(sent ? 1.0f : 0.6f);
    }

    ExternalMidiPanel& owner;
    int channel;
    juce::TextButton patch, arm { "REC" }, mute { "M" }, solo { "S" };
    juce::ComboBox mode, source;
    juce::Slider volume;
    juce::Label volumeValue;
    PartKnob pan { "PAN", Theme::accent }, expression { "EXP", Theme::monitor };
    std::array<std::unique_ptr<PartKnob>, MidiOutPlugin::extraControls.size()> extras;
    juce::StringArray sourceNames;
};

ExternalMidiPanel::ExternalMidiPanel(AudioEngine& e) : engine(e)
{
    addChildComponent(mixer);
    addChildComponent(patches);
    mixer.addAndMakeVisible(incoming);
    incoming.setTooltip("When enabled, a part hears its matching input channel. Otherwise all incoming channels are routed to the selected part.");
    incoming.onClick = [this] { engine.setRecordsByIncomingChannel(track, incoming.getToggleState()); };
    styleToggle(ccView, Theme::accent, "Switch all 16 channels between mixer controls and MIDI CC knobs");
    ccView.onClick = [this]
    {
        const bool show = ccView.getToggleState();
        ccView.setButtonText(show ? "Mixer" : "CC");
        for (auto& row : rows)
            row->showControllers(show);
    };
    mixer.addAndMakeVisible(ccView);
    mixer.addAndMakeVisible(scroll);
    scroll.setViewedComponent(&partRows, false);
    scroll.setScrollBarsShown(true, true);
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
    patch.onClick = [this] { if (engine.isExternalTrack(track)) choosePatch(engine.getExternalChannel(track), patch); };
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
    startTimerHz(30);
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

    loadPatchList();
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

void ExternalMidiPanel::timerCallback()
{
    if (!engine.isExternalTrack(track))
        return;
    for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
    {
        const float velocity = engine.takeExternalActivity(track, ch);
        if (page == Page::Mixer && isShowing())
            rows[(size_t) ch - 1]->meter.push(velocity);
    }
}

void ExternalMidiPanel::loadPatchList()
{
    const auto text = engine.getAudioTrack(track)->state[patchListID].toString();
    if (text != patchText)
    {
        patchText = text;
        patchList = {};
        if (text.isNotEmpty())
            MidiControlEffect::parsePatchList(text, patchList);
    }
}

juce::String ExternalMidiPanel::patchName(const MidiOutPlugin::Part& part) const
{
    const MidiControlEffect::PatchAddress address { part.msb, part.lsb, part.program };
    const auto entry = std::find_if(patchList.patches.begin(), patchList.patches.end(),
                                    [&](const auto& item) { return item.address == address; });
    if (entry != patchList.patches.end())
        return entry->name;
    if (!part.sendPatch)
        return {};
    return (part.msb != 0 || part.lsb != 0 ? "Bank " + juce::String(part.msb) + "/" + juce::String(part.lsb) + " " : juce::String())
         + "Prog " + juce::String(part.program + 1);
}

void ExternalMidiPanel::refreshPatch()
{
    loadPatchList();
    const int channel = engine.getExternalChannel(track);
    const auto part = engine.getExternalPart(track, channel).controls;
    instrument.setText("MIDI " + juce::String(channel) + "  /  "
                        + (patchList.instrument.isNotEmpty() ? patchList.instrument : "No patch list loaded"),
                       juce::dontSendNotification);
    const auto name = patchName(part);
    patch.setButtonText(name.isNotEmpty() && !patchList.patches.empty() ? name : "Choose Patch...");
    patch.setEnabled(!patchList.patches.empty());
    clear.setEnabled(patchText.isNotEmpty());
    sendPatch.setToggleState(part.sendPatch, juce::dontSendNotification);
    const std::array values { part.msb, part.lsb, part.program };
    for (size_t i = 0; i < values.size(); ++i)
        if (!numbers[i].hasKeyboardFocus(true))
            numbers[i].setValue(values[i], juce::dontSendNotification);
}

void ExternalMidiPanel::editPart(int channel, const std::function<void(AudioEngine::ExternalPart&)>& change)
{
    if (!engine.isExternalTrack(track))
        return;
    auto part = engine.getExternalPart(track, channel);
    change(part);
    engine.setExternalPart(track, channel, part);
    refresh();
}

void ExternalMidiPanel::editSelectedPart(const std::function<void(AudioEngine::ExternalPart&)>& change)
{
    if (engine.isExternalTrack(track))
        editPart(engine.getExternalChannel(track), change);
}

void ExternalMidiPanel::setPatchList(const juce::String& text)
{
    if (!engine.isExternalTrack(track))
        return;
    auto& undo = engine.getEdit()->getUndoManager();
    undo.beginNewTransaction("Edit external MIDI patch list");
    engine.getAudioTrack(track)->state.setProperty(patchListID, text, &undo);
    undo.beginNewTransaction();
    refresh();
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

void ExternalMidiPanel::choosePatch(int channel, juce::Component& target)
{
    constexpr int loadListId = 1000000;
    const auto current = engine.getExternalPart(track, channel).controls;
    const MidiControlEffect::PatchAddress address { current.msb, current.lsb, current.program };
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
        destination->addItem((int) i + 1, item.name, true, current.sendPatch && item.address == address);
    }
    for (int i = 0; i < names.size(); ++i)
        menu.addSubMenu(names[i], groups[(size_t) i]);
    if (patchList.patches.empty())
        menu.addItem(loadListId, "Load Patch List...");
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&target),
                       [safe = SafePointer<ExternalMidiPanel>(this), owner = track, text = patchText,
                        edit = engine.getEdit(), channel](int result)
    {
        if (safe == nullptr || safe->track != owner || safe->engine.getEdit() != edit || safe->patchText != text)
            return;
        if (result == loadListId)
            return safe->choosePatchFile();
        if (result <= 0 || (size_t) result > safe->patchList.patches.size())
            return;
        const auto chosen = safe->patchList.patches[(size_t) result - 1].address;
        safe->editPart(channel, [&](auto& part)
        {
            part.controls.sendPatch = true;
            part.controls.msb = chosen.msb;
            part.controls.lsb = chosen.lsb;
            part.controls.program = chosen.program;
        });
    });
}

void ExternalMidiPanel::paint(juce::Graphics& g) { g.fillAll(Theme::panel); }

void ExternalMidiPanel::resized()
{
    mixer.setBounds(getLocalBounds());
    patches.setBounds(getLocalBounds());
    auto area = getLocalBounds().reduced(10, 4);
    auto toolbar = area.removeFromTop(26);
    ccView.setBounds(toolbar.removeFromRight(72).reduced(0, 2));
    incoming.setBounds(toolbar.removeFromLeft(268));
    area.removeFromTop(4);
    scroll.setBounds(area);
    const int width = stripWidth * AudioEngine::kExternalParts;
    const int height = juce::jmax(stripMinHeight, area.getHeight() - (width > area.getWidth() ? scroll.getScrollBarThickness() : 0));
    partRows.setSize(width, height);
    for (size_t i = 0; i < rows.size(); ++i)
        rows[i]->setBounds((int) i * stripWidth, 0, stripWidth, height);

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
