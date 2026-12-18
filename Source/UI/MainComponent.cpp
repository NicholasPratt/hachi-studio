#include "MainComponent.h"
#include "BounceDialog.h"
#include "ExportReview.h"
#include "SongDialog.h"
#include "../Audio/AutomationLanes.h"
#include "Busy.h"
#include "Appliance.h"
#include "AudioSettingsDialog.h"
#include "MidiSettingsDialog.h"
#include "ShortcutHelp.h"
#include "../Audio/DrumSampler.h"
#include "../Project/LegacyNames.h"
#include "../Audio/Mp3Encoder.h"

using namespace Shortcuts;

namespace
{
    juce::TextEditor* textEditorAt(juce::Component* component)
    {
        for (; component != nullptr; component = component->getParentComponent())
            if (auto* editor = dynamic_cast<juce::TextEditor*>(component))
                return editor;
        return nullptr;
    }

    juce::TextEditor* focusedTextEditor()
    {
        return textEditorAt(juce::Component::getCurrentlyFocusedComponent());
    }

    juce::File projectsRoot()
    {
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Hachi Studio Projects");
    }

    constexpr int kSongItemID = 100000;   // not a command

    /** A song's name in a menu, with the folder it's in if another there is called the same. */
    juce::String menuName(const juce::StringArray& names, int index, const juce::File& folder)
    {
        for (int i = 0; i < names.size(); ++i)
            if (i != index && names[i].equalsIgnoreCase(names[index]))
                return names[index] + " (in " + folder.getParentDirectory().getFileName() + ")";
        return names[index];
    }

    /** Buttons and sliders shouldn't take keyboard focus, so Space etc. always reach the shortcuts. */
    void disableFocus(juce::Component& c)
    {
        for (auto* child : c.getChildren())
        {
            if (dynamic_cast<juce::TextEditor*>(child) == nullptr)
            {
                child->setWantsKeyboardFocus(false);
                child->setMouseClickGrabsKeyboardFocus(false);
            }
            disableFocus(*child);
        }
    }
}

void PanelDivider::paint(juce::Graphics& g)
{
    if (isMouseOverOrDragging())
    {
        g.setColour(Theme::accent);
        g.fillRect(getLocalBounds().withSizeKeepingCentre(getWidth(), 2));
    }
}

void PanelDivider::mouseDrag(const juce::MouseEvent& e)
{
    // Screen positions: the divider moves as it's dragged.
    onDrag(heightAtStart - (e.getScreenPosition().y - e.getMouseDownScreenPosition().y));
}

void PanelDivider::mouseUp(const juce::MouseEvent& e)
{
    if (e.mouseWasDraggedSinceMouseDown())
        onDragEnd();
    repaint();
}

MainComponent::MainComponent()
{
    Busy::setHost(this);
    PluginWindowBehaviour::setEngine(&engine, &project);
    project.runInBackground = [](const juce::String& message, const std::function<void()>& work) { Busy::run(message, work); };
    arrange = std::make_unique<ArrangeView>(engine, project);
    transport = std::make_unique<TransportBar>(engine, project, arrange->getView());
    mixer = std::make_unique<MixerPanel>(engine, project);
    miniMixer = std::make_unique<MiniMixer>(engine, project);

    addAndMakeVisible(*transport);
    addAndMakeVisible(*arrange);
    arrange->addMouseListener(this, true);
    addChildComponent(*mixer);
    addChildComponent(*miniMixer);
    mixer->addMouseListener(this, true);
    pianoRoll = std::make_unique<PianoRoll>(engine, project);
    pianoRoll->setArrangeView(&arrange->getView());
    pianoRoll->addMouseListener(this, true);
    pianoRoll->onClose = [this] { closeNoteEditor(); };
    pianoRoll->onExternalPageChanged = [this] { resized(); };
    pianoRoll->canShowDrums = [this](juce::int64 id) { return DrumClipEditor::samplerFor(engine, project, id) != nullptr; };
    pianoRoll->onShowDrums = [this](juce::int64 id) { openDrumEditor(id); };
    addChildComponent(*pianoRoll);
    drumEditor = std::make_unique<DrumClipEditor>(engine, project);
    drumEditor->addMouseListener(this, true);
    drumEditor->onClose = [this] { closeNoteEditor(); };
    drumEditor->onShowPianoRoll = [this](juce::int64 id) { openPianoRoll(id); };
    addChildComponent(*drumEditor);

    auto& props = engine.getTracktion().getPropertyStorage().getPropertiesFile();
    library = std::make_unique<SongLibrary>(projectsRoot(), props);
    mixerHeight = props.getIntValue("mixerHeight", mixerHeight);
    pianoRollHeight = props.getIntValue("pianoRollHeight", pianoRollHeight);
    divider.panelHeight = [this] { return limitPanelHeight(wantedPanelHeight()); };
    divider.onDrag = [this](int height) { setPanelHeight(height); };
    divider.onDragEnd = [this] { savePanelHeights(); };
    divider.onReset = [this] { setPanelHeight(MixerPanel::kHeight); savePanelHeights(); };
    addChildComponent(divider);
    arrange->getLanes().onEditMidiClip = [this](juce::int64 id) { openClipEditor(id); };
    arrange->getLanes().onDetectChords = [this]
    {
        juce::String error;
        if (project.detectChords(arrange->getLanes().getSelection(), error) > 0)
            arrange->showSongwriting(true);   // to show what it found
        else if (error.isNotEmpty())
            showError("Detect Chords", error);
    };
    arrange->getLanes().onCut = [this] { perform(cmdCut, Context::Arrangement); };
    arrange->getLanes().onCopy = [this] { perform(cmdCopy, Context::Arrangement); };
    arrange->getLanes().onDuplicate = [this] { askToDuplicate(); };
    arrange->getLanes().onDuplicateOnce = [this] { perform(cmdDuplicate, Context::Arrangement); };
    arrange->onOpenExternal = [this](int track, TrackHeader::ExternalPage page)
    {
        showNoteEditor(true, false);
        pianoRoll->setExternalTrack(track, page == TrackHeader::ExternalPage::Mixer      ? 2
                                         : page == TrackHeader::ExternalPage::Arranger ? 3 : 0);
        pianoRoll->grabKeyboardFocus();
    };
    arrange->onShowMidiSettings = [this] { perform(cmdMidiSettings); };
    arrange->getLanes().onPaste = [this](int track, juce::int64 position) { pasteClips(clipboard, track, position, false); };
    arrange->getLanes().canPaste = [this] { return !clipboard.empty(); };

    transport->onPlay = [this] { if (engine.getState() == AudioEngine::State::Stopped) engine.play(); };
    transport->onStop = [this] { engine.stop(); };
    transport->onSongDetails = [this] { showSongDetails(); };
    transport->onRecall = [this] { perform(cmdRecall); };
    transport->onRecord = [this] { toggleRecord(); };
    engine.onMackieRecord = transport->onRecord;
    transport->onToStart = [this] { perform(cmdToStart); };
    transport->onRangeMode = [this] { perform(cmdPunch); };
    transport->onZoomIn = [this] { arrange->zoom(0.6); };
    transport->onZoomOut = [this] { arrange->zoom(1.0 / 0.6); };
    transport->onToggleMixer = [this] { toggleMixer(); };
    transport->onOpenDrumPatterns = [this] { openDrumPatterns(); };
    transport->onBounce = [this] { perform(cmdBounce); };
    transport->onGridChanged = [this] { arrange->viewChanged(); };

    project.onChanged = [this] { projectChanged(); };
    engine.addChangeListener(this);

#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(this);
#else
    menuBar = std::make_unique<juce::MenuBarComponent>(this);
    addAndMakeVisible(*menuBar);
#endif

    disableFocus(*this);
    setWantsKeyboardFocus(true);
    pianoRoll->setWantsKeyboardFocus(true);
    drumEditor->setWantsKeyboardFocus(true);
    arrange->getRuler().setWantsKeyboardFocus(true);
    mixer->setWantsKeyboardFocus(true);
    juce::Desktop::getInstance().addFocusChangeListener(this);

    arrange->setInputs(engine.getInputs());
    setSize(1320, 820);
    startTimerHz(30);

    const auto args = juce::JUCEApplicationBase::getCommandLineParameterArray();
    if (!args.contains("--snapshot") && !args.contains("--diagnose"))
        juce::MessageManager::callAsync([safe = juce::Component::SafePointer<MainComponent>(this)]
        {
            if (safe != nullptr)
                safe->offerRecovery();
        });
}

MainComponent::~MainComponent()
{
    engine.onMackieRecord = {};
    stopTimer();
    juce::Desktop::getInstance().removeFocusChangeListener(this);
    if (shortcutHost != nullptr)
        shortcutHost->removeKeyListener(this);
    arrange->removeMouseListener(this);
    mixer->removeMouseListener(this);
    pianoRoll->removeMouseListener(this);
    drumEditor->removeMouseListener(this);
#if JUCE_MAC
    juce::MenuBarModel::setMacMainMenu(nullptr);
#endif
    engine.removeChangeListener(this);
    if (engine.getState() != AudioEngine::State::Stopped)
        engine.stop();
}

void MainComponent::parentHierarchyChanged()
{
    auto* top = getTopLevelComponent();
    if (shortcutHost.getComponent() == top)
        return;
    if (shortcutHost != nullptr)
        shortcutHost->removeKeyListener(this);
    shortcutHost = top;
    shortcutHost->addKeyListener(this);
}

void MainComponent::paint(juce::Graphics& g)
{
    g.fillAll(Theme::bg);
}

void MainComponent::mouseDown(const juce::MouseEvent& e)
{
    // JUCE calls descendant listeners after the clicked control. It may
    // already have opened another window or focused a popup.
    auto* focused = juce::Component::getCurrentlyFocusedComponent();
    if (focused != nullptr && focused->getTopLevelComponent() != getTopLevelComponent())
        return;

    auto* clicked = e.eventComponent;
    if (textEditorAt(clicked) != nullptr)
        return;
    if (pianoRollVisible && (clicked == pianoRoll.get() || pianoRoll->isParentOf(clicked)))
        pianoRoll->grabKeyboardFocus();
    else if (drumEditorVisible && (clicked == drumEditor.get() || drumEditor->isParentOf(clicked)))
        drumEditor->grabKeyboardFocus();
    else if (mixerVisible && (clicked == mixer.get() || mixer->isParentOf(clicked)))
        mixer->grabKeyboardFocus();
    else if (clicked != &arrange->getRuler() || !arrange->getRuler().isSongwritingArea(e.position))
        grabKeyboardFocus();
}

