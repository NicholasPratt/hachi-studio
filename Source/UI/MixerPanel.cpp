#include "MixerPanel.h"
#include "Busy.h"
#include "PluginWindows.h"
#include "../Audio/Effects.h"
#include "../Audio/EqDeEsser.h"
#include "../Audio/SpringReverb.h"

namespace
{
    juce::String dbText(double db) { return db <= -59.9 ? juce::String("-inf") : juce::String(db, 1); }

    void setupFader(juce::Slider& fader, juce::Label& value)
    {
        fader.setSliderStyle(juce::Slider::LinearVertical);
        fader.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
        fader.setRange(-60.0, 6.0, 0.1);
        fader.setSkewFactorFromMidPoint(-12.0);
        fader.setDoubleClickReturnValue(true, 0.0);
        fader.setScrollWheelEnabled(false);
        value.setJustificationType(juce::Justification::centred);
        value.setFont(Theme::font(10.0f));
        value.setColour(juce::Label::textColourId, Theme::textDim);
    }

    template <typename Fn>
    void bind(juce::Slider& s, Project& project, Fn&& onValue)
    {
        s.onValueChange = [&s, fn = std::forward<Fn>(onValue)] { fn((float) s.getValue()); };
        s.onDragEnd = [&project] { project.markDirty(); };
    }

    void sync(juce::Slider& s, float value)
    {
        if (!s.isMouseButtonDown())
            s.setValue(value, juce::dontSendNotification);
    }

    void styleRoute(juce::TextButton& button, juce::Colour colour)
    {
        button.setColour(juce::TextButton::buttonOnColourId, colour);
        button.setColour(juce::TextButton::textColourOnId, Theme::bg);
    }

    /** A mute or solo button. */
    void styleToggle(juce::TextButton& button, juce::Colour colour, std::atomic<bool>& value, Project& project)
    {
        button.setClickingTogglesState(true);
        button.setColour(juce::TextButton::buttonOnColourId, colour);
        button.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
        button.onClick = [&button, &value, &project] { value = button.getToggleState(); project.markDirty(); };
    }

    constexpr int knobRowHeight = 48;
    constexpr int kTopGap = 2;   // above the strips

    bool hasRoomForKnobs(const juce::Component& strip) { return strip.getHeight() + kTopGap >= MixerPanel::kKnobsHeight; }
    void layoutRouteButtons(juce::Rectangle<int> bank, std::initializer_list<juce::TextButton*> buttons)
    {
        for (auto* button : buttons)
        {
            button->setBounds(bank.removeFromTop(20));
            bank.removeFromTop(4);
        }
    }
}

Knob::Knob(const juce::String& label, juce::Colour colour)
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

void Knob::resized()
{
    auto r = getLocalBounds();
    caption.setBounds(r.removeFromBottom(11));
    slider.setBounds(r);
}

//==============================================================================
InsertSlots::InsertSlots(AudioEngine& e, Project& p, int trackIndex) : engine(e), project(p), index(trackIndex)
{
    refresh();
}

void InsertSlots::refresh()
{
    engine.getInserts(index, plugins);
    pendingSlots.clear();
    for (auto* plugin : plugins)
        pendingSlots.push_back({ plugin, plugin->getName(), plugin->isEnabled() });
    if (pendingSlots != slots)
    {
        slots.swap(pendingSlots);
        endDrag();   // what was being dragged may have gone
        repaint();
    }
}

juce::Rectangle<int> InsertSlots::slotBounds(int i) const
{
    return { 0, i * (kSlotHeight + kGap), getWidth(), kSlotHeight };
}

juce::Rectangle<int> InsertSlots::powerBounds(int i) const
{
    return slotBounds(i).removeFromRight(kSlotHeight);
}

void InsertSlots::toggleBypass(te::Plugin& plugin)
{
    if (!plugin.canBeDisabled())
        return;
    plugin.setEnabled(!plugin.isEnabled());
    project.markDirty();
    refresh();
}

