#include "EffectEditor.h"
#include "SamplerEditors.h"
#include "EqEditor.h"
#include "NoiseReductionEditor.h"
#include "../Audio/AnalogSynth.h"
#include "../Audio/MidiControl.h"
#include "../Model/TrackPalette.h"
#include "Theme.h"
#include "Widgets.h"
#include "AutomationMenus.h"

namespace
{
AudioEngine* menuEngine = nullptr;   // for the right-click menu's automation lanes
Project* menuProject = nullptr;

/** A slider, menu or button whose right-click opens the automation menu instead. */
template <typename Base>
struct RightClickable : Base
{
    std::function<void()> onRightClick;
    bool right = false;
    void mouseDown(const juce::MouseEvent& e) override
    {
        right = e.mods.isPopupMenu();
        if (!right)
            Base::mouseDown(e);
        else if (onRightClick)
            onRightClick();
    }
    void mouseDrag(const juce::MouseEvent& e) override { if (!right) Base::mouseDrag(e); }
    void mouseUp(const juce::MouseEvent& e) override
    {
        if (!std::exchange(right, false))
            Base::mouseUp(e);
    }
};

/** One control: a knob, a menu or a switch, with its name and value. */
class ControlView : public EffectControls::Item
{
public:
    ControlView(EffectPlugin& e, const EffectPlugin::Control& c) : effect(e), param(*c.param), kind(c.kind)
    {
        auto* track = effect.getOwnerTrack();
        auto ink = track != nullptr ? track->getColour() : Theme::accent;
        if (ink.isTransparent()) ink = Theme::accent;
        auto* synth = dynamic_cast<AnalogSynth*>(&effect);
        if (synth != nullptr && &param == synth->lfoRate)
            lfoRateOwner = synth;
        const bool isShape = synth != nullptr && &param == synth->lfoShape;
        if (c.row == "LFO") ink = juce::Colour(kTrackPalette[5]);
        cells = c.cells;
        using Kind = EffectPlugin::Control::Kind;
        name.setText(c.label.isNotEmpty() ? c.label : param.getParameterName(), juce::dontSendNotification);
        name.setFont(Theme::font(11.0f, true));
        name.setJustificationType(juce::Justification::centred);
        name.setColour(juce::Label::textColourId, Theme::textDim);
        name.setInterceptsMouseClicks(false, false);
        addAndMakeVisible(name);

        if (kind == Kind::Knob && c.row == "Bank and Program" && dynamic_cast<MidiControlEffect*>(&e) != nullptr)
        {
            number = std::make_unique<RightClickable<juce::TextEditor>>();
            number->setInputRestrictions(3, "0123456789");
            number->setJustification(juce::Justification::centred);
            number->setSelectAllWhenFocused(true);
            number->setTooltip(param.getParameterName() + " (0-127)");
            number->onReturnKey = number->onFocusLost = [this]
            {
                const auto text = number->getText();
                if (text.isNotEmpty())
                {
                    const auto next = param.valueRange.snapToLegalValue(static_cast<float>(text.getIntValue()));
                    if (!juce::approximatelyEqual(next, param.getCurrentValue()))
                        change(next);
                }
                number->setText(param.valueToString(param.getCurrentValue()), false);
            };
            number->onEscapeKey = [this]
            {
                number->setText(param.valueToString(param.getCurrentValue()), false);
                number->giveAwayKeyboardFocus();
            };
            addAndMakeVisible(*number);
        }
        else if (kind == Kind::Knob)
        {
            const auto& r = param.valueRange;
            slider.setNormalisableRange({ (double) r.start, (double) r.end, (double) r.interval, (double) r.skew });
            slider.setSliderStyle(c.row == "Wave Mixer" ? juce::Slider::LinearVertical
                                                            : juce::Slider::RotaryHorizontalVerticalDrag);
            if (isShape)
            {
                constexpr float pi = juce::MathConstants<float>::pi;
                slider.setRotaryParameters(7.f * pi / 6.f, 17.f * pi / 6.f, true);
            }
            slider.setColour(juce::Slider::trackColourId, ink);
            slider.setColour(juce::Slider::thumbColourId, ink);
            slider.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            slider.setColour(juce::Slider::rotarySliderFillColourId, ink);
            slider.setScrollWheelEnabled(false);
            slider.textFromValueFunction = [this](double v) { return param.valueToString((float) v); };
            if (auto def = param.getDefaultValue())
                slider.setDoubleClickReturnValue(true, *def);
            slider.onDragStart = [this] { begin(); };
            slider.onDragEnd = [this] { param.parameterChangeGestureEnd(); };
            slider.onValueChange = [this, synth, isShape]
            {
                if (isShape && synth->lfoWave->getCurrentValue() < 0.5f)
                    synth->lfoWave->setParameter(1.f, juce::sendNotification);
                param.setParameter((float) slider.getValue(), juce::sendNotification);
            };
            slider.setTooltip(param.getParameterName());
            addAndMakeVisible(slider);

            value.setFont(Theme::font(11.0f));
            value.setJustificationType(juce::Justification::centred);
            value.setColour(juce::Label::textColourId, Theme::text);
            value.setInterceptsMouseClicks(false, false);
            addAndMakeVisible(value);
        }
        else if (kind == Kind::Choice)
        {
            for (int i = 0; i < c.choices.size(); ++i)
                menu.addItem(c.choices[i], i + 1);
            menu.onChange = [this]
            {
                if (menu.getSelectedId() > 0 && menu.getSelectedId() - 1 != juce::roundToInt(param.getCurrentValue()))
                    change((float) (menu.getSelectedId() - 1));
            };
            addAndMakeVisible(menu);
        }
        else
        {
            toggle.setClickingTogglesState(false);
            toggle.setColour(juce::TextButton::buttonOnColourId, ink);
            toggle.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
            toggle.onClick = [this] { change(param.getCurrentValue() >= 0.5f ? 0.0f : 1.0f); };
            addAndMakeVisible(toggle);
        }
        for (auto* child : getChildren())
            child->setWantsKeyboardFocus(child == number.get());
        auto automate = [this]
        {
            if (menuEngine != nullptr && menuProject != nullptr)
                AutomationMenus::showForControl(*menuEngine, *menuProject, param);
        };
        slider.onRightClick = menu.onRightClick = toggle.onRightClick = automate;
        if (number != nullptr)
            number->onRightClick = automate;
        update();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu() && menuEngine != nullptr && menuProject != nullptr)
            AutomationMenus::showForControl(*menuEngine, *menuProject, param);
    }

    void paint(juce::Graphics& g) override
    {
        if (lfoRateOwner == nullptr)
            return;
        const auto area = slider.getBounds().toFloat();
        const float diameter = juce::jmin(area.getWidth(), area.getHeight()) + 6.f;
        const auto ring = area.withSizeKeepingCentre(diameter, diameter);
        const juce::Colour cyan { kTrackPalette[5] };
        g.setColour(cyan.withAlpha(0.08f + 0.22f * lfoLight));
        g.drawEllipse(ring.expanded(2.f), 4.f);
        g.setColour(cyan.withAlpha(0.20f + 0.80f * lfoLight));
        g.drawEllipse(ring, 1.6f);
    }

    void resized() override
    {
        using Kind = EffectPlugin::Control::Kind;
        auto r = getLocalBounds();
        if (number != nullptr)
        {
            name.setBounds(r.removeFromTop(14));
            number->setBounds(r.withSizeKeepingCentre(r.getWidth() - 8, 24));
        }
        else if (kind == Kind::Knob)
        {
            name.setBounds(r.removeFromTop(14));
            value.setBounds(r.removeFromBottom(14));
            slider.setBounds(lfoRateOwner != nullptr ? r.reduced(7, 5) : r.reduced(4, 0));
        }
        else
        {
            name.setBounds(r.removeFromTop(14));
            r = r.withSizeKeepingCentre(r.getWidth() - 8, 24);
            (kind == Kind::Choice ? (juce::Component&) menu : (juce::Component&) toggle).setBounds(r);
        }
    }

