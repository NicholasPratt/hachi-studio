#include "PedalboardWindow.h"
#include "../Audio/Pedalboard.h"
#include "TrackHeader.h"
#include "AutomationMenus.h"
#include "TrackLanes.h"
#include "../Audio/Effects.h"
#include "Busy.h"
#include "PluginWindows.h"
#include <map>

namespace
{
    juce::String dbText(double db)
    {
        return db <= -59.9 ? juce::String("-inf dB") : juce::String(db, 1) + " dB";
    }

    juce::String panText(double v)
    {
        if (std::abs(v) < 0.005) return "C";
        return juce::String(juce::roundToInt(std::abs(v) * 100.0)) + (v < 0 ? " L" : " R");
    }
}

// Items are identified by the input's first channel + 1. (Recording the master mix
// isn't wired to the Tracktion engine yet.)
void fillInputSelector(juce::ComboBox& box, const std::vector<AudioEngine::Input>& inputs)
{
    box.clear(juce::dontSendNotification);
    for (auto& in : inputs)
        box.addItem(in.name + "  " + in.label, in.channel + 1);
}

void showTrackInput(juce::ComboBox& box, const TrackParams& p)
{
    const int id = p.inputChannel.load() + 1;
    if (box.indexOfItemId(id) >= 0)
        box.setSelectedId(id, juce::dontSendNotification);
    else if (box.getNumItems() > 0)
        box.setSelectedItemIndex(0, juce::dontSendNotification);
}

void applyInputSelection(const juce::ComboBox& box, TrackParams& p)
{
    if (const int id = box.getSelectedId(); id > 0)
    {
        p.inputChannel = id - 1;   // the engine works out whether it's a pair
        if (p.inputType.load() == (int) InputType::Mix)
            p.inputType = (int) InputType::Mono;
    }
}