void InsertSlots::paint(juce::Graphics& g)
{
    g.setFont(Theme::font(10.0f));
    for (int i = 0; i < AudioEngine::kMaxInserts; ++i)
    {
        const auto r = slotBounds(i).toFloat();
        if (i < (int) slots.size())
        {
            auto& slot = slots[(size_t) i];
            g.setColour(slot.enabled ? Theme::panelLight : Theme::bg);
            g.fillRoundedRectangle(r, 3.0f);
            g.setColour(slot.enabled ? Theme::accent : Theme::textDim.withAlpha(0.5f));
            g.fillRoundedRectangle(r.withWidth(3.0f), 1.5f);
            g.setColour(slot.enabled ? Theme::text : Theme::textDim);
            g.drawText(slot.name, r.toNearestInt().withTrimmedLeft(7).withTrimmedRight(kSlotHeight), juce::Justification::centredLeft, true);

            // The power button: lit while the plugin is on.
            if (slot.plugin->canBeDisabled())
            {
                const auto p = powerBounds(i).toFloat().reduced(4.0f);
                const auto colour = slot.enabled ? Theme::accent : Theme::textDim.withAlpha(0.6f);
                juce::Path icon;
                icon.addCentredArc(p.getCentreX(), p.getCentreY(), p.getWidth() * 0.5f, p.getHeight() * 0.5f, 0.0f,
                                   juce::MathConstants<float>::pi * 0.22f, juce::MathConstants<float>::pi * 1.78f, true);
                icon.startNewSubPath(p.getCentreX(), p.getY() - 0.5f);
                icon.lineTo(p.getCentreX(), p.getCentreY());
                g.setColour(colour);
                g.strokePath(icon, juce::PathStrokeType(1.3f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            }
        }
        else
        {
            g.setColour(Theme::outline);
            g.drawRoundedRectangle(r.reduced(0.5f), 3.0f, 1.0f);
            if (i == (int) slots.size())
            {
                g.setColour(Theme::textDim);
                g.drawText("+", r.toNearestInt(), juce::Justification::centred, false);
            }
        }
    }

    if (dragTo >= 0)
    {
        // The plugin being moved, and a line where it would go.
        g.setColour(Theme::accent);
        g.drawRoundedRectangle(slotBounds(dragFrom).toFloat().reduced(0.5f), 3.0f, 1.0f);
        if (dragTo != dragFrom)
        {
            const auto target = slotBounds(dragTo);
            const int y = dragTo < dragFrom ? juce::jmax(0, target.getY() - kGap) : target.getBottom();
            g.fillRect(0, y, getWidth(), kGap);
        }
    }
}

void InsertSlots::endDrag()
{
    dragFrom = dragTo = -1;
    setMouseCursor(juce::MouseCursor::NormalCursor);
    repaint();
}

void InsertSlots::move(int from, int to)
{
    if (!engine.moveInsert(index, from, to))
        return;
    project.markDirty();
    refresh();
}

void InsertSlots::mouseDown(const juce::MouseEvent& e)
{
    const int i = e.y / (kSlotHeight + kGap);
    dragTo = -1;
    dragFrom = !e.mods.isPopupMenu() && juce::isPositiveAndBelow(i, (int) slots.size()) && !powerBounds(i).contains(e.getPosition()) ? i : -1;
}

void InsertSlots::mouseDrag(const juce::MouseEvent& e)
{
    if (dragFrom < 0 || (dragTo < 0 && e.getDistanceFromDragStart() < 5))
        return;
    // The nearest place it can go: MIDI effects and the rest don't mix.
    int to = juce::jlimit(0, (int) slots.size() - 1, (int) std::floor((float) e.y / (float) (kSlotHeight + kGap)));
    while (to != dragFrom && !engine.canMoveInsert(index, dragFrom, to))
        to += to < dragFrom ? 1 : -1;
    if (to != dragTo)
    {
        dragTo = to;
        setMouseCursor(juce::MouseCursor::DraggingHandCursor);
        repaint();
    }
}

void InsertSlots::mouseUp(const juce::MouseEvent& e)
{
    const int from = dragFrom, to = dragTo;
    endDrag();
    if (to >= 0)
    {
        move(from, to);
        return;
    }
    if (!getLocalBounds().contains(e.getPosition()))
        return;
    const int i = e.y / (kSlotHeight + kGap);
    if (i < (int) slots.size())
    {
        auto* plugin = slots[(size_t) i].plugin;
        if (e.mods.isPopupMenu())
            showPluginMenu(*plugin);
        else if (powerBounds(i).contains(e.getPosition()) && plugin->canBeDisabled())
            toggleBypass(*plugin);
        else
            plugin->showWindowExplicitly();
    }
    else if (i < AudioEngine::kMaxInserts)
    {
        showAddMenu();
    }
}

void InsertSlots::showAddMenu()
{
    juce::Array<juce::PluginDescription> effects;
    for (auto& type : engine.getKnownPlugins().getTypes())
        if (!type.isInstrument)
            effects.add(type);

    constexpr int kFirstEffect = 1000;   // Hachi Studio's own effects; KnownPluginList's ids are far above
    // Hachi Studio's own: effects everywhere; on the 8 tracks, its instruments and MIDI effects too.
    // Those need a MIDI track, so on an empty audio track picking one makes it one.
    const bool isTrack = juce::isPositiveAndBelow(index, kNumTracks);
    const bool midiTrack = engine.isTrackMidi(index);
    const bool canBecomeMidi = isTrack && !midiTrack && project.getArrangement().tracks[(size_t) index].empty();
    const auto builtIn = EffectPlugin::getTypes();
    juce::PopupMenu menu;
    menu.addSectionHeader("Hachi Studio");
    for (size_t i = 0; i < builtIn.size(); ++i)
        if (builtIn[i].kind == EffectPlugin::Kind::Effect
            && (isTrack || builtIn[i].xmlType != BusCrossover::xmlTypeName))
            menu.addItem(juce::PopupMenu::Item(builtIn[i].name).setID(kFirstEffect + (int) i));
    if (isTrack)
    {
        const bool usable = midiTrack || canBecomeMidi;
        const juce::String why = midiTrack ? juce::String() : canBecomeMidi ? " (makes this a MIDI track)" : " (MIDI tracks only)";
        menu.addSectionHeader("Hachi Studio Instruments" + why);
        auto* current = engine.getInstrument(index);
        for (size_t i = 0; i < builtIn.size(); ++i)
            if (builtIn[i].kind == EffectPlugin::Kind::Instrument)
                menu.addItem(juce::PopupMenu::Item(builtIn[i].name)
                                 .setID(kFirstEffect + (int) i)
                                 .setEnabled(usable)
                                 .setTicked(current != nullptr && current->getPluginType() == builtIn[i].xmlType));
        menu.addSectionHeader("Hachi Studio MIDI Effects" + why);
        for (size_t i = 0; i < builtIn.size(); ++i)
            if (builtIn[i].kind == EffectPlugin::Kind::MidiEffect)
                menu.addItem(juce::PopupMenu::Item(builtIn[i].name).setID(kFirstEffect + (int) i).setEnabled(usable));
        if (!usable)
            menu.addItem(-4, "(A track with clips on it can't change to MIDI)", false);
    }
    const bool thirdParty = showsThirdPartyPlugins(engine);
    if (thirdParty)
    {
        menu.addSectionHeader("Plugins");
        if (effects.isEmpty())
            menu.addItem(-1, "No plugins found yet", false);
        else
            juce::KnownPluginList::addToMenu(menu, effects, juce::KnownPluginList::sortByManufacturer);
    }
    else
    {
        effects.clear();   // so no menu id can pick one
    }
    menu.addSeparator();
    menu.addItem(-3, "Show Third-Party Plugins", true, thirdParty);
    if (thirdParty)
        menu.addItem(-2, "Scan for Plugins...");

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                       [safe = SafePointer<InsertSlots>(this), effects, builtIn](int result)
    {
        if (safe == nullptr || result == 0)
            return;
        if (result == -2)
        {
            showPluginManager(safe->engine);
            return;
        }
        if (result == -3)
        {
            setShowsThirdPartyPlugins(safe->engine, !showsThirdPartyPlugins(safe->engine));
            safe->showAddMenu();   // open it again, so the change shows straight away
            return;
        }
        juce::String error;
        te::Plugin* plugin = nullptr;
        if (juce::isPositiveAndBelow(result - kFirstEffect, (int) builtIn.size()))
        {
            const auto& type = builtIn[(size_t) (result - kFirstEffect)];
            if (type.kind != EffectPlugin::Kind::Effect && !safe->engine.isTrackMidi(safe->index))
            {
                if (!safe->project.getArrangement().tracks[(size_t) safe->index].empty())
                    return;
                safe->engine.setTrackMidi(safe->index, true);   // the header follows on its next refresh
            }
            if (type.kind == EffectPlugin::Kind::Instrument)
                plugin = safe->engine.setInstrument(safe->index, type.xmlType, error);
            else
                plugin = safe->engine.addEffect(safe->index, type.xmlType, error);
        }
        else
        {
            const int chosen = juce::KnownPluginList::getIndexChosenByMenu(effects, result);
            if (chosen < 0)
                return;
            const auto& description = effects.getReference(chosen);
            Busy::runHere("Loading " + description.name + "...",
                          [&] { plugin = safe->engine.addInsert(safe->index, description, error); });
        }
        if (plugin != nullptr)
        {
            safe->project.markDirty();
            safe->refresh();
            plugin->showWindowExplicitly();
        }
        else
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                             .withIconType(juce::MessageBoxIconType::WarningIcon)
                                             .withTitle("Couldn't add plugin")
                                             .withMessage(error)
                                             .withButton("OK", 0),
                                         nullptr);
        }
    });
}