    /** Follows the parameter: automation, undo and MIDI move it from elsewhere. */
    void update() override
    {
        using Kind = EffectPlugin::Control::Kind;
        const float v = param.getCurrentValue();
        if (number != nullptr)
        {
            if (!number->hasKeyboardFocus(true))
            {
                const auto text = param.valueToString(v);
                if (number->getText() != text)
                    number->setText(text, false);
            }
        }
        else if (kind == Kind::Knob)
        {
            if (!slider.isMouseButtonDown())
                slider.setValue(v, juce::dontSendNotification);
            const auto text = param.valueToString(v);
            if (value.getText() != text)
                value.setText(text, juce::dontSendNotification);
        }
        else if (kind == Kind::Choice)
        {
            if (menu.getSelectedId() != juce::roundToInt(v) + 1)
                menu.setSelectedId(juce::roundToInt(v) + 1, juce::dontSendNotification);
        }
        else
        {
            toggle.setToggleState(v >= 0.5f, juce::dontSendNotification);
            toggle.setButtonText(v >= 0.5f ? "On" : "Off");
        }

        if (lfoRateOwner != nullptr)
        {
            const auto current = juce::jlimit(0.f, 1.f, 0.5f + 0.5f * lfoRateOwner->displayLfo.load(std::memory_order_relaxed));
            if (std::abs(current - lfoLight) > 0.01f)
            {
                lfoLight = current;
                repaint();
            }
        }

        const bool active = effect.isControlActive(param);
        if (active != isEnabled())
        {
            setEnabled(active);
            setAlpha(active ? 1.0f : 0.35f);
        }
    }

private:
    void begin()
    {
        effect.edit.getUndoManager().beginNewTransaction("Change " + param.getParameterName());
        param.parameterChangeGestureBegin();
    }

    void change(float v)
    {
        begin();
        param.setParameter(v, juce::sendNotification);
        param.parameterChangeGestureEnd();
        update();
    }

    EffectPlugin& effect;
    te::AutomatableParameter& param;
    const EffectPlugin::Control::Kind kind;
    AnalogSynth* lfoRateOwner = nullptr;
    float lfoLight = 0.f;
    juce::Label name, value;
    std::unique_ptr<RightClickable<juce::TextEditor>> number;
    RightClickable<juce::Slider> slider;
    RightClickable<juce::ComboBox> menu;
    RightClickable<juce::TextButton> toggle;
};


/** A menu that isn't a parameter: e.g. which track keys the compressor. */
class SelectorView : public EffectControls::Item
{
public:
    explicit SelectorView(EffectPlugin::Selector s) : selector(std::move(s))
    {
        cells = 2;
        name.setText(selector.name, juce::dontSendNotification);
        name.setFont(Theme::font(11.0f, true));
        name.setJustificationType(juce::Justification::centred);
        name.setColour(juce::Label::textColourId, Theme::textDim);
        addAndMakeVisible(name);
        menu.onChange = [this]
        {
            const int chosen = menu.getSelectedId() - 1;
            if (chosen >= 0 && chosen != selector.get())
                selector.set(chosen);
        };
        menu.setWantsKeyboardFocus(false);
        addAndMakeVisible(menu);
        update();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        name.setBounds(r.removeFromTop(14));
        menu.setBounds(r.withSizeKeepingCentre(r.getWidth() - 8, 24));
    }

    void update() override
    {
        const auto now = selector.options();
        if (now != options)
        {
            options = now;
            menu.clear(juce::dontSendNotification);
            for (int i = 0; i < options.size(); ++i)
                menu.addItem(options[i], i + 1);
        }
        const int current = selector.get();
        if (menu.getSelectedId() != current + 1)
        {
            if (current < 0)
                menu.setText("(missing)", juce::dontSendNotification);
            else
                menu.setSelectedId(current + 1, juce::dontSendNotification);
        }
    }

private:
    EffectPlugin::Selector selector;
    juce::StringArray options;
    juce::Label name;
    juce::ComboBox menu;
};

/** A file the effect loads: Load... and Clear buttons, or drop a file on it. */
class FileView : public EffectControls::Item, public juce::FileDragAndDropTarget
{
public:
    explicit FileView(EffectPlugin::FileSlot s) : slot(std::move(s))
    {
        cells = 3;
        name.setText(slot.name, juce::dontSendNotification);
        name.setFont(Theme::font(11.0f, true));
        name.setJustificationType(juce::Justification::centred);
        name.setColour(juce::Label::textColourId, Theme::textDim);
        addAndMakeVisible(name);
        file.setFont(Theme::font(11.0f));
        file.setJustificationType(juce::Justification::centred);
        file.setColour(juce::Label::textColourId, Theme::text);
        addAndMakeVisible(file);
        load.onClick = [this] { choose(); };
        clear.onClick = [this] { set({}); };
        for (auto* b : { &load, &clear })
        {
            b->setWantsKeyboardFocus(false);
            addAndMakeVisible(*b);
        }
        update();
    }

    void resized() override
    {
        auto r = getLocalBounds();
        name.setBounds(r.removeFromTop(14));
        file.setBounds(r.removeFromTop(24).reduced(4, 0));
        auto buttons = r.withSizeKeepingCentre(r.getWidth() - 8, 24);
        clear.setBounds(buttons.removeFromRight(64));
        buttons.removeFromRight(6);
        load.setBounds(buttons);
    }

    void paint(juce::Graphics& g) override
    {
        if (dragging)
        {
            g.setColour(Theme::accent);
            g.drawRoundedRectangle(getLocalBounds().toFloat().reduced(1.0f), 4.0f, 2.0f);
        }
    }

    void update() override
    {
        const auto f = slot.get();
        const auto text = f == juce::File() ? juce::String("None") : f.getFileName();
        if (file.getText() != text)
        {
            file.setText(text, juce::dontSendNotification);
            file.setTooltip(f.getFullPathName());
        }
        clear.setEnabled(f != juce::File());
    }

    bool isInterestedInFileDrag(const juce::StringArray& files) override
    {
        return files.size() == 1 && juce::File(files[0]).hasFileExtension(slot.wildcard.removeCharacters("*"));
    }
    void fileDragEnter(const juce::StringArray&, int, int) override { dragging = true; repaint(); }
    void fileDragExit(const juce::StringArray&) override { dragging = false; repaint(); }
    void filesDropped(const juce::StringArray& files, int, int) override
    {
        dragging = false;
        repaint();
        set(juce::File(files[0]));
    }

private:
    void choose()
    {
        chooser = std::make_unique<juce::FileChooser>("Load " + slot.name, slot.get(), slot.wildcard);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe = SafePointer<FileView>(this)](const juce::FileChooser& fc)
        {
            if (safe != nullptr && fc.getResult() != juce::File())
                safe->set(fc.getResult());
        });
    }

    void set(const juce::File& f)
    {
        juce::String error;
        if (!slot.set(f, error))
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                             .withIconType(juce::MessageBoxIconType::WarningIcon)
                                             .withTitle("Couldn't load " + f.getFileName())
                                             .withMessage(error)
                                             .withButton("OK", 0),
                                         nullptr);
        update();
    }

    EffectPlugin::FileSlot slot;
    juce::Label name, file;
    juce::TextButton load { "Load..." }, clear { "Clear" };
    std::unique_ptr<juce::FileChooser> chooser;
    bool dragging = false;
};
}

//==============================================================================
EffectControls::EffectControls(EffectPlugin& e, std::function<bool(const juce::String&)> include)
    : EffectControls(e, std::move(include), { kCellWidth, kRowHeight, true })
{
}

