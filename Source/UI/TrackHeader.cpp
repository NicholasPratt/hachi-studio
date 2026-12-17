#include "PedalboardWindow.h"
#include "../Audio/Pedalboard.h"
#include "TrackHeader.h"
#include "AutomationMenus.h"
#include "TrackLanes.h"
#include "../Audio/Effects.h"
#include "Busy.h"
#include "PluginWindows.h"
#include <map>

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

    monitor.setTooltip("Input monitoring: off / auto (A: hear the input while armed) / always on.\n"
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

    for (juce::Button* b : { (juce::Button*) &arm, (juce::Button*) &monitor, (juce::Button*) &automation })
        addAndMakeVisible(b);

    source.setTooltip("What this track records: audio, guitar or bass from an input, or MIDI from a device and channel");
    source.onClick = [this] { showSourceMenu(); };
    addAndMakeVisible(source);
    kindIcon.onClick = [this] { if (onClicked) onClicked(); showSourceMenu(); };
    addAndMakeVisible(kindIcon);

    instrument.setTooltip("The instrument this MIDI track plays");
    instrument.onClick = [this] { showInstrumentMenu(); };
    addChildComponent(instrument);
    boardButton.setTooltip("Open the pedalboard");
    boardButton.onClick = [this] { openBoard(); };
    addChildComponent(boardButton);

    name.addMouseListener(this, false);   // right-click the name for the track menu
    name.setTooltip("Double-click to rename, right-click for the track type");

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
        if (safe != nullptr && result > 0)
            safe->chooseKind(result);
    });
}

void TrackHeader::chooseKind(int result)
{
    if (result == 7)
        openBoard();
    else if (result == 5 || result == 6 || (result == 1 && !params.midi.load()))
    {
        if (engine.getState() == AudioEngine::State::Recording || engine.isExternalTrack(index))
            return;
        if (params.midi.load())
            setMidi(false);
        const auto type = result == 5 ? Pedalboard::Kind::Guitar : result == 6 ? Pedalboard::Kind::Bass : Pedalboard::Kind::None;
        if (Pedalboard::configure(engine, index, type))
        {
            updateKind();
            edited();
            openBoard();
        }
    }
    else if (result == 3 || result == 4)
    {
        if (!engine.isExternalTrack(index))
            engine.setExternalTrack(index, true);
        project.refreshExternalParts();
        updateKind();
        if (engine.isExternalTrack(index) && onOpenExternal)
            onOpenExternal(ExternalPage::Notes);
    }
    else if (result == 1 || result == 2)
    {
        if (engine.isExternalTrack(index))
            leaveExternalTrack(result == 2);
        else
            setMidi(result == 2);
    }
    styleSource();
}

namespace
{
    // The source menu's item ids: an audio type's base + the input's first channel + 1,
    // or the MIDI base + device * 100 (0 = all devices) + channel (0 = any).
    enum { kAudioBase = 10000, kGuitarBase = 20000, kBassBase = 30000, kMidiBase = 40000,
           kExternal = 50000, kOpenExternal, kOpenBoard };
}