//==============================================================================
TrackHeader::TrackHeader(AudioEngine& e, Project& pr, int trackIndex)
    : engine(e), project(pr), index(trackIndex), params(e.getTrack(trackIndex))
{
    name.setFont(Theme::heading(13.0f));
    name.setEditable(false, true, false);
    name.setTooltip("Double-click to rename");
    name.onTextChange = [this]
    {
        params.name = name.getText().trim().isEmpty() ? "Track " + juce::String(index + 1) : name.getText().trim();
        edited();
    };
    addAndMakeVisible(name);

    arm.setClickingTogglesState(true);
    arm.setColour(juce::TextButton::buttonOnColourId, Theme::record);
    arm.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    arm.setTooltip("Arm for recording");
    arm.onClick = [this]
    {
        if (engine.isExternalTrack(index))
        {
            const int channel = engine.getExternalChannel(index);
            auto part = engine.getExternalPart(index, channel);
            part.armed = arm.getToggleState();
            engine.setExternalPart(index, channel, part);
        }
        else
            params.armed = arm.getToggleState();
        edited();
    };

    mute.setClickingTogglesState(true);
    mute.setColour(juce::TextButton::buttonOnColourId, Theme::mute);
    mute.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
    mute.setTooltip("Mute");
    mute.onClick = [this] { params.mute = mute.getToggleState(); edited(); };

    solo.setClickingTogglesState(true);
    solo.setColour(juce::TextButton::buttonOnColourId, Theme::solo);
    solo.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
    solo.setTooltip("Solo");
    solo.onClick = [this] { params.solo = solo.getToggleState(); edited(); };

    monitor.setTooltip("Input monitoring: off / auto (hear the input while armed) / always on.\n"
                       "Use headphones, or you may get feedback.");
    monitor.onClick = [this]
    {
        params.monitor = (params.monitor.load() + 1) % 3;
        styleMonitorButton();
        edited();
    };

    automation.setTooltip("Automation lanes: show or hide this track's lanes. Click a lane's name to show it, and again to choose what it controls,\n"
                          "or right-click a control in an effect window and choose Add to Track Automation");
    automation.onClick = [this] { toggleLanes(); };
    for (int lane = 0; lane < AudioEngine::kAutomationLanes; ++lane)
    {
        laneLabels[(size_t) lane] = std::make_unique<LaneLabel>(*this, lane);
        addChildComponent(*laneLabels[(size_t) lane]);
    }

    for (auto* b : { &arm, &mute, &solo, &monitor, &automation })
        addAndMakeVisible(b);

    input.setTooltip("Recording input");
    input.onChange = [this] { applyInputSelection(input, params); edited(); };
    addAndMakeVisible(input);

    instrument.setTooltip("The instrument this MIDI track plays. It records from every MIDI input.");
    instrument.onClick = [this] { showInstrumentMenu(); };
    addChildComponent(instrument);
    boardButton.setTooltip("Open the pedalboard");
    boardButton.onClick = [this] { openBoard(); };
    addChildComponent(boardButton);

    name.addMouseListener(this, false);   // right-click the name for the track menu
    name.setTooltip("Double-click to rename, right-click for audio/MIDI");

    volume.setSliderStyle(juce::Slider::LinearHorizontal);
    volume.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    volume.setRange(-60.0, 6.0, 0.1);
    volume.setSkewFactorFromMidPoint(-12.0);
    volume.setDoubleClickReturnValue(true, 0.0);
    volume.setScrollWheelEnabled(false);
    volume.setPopupDisplayEnabled(true, true, nullptr);
    volume.textFromValueFunction = dbText;
    volume.onValueChange = [this] { params.volumeDb = (float) volume.getValue(); };
    volume.onDragEnd = [this] { project.markDirty(); };
    addAndMakeVisible(volume);

    pan.setSliderStyle(juce::Slider::RotaryHorizontalVerticalDrag);
    pan.setTextBoxStyle(juce::Slider::NoTextBox, false, 0, 0);
    pan.setRange(-1.0, 1.0, 0.01);
    pan.setDoubleClickReturnValue(true, 0.0);
    pan.setScrollWheelEnabled(false);
    pan.setPopupDisplayEnabled(true, true, nullptr);
    pan.textFromValueFunction = panText;
    pan.onValueChange = [this] { params.pan = (float) pan.getValue(); };
    pan.onDragEnd = [this] { project.markDirty(); };
    addAndMakeVisible(pan);

    midiMixer.setTooltip("Open this external instrument's MIDI mixer: volume, pan and sends for each channel");
    midiMixer.onClick = [this] { if (onOpenExternal) onOpenExternal(ExternalPage::Mixer); };
    midiArranger.setTooltip("Open this external instrument's arranger: every channel's clips");
    midiArranger.onClick = [this] { if (onOpenExternal) onOpenExternal(ExternalPage::Arranger); };
    addChildComponent(midiMixer);
    addChildComponent(midiArranger);

    addAndMakeVisible(meter);
    refresh();
}

void TrackHeader::mouseDown(const juce::MouseEvent& e)
{
    if (onClicked)
        onClicked();
    if (e.mods.isPopupMenu())
        showTrackMenu();
}

void TrackHeader::openBoard()
{
    if (Pedalboard::kind(engine, index) != Pedalboard::Kind::None)
        boardWindow = makePedalboardWindow(engine, project, index);
}