EffectControls::EffectControls(EffectPlugin& e, std::function<bool(const juce::String&)> include, Layout config)
    : effect(e), layout(config)
{
    auto place = [&](Item* item, const juce::String& rowName)
    {
        items.add(item);
        addAndMakeVisible(item);
        auto row = std::find_if(rows.begin(), rows.end(), [&](const Row& r) { return r.name == rowName; });
        if (row == rows.end())
            row = rows.insert(rows.end(), Row { rowName, {} });
        row->items.push_back(item);
    };
    auto wanted = [&](const juce::String& row) { return include == nullptr || include(row); };

    for (auto& control : effect.getControls())
        if (wanted(control.row))
            place(new ControlView(effect, control), control.row);
    for (auto& selector : effect.getSelectors())
        if (wanted(selector.row))
            place(new SelectorView(selector), selector.row);
    for (auto& slot : effect.getFileSlots())
        if (wanted(slot.row))
            place(new FileView(slot), slot.row);

    setSize(naturalWidth(), heightForWidth(naturalWidth()));
    startTimerHz(20);
}

EffectControls::~EffectControls() { stopTimer(); }

int EffectControls::columnsFor(int width) const { return juce::jmax(1, width / layout.cellWidth); }

int EffectControls::linesFor(const Row& row, int columns) const
{
    int lines = 1, used = 0;
    for (auto* item : row.items)
    {
        if (used > 0 && used + item->cells > columns)
            ++lines, used = 0;
        used += item->cells;
    }
    return lines;
}

int EffectControls::naturalWidth() const
{
    int widest = 1;
    for (auto& row : rows)
    {
        int cells = 0;
        for (auto* item : row.items)
            cells += item->cells;
        widest = juce::jmax(widest, cells);
    }
    return juce::jmin(widest, kMaxColumns) * layout.cellWidth;
}

int EffectControls::heightForWidth(int width) const
{
    int height = 0;
    for (auto& row : rows)
        height += kRowTitle + linesFor(row, columnsFor(width)) * layout.rowHeight;
    return height;
}

void EffectControls::resized()
{
    const int columns = columnsFor(getWidth());
    int y = 0;
    for (auto& row : rows)
    {
        y += kRowTitle;
        int used = 0;
        for (auto* item : row.items)
        {
            if (used > 0 && used + item->cells > columns)
                y += layout.rowHeight, used = 0;
            item->setBounds(juce::Rectangle<int>(used * layout.cellWidth, y, item->cells * layout.cellWidth, layout.rowHeight).reduced(3, 4));
            used += item->cells;
        }
        y += layout.rowHeight;
    }
}

void EffectControls::paint(juce::Graphics& g)
{
    const int columns = columnsFor(getWidth());
    const auto font = Theme::heading(10.0f);
    g.setFont(font);
    int y = 0;
    for (auto& row : rows)
    {
        const auto title = juce::Rectangle<int>(0, y, getWidth(), kRowTitle);
        const auto text = row.name.toUpperCase();
        g.setColour(Theme::textDim);
        g.drawText(text, title, juce::Justification::centredLeft, false);
        if (layout.showRules)
        {
            g.setColour(Theme::outline);
            g.drawHorizontalLine(title.getCentreY(), (float) (juce::GlyphArrangement::getStringWidthInt(font, text) + 8), (float) getWidth());
        }
        y += kRowTitle + linesFor(row, columns) * layout.rowHeight;
    }
}

void EffectControls::timerCallback()
{
    for (auto* item : items)
        item->update();
}

//==============================================================================
EffectEditor::EffectEditor(EffectPlugin& e) : effect(e), controls(e)
{
    display = effect.getDisplay();
    addAndMakeVisible(controls);
    const int width = juce::jmax(380 - kMargin * 2, controls.naturalWidth());   // at least as wide as the MIDI Learn bar
    setSize(width + kMargin * 2,
            kMargin * 2 + (display.name.isEmpty() ? 0 : kDisplayHeight + 8) + controls.heightForWidth(width));
    startTimerHz(30);
}

EffectEditor::~EffectEditor() { stopTimer(); }

namespace
{
class AnalogSynthEditor final : public te::Plugin::EditorComponent, private juce::Timer
{
public:
    explicit AnalogSynthEditor(AnalogSynth& instrument)
        : synth(instrument),
          mixer(synth, [](const auto& row) { return row == "Wave Mixer"; }, { 86, 138, false }),
          routing(synth, [](const auto& row) { return row == "Voice"; }),
          modulation(synth, [](const auto& row) { return row == "Modulation"; }, { 78, 96, false }),
          lfo(synth, [](const auto& row) { return row == "LFO"; }, { 78, 96, false }),
          output(synth, [](const auto& row) { return row == "Chorus & Output"; })
    {
        for (auto* controls : { &mixer, &routing, &modulation, &lfo, &output })
            addAndMakeVisible(*controls);
        spectrum.fill(-84.0f);
        setSize(width, controlsTop + routing.heightForWidth(width - 2 * margin)
                                     + lfo.heightForWidth(lfoWidth)
                                     + output.heightForWidth(width - 2 * margin) + 38);
        synth.scope.active.store(true, std::memory_order_relaxed);
        timerCallback();
        startTimerHz(24);
    }

    ~AnalogSynthEditor() override
    {
        stopTimer();
        synth.scope.active.store(false, std::memory_order_relaxed);
        finishGesture();
    }

    bool allowWindowResizing() override { return false; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }

    void resized() override
    {
        mixer.setBounds(margin + 8, margin + 22, 5 * EffectControls::kCellWidth,
                        mixer.heightForWidth(5 * EffectControls::kCellWidth));
        const int available = getWidth() - 2 * margin;
        routing.setBounds(margin, controlsTop, available, routing.heightForWidth(available));
        const int rowY = routing.getBottom() + 12;
        const int modWidth = available - lfoWidth - 12;
        modulation.setBounds(margin, rowY, modWidth, modulation.heightForWidth(modWidth));
        lfo.setBounds(modulation.getRight() + 12, rowY, lfoWidth, lfo.heightForWidth(lfoWidth));
        output.setBounds(margin, lfo.getBottom() + 10, available, output.heightForWidth(available));
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::bg);
        const auto top = juce::Rectangle<int>(margin, margin, width - 2 * margin, topHeight);
        box(g, top, "Oscillator", oscillatorInk, "Wave mix before filtering");
        box(g, routing.getBounds().expanded(0, 5), {}, routingInk, {});
        box(g, output.getBounds().expanded(0, 5), {}, outputInk, {});
        box(g, modulation.getBounds().expanded(0, 5), {}, routingInk, {});
        box(g, lfo.getBounds().expanded(0, 5), {}, lfoInk, {});

        drawOscillator(g, top.withTrimmedLeft(450).reduced(12, 28).toFloat());
        drawFilter(g);
        drawEnvelope(g);
    }

    void mouseDown(const juce::MouseEvent& event) override
    {
        const auto handle = hitTestHandle(event.position);
        if (handle == Handle::none)
            return;
        const auto targets = parameters(handle);
        if (event.mods.isPopupMenu())
        {
            if (menuEngine != nullptr && menuProject != nullptr && targets[0] != nullptr)
            {
                if (handle != Handle::filter)
                {
                    AutomationMenus::showForControl(*menuEngine, *menuProject, *targets[0]);
                    return;
                }
                juce::PopupMenu menu;
                menu.addItem(1, "Cutoff automation");
                menu.addItem(2, "Resonance automation");
                menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                    [safe = SafePointer<AnalogSynthEditor>(this)](int selected)
                    {
                        if (safe != nullptr && (selected == 1 || selected == 2) && menuEngine && menuProject)
                            AutomationMenus::showForControl(*menuEngine, *menuProject,
                                *(selected == 1 ? safe->synth.cutoff : safe->synth.resonance));
                    });
            }
            return;
        }
        if (!event.mods.isLeftButtonDown())
            return;