void TrackHeader::showSourceMenu()
{
    const bool hasClips = !project.getArrangement().tracks[(size_t) index].empty();
    const bool midi = params.midi.load();
    const bool recording = engine.getState() == AudioEngine::State::Recording;
    const bool external = engine.isExternalTrack(index);
    const bool canLeaveExternal = !external || engine.canSetExternalTrack(index, false);
    const auto board = Pedalboard::kind(engine, index);
    const bool canAudio = external ? canLeaveExternal : !recording && (!midi || !hasClips);
    const bool canBoard = !recording && !external && (!midi || !hasClips);
    const bool canMidi = external ? canLeaveExternal : !recording && (midi || !hasClips);
    const int channel = params.inputChannel.load();

    const auto inputMenu = [&](int base, bool current)
    {
        juce::PopupMenu m;
        for (auto& in : inputs)
            m.addItem(base + in.channel + 1, in.name + "  " + in.label, true, current && in.channel == channel);
        if (inputs.empty())
            m.addItem(-1, "No audio inputs: see Audio Settings", false);
        return m;
    };
    const bool audioNow = !midi && !external;
    juce::PopupMenu menu;
    menu.addSubMenu("Audio", inputMenu(kAudioBase, audioNow && board == Pedalboard::Kind::None), canAudio,
                    juce::Image(), audioNow && board == Pedalboard::Kind::None);
    menu.addSubMenu("Guitar", inputMenu(kGuitarBase, audioNow && board == Pedalboard::Kind::Guitar), canBoard,
                    juce::Image(), audioNow && board == Pedalboard::Kind::Guitar);
    menu.addSubMenu("Bass Guitar", inputMenu(kBassBase, audioNow && board == Pedalboard::Kind::Bass), canBoard,
                    juce::Image(), audioNow && board == Pedalboard::Kind::Bass);

    // MIDI: the device, then the channel.
    const auto routing = engine.getMidiRouting(index);
    const bool midiNow = midi && !external;
    const auto midiIns = engine.getMidiInputs();
    const auto channels = [&](int device, bool deviceNow)
    {
        juce::PopupMenu m;
        m.addItem(kMidiBase + device * 100, "Any Channel", true, deviceNow && routing.channel == 0);
        m.addSeparator();
        for (int ch = 1; ch <= 16; ++ch)
            m.addItem(kMidiBase + device * 100 + ch, "Channel " + juce::String(ch), true, deviceNow && routing.channel == ch);
        return m;
    };
    juce::PopupMenu devices;
    const bool allNow = midiNow && routing.input.isEmpty();
    devices.addSubMenu("All MIDI Inputs", channels(0, allNow), true, juce::Image(), allNow);
    if (!midiIns.empty())
        devices.addSeparator();
    for (int i = 0; i < (int) midiIns.size(); ++i)
    {
        const bool now = midiNow && midiIns[(size_t) i].name == routing.input;
        devices.addSubMenu(midiIns[(size_t) i].name + (midiIns[(size_t) i].enabled ? "" : " (off)"),
                           channels(i + 1, now), true, juce::Image(), now);
    }
    menu.addSubMenu("MIDI", devices, canMidi, juce::Image(), midiNow);
    menu.addItem(kExternal, "External Instrument", external || engine.canSetExternalTrack(index, true), external);

    if (board != Pedalboard::Kind::None || external)
        menu.addSeparator();
    if (board != Pedalboard::Kind::None)
        menu.addItem(kOpenBoard, "Open Pedalboard");
    if (external)
        menu.addItem(kOpenExternal, "Open External Sequencer");
    if (recording)
        menu.addItem(-1, "Stop recording to change the track type", false);
    else if (external && !canLeaveExternal)
        menu.addItem(-1, "Stop playback to change the track type", false);
    else if (hasClips && !external)
        menu.addItem(-1, juce::String("Clear the track's clips to change it to ") + (midi ? "audio" : "MIDI"), false);

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&source),
                       [safe = SafePointer<TrackHeader>(this), midiIns](int result)
    {
        if (safe == nullptr || result <= 0)
            return;
        auto& self = *safe;
        if (result == kOpenBoard)          { self.openBoard(); return; }
        if (result == kExternal || result == kOpenExternal) { self.chooseKind(4); return; }

        if (result >= kMidiBase)
        {
            const int device = (result - kMidiBase) / 100, ch = (result - kMidiBase) % 100;
            if (!self.params.midi.load() || self.engine.isExternalTrack(self.index))
                self.chooseKind(2);
            if (!self.params.midi.load() || self.engine.isExternalTrack(self.index))
                return;   // it couldn't change (or is asking first)
            auto next = self.engine.getMidiRouting(self.index);
            next.input = device == 0 || device > (int) midiIns.size() ? juce::String() : midiIns[(size_t) (device - 1)].name;
            next.channel = ch;
            if (device > 0 && device <= (int) midiIns.size() && !midiIns[(size_t) (device - 1)].enabled)
                self.engine.setMidiInputEnabled(device - 1, true);
            self.engine.setMidiRouting(self.index, next);
            self.updateKind();
            self.edited();
            self.styleSource();
            return;
        }

        // An audio type and its input.
        const int base = result / 10000 * 10000;
        self.params.inputChannel = result - base - 1;   // the engine works out whether it's a pair
        if (self.params.inputType.load() == (int) InputType::Mix)
            self.params.inputType = (int) InputType::Mono;
        const auto wanted = base == kGuitarBase ? Pedalboard::Kind::Guitar : base == kBassBase ? Pedalboard::Kind::Bass : Pedalboard::Kind::None;
        const bool sameKind = !self.params.midi.load() && !self.engine.isExternalTrack(self.index)
                              && Pedalboard::kind(self.engine, self.index) == wanted;
        if (sameKind)
        {
            self.edited();
            self.styleSource();
        }
        else
            self.chooseKind(wanted == Pedalboard::Kind::Guitar ? 5 : wanted == Pedalboard::Kind::Bass ? 6 : 1);
    });
}