void InsertSlots::showPluginMenu(te::Plugin& plugin)
{
    juce::PopupMenu menu;
    menu.addSectionHeader(plugin.getName());
    menu.addItem(1, "Open Editor");
    menu.addItem(2, "Bypass", true, !plugin.isEnabled());
    const auto chain = engine.getInserts(index);
    const int place = (int) (std::find(chain.begin(), chain.end(), &plugin) - chain.begin());
    menu.addItem(4, "Move Up", engine.canMoveInsert(index, place, place - 1));
    menu.addItem(5, "Move Down", engine.canMoveInsert(index, place, place + 1));
    menu.addSeparator();
    menu.addItem(3, "Remove");

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                       [safe = SafePointer<InsertSlots>(this), ref = te::Plugin::Ptr(&plugin)](int result)
    {
        if (safe == nullptr || result == 0)
            return;
        // The plugin may have gone (undo) while the menu was open.
        const auto current = safe->engine.getInserts(safe->index);
        const auto found = std::find(current.begin(), current.end(), ref.get());
        if (found == current.end())
            return;
        const int at = (int) (found - current.begin());

        if (result == 1)
            ref->showWindowExplicitly();
        else if (result == 2)
            ref->setEnabled(!ref->isEnabled());
        else if (result == 3)
            safe->engine.removeInsert(*ref);
        else if (result == 4 || result == 5)
            safe->engine.moveInsert(safe->index, at, result == 4 ? at - 1 : at + 1);
        safe->project.markDirty();
        safe->refresh();
    });
}