        dragging = handle;
        start = event.position;
        synth.edit.getUndoManager().beginNewTransaction("Shape " + targets[0]->getParameterName());
        for (auto* parameter : targets)
            if (parameter != nullptr)
                parameter->parameterChangeGestureBegin();
        if (event.getNumberOfClicks() == 2)
        {
            for (auto* parameter : targets)
                if (parameter != nullptr)
                    if (auto value = parameter->getDefaultValue())
                        parameter->setParameter(*value, juce::sendNotification);
            finishGesture();
            refreshControls();
        }
    }

    void mouseDrag(const juce::MouseEvent& event) override
    {
        const auto value = [](float x) { return juce::jlimit(0.f, 1.f, x); };
        const auto set = [](te::AutomatableParameter& parameter, float v) { parameter.setParameter(v, juce::sendNotification); };
        const auto graph = filterGraph();
        const auto delta = event.position - start;
        if (dragging == Handle::filter)
        {
            if (std::abs(delta.x) >= 1.f)
            {
                const auto hz = hzAtX(graph, event.position.x);
                float low = 0.f, high = 1.f;
                for (int i = 0; i < 12; ++i)
                {
                    const float middle = 0.5f * (low + high);
                    if (synth.cutoffHz(middle) < hz) low = middle;
                    else high = middle;
                }
                set(*synth.cutoff, 0.5f * (low + high));
            }
            if (std::abs(delta.y) >= 1.f)
                set(*synth.resonance, value((filterBaseline(graph) - event.position.y) / (graph.getHeight() * resonanceSpan)));
        }
        else if (dragging == Handle::hpf)
        {
            int mode = 0;
            for (int i = 1; i < (int) hpfPositions.size(); ++i)
                if (std::abs(event.position.x - xForHz(graph, hpfPositions[(size_t) i]))
                    < std::abs(event.position.x - xForHz(graph, hpfPositions[(size_t) mode])))
                    mode = i;
            set(*synth.hpf, (float) mode);
        }
        else if (dragging != Handle::none)
        {
            const auto area = envelopeGraph();
            const int stage = (int) dragging - (int) Handle::attack;
            const auto [left, right] = stageRange(area, stage);
            auto* parameter = parameters(dragging)[0];
            const float v = dragging == Handle::sustain
                ? value((area.getBottom() - event.position.y) / area.getHeight())
                : value((event.position.x - left) / (right - left));
            set(*parameter, v);
        }
        refreshControls();
    }

    void mouseUp(const juce::MouseEvent&) override { finishGesture(); }

    void mouseMove(const juce::MouseEvent& event) override
    {
        const auto handle = hitTestHandle(event.position);
        setMouseCursor(handle == Handle::none ? juce::MouseCursor::NormalCursor
                       : handle == Handle::filter ? juce::MouseCursor::DraggingHandCursor
                       : handle == Handle::sustain ? juce::MouseCursor::UpDownResizeCursor
                                                   : juce::MouseCursor::LeftRightResizeCursor);
    }