void MainComponent::resized()
{
    auto r = getLocalBounds();
    if (menuBar != nullptr)
        menuBar->setBounds(r.removeFromTop(24));
    transport->setBounds(r.removeFromTop(52));
    const bool panelVisible = noteEditorVisible() || mixerVisible;
    if (panelVisible)
    {
        auto& panel = pianoRollVisible ? (juce::Component&) *pianoRoll
                    : drumEditorVisible ? (juce::Component&) *drumEditor : (juce::Component&) *mixer;
        panel.setBounds(r.removeFromBottom(limitPanelHeight(wantedPanelHeight())));
        divider.setBounds(r.withTop(r.getBottom()).withHeight(PanelDivider::kThickness)
                              .translated(0, -PanelDivider::kThickness / 2));
        divider.toFront(false);
    }
    divider.setVisible(panelVisible);
    miniMixer->setVisible(!panelVisible);
    if (!panelVisible)
        miniMixer->setBounds(r.removeFromBottom(MiniMixer::kHeight));
    arrange->setBounds(r);
}

int MainComponent::limitPanelHeight(int height) const
{
    constexpr int kMinArrange = 180;
    const int minimum = pianoRollVisible ? PianoRoll::kMinHeight
                    : drumEditorVisible ? DrumClipEditor::kMinHeight : MixerPanel::kMinHeight;
    int most = getHeight() - transport->getBottom() - kMinArrange;
    if (pianoRollVisible)
        most = juce::jmin(most, PianoRoll::kMaxHeight);
    const int least = pianoRollVisible && pianoRoll->isExternalArrangerVisible()
        ? juce::jlimit(minimum, juce::jmax(minimum, most), 285) : minimum;
    return juce::jlimit(least, juce::jmax(least, most), height);
}

void MainComponent::setPanelHeight(int height)
{
    wantedPanelHeight() = limitPanelHeight(height);
    resized();
}

void MainComponent::savePanelHeights()
{
    auto& props = engine.getTracktion().getPropertyStorage().getPropertiesFile();
    props.setValue("mixerHeight", mixerHeight);
    props.setValue("pianoRollHeight", pianoRollHeight);
    props.saveIfNeeded();
}

//==============================================================================
void MainComponent::timerCallback()
{
    const bool canChangeBuffer = !Busy::isBusy() && engine.getState() == AudioEngine::State::Stopped
        && engine.getLoopRecord() == AudioEngine::LoopRecord::Off && !project.getEdit().isRendering();
    if (canChangeBuffer)
        monitorBuffer.update(engine);
    if (monitorBuffer.offerFallback(engine, canChangeBuffer && !isCurrentlyBlockedByAnotherModalComponent()))
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
            .withIconType(juce::MessageBoxIconType::WarningIcon)
            .withTitle("Audio dropout while monitoring")
            .withMessage("The driver reported an interruption at 32 samples. Use 64 samples for live monitoring to give effects more processing time?")
            .withButton("Use 64 samples", 1).withButton("Keep 32", 0).withAssociatedComponent(this),
            [safe = juce::Component::SafePointer<MainComponent>(this)](int result)
            {
                if (safe && result == 1)
                    safe->engine.getTracktion().getPropertyStorage().getPropertiesFile().setValue(MonitorBuffer::setting, 64);
            });
    }

    for (int t = 0; t < kNumTracks; ++t)
    {
        auto& p = engine.getTrack(t);
        const float l = p.peakL.exchange(0.0f), r = p.peakR.exchange(0.0f);
        arrange->setMeter(t, l, r);
        if (mixerVisible)
            mixer->setMeter(t, l, r);
        else if (miniMixer->isVisible())
            miniMixer->setMeter(t, l, r);
    }
    if (miniMixer->isVisible())
        miniMixer->refresh();

    auto& m = engine.getMaster();
    const float ml = m.peakL.exchange(0.0f), mr = m.peakR.exchange(0.0f);
    transport->setMasterPeaks(ml, mr);
    for (int bus = 0; bus < AudioEngine::kStereoBusCount; ++bus)
    {
        auto& output = engine.getBus(bus);
        const auto left = output.peakL.exchange(0.0f);
        const auto right = output.peakR.exchange(0.0f);
        if (mixerVisible)
            mixer->setBusMeter(bus, left, right);
    }
    if (mixerVisible)
    {
        mixer->setMasterMeter(ml, mr);
        mixer->tickLoudness();
        mixer->refresh();
    }
    mixer->tickSpectra();   // also switches the analysers off while the mixer is hidden

    // Freeze at most one idle part per interval. A render takes over the
    // transport, so never start one during playback, a drag or a dialog.
    if (!autoFreeze || engine.getState() != AudioEngine::State::Stopped || project.getEdit().isRendering()
        || juce::Component::getCurrentlyModalComponent() != nullptr || juce::ModifierKeys::currentModifiers.isAnyMouseButtonDown())
        stoppedTicks = 0;
    else if (++stoppedTicks >= 15 * 30)
    {
        stoppedTicks = 0;
        for (int t = 0; t < kNumTracks; ++t)
            if (t != arrange->getSelectedTrack() && project.canFreezeInstrument(t))
            {
                const auto result = project.freezeInstrument(t, true);
                if (result.failed())
                {
                    autoFreeze = false;
                    showError("Automatic freezing paused", result.getErrorMessage());
                }
                break;
            }
    }
    autosaveIfDue();
    transport->tick(project.canRecall(arrange->getSelectedTrack()));
    transport->setDrumPatternsAvailable(selectedDrumSampler() != nullptr);
    transport->setBounceAvailable(engine.getState() == AudioEngine::State::Stopped && !project.getArrangement().isEmpty());
    arrange->tick();
    if (pianoRollVisible && engine.getState() != AudioEngine::State::Stopped)
        pianoRoll->repaint();   // playhead
    if (drumEditorVisible && engine.getState() != AudioEngine::State::Stopped)
        drumEditor->repaint();

    if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
    {
        const auto artist = project.getArtist();
        const auto song = artist.isEmpty() ? project.getName()
            : SongLibrary::nameWithArtist({ project.getFolder(), project.getName(), artist });
        const auto title = song + (project.isDirty() ? " (edited)" : "") + " - Hachi Studio";
        if (window->getName() != title)
            window->setName(title);
    }
}

void MainComponent::changeListenerCallback(juce::ChangeBroadcaster*)
{
    // Audio device changed (or started)
    arrange->setInputs(engine.getInputs());
    project.handleSampleRateChange();
    arrange->viewChanged();
}

void MainComponent::projectChanged()
{
    stoppedTicks = 0;
    arrange->projectChanged();
    transport->refresh();
    mixer->refresh();
    miniMixer->refresh();
    if (pianoRollVisible)
        pianoRoll->refresh();
    else if (drumEditorVisible)
        drumEditor->refresh();
    menuItemsChanged();
}

void MainComponent::showError(const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message);
}

//==============================================================================
void MainComponent::togglePlay()
{
    if (engine.getState() == AudioEngine::State::Stopped)
        engine.play();
    else
        engine.stop();
}

void MainComponent::toggleRecord()
{
    // The looper handles its own second press (finish at the end of the pass).
    if (engine.getState() == AudioEngine::State::Recording && engine.getLoopRecord() == AudioEngine::LoopRecord::Off)
    {
        engine.stop();
        return;
    }

    if (engine.getLoopRecord() == AudioEngine::LoopRecord::Off)
    {
        const auto audio = engine.audioTracksArmedWithMidi();
        if (!audio.isEmpty())
        {
            auto* warning = new juce::AlertWindow("Audio and MIDI are both armed",
                "Recording both can replace existing audio on these tracks:\n"
                + audio.joinIntoString(", ") + "\n\nFor MIDI only, cancel and disarm the audio tracks.",
                juce::MessageBoxIconType::WarningIcon, this);
            warning->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey),
                               juce::KeyPress(juce::KeyPress::returnKey));
            warning->addButton("Record Both", 1);
            juce::Component::SafePointer<MainComponent> safe(this);
            warning->enterModalState(true, juce::ModalCallbackFunction::create([safe, audio](int result)
            {
                if (result == 1 && safe != nullptr && safe->engine.getState() != AudioEngine::State::Recording
                    && safe->engine.getLoopRecord() == AudioEngine::LoopRecord::Off
                    && safe->engine.audioTracksArmedWithMidi() == audio)
                    safe->recordArmedTracks();
            }), true);
            return;
        }
    }
    recordArmedTracks();
}

void MainComponent::recordArmedTracks()
{
    juce::String error;
    if (!project.prepareFolder(error) || !engine.record(project.getAudioFolder(), error))
        showError("Can't record", error);
}

void MainComponent::splitSelection()
{
    const auto playhead = engine.getPosition();
    auto ids = arrange->getLanes().getSelection();

    // Nothing selected: split whatever is under the playhead on the selected track.
    if (ids.empty())
        for (auto& c : project.getArrangement().tracks[(size_t) arrange->getSelectedTrack()])
            if (playhead > c.start && playhead < c.end())
                ids.insert(c.id);

    project.perform([ids, playhead](Arrangement& a)
    {
        bool any = false;
        for (auto id : ids)
            any = a.splitClip(id, playhead) || any;
        return any;
    });
}

void MainComponent::deleteSelection()
{
    auto ids = arrange->getLanes().getSelection();
    project.perform([ids](Arrangement& a)
    {
        bool any = false;
        for (auto id : ids)
            any = a.removeClip(id) || any;
        return any;
    });
    arrange->getLanes().clearSelection();
}

void MainComponent::copySelection()
{
    auto copied = project.getArrangement().copyClips(arrange->getLanes().getSelection());
    if (!copied.empty())
        clipboard = std::move(copied);
}

void MainComponent::paste()
{
    // The topmost copied clip goes on the selected track, the earliest at the playhead.
    pasteClips(clipboard, arrange->getSelectedTrack(), engine.getPosition(), true);
}

namespace
{
    /** The Duplicate dialog: type a count (cursor up and down step it), or click a preset. */
    struct DuplicateWindow final : juce::AlertWindow, private juce::KeyListener
    {
        static constexpr int maxCopies = 100;