//==============================================================================
ChannelStrip::ChannelStrip(AudioEngine& e, Project& p, int trackIndex)
    : engine(e), project(p), params(e.getTrack(trackIndex)), index(trackIndex), eq(e, p, trackIndex, false), inserts(e, p, trackIndex)
{
    eq.onOpen = [this] { openEq(); };
    addAndMakeVisible(eq);

    // A send is off at zero; turning it up sends the track to that bus as well.
    const std::array sends { &send1, &send2 };
    for (size_t bus = 0; bus < sends.size(); ++bus)
    {
        auto& slider = sends[bus]->slider;
        slider.setRange(0.0, 1.0, 0.01);
        slider.setDoubleClickReturnValue(true, 0.0);
        slider.setTooltip("Post-fader send to Bus " + juce::String(static_cast<int>(bus) + 1) + " (off at zero)");
        slider.textFromValueFunction = [](double v)
        {
            return v < 0.005 ? juce::String("Off") : juce::String(juce::Decibels::gainToDecibels(v), 1) + " dB";
        };
        bind(slider, project, [this, bus](float v) { params.sendLevels[bus] = v; });
        addAndMakeVisible(sends[bus]);
    }

    pan.setRange(-1.0, 1.0, 0.01);
    pan.setDoubleClickReturnValue(true, 0.0);
    pan.setPopupDisplayEnabled(true, true, nullptr);
    pan.setScrollWheelEnabled(false);
    pan.setTooltip("Pan (double-click to centre)");
    pan.getProperties().set("bipolar", true);
    pan.textFromValueFunction = [](double v)
    {
        return std::abs(v) < 0.005 ? juce::String("C") : juce::String(juce::roundToInt(std::abs(v) * 100.0)) + (v < 0 ? " L" : " R");
    };
    bind(pan, project, [this](float v) { params.pan = v; });
    addAndMakeVisible(pan);
    addAndMakeVisible(inserts);

    styleRoute(mainRoute, Theme::accent);
    mainRoute.setTooltip("Send directly to Main");
    mainRoute.onClick = [this]
    {
        engine.setTrackRoute(index, AudioEngine::Route::Main, !engine.hasTrackRoute(index, AudioEngine::Route::Main));
        refresh();
    };
    addAndMakeVisible(mainRoute);

    styleToggle(mute, Theme::mute, params.mute, project);
    styleToggle(solo, Theme::solo, params.solo, project);
    addAndMakeVisible(mute);
    addAndMakeVisible(solo);

    setupFader(fader, faderValue);
    bind(fader, project, [this](float v) { params.volumeDb = v; });
    addAndMakeVisible(fader);
    addAndMakeVisible(faderValue);
    addAndMakeVisible(meter);
    refresh();
}