private:
    enum class Handle { none, filter, hpf, attack, decay, sustain, release };
    static constexpr int margin = 14, width = 758, topHeight = 187, graphHeight = 221, lfoWidth = 398;
    static constexpr int graphTop = margin + topHeight + 10, controlsTop = graphTop + graphHeight + 18;
    static constexpr int fftOrder = 11, fftSize = 1 << fftOrder;
    static constexpr float resonanceSpan = 0.30f;
    static constexpr std::array<float, 4> hpfPositions { 30.f, 68.f, 236.f, 754.f };
    static constexpr std::array<const char*, 4> hpfNames { "Bass boost", "Flat", "236 Hz", "754 Hz" };

    juce::Rectangle<int> filterPanel() const { return { margin, graphTop, 360, graphHeight }; }
    juce::Rectangle<int> envelopePanel() const { return { 384, graphTop, width - 384 - margin, graphHeight }; }
    juce::Rectangle<float> filterGraph() const { return filterPanel().reduced(13, 0).withTrimmedTop(43).withTrimmedBottom(30).toFloat(); }
    juce::Rectangle<float> envelopeGraph() const { return envelopePanel().reduced(16, 0).withTrimmedTop(46).withTrimmedBottom(87).toFloat(); }

    static float xForHz(juce::Rectangle<float> area, float hz)
    {
        return area.getX() + area.getWidth() * std::log10(juce::jlimit(20.f, 20000.f, hz) / 20.f) / 3.f;
    }

    static float hzAtX(juce::Rectangle<float> area, float x)
    {
        return 20.f * std::pow(1000.f, juce::jlimit(0.f, 1.f, (x - area.getX()) / area.getWidth()));
    }

    static float filterBaseline(juce::Rectangle<float> area) { return area.getY() + area.getHeight() * 0.43f; }

    static std::pair<float, float> stageRange(juce::Rectangle<float> area, int stage)
    {
        constexpr std::array<float, 4> begin { 0.05f, 0.30f, 0.61f, 0.69f };
        constexpr std::array<float, 4> end { 0.23f, 0.51f, 0.61f, 0.98f };
        return { area.getX() + area.getWidth() * begin[(size_t) stage], area.getX() + area.getWidth() * end[(size_t) stage] };
    }

    std::array<juce::Point<float>, 4> envelopePoints() const
    {
        const auto area = envelopeGraph();
        std::array<juce::Point<float>, 4> points {};
        for (int i = 0; i < (int) points.size(); ++i)
        {
            const auto [left, right] = stageRange(area, i);
            const float level = i == 0 ? 1.f : (i == 3 ? 0.f : envelopeValues[2]);
            points[(size_t) i] = { juce::jmap(envelopeValues[(size_t) i], left, right),
                                  area.getBottom() - area.getHeight() * level };
        }
        return points;
    }

    juce::Point<float> filterPoint() const
    {
        const auto area = filterGraph();
        return { xForHz(area, cutoffHz), filterBaseline(area) - resonance * area.getHeight() * resonanceSpan };
    }

    juce::Point<float> highPassPoint() const
    {
        const auto area = filterGraph();
        return { xForHz(area, hpfPositions[(size_t) hpfMode]), area.getBottom() - 14.f };
    }

    Handle hitTestHandle(juce::Point<float> position) const
    {
        if (position.getDistanceFrom(filterPoint()) < 14.f) return Handle::filter;
        if (position.getDistanceFrom(highPassPoint()) < 16.f) return Handle::hpf;
        const auto points = envelopePoints();
        for (size_t i = 0; i < points.size(); ++i)
            if (position.getDistanceFrom(points[i]) < 14.f)
                return (Handle) ((int) Handle::attack + (int) i);
        return Handle::none;
    }

    std::array<te::AutomatableParameter*, 2> parameters(Handle handle) const
    {
        switch (handle)
        {
            case Handle::filter: return { synth.cutoff, synth.resonance };
            case Handle::hpf: return { synth.hpf, nullptr };
            case Handle::attack: return { synth.attack, nullptr };
            case Handle::decay: return { synth.decay, nullptr };
            case Handle::sustain: return { synth.sustain, nullptr };
            case Handle::release: return { synth.release, nullptr };
            case Handle::none: return {};
        }
        return {};
    }

    void finishGesture()
    {
        for (auto* parameter : parameters(dragging))
            if (parameter != nullptr)
                parameter->parameterChangeGestureEnd();
        dragging = Handle::none;
    }

    static void box(juce::Graphics& g, juce::Rectangle<int> bounds, const juce::String& name,
                    juce::Colour colour, const juce::String& value)
    {
        g.setColour(colour.withAlpha(0.08f).overlaidWith(Theme::panelLight.withAlpha(0.77f)));
        g.fillRoundedRectangle(bounds.toFloat(), 7.f);
        g.setColour(colour.withAlpha(0.44f));
        g.drawRoundedRectangle(bounds.toFloat().reduced(0.5f), 7.f, 1.f);
        const auto label = bounds.reduced(13, 0).removeFromTop(29);
        g.setFont(Theme::font(13.f, true));
        g.setColour(colour);
        g.drawText(name, label, juce::Justification::centredLeft);
        g.setFont(Theme::font(11.f));
        g.setColour(Theme::textDim);
        g.drawText(value, label, juce::Justification::centredRight);
    }

    static void stroke(juce::Graphics& g, const juce::Path& path, juce::Colour colour, float thickness)
    {
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    }

    static void dot(juce::Graphics& g, juce::Point<float> point, juce::Colour colour)
    {
        const auto outline = juce::Rectangle<float>(13.f, 13.f).withCentre(point);
        g.setColour(Theme::bg);
        g.fillEllipse(outline);
        g.setColour(colour);
        g.drawEllipse(outline.reduced(0.75f), 1.5f);
        g.fillEllipse(outline.reduced(4.f));
    }

    void drawFilter(juce::Graphics& g) const
    {
        box(g, filterPanel(), "Filter", filterInk, juce::String(liveHz, 0) + " Hz live");
        const auto area = filterGraph();
        const auto labels = filterPanel().reduced(13, 0).withTrimmedTop(26).removeFromTop(16);
        g.setFont(Theme::font(10.f));
        g.setColour(Theme::textDim);
        g.drawText("Drag cutoff across, resonance up", labels, juce::Justification::centredLeft);
        g.drawText("Hz", labels, juce::Justification::centredRight);
        for (const float hz : { 20.f, 100.f, 1000.f, 10000.f })
        {
            const float x = xForHz(area, hz);
            g.setColour(filterInk.withAlpha(0.16f));
            g.drawVerticalLine(juce::roundToInt(x), area.getY(), area.getBottom());
            g.setColour(Theme::textDim);
            g.drawText(hz >= 1000.f ? juce::String(hz / 1000.f, 0) + "k" : juce::String(hz, 0),
                       (int) x + 3, (int) area.getBottom() + 5, 28, 15, juce::Justification::centredLeft);
        }

        juce::Path analysis;
        analysis.startNewSubPath(area.getBottomLeft());
        for (size_t i = 0; i < spectrum.size(); ++i)
            analysis.lineTo(area.getX() + area.getWidth() * (float) i / (float) (spectrum.size() - 1),
                            area.getBottom() - area.getHeight() * juce::jlimit(0.f, 1.f, (spectrum[i] + 84.f) / 84.f));
        analysis.lineTo(area.getBottomRight());
        analysis.closeSubPath();
        g.setColour(filterInk.withAlpha(0.20f));
        g.fillPath(analysis);
        g.setColour(filterInk.withAlpha(0.35f));
        g.drawHorizontalLine(juce::roundToInt(filterBaseline(area)), area.getX(), area.getRight());

        juce::Path response;
        for (int i = 0; i <= 150; ++i)
        {
            const float x = area.getX() + area.getWidth() * (float) i / 150.f;
            const float hz = hzAtX(area, x);
            const float ratio = hz / juce::jmax(20.f, liveHz);
            const float denominator = std::hypot(1.f - ratio * ratio, ratio / (0.707f + 5.f * resonance));
            const float hpfRatio = hpfPositions[(size_t) hpfMode] / hz;
            const float hpfDb = hpfMode > 1 ? -10.f * std::log10(1.f + hpfRatio * hpfRatio)
                              : hpfMode == 0 ? 4.f / (1.f + hz * hz / 10000.f) : 0.f;
            const float db = hpfDb - 40.f * std::log10(juce::jmax(0.01f, denominator));
            const float y = juce::jlimit(area.getY(), area.getBottom(), filterBaseline(area) - area.getHeight() * db / 88.f);
            if (i == 0) response.startNewSubPath(x, y);
            else response.lineTo(x, y);
        }
        stroke(g, response, filterInk, 2.f);
        const auto marker = xForHz(area, liveHz);
        g.setColour(filterInk.withAlpha(0.36f));
        g.drawVerticalLine(juce::roundToInt(marker), area.getY(), area.getBottom());
        dot(g, filterPoint(), filterInk);
        dot(g, highPassPoint(), oscillatorInk);
        g.setColour(oscillatorInk);
        g.drawText("HPF " + juce::String(hpfNames[(size_t) hpfMode]),
                   (int) highPassPoint().x + 10, (int) highPassPoint().y - 7, 102, 14, juce::Justification::centredLeft);
    }

    void drawEnvelope(juce::Graphics& g) const
    {
        box(g, envelopePanel(), "Envelope", envelopeInk, "Drag the four points");
        const auto area = envelopeGraph();
        const auto points = envelopePoints();
        juce::Path line;
        line.startNewSubPath(area.getBottomLeft());
        line.lineTo(points[0]);
        line.quadraticTo(points[0].x + (points[1].x - points[0].x) * 0.25f, points[1].y, points[1].x, points[1].y);
        line.lineTo(points[2]);
        line.quadraticTo(points[2].x + (points[3].x - points[2].x) * 0.35f, points[3].y, points[3].x, points[3].y);
        auto fill = line;
        fill.closeSubPath();
        g.setColour(envelopeInk.withAlpha(0.19f));
        g.fillPath(fill);
        stroke(g, line, envelopeInk, 2.f);
        for (const auto point : points)
            dot(g, point, envelopeInk);
        const std::array<juce::String, 4> labels { "Attack", "Decay", "Sustain", "Release" };
        const std::array<juce::String, 4> values { timeLabel(times[0]), timeLabel(times[1]),
            juce::String(juce::roundToInt(100.f * envelopeValues[2])) + "%", timeLabel(times[2]) };
        const int column = (int) (area.getWidth() / 4.f);
        for (size_t i = 0; i < labels.size(); ++i)
        {
            const int x = (int) area.getX() + (int) i * column;
            g.setFont(Theme::font(10.f, true));
            g.setColour(envelopeInk);
            g.drawText(labels[i], x, (int) area.getBottom() + 9, column, 12, juce::Justification::centred);
            g.setFont(Theme::font(10.f));
            g.setColour(Theme::textDim);
            g.drawText(values[i], x, (int) area.getBottom() + 22, column, 12, juce::Justification::centred);
        }

        auto scope = envelopePanel().reduced(13, 0).removeFromBottom(46).withTrimmedBottom(10).toFloat();
        g.setColour(Theme::bg.withAlpha(0.6f));
        g.fillRoundedRectangle(scope, 4.f);
        g.setFont(Theme::font(10.f, true));
        g.setColour(scopeInk);
        g.drawText("Scope", scope.removeFromLeft(47.f), juce::Justification::centred);
        scope.reduce(4.f, 3.f);
        juce::Path waveform;
        constexpr int visible = 720;
        int first = fftSize - visible;
        for (int i = first; i > first - 800; --i)
            if (samples[(size_t) i - 1] <= 0.f && samples[(size_t) i] > 0.f)
            {
                first = i;
                break;
            }
        for (int i = 0; i < visible; i += 3)
        {
            const float x = scope.getX() + scope.getWidth() * (float) i / (visible - 3);
            const float y = scope.getCentreY() - juce::jlimit(-1.f, 1.f, samples[(size_t) (first + i)]) * scope.getHeight() * 0.49f;
            if (i == 0) waveform.startNewSubPath(x, y);
            else waveform.lineTo(x, y);
        }
        stroke(g, waveform, scopeInk, 1.3f);
    }

    static juce::String timeLabel(float ms)
    {
        return ms >= 1000.f ? juce::String(ms / 1000.f, 2) + " s" : juce::String(ms, 0) + " ms";
    }

    void drawOscillator(juce::Graphics& g, juce::Rectangle<float> area) const
    {
        g.setColour(Theme::bg.withAlpha(0.53f));
        g.fillRoundedRectangle(area, 5.f);
        area.reduce(7.f, 6.f);
        g.setColour(oscillatorInk.withAlpha(0.35f));
        g.drawHorizontalLine(juce::roundToInt(area.getCentreY()), area.getX(), area.getRight());
        const float saw = synth.saw->getCurrentValue(), pulse = synth.pulse->getCurrentValue();
        const float sub = synth.sub->getCurrentValue(), noise = synth.noise->getCurrentValue();
        const int mode = juce::roundToInt(synth.pwmSource->getCurrentValue());
        const float depth = synth.pwm->getCurrentValue();
        const float lfo = synth.displayLfo.load(std::memory_order_relaxed);
        const float envelope = synth.displayEnvelope.load(std::memory_order_relaxed);
        const float depthNow = mode == 0 ? depth * (0.5f + 0.5f * lfo)
                             : mode == 2 ? depth * envelope : depth;
        const float duty = juce::jlimit(0.05f, 0.95f, 0.5f + 0.45f * depthNow);
        juce::Random random(42);
        juce::Path wave;
        for (int i = 0; i <= 200; ++i)
        {
            const float t = (float) i / 200.f;
            const float phase = 2.f * t - std::floor(2.f * t);
            const float v = saw * (2.f * phase - 1.f) + pulse * (phase < duty ? 1.f : -1.f)
                          + sub * (t < 0.5f ? 1.f : -1.f) + noise * (2.f * random.nextFloat() - 1.f);
            const float y = area.getCentreY() - area.getHeight() * 0.45f * v / juce::jmax(1.f, saw + pulse + sub + noise);
            const float x = area.getX() + area.getWidth() * t;
            if (i == 0) wave.startNewSubPath(x, y);
            else wave.lineTo(x, y);
        }
        stroke(g, wave, oscillatorInk, 1.7f);
    }

    void refreshControls()
    {
        cutoffHz = synth.cutoffHz();
        const float actual = synth.displayCutoff.load(std::memory_order_relaxed);
        liveHz = actual > 0.f ? actual : cutoffHz;
        resonance = synth.resonance->getCurrentValue();
        hpfMode = juce::jlimit(0, 3, juce::roundToInt(synth.hpf->getCurrentValue()));
        const std::array<float, 4> values { synth.attack->getCurrentValue(), synth.decay->getCurrentValue(),
                                           synth.sustain->getCurrentValue(), synth.release->getCurrentValue() };
        const auto model = synth.envModel->getCurrentValue();
        if (values != envelopeValues || !juce::exactlyEqual(model, lastEnvModel))
        {
            envelopeValues = values;
            lastEnvModel = model;
            times = synth.envelopeTimesMs();
        }
        repaint(0, 0, getWidth(), controlsTop + 18);
    }

    void timerCallback() override
    {
        synth.scope.read(samples.data(), (int) samples.size());
        std::copy(samples.begin(), samples.end(), fftData.begin());
        std::fill(fftData.begin() + fftSize, fftData.end(), 0.f);
        window.multiplyWithWindowingTable(fftData.data(), fftSize);
        fft.performFrequencyOnlyForwardTransform(fftData.data(), true);
        const float binHz = synth.displayRate.load(std::memory_order_relaxed) / (float) fftSize;
        for (size_t i = 0; i < spectrum.size(); ++i)
        {
            const float x = (float) i / (float) (spectrum.size() - 1);
            const float half = 0.5f / (float) (spectrum.size() - 1);
            const auto bin = [&](float position) { return juce::jlimit(1, fftSize / 2 - 1,
                juce::roundToInt(20.f * std::pow(1000.f, position) / binHz)); };
            const int first = bin(x - half), last = bin(x + half);
            float peak = 0.f;
            for (int k = first; k <= last; ++k)
                peak = juce::jmax(peak, fftData[(size_t) k]);
            const float db = juce::Decibels::gainToDecibels(peak * (4.f / fftSize), -84.f);
            spectrum[i] = juce::jmax(db, spectrum[i] + 0.22f * (db - spectrum[i]));
        }
        refreshControls();
    }

    AnalogSynth& synth;
    EffectControls mixer, routing, modulation, lfo, output;
    juce::dsp::FFT fft { fftOrder };
    juce::dsp::WindowingFunction<float> window { fftSize, juce::dsp::WindowingFunction<float>::hann, false };
    std::array<float, fftSize * 2> fftData {};
    std::array<float, fftSize> samples {};
    std::array<float, 120> spectrum {};
    std::array<float, 4> envelopeValues {};
    std::array<float, 3> times {};
    float cutoffHz = 1000.f, liveHz = 1000.f, resonance = 0.f, lastEnvModel = -1.f;
    int hpfMode = 1;
    Handle dragging = Handle::none;
    juce::Point<float> start;
    const juce::Colour oscillatorInk { kTrackPalette[2] }, filterInk { kTrackPalette[0] },
        envelopeInk { kTrackPalette[4] }, scopeInk { kTrackPalette[1] }, routingInk { kTrackPalette[5] },
        outputInk { kTrackPalette[3] }, lfoInk { kTrackPalette[5] };
};
}