        DuplicateWindow(int count, juce::Component* parent)
            : juce::AlertWindow("Duplicate", "How many copies? They go end to end after the selection.\n"
                                "Cursor up and down change the number.",
                                juce::MessageBoxIconType::NoIcon, parent)
        {
            // The presets sit in a row above the count box; AlertWindow's own buttons all go along the bottom.
            for (int preset : { 3, 7 })
            {
                auto* button = presets.add(new juce::TextButton(juce::String(preset) + "x"));
                button->setSize(60, 24);
                button->setWantsKeyboardFocus(false);
                button->onClick = [this, preset] { exitModalState(presetResult(preset)); };
                presetRow.addAndMakeVisible(button);
            }
            presetRow.setSize(60 * presets.size() + 8 * (presets.size() - 1), 24);
            for (int i = 0; i < presets.size(); ++i)
                presets[i]->setTopLeftPosition(i * 68, 0);
            addCustomComponent(&presetRow);

            addTextEditor("count", juce::String(count), "Copies:");
            if (auto* editor = getTextEditor("count"))
            {
                editor->setInputRestrictions(3, "0123456789");
                editor->selectAll();
                editor->addKeyListener(this);
            }
            addButton("Duplicate", 1, juce::KeyPress(juce::KeyPress::returnKey));
            addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
        }

        ~DuplicateWindow() override
        {
            removeCustomComponent(0);   // presetRow is a member, so it goes before AlertWindow's destructor runs
            if (auto* editor = getTextEditor("count"))
                editor->removeKeyListener(this);
        }

        static int presetResult(int copies) { return 100 + copies; }

        /** The number of copies a modal result asks for, or 0 for none. */
        int copiesFor(int result) const
        {
            if (result > 100)
                return result - 100;
            if (result == 1)
                return juce::jlimit(0, maxCopies, getTextEditorContents("count").getIntValue());
            return 0;
        }

    private:
        juce::Component presetRow;
        juce::OwnedArray<juce::TextButton> presets;

        using juce::AlertWindow::keyPressed;

        bool keyPressed(const juce::KeyPress& key, juce::Component* origin) override
        {
            const int step = key.getKeyCode() == juce::KeyPress::upKey ? 1
                           : key.getKeyCode() == juce::KeyPress::downKey ? -1 : 0;
            auto* editor = dynamic_cast<juce::TextEditor*>(origin);
            if (step == 0 || editor == nullptr)
                return false;
            const int count = juce::jlimit(1, maxCopies, editor->getText().getIntValue() + step);
            editor->setText(juce::String(count), false);
            editor->selectAll();
            return true;
        }
    };
}

void MainComponent::askToDuplicate()
{
    if (arrange->getLanes().getSelection().empty())
        return;

    auto* window = new DuplicateWindow(lastDuplicateCount, this);
    juce::Component::SafePointer<MainComponent> safe(this);
    window->enterModalState(true, juce::ModalCallbackFunction::create([safe, window](int result)
    {
        const int count = window->copiesFor(result);
        if (safe == nullptr || count < 1)
            return;
        safe->lastDuplicateCount = count;
        safe->duplicateSelection(count);
    }), true);

    // AlertWindow hands focus to its buttons; put it in the count box so the cursor keys work at once.
    juce::Component::SafePointer<juce::TextEditor> editor(window->getTextEditor("count"));
    juce::MessageManager::callAsync([editor]
    {
        if (editor != nullptr && editor->isShowing())
        {
            editor->grabKeyboardFocus();
            editor->selectAll();
        }
    });
}

void MainComponent::duplicateSelection(int times)
{
    // A copy straight after the selection, on the same tracks. Repeating it repeats the copy.
    const auto& arr = project.getArrangement();
    const auto& ids = arrange->getLanes().getSelection();
    auto copied = arr.copyClips(ids);
    if (copied.empty())
        return;

    juce::int64 end = 0;
    int top = kNumTracks;
    for (int t = 0; t < kNumTracks; ++t)
        for (auto& c : arr.tracks[(size_t) t])
            if (ids.count(c.id) != 0)
            {
                end = std::max(end, c.end());
                top = std::min(top, t);
            }
    pasteClips(copied, top, end, false, times);
}

void MainComponent::pasteClips(const std::vector<ClipboardClip>& clips, int track, juce::int64 position, bool movePlayhead, int times)
{
    if (clips.empty() || times < 1)
        return;
    const auto length = Arrangement::lengthOf(clips);

    std::array<bool, kNumTracks> midiTracks {};
    for (int t = 0; t < kNumTracks; ++t)
        midiTracks[(size_t) t] = engine.getTrack(t).midi.load();

    // Where each pasted clip will be, to select them afterwards: their ids change once
    // they are in the Edit.
    std::vector<std::pair<int, juce::int64>> placed;
    if (!project.perform([&](Arrangement& a)
        {
            std::vector<juce::int64> ids;
            for (int copy = 0; copy < times; ++copy)
            {
                const auto pasted = a.pasteClips(clips, track, position + copy * length, midiTracks);
                ids.insert(ids.end(), pasted.begin(), pasted.end());
            }
            for (auto id : ids)
            {
                int t = -1;
                if (auto* c = a.findClip(id, &t))
                    placed.emplace_back(t, c->start);
            }
            return !ids.empty();
        }))
        return;

    std::set<juce::int64> selection;
    for (auto [t, start] : placed)
        for (auto& c : project.getArrangement().tracks[(size_t) t])
            if (c.start == start)
                selection.insert(c.id);
    arrange->getLanes().setSelection(std::move(selection));

    // Move the playhead past the paste, so pasting again carries on from there.
    if (movePlayhead && engine.getState() == AudioEngine::State::Stopped)
        engine.setPosition(std::max<juce::int64>(0, position) + times * length);
    arrange->viewChanged();
}

void MainComponent::setPunchPoint(bool in)
{
    auto pos = engine.getPosition();
    if (arrange->getView().snapOn)
        pos = Grid::make(engine, arrange->getView()).snap(pos);

    if (in)
    {
        engine.punchIn = pos;
        if (engine.punchOut.load() <= pos)
            engine.punchOut = pos + engine.getSamplesPerBar() * 2;
    }
    else
    {
        engine.punchOut = pos;
        if (engine.punchIn.load() >= pos)
            engine.punchIn = std::max<juce::int64>(0, pos - engine.getSamplesPerBar() * 2);
    }
    if (engine.getRangeMode() == AudioEngine::RangeMode::Off && engine.getState() != AudioEngine::State::Recording)
        engine.setRangeMode(AudioEngine::RangeMode::Punch);
    project.markDirty();
    arrange->viewChanged();
}

void MainComponent::setRangeMode(AudioEngine::RangeMode mode)
{
    // Tracktion can't switch between punch and loop in the middle of a recording.
    if (engine.getState() == AudioEngine::State::Recording || engine.getLoopRecord() != AudioEngine::LoopRecord::Off)
        return;
    if (!engine.hasRange())
        setPunchPoint(true);   // a two-bar range at the playhead
    engine.setRangeMode(mode);
    project.markDirty();
    transport->showRangeMode();
    arrange->viewChanged();
}

void MainComponent::openClipEditor(juce::int64 clipId)
{
    if (DrumClipEditor::samplerFor(engine, project, clipId) != nullptr)
        openDrumEditor(clipId);
    else
        openPianoRoll(clipId);
}

void MainComponent::openPianoRoll(juce::int64 clipId)
{
    showNoteEditor(true, false);
    pianoRoll->setClip(clipId);
    pianoRoll->grabKeyboardFocus();
}

void MainComponent::openDrumEditor(juce::int64 clipId)
{
    showNoteEditor(false, true);
    drumEditor->setClip(clipId);
    drumEditor->grabKeyboardFocus();
}

void MainComponent::showNoteEditor(bool roll, bool drums)
{
    pianoRollVisible = roll;
    drumEditorVisible = drums;
    pianoRoll->setVisible(roll);
    drumEditor->setVisible(drums);
    mixer->setVisible(mixerVisible && !roll && !drums);
    resized();
}

void MainComponent::closeNoteEditor()
{
    showNoteEditor(false, false);
    grabKeyboardFocus();
}

void MainComponent::toggleMixer()
{
    if (noteEditorVisible())
        closeNoteEditor();
    mixerVisible = !mixerVisible;
    mixer->setVisible(mixerVisible);
    transport->setMixerVisible(mixerVisible);
    resized();
}

DrumSampler* MainComponent::selectedDrumSampler() const
{
    // The selected track's, or else the first track's that has one (a new song's Drums track).
    if (auto* sampler = dynamic_cast<DrumSampler*>(engine.getInstrument(arrange->getSelectedTrack())))
        return sampler;
    for (int t = 0; t < kNumTracks; ++t)
        if (auto* sampler = dynamic_cast<DrumSampler*>(engine.getInstrument(t)))
            return sampler;
    return nullptr;
}

void MainComponent::openDrumPatterns()
{
    if (auto* sampler = selectedDrumSampler())
        PluginWindowBehaviour::showDrumPatterns(*sampler);
}

//==============================================================================
Shortcuts::Context MainComponent::shortcutContext() const
{
    if (focusedTextEditor() != nullptr)
        return Context::Text;
    if (pianoRollVisible && pianoRoll->hasKeyboardFocus(true))
        return pianoRoll->getExternalArranger() != nullptr ? Context::ExternalArranger : Context::PianoRoll;
    if (drumEditorVisible && drumEditor->hasKeyboardFocus(true))
        return Context::DrumEditor;
    if (arrange->getRuler().hasSongwritingCursor() && arrange->getRuler().hasKeyboardFocus(true))
        return Context::Songwriting;
    if (mixerVisible && mixer->hasKeyboardFocus(true))
        return Context::Mixer;
    return Context::Arrangement;
}

void MainComponent::perform(int command)
{
    perform(command, shortcutContext());
}