ChannelStrip::~ChannelStrip()
{
    if (eqPopup != nullptr)
        if (auto* box = eqPopup->findParentComponentOfClass<juce::CallOutBox>())
            box->dismiss();
}

void ChannelStrip::openEq()
{
    if (eqPopup != nullptr)
        return;
    auto content = std::make_unique<StripEq>(engine, project, index, true);
    content->setSize(460, 220);
    eqPopup = content.get();
    juce::CallOutBox::launchAsynchronously(std::move(content), eq.getScreenBounds(), nullptr);
}

void ChannelStrip::tickSpectrum()
{
    const bool small = eq.isShowing(), popup = eqPopup != nullptr;
    if (auto* tap = engine.getTrackSpectrum(index))
        tap->active = small || popup;
    if (small)
        eq.tick();
    if (popup)
        eqPopup->tick();
}

void ChannelStrip::refresh()
{
    const juce::Colour ink(params.colour);
    if (meter.signalColour != ink || !fader.isColourSpecified(juce::Slider::trackColourId))
    {
        meter.signalColour = ink;
        pan.setColour(juce::Slider::trackColourId, ink);
        for (auto* button : { &mute, &solo })
            button->setColour(juce::TextButton::buttonOnColourId, ink);
        fader.setColour(juce::Slider::trackColourId, ink);
    }
    sync(send1.slider, params.sendLevels[0].load());
    sync(send2.slider, params.sendLevels[1].load());
    sync(pan, params.pan.load());
    sync(fader, params.volumeDb.load());
    inserts.refresh();
    mute.setToggleState(params.mute.load(), juce::dontSendNotification);
    solo.setToggleState(params.solo.load(), juce::dontSendNotification);
    mainRoute.setToggleState(engine.hasTrackRoute(index, AudioEngine::Route::Main), juce::dontSendNotification);
    // While recording the routing can't change: a send that's off stays off.
    const bool routingAvailable = engine.getState() != AudioEngine::State::Recording;
    mainRoute.setEnabled(routingAvailable);
    send1.setEnabled(routingAvailable || params.sendLevels[0].load() > 0.0f);
    send2.setEnabled(routingAvailable || params.sendLevels[1].load() > 0.0f);

    const auto text = dbText(fader.getValue());
    if (faderValue.getText() != text)
        faderValue.setText(text, juce::dontSendNotification);
    const auto kind = TrackIcon::kindOf(engine, index);
    if (paintedName != params.name || paintedColour != params.colour || paintedKind != kind)
    {
        paintedName = params.name;
        paintedColour = params.colour;
        paintedKind = kind;
        repaint(0, 0, getWidth(), 22);
    }
}