namespace
{
class BusCrossoverEditor final : public te::Plugin::EditorComponent, private juce::Timer
{
public:
    BusCrossoverEditor(BusCrossover& effect, AudioEngine& audio, Project* song, int channel)
        : crossover(effect), engine(audio), project(song), track(channel), cutoff(effect, effect.getControls().front())
    {
        setSize(700, 310);
        addAndMakeVisible(cutoff);
        addAndMakeVisible(main);
        main.setTooltip("Send this channel directly to Main");
        main.setColour(juce::TextButton::buttonOnColourId, inks[0]);
        main.setColour(juce::TextButton::textColourOnId, Theme::bg);
        main.onClick = [this]
        {
            engine.setTrackRoute(track, AudioEngine::Route::Main, !engine.hasTrackRoute(track, AudioEngine::Route::Main));
            refresh();
        };

        for (size_t bus = 0; bus < sends.size(); ++bus)
        {
            auto& knob = sends[bus];
            knob.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
            knob.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
            knob.setRange(0.0, 1.0, 0.01);
            knob.setDoubleClickReturnValue(true, 0.0);
            knob.setScrollWheelEnabled(false);
            knob.setColour(juce::Slider::rotarySliderFillColourId, inks[bus + 1]);
            knob.setTooltip("Post-fader send to Bus " + juce::String((int) bus + 1) + " (off at zero)");
            knob.onValueChange = [this, bus]
            {
                const float value = (float) sends[bus].getValue();
                engine.getTrack(track).sendLevels[bus] = value;
                repaint();
            };
            knob.onDragEnd = [this] { if (project != nullptr) project->markDirty(); };
            addAndMakeVisible(knob);
        }

        for (size_t i = 0; i < meters.size(); ++i)
        {
            meters[i].signalColour = inks[i];
            addAndMakeVisible(meters[i]);
        }

        for (int i = 0; i < 3; ++i)
            crossover.takePeaks(i);
        crossover.meterActive.store(true, std::memory_order_relaxed);
        refresh();
        startTimerHz(25);
    }

    ~BusCrossoverEditor() override
    {
        stopTimer();
        crossover.meterActive.store(false, std::memory_order_relaxed);
    }

    bool allowWindowResizing() override { return false; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }

    void resized() override
    {
        cutoff.setBounds(191, 141, 97, 104);
        main.setBounds(347, rows[0] - 14, 112, 28);
        for (size_t i = 0; i < sends.size(); ++i)
            sends[i].setBounds(372, rows[i + 1] - 27, 62, 54);
        for (size_t i = 0; i < meters.size(); ++i)
            meters[i].setBounds(543, rows[i] - 8, 122, 16);
    }