void MainComponent::perform(int command, Context context)
{
    if (Busy::isBusy())
        return;

    if (context == Context::Text)
        if (auto* editor = focusedTextEditor())
        {
            switch (command)
            {
                case cmdUndo: editor->undo(); return;
                case cmdRedo: editor->redo(); return;
                case cmdCut: editor->cutToClipboard(); return;
                case cmdCopy: editor->copyToClipboard(); return;
                case cmdPaste: editor->pasteFromClipboard(); return;
                case cmdDelete: editor->deleteForwards(false); return;
                case cmdSelectAll: editor->selectAll(); return;
                default: break;
            }
        }

    if (isCurrentlyBlockedByAnotherModalComponent())
        return;

    if (context == Context::ExternalArranger)
        switch (command)
        {
            case cmdCut: case cmdCopy: case cmdPaste: case cmdDelete: case cmdSelectAll: case cmdDuplicate:
            case cmdSplit: case cmdJoin: case cmdPrevious: case cmdNext: case cmdPreviousBar: case cmdNextBar:
            case cmdCloseEditor:
                pianoRoll->performShortcut(static_cast<Command>(command));
                menuItemsChanged();
                return;
            default: break;
        }

    switch (command)
    {
        case cmdCut: case cmdCopy: case cmdPaste: case cmdDelete: case cmdSelectAll:
        case cmdDuplicate: case cmdSplit: case cmdPrevious: case cmdNext: case cmdPreviousBar: case cmdNextBar:
        case cmdQuantize: case cmdPitchUp: case cmdPitchDown: case cmdOctaveUp: case cmdOctaveDown:
        case cmdCloseEditor: case cmdEditSongNote:
            if (context == Context::PianoRoll)
                pianoRoll->performShortcut(static_cast<Command>(command));
            else if (context == Context::DrumEditor)
                drumEditor->performShortcut(static_cast<Command>(command));
            else if (context == Context::Songwriting)
            {
                if (command == cmdCloseEditor)
                    grabKeyboardFocus();
                else
                    arrange->getRuler().performSongShortcut(static_cast<Command>(command));
            }
            else if (context == Context::Arrangement)
                break;
            menuItemsChanged();
            return;
        default: break;
    }

    const auto state = engine.getState();
    const bool stopped = state == AudioEngine::State::Stopped;
    if (state == AudioEngine::State::Recording &&
        (command == cmdCut || command == cmdPaste || command == cmdDelete || command == cmdDuplicate || command == cmdSplit || command == cmdJoin
         || command == cmdPrevious || command == cmdNext || command == cmdPreviousBar || command == cmdNextBar))
        return;

    switch (command)
    {
        case cmdNew:      if (stopped) confirmDiscard([this] { project.newProject(); arrange->zoomToFit(); }); break;
        case cmdOpen:     if (stopped) confirmDiscard([this] { openProject(); }); break;
        case cmdSave:     if (stopped) saveProject(project.isUntitled()); break;
        case cmdSaveAs:   if (stopped) saveProject(true); break;
        case cmdSetArtist: setArtist(); break;
        case cmdImport:   if (stopped) importAudio(); break;
        case cmdExport:   exportMix(); break;
        case cmdExportStems: exportMix(true); break;
        case cmdQuit: juce::JUCEApplication::getInstance()->systemRequestedQuit(); break;
        case cmdBounce:   if (stopped) showBounce(); break;
        case cmdAutoFreeze: autoFreeze = !autoFreeze; stoppedTicks = 0; break;
        case cmdFreeze: case cmdFreezeAll: case cmdThawAll:
            if (stopped)
            {
                if (command == cmdThawAll || (command == cmdFreeze && project.isInstrumentFrozen(arrange->getSelectedTrack())))
                    autoFreeze = false;
                juce::StringArray errors;
                for (int t = 0; t < kNumTracks; ++t)
                {
                    if (command == cmdFreeze && t != arrange->getSelectedTrack())
                        continue;
                    const bool frozen = project.isInstrumentFrozen(t);
                    if ((command == cmdFreezeAll && !project.canFreezeInstrument(t)) || (command == cmdThawAll && !frozen))
                        continue;
                    const auto result = project.freezeInstrument(t, !frozen);
                    if (result.failed())
                        errors.add(engine.getTrack(t).name + " — " + result.getErrorMessage());
                }
                if (!errors.isEmpty())
                    showError("Freeze instruments", errors.joinIntoString("\n"));
            }
            break;
        case cmdAudioSettings: showAudioSettings(); break;
        case cmdMidiSettings: showMidiSettings(); break;
        case cmdPlugins: showPluginManager(engine); break;

        case cmdUndo:     if (stopped) project.undo(); break;
        case cmdRedo:     if (stopped) project.redo(); break;
        case cmdCut:      copySelection(); deleteSelection(); break;
        case cmdCopy:     if (!arrange->getLanes().copyAutomationRange()) copySelection(); break;
        case cmdPaste:    if (!arrange->getLanes().pasteAutomationRange()) paste(); break;
        case cmdDuplicate: duplicateSelection(); break;
        case cmdSplit:    splitSelection(); break;
        case cmdJoin:     if (context == Context::Arrangement) arrange->getLanes().joinSelection(); break;
        case cmdDelete:   deleteSelection(); break;
        case cmdSelectAll: arrange->getLanes().selectAll(); break;

        case cmdPlayStop: togglePlay(); break;
        case cmdRecall:
        {
            juce::String error;
            if (!project.recall(arrange->getSelectedTrack(), error))
                showError("Keep what I just played", error);
            break;
        }
        case cmdRecord:   toggleRecord(); break;
        case cmdToStart:
            if (engine.getState() == AudioEngine::State::Recording) break;
            if (!stopped) engine.stop();
            engine.setPosition(0);
            arrange->getView().viewStart = 0.0;
            arrange->viewChanged();
            break;
        case cmdPunch:     setRangeMode(AudioEngine::nextRangeMode(engine.getRangeMode())); break;
        case cmdPunchMode: setRangeMode(engine.getRangeMode() == AudioEngine::RangeMode::Punch ? AudioEngine::RangeMode::Off : AudioEngine::RangeMode::Punch); break;
        case cmdLoop:      setRangeMode(engine.getRangeMode() == AudioEngine::RangeMode::Loop ? AudioEngine::RangeMode::Off : AudioEngine::RangeMode::Loop); break;
        case cmdPunchIn:  setPunchPoint(true); break;
        case cmdPunchOut: setPunchPoint(false); break;
        case cmdClick:    engine.metronomeOn = !engine.metronomeOn.load(); project.markDirty(); break;
        case cmdCountIn:  engine.countInOn = !engine.countInOn.load(); project.markDirty(); transport->refresh(); break;

        case cmdZoomIn:   arrange->zoom(0.6); break;
        case cmdZoomOut:  arrange->zoom(1.0 / 0.6); break;
        case cmdZoomFit:  arrange->zoomToFit(); break;
        case cmdMixer:    toggleMixer(); break;
        case cmdDrumSequencer: openDrumPatterns(); break;
        case cmdShowShortcuts: showShortcutHelp(); break;
        case cmdShowTuner: transport->showTuner(); break;
        case cmdAllNotesOff: engine.allNotesOff(); break;
        case cmdPrevious:    movePlayhead(-1, false); break;
        case cmdNext:        movePlayhead(1, false); break;
        case cmdPreviousBar: movePlayhead(-1, true); break;
        case cmdNextBar:     movePlayhead(1, true); break;
        default: break;
    }
    menuItemsChanged();
}

bool MainComponent::keyPressed(const juce::KeyPress& key, juce::Component*)
{
    const auto context = shortcutContext();
    if (const auto* binding = Shortcuts::find(context, key))
    {
        perform(binding->command, context);
        return true;
    }
    return false;
}

void MainComponent::movePlayhead(int direction, bool byBar)
{
    const auto grid = Grid::make(engine, arrange->getView());
    const auto step = static_cast<juce::int64>(byBar ? grid.samplesPerBar() : grid.step);
    const auto pos = grid.snap(engine.getPosition()) + direction * step;
    engine.setPosition(std::max<juce::int64>(0, pos));
    arrange->viewChanged();
}

//==============================================================================
juce::StringArray MainComponent::getMenuBarNames()
{
    return { "File", "Edit", "Transport", "View", "Help" };
}