void ChannelStrip::paint(juce::Graphics& g)
{
    g.setColour(Theme::panel);
    g.fillRect(getLocalBounds().reduced(1, 0));
    g.setColour(juce::Colour(params.colour));
    g.fillRect(2, 0, getWidth() - 4, 3);

    // The track's type icon, then its name, centred together.
    const auto row = getLocalBounds().withHeight(22).withTrimmedTop(4).reduced(4, 0);
    const auto font = Theme::heading(12.0f);
    constexpr int icon = 15, gap = 4;
    const int textWidth = juce::jmin(row.getWidth() - icon - gap,
                                     (int) std::ceil(juce::GlyphArrangement::getStringWidth(font, params.name)) + 1);
    auto group = row.withSizeKeepingCentre(icon + gap + textWidth, row.getHeight());
    TrackIcon::draw(g, group.removeFromLeft(icon).withSizeKeepingCentre(icon, icon).toFloat(), paintedKind, juce::Colour(params.colour));
    group.removeFromLeft(gap);
    g.setColour(Theme::text);
    g.setFont(font);
    g.drawText(params.name, group, juce::Justification::centredLeft, true);
}

void ChannelStrip::resized()
{
    auto r = getLocalBounds().reduced(5, 0).withTrimmedTop(24).withTrimmedBottom(6);

    const bool showKnobs = hasRoomForKnobs(*this);
    eq.setVisible(showKnobs);
    pan.setVisible(showKnobs);
    if (showKnobs)
    {
        auto top = r.removeFromTop(3 * knobRowHeight);
        pan.setBounds(top.removeFromBottom(20).reduced(2, 0));
        eq.setBounds(top.withTrimmedBottom(4));
    }
    r.removeFromTop(4);
    inserts.setBounds(r.removeFromTop(InsertSlots::preferredHeight()).reduced(2, 0));
    r.removeFromTop(4);

    auto buttons = r.removeFromTop(20);
    mute.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2).reduced(2, 0));
    solo.setBounds(buttons.reduced(2, 0));
    r.removeFromTop(6);

    const auto valueRow = r.removeFromBottom(14);
    meter.setBounds(r.removeFromLeft(10));
    r.removeFromLeft(4);
    {
        // Main, then the bus sends under it
        auto bank = r.removeFromRight(32).withTrimmedTop(2);
        mainRoute.setBounds(bank.removeFromTop(20));
        bank.removeFromTop(4);
        const int knobHeight = juce::jlimit(24, 42, (bank.getHeight() - 4) / 2);
        send1.setBounds(bank.removeFromTop(knobHeight));
        bank.removeFromTop(4);
        send2.setBounds(bank.removeFromTop(knobHeight));
    }
    r.removeFromRight(4);
    faderValue.setBounds(valueRow.withWidth(40).withCentre({ r.getCentreX(), valueRow.getCentreY() }));
    fader.setBounds(r);
}