    void paint(juce::Graphics& g) override
    {
        g.fillAll(Theme::bg);
        const bool enabled = crossover.isEnabled();
        const int splitY = 187;

        label(g, "Channel", { 23, splitY - 35, 92, 20 }, Theme::text);
        label(g, "Post-fader", { 23, splitY + 8, 92, 20 }, Theme::textDim, false);
        line(g, Theme::textDim, { { 24, splitY }, { 124, splitY } }, true);
        line(g, routeInk(0), { { 124, splitY }, { 124, rows[0] }, { 347, rows[0] } }, true);
        line(g, Theme::textDim, { { 124, splitY }, { 177, splitY } }, true);

        g.setColour(Theme::panelLight);
        g.fillRoundedRectangle(177.f, 113.f, 125.f, 142.f, 8.f);
        g.setColour(Theme::outline);
        g.drawRoundedRectangle(177.f, 113.f, 125.f, 142.f, 8.f, 1.f);
        label(g, enabled ? "Crossover" : "Crossover bypassed", { 182, 117, 115, 20 },
              enabled ? Theme::text : Theme::textDim, true, juce::Justification::centred);

        for (size_t bus = 0; bus < sends.size(); ++bus)
        {
            const size_t route = bus + 1;
            const float y = (float) rows[route];
            line(g, routeInk(route), { { 302, splitY }, { 327, splitY }, { 327, y }, { 370, y } }, true);
            line(g, routeInk(route), { { 437, y }, { 543, y } }, true);
            label(g, enabled ? (bus == 0 ? "Highs" : "Lows") : "Full range",
                  { 328, (int) y - 28, 57, 16 }, routeInk(route), false);
            const auto gain = sends[bus].getValue();
            const auto text = gain > 0.0 ? juce::String(juce::Decibels::gainToDecibels(gain), 1) + " dB" : juce::String("Off");
            label(g, text, { 367, (int) y + 27, 72, 18 }, Theme::textDim, false, juce::Justification::centred);
        }

        line(g, routeInk(0), { { 459, rows[0] }, { 543, rows[0] } }, true);
        label(g, "Full range", { 202, rows[0] - 24, 90, 17 }, routeInk(0), false);
        for (size_t i = 0; i < rows.size(); ++i)
            label(g, i == 0 ? "Main" : "Bus " + juce::String((int) i),
                  { 543, rows[i] - 33, 122, 19 }, routeInk(i));

        g.setColour(Theme::textDim);
        g.fillEllipse(120.f, (float) splitY - 4.f, 8.f, 8.f);
        g.fillEllipse(323.f, (float) splitY - 4.f, 8.f, 8.f);
    }

private:
    static void label(juce::Graphics& g, const juce::String& text, juce::Rectangle<int> area, juce::Colour colour,
                      bool bold = true, juce::Justification alignment = juce::Justification::centredLeft)
    {
        g.setFont(Theme::font(bold ? 12.f : 10.f, bold));
        g.setColour(colour);
        g.drawFittedText(text, area, alignment, 1);
    }

    static void line(juce::Graphics& g, juce::Colour colour, std::initializer_list<juce::Point<float>> points, bool arrow)
    {
        juce::Path path;
        auto point = points.begin();
        path.startNewSubPath(*point++);
        for (; point != points.end(); ++point)
            path.lineTo(*point);
        g.setColour(colour);
        g.strokePath(path, juce::PathStrokeType(1.6f, juce::PathStrokeType::curved));
        if (arrow)
        {
            const auto tip = path.getCurrentPosition();
            juce::Path head;
            head.addTriangle(tip.x, tip.y, tip.x - 7.f, tip.y - 3.5f, tip.x - 7.f, tip.y + 3.5f);
            g.fillPath(head);
        }
    }

    juce::Colour routeInk(size_t route) const
    {
        return routed[route] ? inks[route] : inks[route].withAlpha(0.40f);
    }

    void refresh()
    {
        const bool routingAvailable = engine.getState() != AudioEngine::State::Recording;
        const auto& params = engine.getTrack(track);
        routed[0] = engine.hasTrackRoute(track, AudioEngine::Route::Main);
        main.setToggleState(routed[0], juce::dontSendNotification);
        main.setEnabled(routingAvailable);
        cutoff.update();
        for (size_t bus = 0; bus < sends.size(); ++bus)
        {
            const float value = params.sendLevels[bus].load();
            if (!sends[bus].isMouseButtonDown())
                sends[bus].setValue(value, juce::dontSendNotification);
            sends[bus].setEnabled(routingAvailable || value > 0.0f);
            routed[bus + 1] = value > 0.0f;
        }
        for (size_t i = 0; i < meters.size(); ++i)
        {
            const auto reading = crossover.takePeaks((int) i);
            meters[i].setPeaks(reading[0], reading[1]);
        }
        repaint();
    }

    void timerCallback() override { refresh(); }

    BusCrossover& crossover;
    AudioEngine& engine;
    Project* project;
    const int track;
    ControlView cutoff;
    juce::TextButton main { "Main" };
    std::array<juce::Slider, 2> sends;
    std::array<LevelMeter, 3> meters { LevelMeter(false), LevelMeter(false), LevelMeter(false) };
    std::array<bool, 3> routed {};
    static constexpr std::array<int, 3> rows { 58, 138, 236 };
    const std::array<juce::Colour, 3> inks { Theme::accent, juce::Colour(kTrackPalette[0]), juce::Colour(kTrackPalette[1]) };
};
}

namespace
{
class MidiControlEditor final : public te::Plugin::EditorComponent, private juce::Timer
{
public:
    explicit MidiControlEditor(MidiControlEffect& e)
        : effect(e), settings(e, [](const juce::String& row) { return !isControllerRow(row); }, layout),
          controllers(e, isControllerRow, layout)
    {
        addAndMakeVisible(settings);
        addAndMakeVisible(controllers);
        addAndMakeVisible(allNotesOff);
        addAndMakeVisible(instrument);
        addAndMakeVisible(patch);
        addAndMakeVisible(load);
        addAndMakeVisible(clear);
        addAndMakeVisible(copyPrompt);
        instrument.setFont(Theme::font(11.f));
        instrument.setColour(juce::Label::textColourId, Theme::textDim);
        allNotesOff.onClick = [this] { effect.midiPanic(); };
        load.onClick = [this] { chooseFile(); };
        clear.onClick = [this] { effect.clearPatchList(); refreshPatches(); };
        patch.onClick = [this] { showPatches(); };
        copyPrompt.setTooltip("Copy instructions for generating a Hachi MIDI patch list");
        copyPrompt.onClick = [this] { copyPatchListPrompt(); };

        const int height = juce::jmax(settings.heightForWidth(settings.naturalWidth()) + patchHeight + buttonRowHeight,
                                      controllers.heightForWidth(controllers.naturalWidth()));
        setSize(settings.naturalWidth() + columnGap + controllers.naturalWidth() + 2 * EffectEditor::kMargin,
                height + 2 * EffectEditor::kMargin);
        refreshPatches();
        startTimerHz(10);
    }

    ~MidiControlEditor() override { stopTimer(); }
    bool allowWindowResizing() override { return false; }
    juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return nullptr; }

    void paint(juce::Graphics& g) override { g.fillAll(Theme::panel); }

    void resized() override
    {
        auto area = getLocalBounds().reduced(EffectEditor::kMargin);
        auto left = area.removeFromLeft(settings.naturalWidth());
        settings.setBounds(left.removeFromTop(settings.heightForWidth(left.getWidth())));

        auto library = left.removeFromTop(patchHeight).reduced(3, 4);
        auto header = library.removeFromTop(24);
        clear.setBounds(header.removeFromRight(52));
        header.removeFromRight(4);
        load.setBounds(header.removeFromRight(69));
        instrument.setBounds(header);
        library.removeFromTop(4);
        copyPrompt.setBounds(library.removeFromRight(96));
        library.removeFromRight(4);
        patch.setBounds(library);
        allNotesOff.setBounds(left.removeFromTop(buttonRowHeight).removeFromLeft(115).reduced(3, 4));
        area.removeFromLeft(columnGap);
        controllers.setBounds(area);
    }

private:
    static bool isControllerRow(const juce::String& row)
    {
        return row == "Controllers" || row.startsWith("Controller ");
    }