void TrackHeader::showTrackMenu()
{
    const bool hasClips = !project.getArrangement().tracks[(size_t) index].empty();
    const bool midi = params.midi.load();
    const bool recording = engine.getState() == AudioEngine::State::Recording;

    const bool external = engine.isExternalTrack(index);
    const bool canLeaveExternal = !external || engine.canSetExternalTrack(index, false);
    juce::PopupMenu menu;
    menu.addSectionHeader(params.name);
    const auto board = Pedalboard::kind(engine, index);
    menu.addItem(1, "Audio Track", external ? canLeaveExternal : !recording && (!midi || !hasClips),
                 !midi && board == Pedalboard::Kind::None);
    const bool canUseBoard = !recording && !external && (!midi || !hasClips);
    menu.addItem(5, "Guitar", canUseBoard, board == Pedalboard::Kind::Guitar);
    menu.addItem(6, "Bass Guitar", canUseBoard, board == Pedalboard::Kind::Bass);
    if (board != Pedalboard::Kind::None)
        menu.addItem(7, "Open Pedalboard");
    menu.addItem(2, "MIDI Track", external ? canLeaveExternal : !recording && (midi || !hasClips), midi && !external);
    menu.addItem(3, "External Instrument", external || engine.canSetExternalTrack(index, true), external);
    if (external)
        menu.addItem(4, "Open External Sequencer");
    if (external && !canLeaveExternal)
        menu.addItem(-1, "Stop playback to change the track type", false);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&name),
                       [safe = SafePointer<TrackHeader>(this)](int result)
    {
        if (safe == nullptr)
            return;
        if (result == 7)
            safe->openBoard();
        else if (result == 5 || result == 6 || (result == 1 && !safe->params.midi.load()))
        {
            if (safe->engine.getState() == AudioEngine::State::Recording || safe->engine.isExternalTrack(safe->index))
                return;
            if (safe->params.midi.load())
                safe->setMidi(false);
            const auto type = result == 5 ? Pedalboard::Kind::Guitar : result == 6 ? Pedalboard::Kind::Bass : Pedalboard::Kind::None;
            if (Pedalboard::configure(safe->engine, safe->index, type))
            {
                safe->updateKind();
                safe->edited();
                safe->openBoard();
            }
        }
        else if (result == 3 || result == 4)
        {
            if (!safe->engine.isExternalTrack(safe->index))
                safe->engine.setExternalTrack(safe->index, true);
            safe->project.refreshExternalParts();
            safe->updateKind();
            if (safe->engine.isExternalTrack(safe->index) && safe->onOpenExternal)
                safe->onOpenExternal(ExternalPage::Notes);
        }
        else if (result == 1 || result == 2)
        {
            if (safe->engine.isExternalTrack(safe->index))
                safe->leaveExternalTrack(result == 2);
            else
                safe->setMidi(result == 2);
        }
    });
}

void TrackHeader::leaveExternalTrack(bool midi)
{
    const auto plan = engine.planExternalConversion(index, midi);
    if (plan.discardedClips == 0)
    {
        if (engine.convertExternalTrack(index, midi, false))
        {
            project.refreshExternalParts();
            updateKind();
            edited();
        }
        return;
    }

    auto message = juce::String("This will remove ") + juce::String(plan.discardedClips)
                 + (plan.discardedClips == 1 ? " MIDI clip." : " MIDI clips.");
    if (plan.keptClips > 0)
        message << " Clips on MIDI channel " << plan.keepChannel << " will be kept.";
    message << " You can undo this change.";
    const auto options = juce::MessageBoxOptions()
                             .withIconType(juce::MessageBoxIconType::WarningIcon)
                             .withTitle(midi ? "Change to MIDI Track?" : "Change to Audio Track?")
                             .withMessage(message)
                             .withButton("Change Anyway", 1)
                             .withButton("Cancel", 0)
                             .withAssociatedComponent(this);
    juce::AlertWindow::showAsync(options, [safe = SafePointer<TrackHeader>(this), midi, plan, edit = engine.getEdit()](int result)
    {
        if (result != 1 || safe == nullptr || safe->engine.getEdit() != edit
            || safe->engine.planExternalConversion(safe->index, midi) != plan)
            return;
        if (safe->engine.convertExternalTrack(safe->index, midi, true))
        {
            safe->project.refreshExternalParts();
            safe->updateKind();
            safe->edited();
        }
    });
}

void TrackHeader::setMidi(bool midi)
{
    if (params.midi.load() == midi || !project.getArrangement().tracks[(size_t) index].empty())
        return;
    engine.setTrackMidi(index, midi);
    updateKind();
    edited();
}