//==============================================================================
OutputStrip::OutputStrip(AudioEngine& e, Project& p, int mixerIndex)
    : engine(e), project(p),
      params(mixerIndex == AudioEngine::kMasterBus ? e.getMaster() : e.getBus(mixerIndex - AudioEngine::kFirstStereoBus)),
      isBus(mixerIndex != AudioEngine::kMasterBus), bus1(mixerIndex == AudioEngine::kFirstStereoBus),
      name(mixerIndex == AudioEngine::kMasterBus ? "MAIN" : bus1 ? "BUS 1" : "BUS 2"),
      colour(mixerIndex == AudioEngine::kMasterBus ? Theme::accent : bus1 ? Theme::monitor : Theme::solo),
      inserts(e, p, mixerIndex)
{
    addAndMakeVisible(inserts);
    if (bus1)
    {
        for (auto* knob : { &room, &damping, &wet })
        {
            knob->slider.setRange(0.0, 1.0, 0.01);
            knob->slider.textFromValueFunction = [](double v) { return juce::String(juce::roundToInt(v * 100.0)) + "%"; };
            addAndMakeVisible(knob);
        }
        room.slider.textFromValueFunction = [](double v) { return juce::String(SpringReverb::decaySeconds((float) v), 1) + " s"; };
        room.slider.setDoubleClickReturnValue(true, 0.5);
        damping.slider.setDoubleClickReturnValue(true, 0.5);
        wet.slider.setDoubleClickReturnValue(true, 0.33);
        bind(room.slider, p, [this](float v) { engine.getBusReverb().room = v; });
        bind(damping.slider, p, [this](float v) { engine.getBusReverb().damping = v; });
        bind(wet.slider, p, [this](float v) { engine.getBusReverb().wet = v; });

        styleRoute(reverb, Theme::monitor);
        styleRoute(toMain, Theme::accent);
        styleRoute(toBus2, Theme::solo);
        reverb.setTooltip("Enable or bypass the Bus 1 spring reverb");
        toMain.setTooltip("Send Bus 1 directly to Main");
        toBus2.setTooltip("Send Bus 1 through Bus 2");
        reverb.onClick = [this] { engine.setBusReverbEnabled(!engine.isBusReverbEnabled()); refresh(); };
        toMain.onClick = [this] { engine.setBus1FeedsBus2(false); refresh(); };
        toBus2.onClick = [this] { engine.setBus1FeedsBus2(true); refresh(); };
        for (auto* button : { &reverb, &toMain, &toBus2 })
            addAndMakeVisible(button);
    }

    if (isBus)
    {
        styleToggle(mute, colour, params.mute, project);
        styleToggle(solo, colour, params.solo, project);
        mute.setTooltip("Mute this bus");
        solo.setTooltip("Solo this bus: hear only what goes through it.\nSolo a track as well to hear it alone through the bus, along with its direct sound");
        addAndMakeVisible(mute);
        addAndMakeVisible(solo);
    }
    else
    {
        mono.setClickingTogglesState(true);
        mono.setColour(juce::TextButton::buttonOnColourId, Theme::mute);   // a warning: it's easy to forget
        mono.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
        mono.setTooltip("Hear the mix in mono, to check it holds up on one speaker. Only what you hear: bounces stay stereo");
        mono.onClick = [this] { engine.getMasterAnalysis().setMonoAudition(mono.getToggleState()); };
        addAndMakeVisible(mono);
    }

    setupFader(fader, faderValue);
    meter.signalColour = colour;
    fader.setColour(juce::Slider::trackColourId, colour);
    bind(fader, p, [this](float v) { params.volumeDb = v; });
    addAndMakeVisible(fader);
    addAndMakeVisible(faderValue);
    addAndMakeVisible(meter);
    refresh();
}

void OutputStrip::refresh()
{
    if (bus1)
    {
        auto& effect = engine.getBusReverb();
        sync(room.slider, effect.room.load());
        sync(damping.slider, effect.damping.load());
        sync(wet.slider, effect.wet.load());
        const bool active = engine.isBusReverbEnabled();
        reverb.setToggleState(active, juce::dontSendNotification);
        for (auto* knob : { &room, &damping, &wet })
            knob->setEnabled(active);
        const bool cascaded = engine.bus1FeedsBus2();
        toMain.setToggleState(!cascaded, juce::dontSendNotification);
        toBus2.setToggleState(cascaded, juce::dontSendNotification);
        const bool routingAvailable = engine.getState() != AudioEngine::State::Recording;
        toMain.setEnabled(routingAvailable);
        toBus2.setEnabled(routingAvailable);
    }
    inserts.refresh();
    if (isBus)
    {
        mute.setToggleState(params.mute.load(), juce::dontSendNotification);
        solo.setToggleState(params.solo.load(), juce::dontSendNotification);
    }
    else
        mono.setToggleState(engine.getMasterAnalysis().isMonoAudition(), juce::dontSendNotification);
    sync(fader, params.volumeDb.load());
    const auto text = dbText(fader.getValue());
    if (faderValue.getText() != text)
        faderValue.setText(text, juce::dontSendNotification);
}