juce::PopupMenu MainComponent::getMenuForIndex(int index, const juce::String&)
{
    const auto context = shortcutContext();
    auto item = [context](int id, const juce::String& text, bool enabled = true, bool ticked = false)
    {
        juce::PopupMenu::Item i(text);
        i.itemID = id;
        i.shortcutKeyDescription = Shortcuts::keysFor(context, id);
        i.isEnabled = enabled;
        i.isTicked = ticked;
        return i;
    };

    const auto* editor = focusedTextEditor();
    const bool editingText = editor != nullptr;
    auto* channels = context == Context::ExternalArranger ? pianoRoll->getExternalArranger() : nullptr;
    const bool editingChannels = channels != nullptr;
    const bool editingNotes = context == Context::PianoRoll;
    const bool editingSong = context == Context::Songwriting;
    const bool editingClips = context == Context::Arrangement;
    auto& ruler = arrange->getRuler();
    const bool hasSelection = editingText ? !editor->getHighlightedRegion().isEmpty()
        : editingChannels ? channels->hasSelection()
        : editingNotes ? pianoRoll->hasSelectedNotes()
        : editingSong ? ruler.hasSelectedSongNote()
        : editingClips && !arrange->getLanes().getSelection().empty();
    const bool canWriteText = editingText && !editor->isReadOnly();
    const bool canWriteProject = !editingText && engine.getState() != AudioEngine::State::Recording;
    const bool stopped = engine.getState() == AudioEngine::State::Stopped;
    juce::PopupMenu m;
    switch (index)
    {
        case 0:
            m.addItem(item(cmdNew, "New Project", stopped));
            m.addItem(item(cmdOpen, "Open Project...", stopped));
            m.addSubMenu("Open Recent", recentMenu(stopped));
            m.addSubMenu("Artists", artistsMenu(stopped));
            m.addSeparator();
            m.addItem(item(cmdSave, "Save", stopped));
            m.addItem(item(cmdSaveAs, "Save As...", stopped));
            m.addItem(item(cmdSetArtist, "Set Artist..."));
            m.addSeparator();
            m.addItem(item(cmdImport, "Import Audio...", stopped));
            m.addItem(item(cmdBounce, "Bounce Tracks...", stopped));
            {
                const int t = arrange->getSelectedTrack();
                const bool frozen = project.isInstrumentFrozen(t);
                bool canFreeze = false, canThaw = false;
                for (int i = 0; i < kNumTracks; ++i)
                {
                    canFreeze |= project.canFreezeInstrument(i);
                    canThaw |= project.isInstrumentFrozen(i);
                }
                juce::PopupMenu instruments;
                instruments.addItem(item(cmdFreeze, frozen ? "Unfreeze Selected Instrument" : "Freeze Selected Instrument",
                                         stopped && (frozen || project.canFreezeInstrument(t))));
                instruments.addItem(item(cmdFreezeAll, "Freeze All Eligible Instruments", stopped && canFreeze));
                instruments.addItem(item(cmdThawAll, "Unfreeze All Instruments", stopped && canThaw));
                instruments.addSeparator();
                instruments.addItem(item(cmdAutoFreeze, "Auto Freeze While Stopped", true, autoFreeze));
                m.addSubMenu("Instrument Freezing", instruments);
            }
            m.addItem(item(cmdExport, "Export Audio...", stopped));
            m.addItem(item(cmdExportStems, "Export Stems...", stopped));
            m.addSeparator();
            m.addItem(item(cmdAudioSettings, "Audio Settings..."));
            m.addItem(item(cmdMidiSettings, "MIDI Settings..."));
            m.addItem(item(cmdPlugins, "Plugins..."));
            if (!Shortcuts::isMac)   // the Mac's Quit is in its application menu
            {
                m.addSeparator();
                m.addItem(item(cmdQuit, Appliance::isOn() ? "Shut Down..." : "Quit"));
            }
            break;
        case 1:
        {
            m.addItem(item(cmdUndo, "Undo", canWriteText || (stopped && !editingText && project.canUndo())));
            m.addItem(item(cmdRedo, "Redo", canWriteText || (stopped && !editingText && project.canRedo())));
            m.addSeparator();
            m.addItem(item(cmdCut, editingChannels ? "Cut Clips" : editingNotes ? "Cut Notes" : editingSong ? "Cut Chord or Lyric" : "Cut",
                           hasSelection && (canWriteText || canWriteProject)));
            const bool canCopyRange = editingClips && !editingText && arrange->getLanes().canCopyAutomationRange();
            const bool canPasteRange = editingClips && !editingText && arrange->getLanes().canPasteAutomationRange();
            m.addItem(item(cmdCopy, canCopyRange ? "Copy Automation Range" : editingChannels ? "Copy Clips" : editingNotes ? "Copy Notes"
                                      : editingSong ? "Copy Chord or Lyric" : "Copy", canCopyRange || hasSelection));
            const bool canPaste = editingText ? canWriteText
                : editingChannels ? channels->canPaste()
                : editingNotes ? pianoRoll->canPasteNotesAtCursor()
                : editingSong ? ruler.canPasteSongText()
                : editingClips && (canPasteRange || !clipboard.empty());
            m.addItem(item(cmdPaste, canPasteRange ? "Paste Automation at Playhead" : editingChannels ? "Paste at Playhead" : editingNotes ? "Paste Notes" : editingSong ? "Paste at Lane Cursor"
                                      : editingClips ? "Paste at Playhead" : "Paste",
                           canPaste && (canWriteText || canWriteProject)));
            if (editingClips)
            {
                m.addItem(item(cmdDuplicate, "Duplicate Clips", hasSelection && canWriteProject));
                m.addItem(item(cmdSplit, "Split Clips at Playhead", canWriteProject));
                m.addItem(item(cmdJoin, arrange->getLanes().getSelection().size() == 1 ? "Join with Next Clip" : "Join Clips",
                               canWriteProject && !arrange->getLanes().joinTargets().empty()));
            }
            else if (editingChannels)
            {
                m.addItem(item(cmdDuplicate, "Duplicate Clips", hasSelection && canWriteProject));
                m.addItem(item(cmdSplit, "Split Clips at Playhead", canWriteProject));
                m.addItem(item(cmdJoin, channels->getSelection().size() == 1 ? "Join with Next Clip" : "Join Clips",
                               canWriteProject && !channels->joinTargets().empty()));
            }
            else if (editingNotes)
            {
                m.addItem(item(cmdDuplicate, "Duplicate Notes", canWriteProject && pianoRoll->canDuplicateNotes()));
                m.addItem(item(cmdQuantize, "Quantize Notes", hasSelection && canWriteProject));
            }
            else if (editingSong)
            {
                m.addItem(item(cmdEditSongNote, "Add or Edit Chord or Lyric…", canWriteProject));
            }
            m.addSeparator();
            m.addItem(item(cmdDelete, editingChannels ? "Delete Clips" : editingNotes ? "Delete Notes" : editingSong ? "Delete Chord or Lyric" : "Delete",
                           (canWriteProject && hasSelection) || canWriteText));
            m.addItem(item(cmdSelectAll, editingNotes ? "Select All Notes" : "Select All", editingNotes || editingClips || editingText || editingChannels));
            break;
        }
        case 2:
            m.addItem(item(cmdPlayStop, stopped ? "Play" : "Stop"));
            m.addItem(item(cmdRecord, engine.getState() == AudioEngine::State::Recording ? "Stop Recording" : "Record"));
            m.addItem(item(cmdRecall, "Keep what I just played", project.canRecall(arrange->getSelectedTrack())));
            m.addItem(item(cmdToStart, "Go to Start"));
            m.addSeparator();
            m.addItem(item(cmdPunch, "Range: Off / Loop / Punch"));
            m.addItem(item(cmdPunchMode, "Punch In/Out", true, engine.getRangeMode() == AudioEngine::RangeMode::Punch));
            m.addItem(item(cmdLoop, "Loop", true, engine.getRangeMode() == AudioEngine::RangeMode::Loop));
            m.addItem(item(cmdPunchIn, "Set Range Start at Playhead"));
            m.addItem(item(cmdPunchOut, "Set Range End at Playhead"));
            m.addSeparator();
            m.addItem(item(cmdClick, "Metronome", true, engine.metronomeOn.load()));
            m.addItem(item(cmdCountIn, "Recording Count-in", true, engine.countInOn.load()));
            m.addSeparator();
            m.addItem(item(cmdAllNotesOff, "MIDI Panic (All Notes Off)"));
            break;
        case 3:
            m.addItem(item(cmdZoomIn, "Zoom In"));
            m.addItem(item(cmdZoomOut, "Zoom Out"));
            m.addItem(item(cmdZoomFit, "Zoom to Fit"));
            m.addSeparator();
            m.addItem(item(cmdMixer, "Mixer", true, mixer->isVisible()));
            m.addItem(item(cmdDrumSequencer, "Drum Patterns", selectedDrumSampler() != nullptr));
            m.addItem(item(cmdShowTuner, "Tuner"));
            break;
        case 4:
            m.addItem(item(cmdShowShortcuts, "Keyboard Shortcuts…"));
            break;
        default: break;
    }
    return m;
}

void MainComponent::menuItemSelected(int itemId, int)
{
    perform(itemId);
}

void MainComponent::showShortcutHelp()
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new ShortcutHelp());
    options.componentToCentreAround = this;
    options.dialogTitle = "Keyboard Shortcuts";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    if (auto* window = options.launchAsync())
        window->setResizeLimits(490, 360, 1100, 1000);
}

//==============================================================================
namespace
{
    // Where the last recovery copy was written, so the next launch can find it after a crash.
    const juce::String autosaveSetting { "autosave" };
}

void MainComponent::autosaveIfDue()
{
    const auto now = juce::Time::getMillisecondCounter();
    if (!project.isDirty())
    {
        autosaveDue = now + kAutosaveMs;   // a minute after the first change
        return;
    }
    // Not while playing or recording (writing could interrupt the audio), nor during other file work.
    if ((juce::int32) (now - autosaveDue) < 0 || engine.getState() != AudioEngine::State::Stopped || Busy::isBusy())
        return;
    autosaveDue = now + kAutosaveMs;

    juce::String error;
    if (!project.autosave(error))
    {
        if (!std::exchange(autosaveFailed, true))
            showError("Autosave failed", error + "\n\nSave the song to keep your changes.");
        return;
    }
    autosaveFailed = false;
    auto& props = engine.getTracktion().getPropertyStorage().getPropertiesFile();
    const auto path = project.getAutosaveFile().getFullPathName();
    if (props.getValue(autosaveSetting) != path)
    {
        props.setValue(autosaveSetting, path);
        props.saveIfNeeded();   // now: it's for after a crash
    }
}

void MainComponent::offerRecovery()
{
    auto& props = engine.getTracktion().getPropertyStorage().getPropertiesFile();
    const auto path = props.getValue(autosaveSetting);
    const juce::File file = path.isNotEmpty() && juce::File::isAbsolutePath(path) ? juce::File(path) : juce::File();
    if (file == juce::File() || !file.existsAsFile() || file == project.getAutosaveFile())
        return;

    const auto folder = file.getParentDirectory();
    const bool untitledSong = Project::isUntitledFolder(folder);
    const auto saved = folder.getChildFile(Project::kProjectFileName);
    if (!untitledSong && saved.getLastModificationTime() > file.getLastModificationTime())
    {
        file.deleteFile();   // the song was saved after this copy was made
        return;
    }

    const auto song = untitledSong ? juce::String("an untitled song") : "\"" + folder.getFileName() + "\"";
    auto options = juce::MessageBoxOptions()
                       .withIconType(juce::MessageBoxIconType::QuestionIcon)
                       .withTitle("Recover unsaved changes?")
                       .withMessage("Hachi Studio closed before the changes to " + song + " were saved. They were autosaved at "
                                    + file.getLastModificationTime().toString(true, true, false) + ".")
                       .withButton("Recover", 1)
                       .withButton("Discard", 0)
                       .withAssociatedComponent(this);
    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<MainComponent>(this), file, untitledSong](int result)
    {
        if (safe == nullptr)
            return;
        if (result != 1)
        {
            file.deleteFile();
            return;
        }
        juce::String error;
        bool recovered = false;
        Busy::runHere("Recovering...", [&] { recovered = safe->project.recover(file, error); });
        if (!recovered)
        {
            safe->showError("Couldn't recover the song", error);
            return;
        }
        if (error.isNotEmpty())
            safe->showError("Song recovered with problems", error);
        if (!untitledSong)
            safe->library->songUsed(file.getParentDirectory());
        safe->menuItemsChanged();
        safe->arrange->zoomToFit();
    });
}

void MainComponent::confirmDiscard(std::function<void()> proceed)
{
    if (!project.isDirty())
    {
        proceed();
        return;
    }

    auto options = juce::MessageBoxOptions()
                       .withIconType(juce::MessageBoxIconType::QuestionIcon)
                       .withTitle("Save changes to \"" + project.getName() + "\"?")
                       .withMessage("Your changes will be lost if you don't save them.")
                       .withButton("Save", 1)
                       .withButton("Don't Save", 2)
                       .withButton("Cancel", 0)
                       .withAssociatedComponent(this);

    juce::AlertWindow::showAsync(options, [this, proceed](int result)
    {
        if (result == 1)
            saveProject(project.isUntitled(), [proceed](bool saved) { if (saved) proceed(); });
        else if (result == 2)
            proceed();
    });
}