void TrackHeader::showInstrumentMenu()
{
    juce::Array<juce::PluginDescription> instruments;
    const bool thirdParty = showsThirdPartyPlugins(engine);
    if (thirdParty)
        for (auto& type : engine.getKnownPlugins().getTypes())
            if (type.isInstrument)
                instruments.add(type);

    auto* current = engine.getInstrument(index);
    std::vector<EffectPlugin::Type> builtIn;   // Hachi Studio's own instruments
    for (auto& type : EffectPlugin::getTypes())
        if (type.kind == EffectPlugin::Kind::Instrument)
            builtIn.push_back(type);
    juce::PopupMenu choose;
    choose.addSectionHeader("Hachi Studio");
    for (size_t i = 0; i < builtIn.size(); ++i)
        choose.addItem(juce::PopupMenu::Item(builtIn[i].name)
                           .setID(kFirstBuiltIn + (int) i)
                           .setTicked(current != nullptr && current->getPluginType() == builtIn[i].xmlType));
    if (thirdParty)
    {
        choose.addSectionHeader("Plugins");
        if (instruments.isEmpty())
            choose.addItem(-1, "No instruments found yet", false);
        else
            juce::KnownPluginList::addToMenu(choose, instruments, juce::KnownPluginList::sortByManufacturer,
                                             current != nullptr ? current->getIdentifierString() : juce::String());
    }

    juce::PopupMenu menu;
    if (engine.isExternalTrack(index))
        menu.addItem(-6, "Open External Sequencer");
    else if (current != nullptr)
    {
        menu.addItem(-3, "Open " + current->getName());
        menu.addItem(-4, "Remove Instrument");
        menu.addSeparator();
        menu.addSubMenu("Change Instrument", choose);
    }
    else
    {
        menu = choose;
    }
    menu.addSeparator();
    if (!engine.isExternalTrack(index))
    {
        menu.addItem(-5, "Show Third-Party Plugins", true, thirdParty);
        if (thirdParty)
            menu.addItem(-2, "Scan for Plugins...");
    }

    // Where the track's MIDI comes from and goes to.
    const auto routing = engine.getMidiRouting(index);
    const bool external = engine.isExternalTrack(index);
    const auto midiIns = engine.getMidiInputs();
    const auto midiOuts = engine.getMidiOutputs();
    juce::PopupMenu inputMenu, channelMenu, outputMenu;
    inputMenu.addItem(kAllInputs, "All MIDI Inputs", true, routing.input.isEmpty());
    inputMenu.addSeparator();
    bool inputFound = routing.input.isEmpty();
    for (int i = 0; i < (int) midiIns.size(); ++i)
    {
        inputFound = inputFound || midiIns[(size_t) i].name == routing.input;
        inputMenu.addItem(kFirstInput + i, midiIns[(size_t) i].name + (midiIns[(size_t) i].enabled ? "" : " (off)"),
                          true, midiIns[(size_t) i].name == routing.input);
    }
    if (!inputFound)
        inputMenu.addItem(kMissingInput, routing.input + " (not connected)", false, true);
    channelMenu.addItem(kAnyChannel, "Any Channel", true, routing.channel == 0);
    channelMenu.addSeparator();
    for (int ch = 1; ch <= 16; ++ch)
        channelMenu.addItem(kAnyChannel + ch, "Channel " + juce::String(ch), true, routing.channel == ch);
    outputMenu.addItem(kNoOutput, external ? "None" : "None (the instrument only)", true, routing.output.isEmpty());
    outputMenu.addSeparator();
    bool outputFound = routing.output.isEmpty();
    for (int i = 0; i < (int) midiOuts.size(); ++i)
    {
        outputFound = outputFound || midiOuts[(size_t) i].name == routing.output;
        outputMenu.addItem(kFirstOutput + i, midiOuts[(size_t) i].name, true, midiOuts[(size_t) i].name == routing.output);
    }
    if (!outputFound)
        outputMenu.addItem(kMissingOutput, routing.output + " (not connected)", false, true);
    if (midiOuts.empty())
        outputMenu.addItem(kMissingOutput, "No MIDI outputs found", false);
    menu.addSeparator();
    if (!external)
    {
        outputMenu.addSeparator();
        outputMenu.addItem(kBothPlay, "Instrument Plays Too", routing.output.isNotEmpty(),
                           routing.output.isNotEmpty() && !routing.replaceInstrument);
        menu.addSubMenu("MIDI Input: " + (routing.input.isEmpty() ? juce::String("All") : routing.input), inputMenu);
        menu.addSubMenu("MIDI Channel: " + (routing.channel == 0 ? juce::String("Any") : juce::String(routing.channel)), channelMenu);
    }
    else
    {
        juce::PopupMenu parts;
        for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
            parts.addItem(kExternalPart + ch, "Channel " + juce::String(ch),
                          engine.getState() != AudioEngine::State::Recording, ch == engine.getExternalChannel(index));
        menu.addSubMenu("Show MIDI Channel", parts);
    }
    menu.addSubMenu("MIDI Output: " + (routing.output.isEmpty() ? juce::String("None") : routing.output), outputMenu);
    menu.addItem(kMidiSettings, "MIDI Settings...");

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&instrument),
                       [safe = SafePointer<TrackHeader>(this), instruments, builtIn, routing, midiIns, midiOuts](int result)
    {
        if (safe == nullptr || result == 0)
            return;
        auto& eng = safe->engine;
        const int track = safe->index;

        if (result == -6)
        {
            if (safe->onOpenExternal)
                safe->onOpenExternal(ExternalPage::Notes);
            return;
        }
        if (result > kExternalPart && result <= kExternalPart + AudioEngine::kExternalParts)
        {
            eng.setExternalChannel(track, result - kExternalPart);
            safe->project.refreshExternalParts();
            safe->updateKind();
            return;
        }
        auto next = routing;
        if (result == kAllInputs)                                                   next.input = {};
        else if (result >= kFirstInput && result < kFirstInput + (int) midiIns.size()) next.input = midiIns[(size_t) (result - kFirstInput)].name;
        else if (result >= kAnyChannel && result <= kAnyChannel + 16)                next.channel = result - kAnyChannel;
        else if (result == kNoOutput)                                               next.output = {};
        else if (result >= kFirstOutput && result < kFirstOutput + (int) midiOuts.size())
        {
            next.output = midiOuts[(size_t) (result - kFirstOutput)].name;
            if (!midiOuts[(size_t) (result - kFirstOutput)].enabled)
                eng.setMidiOutputEnabled(result - kFirstOutput, true);
        }
        else if (result == kBothPlay)                                               next.replaceInstrument = !next.replaceInstrument;
        if (!(next == routing))
        {
            eng.setMidiRouting(track, next);
            safe->edited();
            safe->updateKind();
            return;
        }
        if (result == kMidiSettings)
        {
            if (safe->onShowMidiSettings)
                safe->onShowMidiSettings();
            return;
        }

        if (result == -5)
        {
            setShowsThirdPartyPlugins(eng, !showsThirdPartyPlugins(eng));
            safe->showInstrumentMenu();   // open it again, so the change shows straight away
            return;
        }
        if (result == -2)
            showPluginManager(eng);
        else if (result == -3)
        {
            if (auto* p = eng.getInstrument(track))
                p->showWindowExplicitly();
        }
        else if (result == -4)
        {
            eng.removeInstrument(track);
            safe->edited();
        }
        else if (juce::isPositiveAndBelow(result - kFirstBuiltIn, (int) builtIn.size()))
        {
            juce::String error;
            if (auto* p = eng.setInstrument(track, builtIn[(size_t) (result - kFirstBuiltIn)].xmlType, error))
            {
                p->showWindowExplicitly();
                safe->edited();
            }
            else if (error.isNotEmpty())
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Couldn't add the instrument", error);
        }
        else if (const int chosen = juce::KnownPluginList::getIndexChosenByMenu(instruments, result); chosen >= 0)
        {
            juce::String error;
            te::Plugin* p = nullptr;
            const auto& description = instruments.getReference(chosen);
            Busy::runHere("Loading " + description.name + "...", [&] { p = eng.setInstrument(track, description, error); });
            if (p != nullptr)
            {
                p->showWindowExplicitly();
                safe->edited();
            }
            else
            {
                juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                                 .withIconType(juce::MessageBoxIconType::WarningIcon)
                                                 .withTitle("Couldn't load instrument")
                                                 .withMessage(error)
                                                 .withButton("OK", 0),
                                             nullptr);
            }
        }
        safe->updateKind();
    });
}