    void chooseFile()
    {
        chooser = std::make_unique<juce::FileChooser>("Load a MIDI patch list", juce::File(), "*.json");
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe = SafePointer<MidiControlEditor>(this)](const juce::FileChooser& dialog)
        {
            if (safe == nullptr || dialog.getResult() == juce::File())
                return;
            const auto result = safe->effect.loadPatchList(dialog.getResult());
            if (result.failed())
                juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                                 .withIconType(juce::MessageBoxIconType::WarningIcon)
                                                 .withTitle("Couldn't load MIDI patch list")
                                                 .withMessage(result.getErrorMessage())
                                                 .withButton("OK", 0),
                                             nullptr);
            else
                safe->refreshPatches();
        });
    }

    void copyPatchListPrompt()
    {
        refreshPatches();
        const auto model = list.instrument.isNotEmpty() ? list.instrument : juce::String("[MODEL]");
        const auto prompt = "Create a Hachi Studio MIDI Control patch list for " + model
                    + R"( using the manufacturer's MIDI Data List or tone table for that exact model.
If the source is missing or ambiguous, ask me for the relevant manual pages.

Return valid UTF-8 JSON only, without Markdown, comments, or trailing commas.
Use this exact structure and replace the example values with verified data:
{"version":1,"instrument":"Model name","patches":[
  {"name":"Patch name","msb":0,"lsb":0,"program":0,"group":"Optional category"}
]}

Use the manufacturer's patch names. Each msb, lsb, and program must be an
integer from 0 to 127. MSB and LSB are the values for MIDI CC 0 and CC 32.
Use the raw zero-based Program Change byte. Subtract 1 only if the manual
documents that its program column is numbered 1-128. Do not use the
front-panel voice or tone number as the program.

Never guess missing MSB or LSB values, including assuming zero. Use a
shared bank value only when the manual says it applies to the row. Use
the optional group field for a category or bank submenu. Keep the source
order and include one patch per unique (msb, lsb, program). Do not invent
patches or addresses.
)";
        juce::SystemClipboard::copyTextToClipboard(prompt);
        copyPrompt.setButtonText("Copied");
        copiedUntil = juce::Time::getMillisecondCounterHiRes() + 1500.0;
    }

    void refreshPatches()
    {
        const auto text = effect.getPatchListText();
        const auto address = effect.getPatchAddress();
        const bool listChanged = text != loadedText;
        if (listChanged)
        {
            loadedText = text;
            list = {};
            if (text.isNotEmpty())
                MidiControlEffect::parsePatchList(text, list);
        }
        if (!listChanged && address == displayedAddress)
            return;
        displayedAddress = address;

        const auto entry = std::find_if(list.patches.begin(), list.patches.end(),
                                         [&](const auto& item) { return item.address == address; });
        const bool loaded = !list.patches.empty();
        instrument.setText(loaded ? list.instrument : "No patch list loaded", juce::dontSendNotification);
        instrument.setTooltip(list.instrument);
        patch.setButtonText(entry != list.patches.end() ? entry->name
                                                        : loaded ? "Choose patch..." : "Load a patch list");
        patch.setEnabled(loaded);
        clear.setEnabled(loaded);
    }

    void showPatches()
    {
        juce::PopupMenu menu;
        juce::StringArray groupNames;
        std::vector<juce::PopupMenu> groups;
        for (size_t i = 0; i < list.patches.size(); ++i)
        {
            const auto& item = list.patches[i];
            auto* destination = &menu;
            if (item.group.isNotEmpty())
            {
                int group = groupNames.indexOf(item.group);
                if (group < 0)
                {
                    group = groupNames.size();
                    groupNames.add(item.group);
                    groups.emplace_back();
                }
                destination = &groups[(size_t) group];
            }
            destination->addItem((int) i + 1, item.name, true, item.address == displayedAddress);
        }
        for (int i = 0; i < groupNames.size(); ++i)
            menu.addSubMenu(groupNames[i], groups[(size_t) i]);

        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&patch),
                           [safe = SafePointer<MidiControlEditor>(this), text = loadedText](int result)
        {
            if (safe != nullptr && text == safe->effect.getPatchListText() && text == safe->loadedText
                && result > 0 && (size_t) result <= safe->list.patches.size())
            {
                safe->effect.selectPatch(safe->list.patches[(size_t) result - 1].address);
                safe->refreshPatches();
            }
        });
    }

    void timerCallback() override
    {
        refreshPatches();
        if (copiedUntil > 0.0 && juce::Time::getMillisecondCounterHiRes() >= copiedUntil)
        {
            copyPrompt.setButtonText("Copy Prompt");
            copiedUntil = 0.0;
        }
    }

    static constexpr EffectControls::Layout layout { EffectControls::kCellWidth, 54, true };
    static constexpr int columnGap = 20, buttonRowHeight = 32, patchHeight = 60;
    MidiControlEffect& effect;
    EffectControls settings, controllers;
    juce::Label instrument;
    juce::TextButton allNotesOff { "All Notes Off" }, load { "Load..." }, clear { "Clear" }, patch;
    juce::TextButton copyPrompt { "Copy Prompt" };
    double copiedUntil = 0.0;
    std::unique_ptr<juce::FileChooser> chooser;
    juce::String loadedText;
    MidiControlEffect::PatchList list;
    MidiControlEffect::PatchAddress displayedAddress;
};

}

void EffectEditor::install(AudioEngine* engine, Project* project)
{
    menuEngine = engine;
    menuProject = project;
    EffectPlugin::editorFactory = [engine, project](EffectPlugin& e) -> std::unique_ptr<te::Plugin::EditorComponent>
    {
        if (auto custom = createSamplerEditor(e, engine, project))
            return custom;
        if (auto* crossover = dynamic_cast<BusCrossover*>(&e); crossover != nullptr && engine != nullptr && crossover->getOwnerTrack() != nullptr)
            for (int track = 0; track < kNumTracks; ++track)
                if (engine->getAudioTrack(track) == crossover->getOwnerTrack())
                    return std::make_unique<BusCrossoverEditor>(*crossover, *engine, project, track);
        if (auto* synth = dynamic_cast<AnalogSynth*>(&e))
            return std::make_unique<AnalogSynthEditor>(*synth);
        if (auto* midi = dynamic_cast<MidiControlEffect*>(&e))
            return std::make_unique<MidiControlEditor>(*midi);
        if (auto* eq = dynamic_cast<EqEffect*>(&e))
            return std::make_unique<EqEditor>(*eq);
        if (auto* noise = dynamic_cast<NoiseReductionEffect*>(&e))
            return std::make_unique<NoiseReductionEditor>(*noise);
        return std::make_unique<EffectEditor>(e);
    };
}

juce::Rectangle<int> EffectEditor::displayBounds() const
{
    if (display.name.isEmpty())
        return {};
    return getLocalBounds().reduced(kMargin).removeFromTop(kDisplayHeight);
}

void EffectEditor::resized()
{
    auto r = getLocalBounds().reduced(kMargin);
    if (!display.name.isEmpty())
        r.removeFromTop(kDisplayHeight + 8);
    controls.setBounds(r);
}

void EffectEditor::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    if (!display.name.isEmpty())
        paintDisplay(g, displayBounds(), display);
}

void EffectEditor::paintDisplay(juce::Graphics& g, juce::Rectangle<int> box, const EffectPlugin::Display& display)
{
    g.setColour(Theme::bg);
    g.fillRoundedRectangle(box.toFloat(), 4.0f);
    auto bar = box.reduced(10, 0).withTrimmedLeft(84).toFloat();
    bar = bar.withSizeKeepingCentre(bar.getWidth(), 8.0f);
    g.setColour(Theme::control);
    g.fillRoundedRectangle(bar, 4.0f);

    const float v = juce::jlimit(display.bipolar ? -1.0f : 0.0f, 1.0f, display.value);
    g.setColour(Theme::accent);
    if (display.bipolar)
    {
        const float x = bar.getCentreX() + v * bar.getWidth() * 0.5f;
        g.fillRect(juce::Rectangle<float>(bar.getCentreX() - 0.5f, bar.getY() - 3.0f, 1.0f, bar.getHeight() + 6.0f));
        g.fillEllipse(juce::Rectangle<float>(12.0f, 12.0f).withCentre({ x, bar.getCentreY() }));
    }
    else
    {
        g.fillRoundedRectangle(bar.withWidth(juce::jmax(8.0f, bar.getWidth() * v)), 4.0f);
    }

    g.setColour(Theme::textDim);
    g.setFont(Theme::font(11.0f, true));
    g.drawText(display.name.toUpperCase(), box.reduced(10, 0).withWidth(80), juce::Justification::centredLeft, false);
    if (display.bipolar)
    {
        g.setFont(Theme::font(9.0f));
        g.drawText(display.low, bar.toNearestInt().translated(0, 10).withHeight(10), juce::Justification::left, false);
        g.drawText(display.high, bar.toNearestInt().translated(0, 10).withHeight(10), juce::Justification::right, false);
    }
}

void EffectEditor::timerCallback()
{
    const auto now = effect.getDisplay();
    if (std::abs(now.value - display.value) > 0.002f || now.name != display.name)
    {
        display = now;
        repaint(displayBounds());
    }
}