void MainComponent::requestQuit(std::function<void()> quit)
{
    if (Busy::isBusy())
        return;
    if (engine.getState() != AudioEngine::State::Stopped)
        engine.stop();
    if (Appliance::isOn() && !project.isDirty())
    {
        // Quitting turns the computer off, so ask even when there's nothing to save.
        auto options = juce::MessageBoxOptions()
                           .withIconType(juce::MessageBoxIconType::QuestionIcon)
                           .withTitle("Shut down?")
                           .withMessage("Your songs are saved on the drive. Unplug it once the screen goes dark.")
                           .withButton("Shut Down", 1)
                           .withButton("Cancel", 0)
                           .withAssociatedComponent(this);
        juce::AlertWindow::showAsync(options, [quit](int result) { if (result == 1) quit(); });
        return;
    }
    confirmDiscard(std::move(quit));
}

void MainComponent::saveProject(bool chooseLocation, std::function<void(bool)> then)
{
    if (!chooseLocation)
    {
        juce::String error;
        const bool ok = project.save(error);
        if (ok)
        {
            library->songUsed(project.getFolder());
            menuItemsChanged();
        }
        else
            showError("Save failed", error);
        if (then) then(ok);
        return;
    }

    const bool untitled = project.isUntitled();
    auto dialog = std::make_unique<SongDialog>(SongDialog::Mode::save, untitled ? juce::String("My Song") : project.getName(),
                                               project.getArtist(), library->artistNames(),
                                               untitled ? projectsRoot() : project.getFolder().getParentDirectory(),
                                               untitled ? juce::File() : project.getFolder());
    dialog->onSave = [safe = juce::Component::SafePointer<MainComponent>(this), then](juce::File folder, juce::String artist)
    {
        // Once the dialog has closed.
        juce::MessageManager::callAsync([safe, then, folder, artist]
        {
            if (safe == nullptr)
                return;
            folder.getParentDirectory().createDirectory();
            safe->project.setArtist(artist);
            juce::String error;
            const bool ok = safe->project.saveAs(folder, error);
            if (ok)
            {
                safe->library->songUsed(folder);
                safe->menuItemsChanged();
            }
            else
                safe->showError("Save failed", error);
            if (then) then(ok);
        });
    };
    showSongDialog(std::move(dialog), untitled ? "Save Song" : "Save Song As");
}

void MainComponent::showSongDialog(std::unique_ptr<SongDialog> dialog, const juce::String& title)
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(dialog.release());
    options.componentToCentreAround = this;
    options.dialogTitle = title;
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void MainComponent::setArtist()
{
    // A song saved as "Artist - Song" before there were artists: offer that one.
    auto artist = project.getArtist();
    if (artist.isEmpty() && !project.isUntitled())
        artist = project.getName().upToFirstOccurrenceOf(" - ", false, false);
    if (artist == project.getName())
        artist.clear();
    auto dialog = std::make_unique<SongDialog>(SongDialog::Mode::artistOnly, project.getName(), artist, library->artistNames(),
                                               juce::File(), juce::File());
    dialog->onSave = [safe = juce::Component::SafePointer<MainComponent>(this)](juce::File, juce::String name)
    {
        if (safe != nullptr)
            safe->project.setArtist(name);
    };
    showSongDialog(std::move(dialog), "Set Artist");
}

void MainComponent::showSongDetails()
{
    if (engine.getState() != AudioEngine::State::Stopped || Busy::isBusy())
        return;
    if (project.isUntitled())
    {
        saveProject(true);   // naming a song is saving it
        return;
    }
    const auto current = project.getFolder();
    auto dialog = std::make_unique<SongDialog>(SongDialog::Mode::details, project.getName(), project.getArtist(),
                                               library->artistNames(), current.getParentDirectory(), current);
    dialog->onSave = [safe = juce::Component::SafePointer<MainComponent>(this)](juce::File folder, juce::String artist)
    {
        // Once the dialog has closed.
        juce::MessageManager::callAsync([safe, folder, artist]
        {
            if (safe == nullptr)
                return;
            safe->project.setArtist(artist);
            const auto before = safe->project.getFolder();
            if (folder.getFullPathName() == before.getFullPathName())
                return;
            juce::String error;
            if (safe->project.rename(folder.getFileName(), error))
            {
                safe->library->songMoved(before, safe->project.getFolder());
                safe->menuItemsChanged();
            }
            else
                safe->showError("Rename failed", error);
        });
    };
    showSongDialog(std::move(dialog), "Song");
}

void MainComponent::globalFocusChanged(juce::Component*)
{
    // Songs may have come or gone while another app was in front.
    const auto now = juce::Time::getMillisecondCounter();
    if (library != nullptr && now - lastLibraryRefresh > 5000)
    {
        lastLibraryRefresh = now;
        library->refresh();
    }
    menuItemsChanged();
}

juce::PopupMenu::Item MainComponent::songItem(const SongLibrary::Song& song, const juce::String& text, bool enabled)
{
    juce::PopupMenu::Item item(text);
    item.itemID = kSongItemID;   // the action does the work: the menu may have been rebuilt since
    item.isEnabled = enabled;
    item.isTicked = !project.isUntitled() && song.folder == project.getFolder();
    item.action = [safe = juce::Component::SafePointer<MainComponent>(this), folder = song.folder]
    {
        if (safe == nullptr || Busy::isBusy() || safe->isCurrentlyBlockedByAnotherModalComponent()
            || safe->engine.getState() != AudioEngine::State::Stopped)
            return;
        safe->confirmDiscard([safe, folder] { if (safe != nullptr) safe->openProject(folder); });
    };
    return item;
}

juce::PopupMenu MainComponent::recentMenu(bool enabled)
{
    juce::PopupMenu menu;
    const auto songs = library->recent();
    juce::StringArray names;
    for (const auto& song : songs)
        names.add(SongLibrary::nameWithArtist(song));
    for (size_t i = 0; i < songs.size(); ++i)
        menu.addItem(songItem(songs[i], menuName(names, (int) i, songs[i].folder), enabled));
    if (!songs.empty())
    {
        menu.addSeparator();
        juce::PopupMenu::Item clear("Clear Menu");
        clear.itemID = kSongItemID;
        clear.action = [safe = juce::Component::SafePointer<MainComponent>(this)]
        {
            if (safe == nullptr)
                return;
            safe->library->clearRecent();
            safe->menuItemsChanged();
        };
        menu.addItem(clear);
    }
    return menu;
}

juce::PopupMenu MainComponent::artistsMenu(bool enabled)
{
    juce::PopupMenu menu;
    for (const auto& artist : library->artists())
    {
        juce::PopupMenu songs;
        juce::StringArray names;
        for (const auto& song : artist.songs)
            names.add(SongLibrary::nameUnderArtist(song));
        for (size_t i = 0; i < artist.songs.size(); ++i)
            songs.addItem(songItem(artist.songs[i], menuName(names, (int) i, artist.songs[i].folder), enabled));
        if (artist.name.isEmpty() && menu.getNumItems() > 0)
            menu.addSeparator();
        menu.addSubMenu(artist.name.isEmpty() ? juce::String("No Artist") : artist.name, songs);
    }
    return menu;
}

void MainComponent::openProject()
{
    chooser = std::make_shared<juce::FileChooser>("Open a Hachi Studio project", projectsRoot(), juce::String("*.hachi;") + LegacyNames::songPatterns);
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::canSelectDirectories,
                         [this](const juce::FileChooser& fc)
    {
        auto result = fc.getResult();
        if (result != juce::File())
            openProject(result);
    });
}

void MainComponent::openProject(const juce::File& folderOrFile)
{
    juce::String error;
    bool loaded = false;
    Busy::runHere("Opening " + (folderOrFile.isDirectory() ? folderOrFile : folderOrFile.getParentDirectory()).getFileName() + "...",
                  [&] { loaded = project.load(folderOrFile, error); });
    if (!loaded)
    {
        showError("Couldn't open project", error);
        return;
    }
    if (error.isNotEmpty())
        showError("Project opened with problems", error);
    library->songUsed(project.getFolder());
    menuItemsChanged();
    arrange->zoomToFit();
}

void MainComponent::importAudio()
{
    chooser = std::make_shared<juce::FileChooser>("Import audio", juce::File::getSpecialLocation(juce::File::userMusicDirectory),
                                                  "*.wav;*.aif;*.aiff;*.flac;*.ogg;*.mp3");
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::canSelectMultipleItems,
                         [this](const juce::FileChooser& fc)
    {
        int track = arrange->getSelectedTrack();
        juce::StringArray errors;
        for (auto& f : fc.getResults())
        {
            juce::String error;
            if (!project.importAudio(f, track, engine.getPosition(), error))
                errors.add(error);
            track = juce::jmin(kNumTracks - 1, track + 1);
        }
        if (!errors.isEmpty())
            showError("Import", errors.joinIntoString("\n"));
    });
}