void TrackHeader::toggleLanes()
{
    engine.setLanesOpen(index, !engine.areLanesOpen(index));
    styleAutomationButton();
    if (onChanged)
        onChanged();
}

void TrackHeader::LaneLabel::paint(juce::Graphics& g)
{
    auto& engine = header.engine;
    const auto colour = juce::Colour(0xfff2b84b);
    const bool isShown = engine.getShownLane(header.index) == lane;
    auto r = getLocalBounds();
    g.setColour(isShown ? Theme::control : Theme::bg.withAlpha(0.35f));
    g.fillRect(r);
    g.setColour(Theme::bg);
    g.drawHorizontalLine(0, 0.0f, (float) getWidth());
    if (isShown)
    {
        g.setColour(colour);
        g.fillRect(r.removeFromRight(3).withTrimmedTop(1));
    }

    r = r.reduced(6, 0);
    auto* param = engine.getLaneTarget(header.index, lane);
    const auto title = AutomationMenus::laneTitle(engine, header.index, lane);
    const bool automated = param != nullptr && param->hasAutomationPoints();
    g.setFont(Theme::font(11.0f, true));
    g.setColour(colour.withAlpha(automated ? 1.0f : 0.5f));
    g.drawText(juce::String(lane + 1), r.removeFromLeft(12), juce::Justification::centredLeft);

    if (param != nullptr)
    {
        g.setFont(Theme::font(11.0f));
        g.setColour(colour.withAlpha(isShown ? 1.0f : 0.6f));
        g.drawText(param->getCurrentValueAsString(), r.removeFromRight(66), juce::Justification::centredRight, true);
        r.removeFromRight(4);
    }
    g.setFont(Theme::font(11.0f, isShown));
    g.setColour(title.isEmpty() || !isShown ? Theme::textDim : Theme::text);
    const auto text = title.isNotEmpty() ? title : juce::String(isShown ? "Empty: click to choose" : "Empty");
    if (isShown)
    {
        const juce::String arrow = juce::String::fromUTF8(" \xe2\x96\xbe");   // it opens the menu of controls
        const int arrowWidth = 14;
        const int w = juce::jmin(r.getWidth() - arrowWidth,
                                 (int) std::ceil(juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text)) + 1);
        g.drawText(text, r.removeFromLeft(w), juce::Justification::centredLeft, true);
        g.drawText(arrow, r.removeFromLeft(arrowWidth), juce::Justification::centredLeft, false);
    }
    else
    {
        g.drawText(text, r, juce::Justification::centredLeft, true);
    }
}