void TrackHeader::styleSource()
{
    const bool external = engine.isExternalTrack(index);
    const auto dot = juce::String::fromUTF8(" \xc2\xb7 ");
    juce::String text;
    if (external)
        text = "External";
    else if (params.midi.load())
    {
        const auto routing = engine.getMidiRouting(index);
        text << "MIDI" << dot << (routing.input.isEmpty() ? juce::String("All") : routing.input);
        if (routing.channel > 0)
            text << dot << "Ch " << routing.channel;
    }
    else
    {
        const auto pedals = Pedalboard::kind(engine, index);
        text = pedals == Pedalboard::Kind::Guitar ? "Guitar" : pedals == Pedalboard::Kind::Bass ? "Bass" : "Audio";
        const int channel = params.inputChannel.load();
        for (auto& in : inputs)
            if (in.channel == channel)
                text << dot << in.name;
    }
    text << juce::String::fromUTF8(" \xe2\x96\xbe");

    const auto kind = TrackIcon::kindOf(engine, index);
    if (kindIcon.kind != kind || kindIcon.colour != juce::Colour(params.colour))
    {
        kindIcon.kind = kind;
        kindIcon.colour = juce::Colour(params.colour);
        kindIcon.setTooltip(juce::StringArray { "Audio track", "Guitar track", "Bass guitar track", "MIDI track",
                                                "External instrument", "Drum track", "Sampler track", "Noise track" }[(int) kind]
                            + ": click to change");
        kindIcon.repaint();
    }
    if (source.getButtonText() != text)
        source.setButtonText(text);
    source.setEnabled(engine.getState() != AudioEngine::State::Recording);
}

void TrackHeader::KindIcon::paint(juce::Graphics& g)
{
    TrackIcon::draw(g, getLocalBounds().toFloat().reduced(0.5f), kind, colour);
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
    const juce::String label = "Pedalboard";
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

    instrument.setVisible(midi);
    midiMixer.setVisible(external);
    midiArranger.setVisible(external);
    resized();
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
    if (monitor.mode != params.monitor.load())
    {
        monitor.mode = params.monitor.load();
        monitor.repaint();
    }
}

void TrackHeader::ArmButton::paintButton(juce::Graphics& g, bool highlighted, bool down)
{
    const bool on = getToggleState();
    const float size = (float) juce::jmin(getWidth(), getHeight()) - 6.0f;
    auto disc = getLocalBounds().toFloat().withSizeKeepingCentre(size, size);
    float alpha = on ? 1.0f : highlighted ? 0.55f : 0.35f;
    if (!isEnabled()) alpha *= 0.6f;
    auto red = Theme::record.withMultipliedAlpha(alpha);
    if (down) red = red.brighter(0.2f);
    if (on)
    {
        g.setColour(Theme::record.withAlpha(0.3f));   // a soft glow while armed
        g.fillEllipse(disc.expanded(2.0f));
    }
    g.setColour(red);
    g.fillEllipse(disc);
    g.setColour(juce::Colours::white.withAlpha(on ? 1.0f : alpha));
    g.fillEllipse(disc.withSizeKeepingCentre(size * 0.4f, size * 0.4f));
}