void MainComponent::showBounce()
{
    if (project.getArrangement().isEmpty())
    {
        showError("Bounce Tracks", "There's nothing to bounce yet.");
        return;
    }
    auto dialog = std::make_unique<BounceDialog>(engine, project);
    dialog->onBounce = [safe = juce::Component::SafePointer<MainComponent>(this)](Project::BounceSettings settings)
    {
        // Once the dialog has closed.
        juce::MessageManager::callAsync([safe, settings]
        {
            if (safe == nullptr)
                return;
            juce::String error;
            if (!safe->project.bounce(settings, error))
                safe->showError("Couldn't bounce", error);
            safe->arrange->viewChanged();
        });
    };
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(dialog.release());
    options.componentToCentreAround = this;
    options.dialogTitle = "Bounce Tracks";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void MainComponent::exportMix(bool stems)
{
    if (engine.getState() != AudioEngine::State::Stopped)
        return;
    if (project.getArrangement().getEnd() <= 0)
    {
        showError(stems ? "Export Stems" : "Export Audio", "There's nothing to export yet.");
        return;
    }

    using Settings = Project::ExportSettings;
    auto* dialog = new juce::AlertWindow(stems ? "Export Stems" : "Export Audio",
                                         stems ? "Each track on its own, as it sounds in the mix (without the master), "
                                                 "all starting at the top of the song. Muted tracks are left out."
                                               : juce::String(),
                                         juce::MessageBoxIconType::NoIcon, this);
    juce::StringArray formats { "WAV" };
    if (Mp3Encoder::isAvailable())
        formats.add("MP3");
    dialog->addComboBox("format", formats, "Format");
    dialog->addComboBox("quality", {}, "Bit depth / bitrate");

    auto* format = dialog->getComboBoxComponent("format");
    auto* quality = dialog->getComboBoxComponent("quality");
    const auto updateQuality = [format, quality]
    {
        quality->clear(juce::dontSendNotification);
        if (format->getSelectedId() == 2)
        {
            for (auto bitrate : Settings::mp3Bitrates)
                quality->addItem(juce::String(bitrate) + " kbps", bitrate);
            quality->setSelectedId(Settings{}.mp3BitrateKbps, juce::dontSendNotification);
        }
        else
        {
            for (auto depth : Settings::wavBitDepths)
                quality->addItem(juce::String(depth) + (depth == 32 ? "-bit float" : "-bit PCM"), depth);
            quality->setSelectedId(Settings{}.wavBitDepth, juce::dontSendNotification);
        }
    };
    format->setSelectedId(1, juce::dontSendNotification);
    format->onChange = updateQuality;
    updateQuality();
    dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    dialog->addButton("Choose Location...", 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->enterModalState(true, juce::ModalCallbackFunction::create(
        [safe = juce::Component::SafePointer<MainComponent>(this), format, quality, stems](int result)
        {
            if (safe == nullptr || result != 1)
                return;
            Settings settings;
            if (format->getSelectedId() == 2)
            {
                settings.format = Settings::Format::mp3;
                settings.mp3BitrateKbps = quality->getSelectedId();
            }
            else
            {
                settings.wavBitDepth = quality->getSelectedId();
            }
            if (stems)
                safe->chooseStemsFolder(settings);
            else
                safe->chooseExportFile(settings);
        }), true);
}

void MainComponent::chooseStemsFolder(Project::ExportSettings settings)
{
    chooser = std::make_shared<juce::FileChooser>("Choose where to put the stems",
                                                  juce::File::getSpecialLocation(juce::File::userDocumentsDirectory));
    chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectDirectories,
                         [safe = juce::Component::SafePointer<MainComponent>(this), settings](const juce::FileChooser& fc)
    {
        const auto parent = fc.getResult();
        if (safe == nullptr || parent == juce::File())
            return;

        // A new folder each time, so stems from different exports never mix.
        const auto folder = parent.getNonexistentChildFile(juce::File::createLegalFileName(safe->project.getName() + " Stems"), {}, false);
        juce::String error;
        juce::StringArray skipped;
        juce::Array<juce::File> written;
        Project::ExportMonitor monitor;
        monitor.run = ExportReview::runRender;
        const bool exported = safe->project.exportStems(folder, settings, error, &skipped, &written, &monitor);
        if (!exported)
        {
            if (written.isEmpty())
                folder.deleteRecursively();
            if (safe != nullptr)
            {
                if (monitor.preview.isCancelled())
                    safe->showExportReview(written, true);
                else
                    safe->showError("Export failed", error);
            }
            return;
        }
        if (safe == nullptr)
            return;
        if (skipped.isEmpty())
            safe->showExportReview(written, true);
        else
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle("Export Stems")
                .withMessage("Left out (they play through MIDI hardware or have no instrument): "
                             + skipped.joinIntoString(", ") + ". Record them onto audio tracks to include them.")
                .withButton("OK", 1).withAssociatedComponent(safe.getComponent()),
                [safe, written](int) { if (safe != nullptr) safe->showExportReview(written, true); });
    });
}

void MainComponent::chooseExportFile(Project::ExportSettings settings)
{
    const auto extension = "." + juce::String(settings.extension());
    chooser = std::make_shared<juce::FileChooser>("Save audio export",
                                                  juce::File::getSpecialLocation(juce::File::userDocumentsDirectory)
                                                      .getChildFile(project.getName() + extension),
                                                  "*" + extension);
    chooser->launchAsync(juce::FileBrowserComponent::saveMode | juce::FileBrowserComponent::canSelectFiles
                             | juce::FileBrowserComponent::warnAboutOverwriting,
                         [safe = juce::Component::SafePointer<MainComponent>(this), settings, extension](const juce::FileChooser& fc)
    {
        const auto chosen = fc.getResult();
        if (safe == nullptr || chosen == juce::File())
            return;

        const auto file = chosen.hasFileExtension(extension) ? chosen : chosen.withFileExtension(extension);
        const auto render = [safe, settings, file]
        {
            if (safe == nullptr)
                return;
            juce::String error;
            Project::ExportMonitor monitor;
            monitor.run = ExportReview::runRender;
            const bool exported = safe->project.exportMix(file, settings, error, &monitor);
            if (safe == nullptr || monitor.preview.isCancelled())
                return;
            if (!exported)
                safe->showError("Export failed", error);
            else
                safe->showExportReview({ file }, false);
        };

        // The chooser only confirms overwriting the path it returns.
        if (file != chosen && file.existsAsFile())
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                .withIconType(juce::MessageBoxIconType::WarningIcon)
                .withTitle("Replace existing audio file?")
                .withMessage(file.getFileName() + " already exists in this folder.")
                .withButton("Replace", 1).withButton("Cancel", 0).withAssociatedComponent(safe.getComponent()),
                [render](int result) { if (result == 1) render(); });
        }
        else
            render();
    });
}

void MainComponent::showExportReview(const juce::Array<juce::File>& paths, bool stems)
{
    if (paths.isEmpty())
        return;

    const juce::Component::SafePointer<MainComponent> safe(this);
    std::vector<ExportReview::File> files;
    files.reserve((size_t) paths.size());
    Busy::run("Checking exported levels...", [&]
    {
        for (const auto& path : paths)
            files.push_back({ path, ExportAnalysis::read(path) });
    });
    if (safe == nullptr)
        return;

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new ExportReview(std::move(files)));
    options.componentToCentreAround = safe.getComponent();
    options.dialogTitle = stems ? "Exported Stems" : "Exported Audio";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    if (auto* window = options.launchAsync())
        window->setResizeLimits(460, 320, 1400, 900);
}

void MainComponent::showMidiSettings()
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new MidiSettingsDialog(engine));
    options.dialogTitle = "MIDI Settings";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

void MainComponent::showAudioSettings()
{
    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new AudioSettingsDialog(engine));
    options.dialogTitle = "Audio Settings";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = false;
    options.launchAsync();
}