void TrackHeader::LaneLabel::mouseDown(const juce::MouseEvent& e)
{
    if (header.onClicked)
        header.onClicked();
    const bool wasShown = header.engine.getShownLane(header.index) == lane;
    if (!wasShown)
    {
        header.engine.setShownLane(header.index, lane);
        header.styleAutomationButton();   // repaints the tabs
        if (header.onChanged)
            header.onChanged();
    }
    if (wasShown || e.mods.isPopupMenu())
        AutomationMenus::chooseLaneTarget(header.engine, header.project, header.index, lane, this);
}

void TrackHeader::styleAutomationButton()
{
    const bool on = engine.areLanesOpen(index);
    for (auto& label : laneLabels)
    {
        if (label->isVisible() != on)
            label->setVisible(on);
        if (on)
            label->repaint();   // the value at the playhead
    }
    automation.setColour(juce::TextButton::buttonColourId, on ? juce::Colour(0xfff2b84b) : Theme::control);
    automation.setColour(juce::TextButton::textColourOffId, on ? juce::Colours::black : Theme::text);
}

void TrackHeader::updateKind()
{
    const bool midi = params.midi.load();
    const auto board = Pedalboard::kind(engine, index);
    const bool showBoard = !midi && board != Pedalboard::Kind::None;
    const juce::String label = board == Pedalboard::Kind::Bass ? "Bass Guitar" : "Guitar";
    if (showBoard != boardButton.isVisible() || (showBoard && label != boardButton.getButtonText()))
    {
        boardWindow.reset();
        boardButton.setButtonText(label);
        boardButton.setVisible(showBoard);
        resized();
    }
    if (!midi && !shownAsMidi)
        return;
    auto* inst = engine.getInstrument(index);
    const auto instName = inst != nullptr ? inst->getName() : juce::String();
    const auto routing = engine.getMidiRouting(index);
    const bool external = engine.isExternalTrack(index);
    const int externalChannel = external ? engine.getExternalChannel(index) : 0;
    const bool frozen = project.isInstrumentFrozen(index);
    if (midi == shownAsMidi && instName == shownInstrument && routing == shownRouting
        && externalChannel == shownExternalChannel && frozen == shownFrozen)
        return;
    shownAsMidi = midi;
    shownInstrument = instName;
    shownRouting = routing;
    shownExternalChannel = externalChannel;
    shownFrozen = frozen;
    juce::String route = "In: " + (routing.input.isEmpty() ? juce::String("all MIDI inputs") : routing.input)
                       + ", " + (routing.channel == 0 ? juce::String("any channel") : "channel " + juce::String(routing.channel));
    if (routing.output.isNotEmpty())
        route << "\nOut: " << routing.output << (routing.replaceInstrument ? " (instead of the instrument)" : " and the instrument");
    if (external)
        route << "\nExternal instrument, MIDI channel " << externalChannel;
    if (frozen)
        route << "\nFrozen. Unfreeze from File > Instrument Freezing.";
    instrument.setTooltip(route);

    input.setVisible(!midi);
    instrument.setVisible(midi);
    volume.setVisible(!external);
    pan.setVisible(!external);
    midiMixer.setVisible(external);
    midiArranger.setVisible(external);
    // A track that only plays hardware shows where it goes.
    const auto shown = routing.output.isNotEmpty() && (routing.replaceInstrument || instName.isEmpty())
                           ? juce::String::fromUTF8("\xe2\x86\x92 ") + routing.output
                           : instName.isNotEmpty() ? instName : juce::String("Choose instrument...");
    instrument.setButtonText(external ? "EXT " + juce::String(engine.getExternalChannel(index))
                                      + (routing.output.isEmpty() ? juce::String() : " / " + routing.output)
                                      : frozen ? "Frozen · " + shown : shown);
    instrument.setColour(juce::TextButton::textColourOffId, instName.isNotEmpty() || routing.output.isNotEmpty() ? Theme::text : Theme::textDim);
    repaint();
}