void OutputStrip::paint(juce::Graphics& g)
{
    g.setColour(Theme::panelLight);
    g.fillRect(getLocalBounds().reduced(1, 0));
    g.setColour(colour);
    g.fillRect(2, 0, getWidth() - 4, 3);
    g.setColour(Theme::text);
    g.setFont(Theme::heading(12.0f));
    g.drawText(name, getLocalBounds().withHeight(22).withTrimmedTop(4),
               juce::Justification::centred, false);
}

void OutputStrip::resized()
{
    auto r = getLocalBounds().reduced(6, 0).withTrimmedTop(24).withTrimmedBottom(6);
    if (bus1)
    {
        reverb.setBounds(r.removeFromTop(24).reduced(0, 2));
        const bool showKnobs = hasRoomForKnobs(*this);
        for (auto* knob : { &room, &damping, &wet })
            knob->setVisible(showKnobs);
        if (showKnobs)
        {
            auto row = r.removeFromTop(knobRowHeight);
            const int width = row.getWidth() / 3;
            room.setBounds(row.removeFromLeft(width));
            damping.setBounds(row.removeFromLeft(width));
            wet.setBounds(row);
        }
    }
    r.removeFromTop(4);
    inserts.setBounds(r.removeFromTop(InsertSlots::preferredHeight()).reduced(2, 0));
    r.removeFromTop(4);
    auto buttons = r.removeFromTop(20);
    if (isBus)
    {
        mute.setBounds(buttons.removeFromLeft(buttons.getWidth() / 2).reduced(2, 0));
        solo.setBounds(buttons.reduced(2, 0));
    }
    else
        mono.setBounds(buttons.reduced(2, 0));
    r.removeFromTop(6);

    const auto valueRow = r.removeFromBottom(14);
    if (bus1)
    {
        layoutRouteButtons(r.removeFromLeft(36).withTrimmedTop(2), { &toMain, &toBus2 });
        r.removeFromLeft(4);
    }
    meter.setBounds(r.removeFromRight(34));
    r.removeFromRight(4);
    faderValue.setBounds(valueRow.withWidth(40).withCentre({ r.getCentreX(), valueRow.getCentreY() }));
    fader.setBounds(r);
}

//==============================================================================
MixerPanel::MixerPanel(AudioEngine& e, Project& p)
    : bus1(e, p, AudioEngine::kFirstStereoBus),
      bus2(e, p, AudioEngine::kFirstStereoBus + 1),
      master(e, p, AudioEngine::kMasterBus),
      loudness(e.getMasterAnalysis())
{
    for (int t = 0; t < kNumTracks; ++t)
    {
        strips[(size_t) t] = std::make_unique<ChannelStrip>(e, p, t);
        addAndMakeVisible(*strips[(size_t) t]);
    }
    for (auto* output : { &bus1, &bus2, &master })
        addAndMakeVisible(output);
    addAndMakeVisible(loudness);
}

void MixerPanel::refresh()
{
    for (auto& s : strips)
        s->refresh();
    bus1.refresh();
    bus2.refresh();
    master.refresh();
}

void MixerPanel::paint(juce::Graphics& g)
{
    g.fillAll(Theme::bg);
    g.setColour(Theme::outline);
    g.drawHorizontalLine(0, 0.0f, (float) getWidth());
}

void MixerPanel::resized()
{
    auto r = getLocalBounds().withTrimmedTop(kTopGap).withTrimmedRight(12);
    const int outputWidth = juce::jmin(124, r.getWidth() / (kNumTracks + AudioEngine::kStereoBusCount + 2));
    loudness.setBounds(r.removeFromRight(juce::jmin(140, outputWidth + 16)));
    master.setBounds(r.removeFromRight(outputWidth));
    bus2.setBounds(r.removeFromRight(outputWidth));
    bus1.setBounds(r.removeFromRight(outputWidth));
    const int w = r.getWidth() / kNumTracks;
    for (auto& s : strips)
        s->setBounds(r.removeFromLeft(w));
}