void TrackHeader::MonitorButton::paintButton(juce::Graphics& g, bool highlighted, bool)
{
    const auto m = (MonitorMode) mode;
    auto colour = m == MonitorMode::Off ? Theme::textDim.withAlpha(highlighted ? 0.75f : 0.45f)
                : m == MonitorMode::Auto ? Theme::monitor.withAlpha(highlighted ? 0.9f : 0.7f)
                                         : Theme::monitor;
    g.setColour(colour);
    auto r = getLocalBounds().toFloat().withSizeKeepingCentre(16.0f, 12.0f);
    const float x = r.getX(), cy = r.getCentreY();

    juce::Path speaker;   // magnet and cone
    speaker.startNewSubPath(x, cy - 2.0f);
    speaker.lineTo(x + 3.0f, cy - 2.0f);
    speaker.lineTo(x + 7.0f, cy - 6.0f);
    speaker.lineTo(x + 7.0f, cy + 6.0f);
    speaker.lineTo(x + 3.0f, cy + 2.0f);
    speaker.lineTo(x, cy + 2.0f);
    speaker.closeSubPath();
    g.fillPath(speaker);

    const auto wave = [&](float radius)
    {
        juce::Path arc;
        arc.addCentredArc(x + 7.0f, cy, radius, radius, 0.0f,
                          juce::MathConstants<float>::pi * 0.25f, juce::MathConstants<float>::pi * 0.75f, true);
        g.strokePath(arc, juce::PathStrokeType(1.4f, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
    };
    if (m == MonitorMode::On)
    {
        wave(4.0f);
        wave(7.5f);
    }
    else if (m == MonitorMode::Auto)
    {
        g.setFont(Theme::font(9.0f, true));
        g.drawText("A", juce::Rectangle<float>(x + 8.0f, cy - 6.0f, 9.0f, 12.0f), juce::Justification::centred, false);
    }
    else
    {
        g.drawLine(x + 10.0f, cy - 3.0f, x + 15.0f, cy + 3.0f, 1.3f);   // a cross: silent
        g.drawLine(x + 10.0f, cy + 3.0f, x + 15.0f, cy - 3.0f, 1.3f);
    }
}

void TrackHeader::setInputs(const std::vector<AudioEngine::Input>& deviceInputs)
{
    inputs = deviceInputs;
    // In case the old channel no longer exists, use the first input.
    const int channel = params.inputChannel.load();
    if (!inputs.empty() && std::none_of(inputs.begin(), inputs.end(), [channel](auto& in) { return in.channel == channel; }))
    {
        params.inputChannel = inputs.front().channel;
        if (params.inputType.load() == (int) InputType::Mix)
            params.inputType = (int) InputType::Mono;
    }
    styleSource();
}

void TrackHeader::refresh()
{
    const juce::Colour ink(params.colour);
    if (meter.signalColour != ink)
        meter.signalColour = ink;
    if (!name.isBeingEdited() && name.getText() != params.name)
        name.setText(params.name, juce::dontSendNotification);

    arm.setToggleState(engine.isExternalTrack(index)
        ? engine.getExternalPart(index, engine.getExternalChannel(index)).armed
        : params.armed.load(), juce::dontSendNotification);
    arm.setEnabled(engine.getState() != AudioEngine::State::Recording);
    styleMonitorButton();
    styleAutomationButton();
    updateKind();
    styleSource();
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

    auto r = all.withHeight(rowHeight).withTrimmedLeft(10).withTrimmedRight(8).withTrimmedTop(6).withTrimmedBottom(5);

    // The type's tile beside the first two rows (a short track gets a smaller one).
    const int tile = juce::jlimit(0, 44, r.getHeight() - 10);
    kindIcon.setBounds(r.getX(), r.getY() + juce::jmax(0, (47 - tile) / 2), tile, tile);
    kindIcon.setVisible(tile >= 20);
    r.removeFromLeft(kindIcon.isVisible() ? tile + 8 : 0);

    // Name, then the track's switches: record, monitor, automation.
    auto row1 = r.removeFromTop(22);
    automation.setBounds(row1.removeFromRight(20).reduced(0, 2));
    row1.removeFromRight(4);
    monitor.setBounds(row1.removeFromRight(22));
    arm.setBounds(row1.removeFromRight(22));
    row1.removeFromRight(4);
    name.setBounds(row1.withTrimmedLeft(-4));

    // A short track keeps the rows that fit.
    const auto nextRow = [&r](int height) { r.removeFromTop(5); return r.getHeight() >= height ? r.removeFromTop(height) : juce::Rectangle<int>(); };
    // Row 2: the track's type and input, then its pedalboard or instrument.
    auto row2 = nextRow(20);
    if (boardButton.isVisible())
    {
        boardButton.setBounds(row2.removeFromRight(80));
        row2.removeFromRight(4);
    }
    else if (instrument.isVisible())
    {
        instrument.setBounds(row2.removeFromRight(row2.getWidth() / 2));
        row2.removeFromRight(4);
    }
    source.setBounds(row2);

    if (midiMixer.isVisible())
    {
        auto buttons = nextRow(18);
        midiMixer.setBounds(buttons.removeFromLeft((buttons.getWidth() - 4) / 2));
        buttons.removeFromLeft(4);
        midiArranger.setBounds(buttons);
    }

    // A thin level meter along the bottom of the row.
    meter.setBounds(r.getHeight() >= 6 ? r.removeFromBottom(4) : juce::Rectangle<int>());
}