void TrackHeader::edited()
{
    project.markDirty();
    if (onChanged)
        onChanged();
}

void TrackHeader::styleMonitorButton()
{
    const auto mode = (MonitorMode) params.monitor.load();
    monitor.setButtonText(mode == MonitorMode::Auto ? "A" : "I");
    monitor.setColour(juce::TextButton::buttonColourId,
                      mode == MonitorMode::On ? Theme::monitor
                      : mode == MonitorMode::Auto ? Theme::monitor.withAlpha(0.35f) : Theme::control);
    monitor.setColour(juce::TextButton::textColourOffId, mode == MonitorMode::On ? juce::Colours::black : Theme::text);
}

void TrackHeader::setInputs(const std::vector<AudioEngine::Input>& inputs)
{
    fillInputSelector(input, inputs);
    showTrackInput(input, params);
    applyInputSelection(input, params);   // in case the old channel no longer exists
}

void TrackHeader::refresh()
{
    const juce::Colour ink(params.colour);
    if (meter.signalColour != ink || !volume.isColourSpecified(juce::Slider::trackColourId))
    {
        meter.signalColour = ink;
        volume.setColour(juce::Slider::trackColourId, ink);
        pan.setColour(juce::Slider::rotarySliderFillColourId, ink);
    }
    if (!name.isBeingEdited() && name.getText() != params.name)
        name.setText(params.name, juce::dontSendNotification);

    arm.setToggleState(engine.isExternalTrack(index)
        ? engine.getExternalPart(index, engine.getExternalChannel(index)).armed
        : params.armed.load(), juce::dontSendNotification);
    arm.setEnabled(engine.getState() != AudioEngine::State::Recording);
    mute.setToggleState(params.mute.load(), juce::dontSendNotification);
    solo.setToggleState(params.solo.load(), juce::dontSendNotification);
    styleMonitorButton();
    styleAutomationButton();
    updateKind();
    if (!input.isPopupActive())
        showTrackInput(input, params);
    input.setEnabled(engine.getState() != AudioEngine::State::Recording);

    if (!volume.isMouseButtonDown())
        volume.setValue(params.volumeDb.load(), juce::dontSendNotification);
    if (!pan.isMouseButtonDown())
        pan.setValue(params.pan.load(), juce::dontSendNotification);
}