#if JUCE_DEBUG
void MainComponent::runDebugSnapshot(const juce::StringArray& args)
{
    juce::File output;
    int track = 0;
    for (int i = 0; i < args.size(); ++i)
    {
        if (args[i] == "--snapshot" && i + 1 < args.size())
            output = juce::File(args[++i]);
        else if (args[i] == "--import" && i + 1 < args.size())
        {
            juce::String error;
            const auto at = (juce::int64) (engine.getSamplesPerBar() * track);
            if (!project.importAudio(juce::File(args[++i]), track, at, error))
                DBG(error);
            ++track;
        }
        else if (args[i] == "--mixer" && !mixerVisible)
            toggleMixer();
        else if (args[i] == "--panel-height" && i + 1 < args.size())   // after --mixer: the bottom panel, as if dragged
            setPanelHeight(args[++i].getIntValue());
        else if (args[i] == "--track-height" && i + 1 < args.size())   // the vertical zoom, as if dragged
            arrange->setTrackHeight(args[++i].getIntValue(), 0.0);
        else if (args[i] == "--midi" && i + 1 < args.size())   // --midi <track>: a MIDI track with notes, piano roll open
        {
            const int t = args[++i].getIntValue();
            engine.getTrack(t).midi = true;
            engine.syncNow();
            juce::OwnedArray<juce::PluginDescription> found;
            for (auto* format : engine.getTracktion().getPluginManager().pluginFormatManager.getFormats())
                if (format->getName() == "AudioUnit")
                    format->findAllTypesForFile(found, "AudioUnit:Synths/aumu,dls ,appl");
            juce::String error;
            if (!found.isEmpty())
                engine.setInstrument(t, *found[0], error);
            const auto bar = engine.getSamplesPerBar();
            if (auto* clip = project.createMidiClip(t, bar, 2 * bar))
            {
                const int pitches[] = { 60, 64, 67, 72, 71, 67, 64, 62 };
                for (int n = 0; n < 8; ++n)
                    clip->getSequence().addNote(pitches[n], te::BeatPosition::fromBeats(n), te::BeatDuration::fromBeats(n % 4 == 3 ? 1.0 : 0.5),
                                                90 + n * 4, 0, &project.getEdit().getUndoManager());
                juce::Timer::callAfterDelay(300, [this, t]
                {
                    for (auto& c : project.getArrangement().tracks[(size_t) t])
                        if (c.midi)
                            openPianoRoll(c.id);
                });
            }
        }
        else if (args[i] == "--drum-clip" && i + 1 < args.size())   // --drum-clip <track>: a Drum Sampler track with a clip, drum editor open
        {
            const int t = args[++i].getIntValue();
            engine.setTrackMidi(t, true);
            engine.syncNow();
            juce::String error;
            engine.setInstrument(t, DrumSampler::xmlTypeName, error);
            DrumPattern demo;
            demo.steps = 32;
            if (args.contains("--swing"))
                demo.swing = 50;
            using Step = DrumPattern::Step;
            using Hit = DrumPattern::Hit;
            using Ramp = DrumPattern::Ramp;
            for (int s = 0; s < 32; s += 8)
            {
                demo.setStep(0, s, { true, Hit::Accent });
                demo.setStep(1, s + 4, { true, s == 24 ? Hit::Flam : Hit::Hit });
                demo.setStep(1, s + 7, { true, Hit::Ghost });
            }
            for (int s = 0; s < 32; s += 2)
                demo.setStep(2, s, { true, Hit::Hit, s == 14 ? 2 : s == 30 ? 4 : 0, s == 30 ? Ramp::Swell : Ramp::Fade });
            project.setDrumPattern(0, demo);
            if (auto* clip = project.placeDrumPattern(t, 0, te::BeatPosition()))
            {
                clip->getSequence().addNote(DrumSampler::kFirstNote + 4, te::BeatPosition::fromBeats(1.08), te::BeatDuration::fromBeats(0.1), 81, 0, nullptr);
                juce::Timer::callAfterDelay(300, [this, id = (juce::int64) clip->itemID.getRawID()] { openClipEditor(id); });
            }
        }
        else if (args[i] == "--lanes-demo" && i + 1 < args.size())   // --lanes-demo <track>: a Filter with three lanes drawn
        {
            const int t = args[++i].getIntValue();
            juce::String error;
            if (auto* filter = dynamic_cast<FilterEffect*>(engine.addEffect(t, FilterEffect::xmlTypeName, error)))
            {
                auto keyOf = [&](te::AutomatableParameter* p)
                {
                    for (auto& target : engine.getAutomationTargets(t))
                        if (target.param == p)
                            return target.key;
                    return juce::String();
                };
                const double bar = (double) engine.getSamplesPerBar() / engine.getSampleRate();
                auto* um = &project.getEdit().getUndoManager();
                auto& cutoff = filter->cutoff->getCurve();
                cutoff.addPoint(te::TimePosition(), 200.0f, 0.0f, um);
                cutoff.addPoint(te::TimePosition::fromSeconds(bar * 2), 8000.0f, 0.0f, um);
                cutoff.addPoint(te::TimePosition::fromSeconds(bar * 3), 1000.0f, 0.0f, um);
                Automation::writeBlocks(*filter->mode, { { 0.0, 0.0f }, { bar * 1.5, 1.0f }, { bar * 2.5, 3.0f }, { bar * 3.5, 0.0f } }, um);
                Automation::writeBlocks(*filter->lfoSync, { { 0.0, 1.0f }, { bar * 2, 0.0f } }, um);
                engine.setLane(t, 0, keyOf(filter->cutoff));
                engine.setLane(t, 1, keyOf(filter->mode));
                engine.setLane(t, 2, keyOf(filter->lfoSync));
                engine.setLanesOpen(t, true);
            }
        }
        else if (args[i] == "--automate" && i + 1 < args.size())   // --automate <track>: a volume curve, shown
        {
            const int t = args[++i].getIntValue();
            for (auto& target : engine.getAutomationTargets(t))
                if (target.name == "Volume")
                {
                    auto& curve = target.param->getCurve();
                    auto* um = &project.getEdit().getUndoManager();
                    const float unity = target.param->getCurrentValue();
                    const double bar = (double) engine.getSamplesPerBar() / engine.getSampleRate();
                    curve.addPoint(te::TimePosition::fromSeconds(0.0), unity, 0.0f, um);
                    curve.addPoint(te::TimePosition::fromSeconds(bar), unity, 0.0f, um);
                    curve.addPoint(te::TimePosition::fromSeconds(bar * 2.0), unity * 0.35f, 0.0f, um);
                    curve.addPoint(te::TimePosition::fromSeconds(bar * 3.0), unity * 0.35f, 0.0f, um);
                    curve.addPoint(te::TimePosition::fromSeconds(bar * 3.5), unity, 0.0f, um);
                    engine.setLane(t, 0, target.key);
                    engine.setLanesOpen(t, true);
                }
        }
        else if (args[i] == "--instrument" && i + 2 < args.size())   // --instrument <track> <Hachi Studio instrument, e.g. hachiAnalogSynth>
        {
            const int t = args[++i].getIntValue();
            engine.setTrackMidi(t, true);
            engine.syncNow();
            juce::String error;
            if (engine.setInstrument(t, args[++i], error) == nullptr)
                DBG("instrument failed: " + error);
        }
        else if (args[i] == "--insert" && i + 2 < args.size())   // --insert <track | master> <AU id, e.g. aufx,dely,appl, or a Hachi Studio effect, e.g. hachiFilter>
        {
            const int t = args[i + 1] == "master" ? AudioEngine::kMasterBus : args[i + 1].getIntValue();
            ++i;
            if (args[i + 1].startsWith("hachi"))
            {
                juce::String error;
                if (engine.addEffect(t, args[++i], error) == nullptr)
                    DBG("insert failed: " + error);
                continue;
            }
            juce::OwnedArray<juce::PluginDescription> found;
            for (auto* format : engine.getTracktion().getPluginManager().pluginFormatManager.getFormats())
                if (format->getName() == "AudioUnit")
                    format->findAllTypesForFile(found, "AudioUnit:Effects/" + args[++i]);
            juce::String error;
            if (found.isEmpty() || engine.addInsert(t, *found[0], error) == nullptr)
                DBG("insert failed: " + error);
        }
    }

    engine.punchIn = engine.getSamplesPerBar() * 2;
    engine.punchOut = engine.getSamplesPerBar() * 4;
    engine.punchOn = true;
    engine.setPosition(engine.getSamplesPerBar() * 3);
    arrange->zoomToFit();
    if (!project.getArrangement().tracks[0].empty())
    {
        arrange->getLanes().selectAll();
        arrange->getLanes().clearSelection();
    }

    const bool settings = args.contains("--settings"), midiSettings = args.contains("--midi-settings");
    juce::Timer::callAfterDelay(1200, [this, output, settings, midiSettings, args]
    {
        std::unique_ptr<juce::Component> dialog;
        if (settings)
            dialog = std::make_unique<AudioSettingsDialog>(engine);
        else if (args.contains("--bounce"))
            dialog = std::make_unique<BounceDialog>(engine, project);
        else if (args.contains("--save-song") || args.contains("--song-details") || args.contains("--set-artist"))
            dialog = std::make_unique<SongDialog>(args.contains("--save-song") ? SongDialog::Mode::save
                                                  : args.contains("--song-details") ? SongDialog::Mode::details : SongDialog::Mode::artistOnly,
                                                  "My Song", "", juce::StringArray { "Someone" }, projectsRoot(), juce::File());
        else if (midiSettings)
            dialog = std::make_unique<MidiSettingsDialog>(engine);
        if (dialog != nullptr)
            dialog->setVisible(true);

        // --plugin-window: the first plugin on track 1 (or the master), in its window.
        juce::Component* window = nullptr;
        if (args.contains("--plugin-window"))
        {
            auto inserts = engine.getInserts(0);
            if (inserts.empty())
                if (auto* instrument = engine.getInstrument(0))
                    inserts.push_back(instrument);
            if (inserts.empty())
                inserts = engine.getInserts(AudioEngine::kMasterBus);
            if (!inserts.empty())
            {
                inserts.front()->showWindowExplicitly();
                window = inserts.front()->windowState->pluginWindow.get();
            }
        }
        if (auto* doc = dynamic_cast<juce::DocumentWindow*>(window); doc != nullptr && doc->getContentComponent() != nullptr)
        {
            // The window swaps its "Opening..." placeholder for the editor, so find the content when the time comes.
            juce::Timer::callAfterDelay(800, [output, args, safeWindow = juce::Component::SafePointer<juce::DocumentWindow>(doc)]
            {
                auto* safe = safeWindow != nullptr ? safeWindow->getContentComponent() : nullptr;
                if (safe == nullptr)
                {
                    juce::JUCEApplication::getInstance()->quit();
                    return;
                }
                // --window-width <w>: as if the window's side had been dragged.
                if (const int i = args.indexOf("--window-width"); i >= 0 && i + 1 < args.size())
                    safeWindow->setBoundsConstrained(safeWindow->getBounds().withWidth(args[i + 1].getIntValue()));
                // The plugin's own view is native and doesn't draw into a snapshot; the Hachi Studio parts do.
                auto image = safe->createComponentSnapshot(safe->getLocalBounds(), true, 2.0f);
                output.deleteFile();
                juce::FileOutputStream stream(output);
                juce::PNGImageFormat().writeImageToStream(image, stream);
                stream.flush();
                juce::JUCEApplication::getInstance()->quit();
            });
            return;
        }
        auto image = dialog != nullptr ? dialog->createComponentSnapshot(dialog->getLocalBounds(), true, 2.0f)
                                       : createComponentSnapshot(getLocalBounds(), true, 2.0f);
        output.deleteFile();
        juce::FileOutputStream stream(output);
        juce::PNGImageFormat().writeImageToStream(image, stream);
        stream.flush();
        juce::JUCEApplication::getInstance()->quit();
    });
}

void MainComponent::runDiagnostics()
{
    juce::Timer::callAfterDelay(1500, [this]
    {
        auto& dm = engine.getDeviceManager();
        auto setup = dm.getAudioDeviceSetup();
        std::cout << "device type:   " << dm.getCurrentAudioDeviceType() << "\n"
                  << "input device:  '" << setup.inputDeviceName << "'\n"
                  << "output device: '" << setup.outputDeviceName << "'\n";

        auto* device = dm.getCurrentAudioDevice();
        if (device == nullptr)
        {
            std::cout << "NO DEVICE OPEN" << std::endl;
            juce::JUCEApplication::getInstance()->quit();
            return;
        }
        std::cout << "open device:   '" << device->getName() << "' running=" << device->isPlaying()
                  << " sr=" << device->getCurrentSampleRate() << " block=" << device->getCurrentBufferSizeSamples() << "\n"
                  << "input chans available: " << device->getInputChannelNames().joinIntoString(", ") << "\n"
                  << "active input bits: " << device->getActiveInputChannels().toString(2) << "\n"
                  << "inputs: " << engine.getInputs().size() << "\n"
                  << "latency in/out: " << device->getInputLatencyInSamples() << "/" << device->getOutputLatencyInSamples() << std::endl;

        // Arm one track per active input (monitoring off) and watch the meters.
        const auto inputs = engine.getInputs();
        const int numIns = juce::jmin(kNumTracks, (int) inputs.size());
        for (int t = 0; t < numIns; ++t)
        {
            engine.getTrack(t).inputType = (int) (inputs[(size_t) t].numChannels > 1 ? InputType::Stereo : InputType::Mono);
            engine.getTrack(t).inputChannel = inputs[(size_t) t].channel;
            engine.getTrack(t).monitor = (int) MonitorMode::Off;
            engine.getTrack(t).armed = true;
        }
        stopTimer();   // keep the UI timer from draining the meters

        auto peaks = std::make_shared<std::vector<float>>((size_t) juce::jmax(1, numIns), 0.0f);
        for (int i = 1; i <= 30; ++i)
            juce::Timer::callAfterDelay(i * 100, [this, peaks, numIns, i]
            {
                for (int t = 0; t < numIns; ++t)
                    (*peaks)[(size_t) t] = juce::jmax((*peaks)[(size_t) t], engine.getTrack(t).peakL.exchange(0.0f));
                if (i == 30)
                {
                    for (int t = 0; t < numIns; ++t)
                        std::cout << "input " << t + 1 << " peak over 3s: " << (*peaks)[(size_t) t]
                                  << " (" << juce::Decibels::gainToDecibels((*peaks)[(size_t) t], -120.0f) << " dB)\n";
                    std::cout << std::flush;
                    juce::JUCEApplication::getInstance()->quit();
                }
            });
    });
}
#endif