void TrackHeader::paint(juce::Graphics& g)
{
    auto bounds = getLocalBounds();
    // The tracks an edit acts on are much lighter, with an accent edge beside the lane.
    g.setColour(selected ? juce::Colour(0xff262b33) : Theme::panel);
    g.fillRect(bounds);
    if (selected)
    {
        g.setColour(Theme::accent);
        g.fillRect(bounds.withLeft(bounds.getRight() - 4));
    }
    g.setColour(juce::Colour(params.colour));
    g.fillRect(bounds.removeFromLeft(4));
    g.setColour(Theme::bg);
    g.drawHorizontalLine(getHeight() - 1, 0.0f, (float) getWidth());
    g.drawVerticalLine(getWidth() - 1, 0.0f, (float) getHeight());
}

void TrackHeader::resized()
{
    auto all = getLocalBounds();
    auto lanesArea = all.withTrimmedTop(rowHeight).withTrimmedLeft(4);
    for (auto& label : laneLabels)
        label->setBounds(lanesArea.removeFromTop(rowHeight / AudioEngine::kAutomationLanes));

    auto r = all.withHeight(rowHeight).withTrimmedLeft(10).withTrimmedRight(8).withTrimmedTop(5).withTrimmedBottom(4);

    auto row1 = r.removeFromTop(22);
    const int bw = 24;
    for (auto* b : { &automation, &monitor, &solo, &mute, &arm })
    {
        b->setBounds(row1.removeFromRight(bw));
        row1.removeFromRight(3);
    }
    name.setBounds(row1.withTrimmedLeft(-4));

    // A short track keeps the rows that fit; the mixer has the rest.
    const auto nextRow = [&r](int height) { r.removeFromTop(4); return r.getHeight() >= height ? r.removeFromTop(height) : juce::Rectangle<int>(); };
    auto source = nextRow(20);
    if (boardButton.isVisible())
    {
        boardButton.setBounds(source.removeFromRight(85));
        source.removeFromRight(4);
    }
    input.setBounds(source);
    instrument.setBounds(input.getBounds());

    auto row3 = nextRow(18);
    auto buttons = row3;
    pan.setBounds(row3.removeFromRight(20));
    row3.removeFromRight(4);
    volume.setBounds(row3);
    midiMixer.setBounds(buttons.removeFromLeft((buttons.getWidth() - 4) / 2));
    buttons.removeFromLeft(4);
    midiArranger.setBounds(buttons);

    meter.setBounds(row3.isEmpty() ? juce::Rectangle<int>() : r.withTrimmedTop(2).withHeight(4));
}
