#include "PianoRoll.h"

namespace
{
    constexpr double epsilon = 1e-9;
    constexpr double kMinLength = 1.0 / 32.0;

    bool isBlackKey(int note)
    {
        const int n = note % 12;
        return n == 1 || n == 3 || n == 6 || n == 8 || n == 10;
    }

    juce::String noteName(int note) { return juce::MidiMessage::getMidiNoteName(note, true, true, 4); }

    constexpr double kMaxPixelsPerBeat = 640.0;

    // Rows behind the notes: lighter for white keys, darker for black ones; with a scale chosen,
    // notes outside it are darker still.
    const juce::Colour whiteRow { 0xff1d1d22 }, blackRow { 0xff121215 }, outOfScaleRow { 0xff0a0a0c };
    const juce::Colour whiteKey { 0xffe4e4e2 }, blackKey { 0xff1b1c20 }, keyLine { 0xff9a9a98 };
    const juce::Colour noteColour { 0xffb084f5 };

    float wheelZoom(const juce::MouseWheelDetails& wheel) { return std::pow(0.85f, wheel.deltaY * 6.0f); }
}

PianoRoll::PianoRoll(AudioEngine& e, Project& p) : engine(e), project(p)
{
    closeButton.onClick = [this] { if (onClose) onClose(); };
    addAndMakeVisible(closeButton);
    drums.setTooltip("Edit this clip as drum steps, with hit types and rolls");
    drums.onClick = [this] { if (onShowDrums) onShowDrums(clipId); };
    addChildComponent(drums);
    for (const int denominator : { 2, 4, 8, 16, 32 })
        subdivision.addItem("1/" + juce::String(denominator), denominator);
    subdivision.setSelectedId(16, juce::dontSendNotification);
    subdivision.setTooltip("Grid and quantize resolution");
    subdivision.onChange = [this] { grabKeyboardFocus(); repaint(); };
    addAndMakeVisible(subdivision);
    quantize.setTooltip("Snap selected note starts to the grid (Q)");
    quantize.onClick = [this] { quantizeNotes(); grabKeyboardFocus(); };
    addAndMakeVisible(quantize);
    expression.addItem("Velocity", 1);
    auto addController = [](juce::PopupMenu& menu, int cc)
    {
        auto name = juce::String("CC ") + juce::String(cc);
        if (const auto* label = juce::MidiMessage::getControllerName(cc))
            name << "  " << label;
        menu.addItem(cc + 2, name);
    };
    auto& expressionMenu = *expression.getRootMenu();
    expressionMenu.addSeparator();
    constexpr int commonControllers[] { 1, 7, 10, 11, 64, 74 };
    for (auto cc : commonControllers)
        addController(expressionMenu, cc);
    for (int first = 0; first < 120; first += 20)
    {
        juce::PopupMenu controllers;
        for (int cc = first; cc < first + 20; ++cc)
            if (std::find(std::begin(commonControllers), std::end(commonControllers), cc) == std::end(commonControllers))
                addController(controllers, cc);
        expressionMenu.addSubMenu("CC " + juce::String(first) + "–" + juce::String(first + 19), controllers);
    }
    expression.setSelectedId(1, juce::dontSendNotification);
    expression.setTooltip("Show note velocity or MIDI controller data below the notes");
    expression.onChange = [this] { grabKeyboardFocus(); repaint(); };
    addAndMakeVisible(expression);

    for (int root = 0; root < 12; ++root)
        keyRoot.addItem(Scales::rootNames[static_cast<size_t>(root)], root + 1);
    keyRoot.setSelectedId(1, juce::dontSendNotification);
    keyRoot.setTooltip("The song's key");
    keyRoot.onChange = [this] { keyChanged(); };
    addAndMakeVisible(keyRoot);
    keyScale.addItem("No scale", 1);
    for (size_t i = 0; i < Scales::all.size(); ++i)
        keyScale.addItem(Scales::all[i].name, static_cast<int>(i) + 2);
    keyScale.setSelectedId(1, juce::dontSendNotification);
    keyScale.setTooltip("Shade the notes in this scale; the arrow keys move notes along it. Saved with the song.");
    keyScale.onChange = [this] { keyChanged(); };
    addAndMakeVisible(keyScale);
    fold.setClickingTogglesState(true);
    fold.setTooltip("Show only the notes in the scale (and any others this clip uses)");
    fold.onClick = [this] { updateRows(); grabKeyboardFocus(); };
    addAndMakeVisible(fold);

    hScroll.setTooltip("Drag to scroll. Drag either end to zoom. Double-click to see the whole clip.");
    hScroll.onScroll = [this](double start) { setViewBeats(clipBeats().getStart() + start / kTicksPerBeat, viewBeats().getLength()); };
    hScroll.onZoom = [this](double start, double visible)
    {
        setViewBeats(clipBeats().getStart() + start / kTicksPerBeat, visible / kTicksPerBeat);
    };
    hScroll.onFit = [this] { setViewBeats(clipBeats().getStart(), clipBeats().getLength()); };
    addAndMakeVisible(hScroll);
    vScroll.setTooltip("Drag to scroll. Drag either end to make the rows taller or shorter. Double-click to fit the clip's notes.");
    vScroll.onScroll = [this](double start) { scrollRows(juce::roundToInt(start)); };
    vScroll.onZoom = [this](double start, double visible)
    {
        rowHeight = juce::jlimit(kMinRowHeight, kMaxRowHeight,
                                 juce::roundToInt(juce::jmax(1, gridArea().getHeight()) / juce::jmax(1.0, visible)));
        scrollRows(juce::roundToInt(start));
    };
    vScroll.onFit = [this] { fitNotes(); };
    addAndMakeVisible(vScroll);

    for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
        partSelector.addItem("MIDI " + juce::String(ch), ch);
    partSelector.setTooltip("Show this channel's clips in the track lane and piano roll");
    partSelector.onChange = [this]
    {
        if (externalTrack < 0 || partSelector.getSelectedId() == 0)
            return;
        if (auto* current = project.getArrangement().findClip(clipId))
            externalAnchor = current->start;
        releaseKeys(true);
        engine.setExternalChannel(externalTrack, partSelector.getSelectedId());
        project.refreshExternalParts();
        followExternalPart();
        refreshExternalControls();
    };
    clipSelector.setTextWhenNothingSelected("No clip");
    clipSelector.onChange = [this]
    {
        const int index = clipSelector.getSelectedId() - 1;
        if (juce::isPositiveAndBelow(index, (int) partClips.size()))
        {
            showClip(partClips[(size_t) index]);
            refreshExternalControls();
        }
    };
    addPartClip.setTooltip("Add a MIDI clip at the playhead on the selected channel");
    addPartClip.onClick = [this]
    {
        if (externalTrack >= 0)
            if (auto* added = project.addMidiBar(externalTrack, engine.getPosition()))
            {
                externalAnchor = engine.toSamples(added->getPosition().getStart());
                showClip((juce::int64) added->itemID.getRawID());
                setExternalPage(0);
            }
    };
    notesPage.onClick = [this] { setExternalPage(0); };
    patchesPage.onClick = [this] { setExternalPage(1); };
    mixerPage.onClick = [this] { setExternalPage(2); };
    arrangerPage.onClick = [this] { setExternalPage(3); };
    capturePattern.setTooltip("Copy the selected MIDI clip into a pattern slot for this MIDI part.");
    capturePattern.onClick = [this] { showExternalPatternSlots(); };
    for (auto* control : std::array<juce::Component*, 8> { &partSelector, &clipSelector, &notesPage,
                                                           &patchesPage, &mixerPage, &arrangerPage, &addPartClip,
                                                           &capturePattern })
        addChildComponent(control);

    updateRows();
    updateSelectionControls();
    setWantsKeyboardFocus(true);
}

PianoRoll::~PianoRoll()
{
    releaseKeys(true);
}

void PianoRoll::visibilityChanged()
{
    if (!isVisible())
        releaseKey();
}

void PianoRoll::setClip(juce::int64 id)
{
    int track = -1;
    const auto* region = project.getArrangement().findClip(id, &track);
    externalTrack = region != nullptr && engine.isExternalTrack(track) ? track : -1;
    externalChannel = externalTrack >= 0 ? engine.getExternalChannel(externalTrack) : 0;
    externalAnchor = region != nullptr ? region->start : engine.getPosition();
    externalPage = 0;
    showClip(id);
    refreshExternalControls();
}

void PianoRoll::setExternalTrack(int track)
{
    if (!engine.isExternalTrack(track))
        return;
    externalTrack = track;
    externalChannel = 0;
    externalAnchor = engine.getPosition();
    externalPage = 0;
    followExternalPart();
    refreshExternalControls();
}

void PianoRoll::followExternalPart()
{
    if (externalTrack < 0)
        return;
    const int channel = engine.getExternalChannel(externalTrack);
    const auto& clips = project.getArrangement().tracks[(size_t) externalTrack];
    if (channel == externalChannel && std::any_of(clips.begin(), clips.end(),
                                                   [&](const Clip& region) { return region.id == clipId; }))
        return;

    externalChannel = channel;
    const auto atAnchor = std::find_if(clips.begin(), clips.end(), [&](const Clip& region)
    {
        return region.start <= externalAnchor && externalAnchor < region.end();
    });
    const auto id = atAnchor != clips.end() ? atAnchor->id : clips.empty() ? 0 : clips.front().id;
    if (id != clipId)
        showClip(id);
}

void PianoRoll::refreshExternalControls()
{
    const bool external = externalTrack >= 0;
    for (auto* control : std::array<juce::Component*, 6> { &partSelector, &clipSelector, &notesPage,
                                                           &patchesPage, &mixerPage, &arrangerPage })
        control->setVisible(external);
    const bool showNotes = !external || externalPage == 0;
    const bool showArranger = external && externalPage == 3;
    addPartClip.setVisible(external && !showArranger);
    capturePattern.setVisible(showArranger);
    for (auto* control : std::array<juce::Component*, 8> { &quantize, &subdivision, &expression, &fold,
                                                           &keyScale, &keyRoot, &hScroll, &vScroll })
        control->setVisible(showNotes);
    updateDrumsButton();
    if (external)
    {
        partSelector.setSelectedId(engine.getExternalChannel(externalTrack), juce::dontSendNotification);
        const bool canEdit = engine.getState() != AudioEngine::State::Recording;
        partSelector.setEnabled(canEdit);
        addPartClip.setEnabled(canEdit);
        notesPage.setToggleState(externalPage == 0, juce::dontSendNotification);
        patchesPage.setToggleState(externalPage == 1, juce::dontSendNotification);
        mixerPage.setToggleState(externalPage == 2, juce::dontSendNotification);
        arrangerPage.setToggleState(showArranger, juce::dontSendNotification);

        std::vector<juce::int64> ids;
        const auto& clips = project.getArrangement().tracks[(size_t) externalTrack];
        for (const auto& region : clips)
            ids.push_back(region.id);
        if (ids != partClips)
        {
            partClips = std::move(ids);
            clipSelector.clear(juce::dontSendNotification);
            for (size_t i = 0; i < clips.size(); ++i)
            {
                auto* midi = project.getMidiClip(clips[i].id);
                juce::String name = midi != nullptr ? midi->getName() : juce::String("Clip");
                clipSelector.addItem(name + " / " + juce::String(engine.toTime(clips[i].start).inSeconds(), 2) + " s",
                                     (int) i + 1);
            }
        }
        const auto current = std::find(partClips.begin(), partClips.end(), clipId);
        clipSelector.setSelectedId(current != partClips.end() ? (int) (current - partClips.begin()) + 1 : 0,
                                   juce::dontSendNotification);
        capturePattern.setEnabled(canEdit && current != partClips.end());
    }
    else if (!partClips.empty())
    {
        partClips.clear();
        clipSelector.clear(juce::dontSendNotification);
    }
    if (showArranger)
    {
        if (externalArranger == nullptr)
        {
            externalArranger = std::make_unique<ExternalArranger>(engine, project, [this](int channel)
            {
                partSelector.setSelectedId(channel, juce::sendNotificationSync);
            });
            addChildComponent(*externalArranger);
        }
        externalArranger->refresh(externalTrack, engine.getExternalChannel(externalTrack));
    }
    if (externalArranger != nullptr)
        externalArranger->setVisible(showArranger);
    if (!showNotes && !showArranger)
    {
        if (externalPanel == nullptr)
        {
            externalPanel = std::make_unique<ExternalMidiPanel>(engine);
            addAndMakeVisible(*externalPanel);
        }
        externalPanel->showPage(externalTrack, externalPage == 1 ? ExternalMidiPanel::Page::Patches
                                                                 : ExternalMidiPanel::Page::Mixer);
        externalPanel->setVisible(true);
    }
    else if (externalPanel != nullptr)
        externalPanel->setVisible(false);
    resized();
    repaint();
}

void PianoRoll::showExternalPatternSlots()
{
    const auto edit = project.getEdit().state;
    const int track = externalTrack, channel = engine.getExternalChannel(track);
    juce::PopupMenu slots;
    for (int slot = 0; slot < Project::kExternalPatternSlots; ++slot)
    {
        const auto pattern = project.getExternalPattern(track, slot);
        const auto label = "Pattern " + juce::String(slot + 1);
        slots.addItem(slot + 1, pattern.beats > 0 ? label + " - Replace " + pattern.name : label + " - Empty");
    }
    slots.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&capturePattern),
        [safe = SafePointer<PianoRoll>(this), edit, track, channel, source = clipId](int result)
        {
            if (safe == nullptr || result == 0 || safe->project.getEdit().state != edit
                || safe->externalTrack != track || safe->engine.getExternalChannel(track) != channel)
                return;
            if (safe->project.captureExternalPattern(track, result - 1, source))
                safe->refreshExternalControls();
        });
}

void PianoRoll::setExternalPage(int page)
{
    releaseKey();
    externalPage = page;
    refreshExternalControls();
    if (onExternalPageChanged)
        onExternalPageChanged();
}

void PianoRoll::showClip(juce::int64 id)
{
    releaseKey();
    clipId = id;
    selected.clear();
    selectionBeforeDrag.clear();
    movingNotes.clear();
    dragNote = {};
    dragController = {};
    marquee.reset();
    insertionBeat.reset();
    drag = Drag::None;
    dragLabel.reset();
    zoomed = false;
    loadKey();
    updateRows();
    updateSelectionControls();
    updateDrumsButton();
    centreOnNotes();
    repaint();
}

void PianoRoll::refresh()
{
    if (externalTrack >= 0)
    {
        if (!engine.isExternalTrack(externalTrack))
        {
            externalTrack = -1;
            setClip(0);
            if (onClose)
                onClose();
            return;
        }
        followExternalPart();
        refreshExternalControls();
    }
    auto* mc = clip();
    if (clipId != 0 && mc == nullptr)
    {
        releaseKey();
        // The clip went away (deleted, undone, or replaced by an edit that cut it).
        clipId = 0;
        if (onClose)
            onClose();
        return;
    }
    if (mc != nullptr)
        std::erase_if(selected, [&](const auto& note) { return mc->getSequence().getNoteFor(note) == nullptr; });
    loadKey();
    updateRows();
    updateSelectionControls();
    updateDrumsButton();
    updateScrollBars();
    repaint();
}

void PianoRoll::loadKey()
{
    const auto songKey = project.getKey();
    if (songKey.isSet())
        keyRoot.setSelectedId(songKey.root + 1, juce::dontSendNotification);
    keyScale.setSelectedId(songKey.isSet() ? songKey.scale + 2 : 1, juce::dontSendNotification);
    fold.setEnabled(songKey.isSet());
    if (songKey != key)
    {
        key = songKey;
        updateRows();
    }
}

void PianoRoll::keyChanged()
{
    Scales::Key chosen;
    chosen.root = keyRoot.getSelectedId() - 1;
    chosen.scale = keyScale.getSelectedId() - 2;
    project.setKey(chosen);
    key = chosen.isSet() ? chosen : Scales::Key();
    fold.setEnabled(key.isSet());
    updateRows();
    grabKeyboardFocus();
}

//==============================================================================
int PianoRoll::visibleRowCount() const
{
    return juce::jmax(1, gridArea().getHeight() / rowHeight);
}

int PianoRoll::rowOf(int note) const
{
    // Rows run from the highest note down: the first at or below this note.
    const auto it = std::lower_bound(rows.begin(), rows.end(), note, std::greater<int>());
    return juce::jmax(0, static_cast<int>(it - rows.begin()) - (it == rows.end() ? 1 : 0));
}

void PianoRoll::updateRows()
{
    // Not in the middle of a drag: the row under the mouse would change.
    if (drag == Drag::Move || drag == Drag::Resize)
        return;
    const int keep = rows.empty() ? 84 : rows[static_cast<size_t>(juce::jlimit(0, static_cast<int>(rows.size()) - 1, topRow))];
    const bool folding = key.isSet() && fold.getToggleState();
    std::array<bool, 128> used {};
    if (auto* mc = clip(); mc != nullptr && folding)
        for (auto* note : mc->getSequence().getNotes())
            used[static_cast<size_t>(juce::jlimit(0, 127, note->getNoteNumber()))] = true;
    rows.clear();
    for (int note = 127; note >= 0; --note)
        if (!folding || key.contains(note) || used[static_cast<size_t>(note)])
            rows.push_back(note);
    scrollRows(rowOf(keep));
}

void PianoRoll::scrollRows(int top)
{
    topRow = juce::jlimit(0, juce::jmax(0, static_cast<int>(rows.size()) - visibleRowCount()), top);
    updateScrollBars();
    repaint();
}

void PianoRoll::setRowHeight(int height)
{
    rowHeight = juce::jlimit(kMinRowHeight, kMaxRowHeight, height);
    scrollRows(topRow);
}

void PianoRoll::zoomRows(float y, double factor)
{
    const double offset = y - static_cast<float>(gridArea().getY());
    const double anchor = topRow + offset / rowHeight;   // the row under the mouse stays there
    int height = juce::jlimit(kMinRowHeight, kMaxRowHeight, juce::roundToInt(rowHeight / factor));
    if (height == rowHeight && !juce::approximatelyEqual(factor, 1.0))
        height = juce::jlimit(kMinRowHeight, kMaxRowHeight, rowHeight + (factor < 1.0 ? 1 : -1));
    rowHeight = height;
    scrollRows(juce::roundToInt(anchor - offset / rowHeight));
}

double PianoRoll::minViewLength() const
{
    return juce::jmin(clipBeats().getLength(), juce::jmax(1, gridArea().getWidth()) / kMaxPixelsPerBeat);
}

juce::Range<double> PianoRoll::viewBeats() const
{
    const auto whole = clipBeats();
    if (!zoomed)
        return whole;
    const double length = juce::jmin(viewLength, whole.getLength());
    const double start = juce::jlimit(whole.getStart(), whole.getEnd() - length, viewStart);
    return { start, start + length };
}

void PianoRoll::setViewBeats(double start, double length)
{
    const auto whole = clipBeats();
    viewLength = juce::jlimit(minViewLength(), whole.getLength(), length);
    viewStart = juce::jlimit(whole.getStart(), whole.getEnd() - viewLength, start);
    zoomed = viewLength < whole.getLength() - 1.0e-6;
    updateScrollBars();
    repaint();
}

void PianoRoll::zoomTime(float x, double factor)
{
    const auto view = viewBeats();
    const auto area = gridArea();
    const double anchor = beatAtX(x), across = (double) (x - static_cast<float>(area.getX())) / juce::jmax(1, area.getWidth());
    const double length = juce::jlimit(minViewLength(), clipBeats().getLength(), view.getLength() * factor);
    setViewBeats(anchor - across * length, length);
}

void PianoRoll::updateScrollBars()
{
    const auto whole = clipBeats(), view = viewBeats();
    hScroll.setVisibleLimits(juce::jmax(1.0, minViewLength() * kTicksPerBeat), whole.getLength() * kTicksPerBeat);
    hScroll.setRange(whole.getLength() * kTicksPerBeat, (view.getStart() - whole.getStart()) * kTicksPerBeat,
                     view.getLength() * kTicksPerBeat);
    const double height = juce::jmax(1, gridArea().getHeight());
    vScroll.setVisibleLimits(height / kMaxRowHeight, height / kMinRowHeight);
    vScroll.setRange(static_cast<double>(rows.size()), topRow, height / rowHeight);
}

void PianoRoll::fitNotes()
{
    int low = 55, high = 79;   // two octaves around middle C for an empty clip
    if (auto* mc = clip(); mc != nullptr && mc->getSequence().getNumNotes() > 0)
    {
        const auto range = mc->getSequence().getNoteNumberRange();
        low = range.getStart();
        high = range.getEnd();
    }
    const int first = rowOf(high) - 1, count = rowOf(low) - rowOf(high) + 3;
    rowHeight = juce::jlimit(kMinRowHeight, kMaxRowHeight, juce::jmax(1, gridArea().getHeight()) / juce::jmax(1, count));
    scrollRows(first - (visibleRowCount() - count) / 2);
}

void PianoRoll::centreOnNotes()
{
    int centre = 60;
    if (auto* mc = clip(); mc != nullptr && mc->getSequence().getNumNotes() > 0)
    {
        const auto range = mc->getSequence().getNoteNumberRange();
        centre = (range.getStart() + range.getEnd()) / 2;
    }
    scrollRows(rowOf(centre) - visibleRowCount() / 2);
}

//==============================================================================
juce::Rectangle<int> PianoRoll::gridArea() const
{
    return getLocalBounds().withTrimmedTop(editorTop() + kHeaderHeight + kRulerHeight).withTrimmedLeft(kKeyboardWidth)
        .withTrimmedRight(ZoomScrollBar::kHeight).withTrimmedBottom(kExpressionHeight + ZoomScrollBar::kHeight);
}

juce::Rectangle<int> PianoRoll::expressionArea() const
{
    auto area = getLocalBounds().withTrimmedTop(editorTop() + kHeaderHeight).withTrimmedBottom(ZoomScrollBar::kHeight);
    return area.removeFromBottom(kExpressionHeight).withTrimmedLeft(kKeyboardWidth).withTrimmedRight(ZoomScrollBar::kHeight);
}

juce::Rectangle<int> PianoRoll::keyboardArea() const
{
    return gridArea().withX(0).withWidth(kKeyboardWidth);
}

void PianoRoll::pressKey(float y)
{
    const auto area = keyboardArea().toFloat();
    playKey(noteAtY(juce::jlimit(area.getY(), area.getBottom() - 1.0f, y)));
}

void PianoRoll::playKey(int note)
{
    auto* mc = clip();
    int track = -1;
    if (mc == nullptr || project.getArrangement().findClip(clipId, &track) == nullptr || note == heldKey)
        return;
    releaseKey();

    const Key pressed { note, track, mc->getMidiChannel().getChannelNumber(), juce::Time::getMillisecondCounter(), true };
    std::erase_if(keys, [&](const Key& k)   // still sounding from the last press
    {
        const bool same = k.note == note && k.track == track && k.channel == pressed.channel;
        if (same)
            sendKey(k, false);
        return same;
    });
    sendKey(pressed, true);
    keys.push_back(pressed);
    heldKey = note;
    repaint();
}

void PianoRoll::releaseKey()
{
    if (heldKey < 0)
        return;
    heldKey = -1;
    for (auto& k : keys)
        k.held = false;
    startTimer(10);
    repaint();
}

void PianoRoll::releaseKeys(bool now)
{
    const auto time = juce::Time::getMillisecondCounter();
    std::erase_if(keys, [&](const Key& k)
    {
        const bool due = now || (!k.held && time - k.pressedAt >= kMinKeyMs);
        if (due)
            sendKey(k, false);
        return due;
    });
    if (std::none_of(keys.begin(), keys.end(), [](const Key& k) { return !k.held; }))
        stopTimer();
}

void PianoRoll::sendKey(const Key& k, bool on)
{
    // Injected at the start of the track, so it goes wherever the clip's notes do:
    // the arpeggiator, the instrument and any hardware MIDI output.
    auto* target = engine.isExternalTrack(k.track) ? engine.getExternalPartTrack(k.track, k.channel)
                                                   : engine.getAudioTrack(k.track);
    if (target != nullptr)
        target->injectLiveMidiMessage(on ? juce::MidiMessage::noteOn(k.channel, k.note, (juce::uint8) 100)
                                    : juce::MidiMessage::noteOff(k.channel, k.note), {});
}

float PianoRoll::yForValue(int value) const
{
    const auto area = expressionArea().reduced(0, 6);
    return static_cast<float>(area.getBottom()) - static_cast<float>(value) * static_cast<float>(area.getHeight()) / 127;
}

int PianoRoll::valueAtY(float y) const
{
    const auto area = expressionArea().reduced(0, 6);
    return juce::jlimit(0, 127, juce::roundToInt((static_cast<float>(area.getBottom()) - y) * 127
                                                / static_cast<float>(juce::jmax(1, area.getHeight()))));
}

juce::Range<double> PianoRoll::clipBeats() const
{
    auto* mc = clip();
    if (mc == nullptr)
        return { 0.0, 4.0 };
    const auto pos = mc->getPosition();
    const double a = mc->getContentBeatAtTime(pos.getStart()).inBeats();
    const double b = mc->getContentBeatAtTime(pos.getEnd()).inBeats();
    return { a, juce::jmax(a + epsilon, b) };
}

float PianoRoll::xForBeat(double beat) const
{
    const auto area = gridArea();
    const auto beats = viewBeats();
    return (float) area.getX() + (float) ((beat - beats.getStart()) / beats.getLength()) * (float) area.getWidth();
}

double PianoRoll::beatAtX(float x) const
{
    const auto area = gridArea();
    const auto beats = viewBeats();
    return beats.getStart() + (double) (x - (float) area.getX()) / (double) juce::jmax(1, area.getWidth()) * beats.getLength();
}

int PianoRoll::noteAtY(float y) const
{
    if (rows.empty())
        return 60;
    const int row = topRow + (int) std::floor((y - (float) gridArea().getY()) / (float) rowHeight);
    return rows[static_cast<size_t>(juce::jlimit(0, static_cast<int>(rows.size()) - 1, row))];
}

float PianoRoll::yForNote(int note) const
{
    return (float) gridArea().getY() + (float) ((rowOf(note) - topRow) * rowHeight);
}

double PianoRoll::songBeatOffset() const
{
    auto* mc = clip();
    if (mc == nullptr)
        return 0.0;
    const auto start = mc->getTimeOfContentBeat(te::BeatPosition::fromBeats(0.0));
    return (double) engine.toSamples(start) / juce::jmax(1.0, engine.getSamplesPerBeat());
}

juce::String PianoRoll::positionText(double contentBeat) const
{
    const int perBar = juce::jmax(1, engine.beatsPerBar.load());
    const double beat = juce::jmax(0.0, contentBeat + songBeatOffset()) + 1.0e-6;
    const int bar = (int) std::floor(beat / perBar);
    const double inBar = beat - bar * perBar;
    const int beatInBar = (int) std::floor(inBar);
    const int sixteenth = (int) std::floor((inBar - beatInBar) * 4.0);
    return juce::String(bar + 1) + "." + juce::String(beatInBar + 1) + "." + juce::String(sixteenth + 1);
}

juce::String PianoRoll::lengthText(double beats) const
{
    const int perBar = juce::jmax(1, engine.beatsPerBar.load());
    const double sixteenths = beats * 4.0;
    const int whole = juce::roundToInt(sixteenths);
    if (std::abs(sixteenths - whole) > 1.0e-6 || whole <= 0)
        return juce::String(beats, 2) + " beats";
    if (whole % (perBar * 4) == 0)
        return juce::String(whole / (perBar * 4)) + (whole == perBar * 4 ? " bar" : " bars");
    if (whole < 16)
    {
        const int divisor = std::gcd(whole, 16);
        return juce::String(whole / divisor) + "/" + juce::String(16 / divisor);
    }
    return whole % 4 == 0 ? juce::String(whole / 4) + " beats" : juce::String(beats, 2) + " beats";
}

double PianoRoll::gridStep() const
{
    return 4.0 / juce::jmax(2, subdivision.getSelectedId());
}

double PianoRoll::snap(double beat, const juce::ModifierKeys& mods) const
{
    const double step = gridStep();
    return mods.isCommandDown() ? beat : std::round(beat / step) * step;
}

double PianoRoll::editBeat(float x, const juce::ModifierKeys& mods) const
{
    const double clicked = beatAtX(x);
    const double step = gridStep();
    const auto visible = clipBeats();
    return visible.clipValue(mods.isCommandDown() ? clicked : std::floor((clicked + epsilon) / step) * step);
}

juce::Rectangle<float> PianoRoll::noteBounds(const te::MidiNote& note) const
{
    const float x = xForBeat(note.getStartBeat().inBeats());
    const float right = xForBeat(note.getEndBeat().inBeats());
    return { x, yForNote(note.getNoteNumber()) + 0.5f, juce::jmax(3.0f, right - x), (float) rowHeight - 1.0f };
}

te::MidiNote* PianoRoll::noteAt(juce::Point<float> point, bool& onRightEdge) const
{
    onRightEdge = false;
    auto* mc = clip();
    if (mc == nullptr)
        return nullptr;
    // The last drawn note is on top when notes overlap.
    const auto& notes = mc->getSequence().getNotes();
    for (int i = notes.size(); --i >= 0;)
    {
        auto* note = notes[i];
        const auto bounds = noteBounds(*note);
        if (bounds.contains(point))
        {
            onRightEdge = point.x >= bounds.getRight() - juce::jmin(6.0f, bounds.getWidth() / 3.0f);
            return note;
        }
    }
    return nullptr;
}

bool PianoRoll::isSelected(const juce::ValueTree& note) const
{
    return std::find(selected.begin(), selected.end(), note) != selected.end();
}

void PianoRoll::updateDrumsButton()
{
    const bool show = canShowDrums != nullptr && canShowDrums(clipId);
    if (drums.isVisible() != show)
    {
        drums.setVisible(show);
        resized();
        repaint();
    }
}

void PianoRoll::updateSelectionControls()
{
    quantize.setEnabled(!selected.empty());
}

//==============================================================================
void PianoRoll::paint(juce::Graphics& g)
{
    g.fillAll(Theme::bg);
    if (externalTrack >= 0 && externalPage != 0)
        return;
    auto* mc = clip();
    const auto area = gridArea();

    // Header
    const auto header = getLocalBounds().withTrimmedTop(editorTop()).withHeight(kHeaderHeight);
    g.setColour(Theme::panel);
    g.fillRect(header);
    g.setColour(Theme::text);
    g.setFont(Theme::font(12.0f, true));
    juce::String title = "Notes";
    int track = -1;
    if (mc != nullptr && project.getArrangement().findClip(clipId, &track) != nullptr)
        title << "  -  " << engine.getTrack(track).name;
    g.drawText(title, header.withTrimmedLeft(10).withWidth(200), juce::Justification::centredLeft, true);
    if (const int hintRight = keyRoot.getX() - 8; hintRight - 220 > 120)
    {
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(11.0f));
        g.drawText("Click to add  |  Right-drag to select  |  Cmd-wheel to zoom",
                   header.withLeft(220).withRight(hintRight), juce::Justification::centredLeft, true);
    }

    if (mc == nullptr)
    {
        if (externalTrack >= 0)
        {
            g.setColour(Theme::textDim);
            g.drawText("Add a clip or record this MIDI part", area, juce::Justification::centred, true);
        }
        return;
    }

    paintRuler(g, *mc);

    // Rows: a line under each, stronger between B and C (the octave) and between E and F.
    const bool scale = key.isSet();
    {
        juce::Graphics::ScopedSaveState restore(g);
        g.reduceClipRegion(area);
        for (int row = topRow; row < static_cast<int>(rows.size()); ++row)
        {
            const float y = (float) (area.getY() + (row - topRow) * rowHeight);
            if (y >= (float) area.getBottom())
                break;
            const int note = rows[static_cast<size_t>(row)];
            auto fill = scale && !key.contains(note) ? outOfScaleRow : isBlackKey(note) ? blackRow : whiteRow;
            if (key.isRoot(note))
                fill = fill.interpolatedWith(Theme::accent, 0.14f);
            if (note == hoverNote)
                fill = fill.interpolatedWith(Theme::text, 0.07f);
            g.setColour(fill);
            g.fillRect((float) area.getX(), y, (float) area.getWidth(), (float) rowHeight);

            const int below = row + 1 < static_cast<int>(rows.size()) ? rows[static_cast<size_t>(row + 1)] : -1;
            const bool octave = below >= 0 && below / 12 != note / 12;
            const bool eToF = !octave && below >= 0 && note % 12 >= 5 && below % 12 <= 4;
            g.setColour(octave ? Theme::outline : eToF ? Theme::outline.withAlpha(0.5f) : juce::Colours::black.withAlpha(0.55f));
            g.fillRect((float) area.getX(), y + (float) rowHeight - 1.0f, (float) area.getWidth(), 1.0f);
        }
    }

    // Beat grid: bar lines where the song's bars are.
    const auto beats = viewBeats();
    const int perBar = juce::jmax(1, engine.beatsPerBar.load());
    const double offset = songBeatOffset();
    const double step = gridStep();
    const double pixelsPerBeat = (double) juce::jmax(1, area.getWidth()) / beats.getLength();
    double displayedStep = step;
    while (pixelsPerBeat * displayedStep < 4)
        displayedStep *= 2;
    for (double b = std::ceil(beats.getStart() / displayedStep) * displayedStep; b <= beats.getEnd(); b += displayedStep)
    {
        const bool onBeat = std::abs(b - std::round(b)) < 1.0e-6;
        const double songBeat = b + offset;
        const bool onBar = std::abs(songBeat / perBar - std::round(songBeat / perBar)) * perBar < 1.0e-6;
        g.setColour(onBar ? Theme::textDim.withAlpha(0.5f) : onBeat ? Theme::outline.withAlpha(0.8f) : Theme::outline.withAlpha(0.3f));
        if (onBar)   // two pixels wide, so bars stand out from beats
            g.fillRect((float) (int) xForBeat(b), (float) area.getY(), 2.0f, (float) area.getHeight());
        else
            g.drawVerticalLine((int) xForBeat(b), (float) area.getY(), (float) area.getBottom());
    }

    // Notes, named when there's room; with a scale chosen, notes outside it are outlined in red.
    {
        juce::Graphics::ScopedSaveState restore(g);
        g.reduceClipRegion(area);
        const auto font = Theme::font(juce::jlimit(7.0f, 11.0f, (float) rowHeight - 2.0f), true);
        for (auto* n : mc->getSequence().getNotes())
        {
            const auto r = noteBounds(*n);
            if (r.getRight() < (float) area.getX() || r.getX() > (float) area.getRight()
                || r.getBottom() < (float) area.getY() || r.getY() > (float) area.getBottom())
                continue;
            const bool noteSelected = isSelected(n->state);
            g.setColour(noteColour.withAlpha(0.35f + 0.65f * (float) n->getVelocity() / 127.0f));
            g.fillRoundedRectangle(r, 2.0f);
            const bool outside = scale && !key.contains(n->getNoteNumber());
            g.setColour(noteSelected ? Theme::text : outside ? Theme::record : noteColour.brighter(0.4f));
            g.drawRoundedRectangle(r, 2.0f, noteSelected || outside ? 1.5f : 0.8f);
            if (rowHeight >= 10 && r.getWidth() > 24.0f)
            {
                g.setColour(juce::Colours::black.withAlpha(0.75f));
                g.setFont(font);
                g.drawText(noteName(n->getNoteNumber()), r.withTrimmedLeft(4.0f).withTrimmedRight(2.0f),
                           juce::Justification::centredLeft, false);
            }
        }
        if (marquee)
        {
            g.setColour(Theme::accent.withAlpha(0.14f));
            g.fillRect(*marquee);
            g.setColour(Theme::accent);
            g.drawRect(*marquee, 1.0f);
        }
        if (insertionBeat && !clipboard.empty())
        {
            const auto x = xForBeat(*insertionBeat);
            g.setColour(Theme::accent.withAlpha(0.65f));
            g.drawLine(x, (float) area.getY(), x, (float) area.getBottom(), 1.0f);
        }
    }

    paintKeyboard(g);
    paintExpression(g, *mc);

    // Playhead
    const auto playhead = engine.toTime(engine.getPosition());
    if (mc->getPosition().time.contains(playhead))
    {
        const auto beat = mc->getContentBeatAtTime(playhead).inBeats();
        if (beats.contains(beat))
        {
            g.setColour(Theme::text);
            g.drawVerticalLine((int) xForBeat(beat), (float) area.getY() - kRulerHeight, (float) expressionArea().getBottom());
        }
    }

    paintDragLabel(g);
}

void PianoRoll::paintRuler(juce::Graphics& g, te::MidiClip&)
{
    const auto area = gridArea();
    const juce::Rectangle<int> ruler(0, editorTop() + kHeaderHeight, getWidth(), kRulerHeight);
    g.setColour(Theme::panelLight);
    g.fillRect(ruler);
    g.setColour(Theme::outline);
    g.fillRect(ruler.getX(), ruler.getBottom() - 1, ruler.getWidth(), 1);

    // Song bar numbers, every bar or as many as fit.
    const auto beats = viewBeats();
    const int perBar = juce::jmax(1, engine.beatsPerBar.load());
    const double offset = songBeatOffset();
    const double pixelsPerBar = (double) juce::jmax(1, area.getWidth()) / beats.getLength() * perBar;
    int every = 1;
    while (pixelsPerBar * every < 28.0)
        every *= 2;
    juce::Graphics::ScopedSaveState restore(g);
    g.reduceClipRegion(ruler.withX(area.getX()).withRight(area.getRight()));
    g.setFont(Theme::font(10.0f));
    for (int bar = (int) std::floor((beats.getStart() + offset) / perBar); ; ++bar)
    {
        const double contentBeat = bar * perBar - offset;
        if (contentBeat > beats.getEnd())
            break;
        if (bar < 0 || bar % every != 0)
            continue;
        const float x = xForBeat(contentBeat);
        g.setColour(Theme::textDim.withAlpha(0.6f));
        g.fillRect((float) (int) x, (float) ruler.getY() + 3.0f, 2.0f, (float) kRulerHeight - 4.0f);
        g.setColour(Theme::textDim);
        g.drawText(juce::String(bar + 1), juce::Rectangle<float>(x + 3.0f, (float) ruler.getY(), 40.0f, (float) kRulerHeight - 1.0f),
                   juce::Justification::centredLeft, false);
    }
}

void PianoRoll::paintKeyboard(juce::Graphics& g)
{
    // A piano on its side: black keys reach part way across, with the white keys' edges beside
    // them. With Fold, the rows are no longer a piano, so each key gets its own row.
    const auto area = keyboardArea();
    juce::Graphics::ScopedSaveState restore(g);
    g.reduceClipRegion(area);
    const float width = (float) area.getWidth() - 1.0f, blackWidth = std::round(width * 0.58f);
    const bool folded = rows.size() < 128;
    g.setColour(whiteKey);
    g.fillRect(area.withWidth((int) width));

    const auto labelFont = [this](bool bold) { return Theme::font(juce::jlimit(7.0f, 11.0f, (float) rowHeight - 1.0f), bold); };
    for (int row = topRow; row < static_cast<int>(rows.size()); ++row)
    {
        const float y = (float) (area.getY() + (row - topRow) * rowHeight);
        if (y >= (float) area.getBottom())
            break;
        const int note = rows[static_cast<size_t>(row)];
        const bool black = isBlackKey(note), lit = note == heldKey, hover = note == hoverNote;
        const bool outside = key.isSet() && !key.contains(note);
        const juce::Rectangle<float> rowArea(0.0f, y, width, (float) rowHeight);
        const int below = row + 1 < static_cast<int>(rows.size()) ? rows[static_cast<size_t>(row + 1)] : -1;

        if (folded || !black)
        {
            auto colour = folded && black ? blackKey : whiteKey;
            if (outside)
                colour = colour.interpolatedWith(juce::Colours::grey, 0.45f);
            if (key.isRoot(note))
                colour = colour.interpolatedWith(Theme::accent, 0.3f);
            if (hover)
                colour = colour.interpolatedWith(Theme::accent, 0.25f);
            if (lit)
                colour = Theme::accent;
            g.setColour(colour);
            g.fillRect(rowArea);
            // The edge between two white keys next to each other (E-F, B-C), or every row when folded.
            if (folded || (below >= 0 && !isBlackKey(below)))
            {
                g.setColour(below >= 0 && below / 12 != note / 12 ? juce::Colour(0xff55555a) : keyLine);
                g.fillRect(0.0f, rowArea.getBottom() - 1.0f, width, 1.0f);
            }
        }
        else
        {
            // Beside a black key, the edge between the two white keys either side of it.
            g.setColour(keyLine);
            g.fillRect(blackWidth, y + std::floor((float) rowHeight * 0.5f), width - blackWidth, 1.0f);
            auto colour = lit ? Theme::accent : hover ? blackKey.interpolatedWith(Theme::accent, 0.45f) : blackKey;
            if (outside && !lit && !hover)
                colour = colour.interpolatedWith(juce::Colours::grey, 0.25f);
            g.setColour(colour);
            g.fillRoundedRectangle(juce::Rectangle<float>(-3.0f, y + 0.5f, blackWidth + 3.0f, (float) rowHeight - 1.0f), 2.0f);
        }

        // Names: every C, the key under the mouse or playing, and every key once the rows are tall enough.
        const bool named = note % 12 == 0 || lit || hover || (rowHeight >= 14 && (!black || folded)) || (folded && rowHeight >= 9);
        if (named && rowHeight >= 7)
        {
            const bool onDark = (folded && black && !lit) || (lit && black && !folded);
            g.setColour(onDark || lit ? juce::Colours::white : juce::Colours::black.withAlpha(note % 12 == 0 ? 0.85f : 0.6f));
            g.setFont(labelFont(note % 12 == 0 || lit || hover));
            const auto text = rowArea.withTrimmedRight(4.0f).withTrimmedLeft(black && !folded ? 0.0f : 2.0f);
            g.drawText(noteName(note), text, juce::Justification::centredRight, false);
        }
    }
    g.setColour(Theme::outline);
    g.fillRect(width, (float) area.getY(), 1.0f, (float) area.getHeight());
}

void PianoRoll::setDragLabel(juce::String name, juce::String detail, juce::Point<float> at)
{
    dragLabel = DragLabel { std::move(name), std::move(detail), at };
    repaint();
}

void PianoRoll::paintDragLabel(juce::Graphics& g)
{
    if (!dragLabel)
        return;
    const auto nameFont = Theme::font(14.0f, true), detailFont = Theme::font(12.0f);
    const float nameWidth = juce::GlyphArrangement::getStringWidth(nameFont, dragLabel->name);
    const float detailWidth = dragLabel->detail.isEmpty() ? 0.0f : juce::GlyphArrangement::getStringWidth(detailFont, dragLabel->detail) + 10.0f;
    auto box = juce::Rectangle<float>(nameWidth + detailWidth + 18.0f, 24.0f)
                   .withPosition(dragLabel->at.translated(14.0f, -34.0f));
    // Kept on screen: beside the mouse, flipped below or to the left near the edges.
    const auto bounds = getLocalBounds().toFloat().reduced(2.0f);
    if (box.getY() < bounds.getY() + editorTop() + kHeaderHeight)
        box.setY(dragLabel->at.y + 16.0f);
    if (box.getRight() > bounds.getRight())
        box.setX(dragLabel->at.x - 14.0f - box.getWidth());
    box = box.constrainedWithin(bounds);

    g.setColour(juce::Colours::black.withAlpha(0.35f));
    g.fillRoundedRectangle(box.translated(0.0f, 2.0f), 5.0f);
    g.setColour(Theme::control.withAlpha(0.97f));
    g.fillRoundedRectangle(box, 5.0f);
    g.setColour(Theme::accent);
    g.drawRoundedRectangle(box.reduced(0.5f), 5.0f, 1.0f);
    auto text = box.reduced(9.0f, 0.0f);
    g.setColour(Theme::text);
    g.setFont(nameFont);
    g.drawText(dragLabel->name, text.removeFromLeft(nameWidth + 1.0f), juce::Justification::centredLeft, false);
    if (dragLabel->detail.isNotEmpty())
    {
        g.setColour(Theme::textDim);
        g.setFont(detailFont);
        g.drawText(dragLabel->detail, text.withTrimmedLeft(10.0f), juce::Justification::centredLeft, false);
    }
}

void PianoRoll::resized()
{
    auto row = getLocalBounds().withTrimmedTop(editorTop()).withHeight(kHeaderHeight);
    if (externalTrack >= 0)
    {
        auto toolbar = getLocalBounds().withHeight(kHeaderHeight);
        closeButton.setBounds(toolbar.removeFromRight(76).reduced(4, 3));
        partSelector.setBounds(toolbar.removeFromLeft(88).reduced(4, 3));
        notesPage.setBounds(toolbar.removeFromLeft(88).reduced(3, 3));
        patchesPage.setBounds(toolbar.removeFromLeft(78).reduced(3, 3));
        mixerPage.setBounds(toolbar.removeFromLeft(86).reduced(3, 3));
        arrangerPage.setBounds(toolbar.removeFromLeft(82).reduced(3, 3));
        if (capturePattern.isVisible())
            capturePattern.setBounds(toolbar.removeFromLeft(116).reduced(3, 3));
        else if (addPartClip.isVisible())
            addPartClip.setBounds(toolbar.removeFromLeft(80).reduced(3, 3));
        clipSelector.setBounds(toolbar.removeFromLeft(196).reduced(3, 3));
        if (externalPanel != nullptr)
            externalPanel->setBounds(getLocalBounds().withTrimmedTop(editorTop()));
        if (externalArranger != nullptr)
            externalArranger->setBounds(getLocalBounds().withTrimmedTop(editorTop()));
    }
    else
        closeButton.setBounds(row.removeFromRight(76).reduced(4, 3));
    if (drums.isVisible())
        drums.setBounds(row.removeFromRight(100).reduced(4, 3));
    quantize.setBounds(row.removeFromRight(84).reduced(4, 3));
    subdivision.setBounds(row.removeFromRight(74).reduced(4, 3));
    expression.setBounds(row.removeFromRight(158).reduced(4, 3));
    row.removeFromRight(8);
    fold.setBounds(row.removeFromRight(58).reduced(4, 3));
    keyScale.setBounds(row.removeFromRight(150).reduced(4, 3));
    keyRoot.setBounds(row.removeFromRight(62).reduced(4, 3));

    const auto grid = gridArea();
    hScroll.setBounds(grid.getX(), getHeight() - ZoomScrollBar::kHeight, grid.getWidth(), ZoomScrollBar::kHeight);
    vScroll.setBounds(grid.getRight(), grid.getY(), ZoomScrollBar::kHeight, grid.getHeight());

    // The top row stays put, unless that would leave empty space below the lowest one.
    scrollRows(topRow);
}

//==============================================================================
void PianoRoll::mouseMove(const juce::MouseEvent& e)
{
    const int hovered = gridArea().contains(e.getPosition()) || keyboardArea().contains(e.getPosition()) ? noteAtY(e.position.y) : -1;
    if (hovered != hoverNote)
    {
        hoverNote = hovered;
        repaint();
    }
    bool edge = false;
    const auto* n = gridArea().contains(e.getPosition()) ? noteAt(e.position, edge) : nullptr;
    setMouseCursor(keyboardArea().contains(e.getPosition()) ? juce::MouseCursor::PointingHandCursor
                   : n == nullptr ? juce::MouseCursor::NormalCursor
                   : edge       ? juce::MouseCursor::LeftRightResizeCursor
                                : juce::MouseCursor::DraggingHandCursor);
}

void PianoRoll::mouseExit(const juce::MouseEvent&)
{
    if (hoverNote >= 0)
    {
        hoverNote = -1;
        repaint();
    }
}

void PianoRoll::mouseDown(const juce::MouseEvent& e)
{
    if (isShowing())
        grabKeyboardFocus();
    drag = Drag::None;
    auto* mc = clip();
    if (mc == nullptr)
        return;
    if (expressionArea().contains(e.getPosition()))
    {
        expressionMouseDown(e);
        return;
    }
    if (keyboardArea().contains(e.getPosition()))
    {
        if (!e.mods.isPopupMenu())
        {
            drag = Drag::Keys;
            pressKey(e.position.y);
        }
        return;
    }
    if (!gridArea().contains(e.getPosition()))
        return;

    insertionBeat = editBeat(e.position.x, e.mods);
    if (e.mods.isPopupMenu())
    {
        drag = Drag::Select;
        selectionBeforeDrag = e.mods.isShiftDown() ? selected : std::vector<juce::ValueTree>();
        repaint();
        return;
    }

    bool edge = false;
    auto* note = noteAt(e.position, edge);
    undo().beginNewTransaction("Edit notes");
    const bool newNote = note == nullptr;
    if (newNote)
    {
        const double start = *insertionBeat;
        const double length = juce::jmin(lastLength, clipBeats().getEnd() - start);
        if (length <= epsilon)
            return;
        note = mc->getSequence().addNote(noteAtY(e.position.y), te::BeatPosition::fromBeats(start),
                                        te::BeatDuration::fromBeats(length), 100, 0, &undo());
        if (note == nullptr)
            return;
        edge = true;
        project.markDirty();
    }

    if (!isSelected(note->state))
        selected = { note->state };
    dragNote = note->state;
    dragStartBeat = note->getStartBeat().inBeats();
    dragLength = note->getLengthBeats().inBeats();
    dragDownBeat = beatAtX(e.position.x);
    dragDownNote = noteAtY(e.position.y);
    drag = edge ? Drag::Resize : Drag::Move;
    movingNotes.clear();
    if (drag == Drag::Move)
        for (const auto& state : selected)
            if (auto* item = mc->getSequence().getNoteFor(state))
                movingNotes.push_back({ state, item->getStartBeat().inBeats(), item->getLengthBeats().inBeats(), item->getNoteNumber() });
    // Hear the note, and see where it is.
    if (drag == Drag::Move || newNote)
        playKey(note->getNoteNumber());
    setDragLabel(noteName(note->getNoteNumber()),
                 drag == Drag::Move || newNote ? "at " + positionText(dragStartBeat) : "length " + lengthText(dragLength), e.position);
    updateSelectionControls();
    repaint();
}

void PianoRoll::updateMarquee(const juce::MouseEvent& e)
{
    const auto from = e.getMouseDownPosition().toFloat(), to = e.position;
    auto box = juce::Rectangle<float>::leftTopRightBottom(juce::jmin(from.x, to.x), juce::jmin(from.y, to.y),
                                                        juce::jmax(from.x, to.x), juce::jmax(from.y, to.y));
    marquee = box.getIntersection(gridArea().toFloat());
    selected = selectionBeforeDrag;
    if (auto* mc = clip())
        for (auto* note : mc->getSequence().getNotes())
            if (marquee->intersects(noteBounds(*note)) && !isSelected(note->state))
                selected.push_back(note->state);
    updateSelectionControls();
    repaint();
}

void PianoRoll::mouseDrag(const juce::MouseEvent& e)
{
    if (drag == Drag::Keys)
    {
        pressKey(e.position.y);
        return;
    }
    if (drag == Drag::Velocity || drag == Drag::Controller)
    {
        editExpression(e);
        return;
    }
    if (drag == Drag::Select)
    {
        if (e.mouseWasDraggedSinceMouseDown())
            updateMarquee(e);
        return;
    }

    auto* mc = clip();
    if (mc == nullptr || drag == Drag::None)
        return;

    const double delta = beatAtX(e.position.x) - dragDownBeat;
    const auto visible = clipBeats();
    if (drag == Drag::Move)
    {
        double beatShift = snap(dragStartBeat + delta, e.mods) - dragStartBeat;
        int pitchShift = noteAtY(e.position.y) - dragDownNote;
        double minShift = -std::numeric_limits<double>::infinity(), maxShift = -minShift;
        int minPitch = -127, maxPitch = 127;
        for (const auto& note : movingNotes)
        {
            minShift = juce::jmax(minShift, juce::jmin(0.0, visible.getStart() - note.start));
            maxShift = juce::jmin(maxShift, juce::jmax(0.0, visible.getEnd() - note.start - note.length));
            minPitch = juce::jmax(minPitch, -note.pitch);
            maxPitch = juce::jmin(maxPitch, 127 - note.pitch);
        }
        beatShift = juce::jlimit(minShift, maxShift, beatShift);
        pitchShift = juce::jlimit(minPitch, maxPitch, pitchShift);
        for (const auto& note : movingNotes)
            if (auto* item = mc->getSequence().getNoteFor(note.state))
            {
                item->setStartAndLength(te::BeatPosition::fromBeats(note.start + beatShift),
                                        te::BeatDuration::fromBeats(note.length), &undo());
                if (item->getNoteNumber() != note.pitch + pitchShift)
                    item->setNoteNumber(note.pitch + pitchShift, &undo());
            }
        if (auto* dragged = mc->getSequence().getNoteFor(dragNote))
        {
            playKey(dragged->getNoteNumber());
            auto detail = "at " + positionText(dragged->getStartBeat().inBeats());
            if (movingNotes.size() > 1)
                detail << "  (" << juce::String((int) movingNotes.size()) << " notes)";
            setDragLabel(noteName(dragged->getNoteNumber()), detail, e.position);
        }
    }
    else if (auto* note = mc->getSequence().getNoteFor(dragNote))
    {
        const double end = snap(dragStartBeat + dragLength + delta, e.mods);
        const double maxLength = juce::jmax(epsilon, visible.getEnd() - dragStartBeat);
        const double minLength = juce::jmin(maxLength, e.mods.isCommandDown() ? kMinLength : gridStep());
        const double length = juce::jlimit(minLength, maxLength, end - dragStartBeat);
        note->setStartAndLength(te::BeatPosition::fromBeats(dragStartBeat), te::BeatDuration::fromBeats(length), &undo());
        lastLength = length;
        setDragLabel(noteName(note->getNoteNumber()), "length " + lengthText(length), e.position);
    }
    project.markDirty();
    repaint();
}

void PianoRoll::mouseUp(const juce::MouseEvent& e)
{
    releaseKey();
    const auto finishedDrag = std::exchange(drag, Drag::None);
    if (dragLabel)
    {
        dragLabel.reset();
        repaint();
    }
    if (finishedDrag == Drag::Move || finishedDrag == Drag::Resize)
        updateRows();   // with Fold, a note may have moved to a row that wasn't shown
    if (finishedDrag == Drag::Select)
    {
        if (marquee)
        {
            updateMarquee(e);
            marquee.reset();
            repaint();
        }
        else if (gridArea().contains(e.getPosition()))
            showNoteMenu(e);
        selectionBeforeDrag.clear();
    }
    else if (finishedDrag != Drag::None)
        undo().beginNewTransaction();
}

void PianoRoll::mouseDoubleClick(const juce::MouseEvent& e)
{
    if (e.mods.isPopupMenu() || !gridArea().contains(e.getPosition()))
        return;
    bool edge = false;
    if (auto* note = noteAt(e.position, edge))
    {
        selected = { note->state };
        deleteNotes();
    }
}

void PianoRoll::showNoteMenu(const juce::MouseEvent& e)
{
    auto* mc = clip();
    if (mc == nullptr)
        return;
    bool edge = false;
    if (auto* note = noteAt(e.position, edge))
    {
        if (e.mods.isShiftDown())
        {
            if (isSelected(note->state))
                std::erase(selected, note->state);
            else
                selected.push_back(note->state);
        }
        else if (!isSelected(note->state))
            selected = { note->state };
    }

    const double beat = editBeat(e.position.x, e.mods);
    insertionBeat = beat;
    updateSelectionControls();
    repaint();

    juce::PopupMenu menu;
    menu.addItem(1, "Copy Notes", !selected.empty());
    menu.addItem(2, "Paste Notes Here", canPasteAt(beat));
    if (!clipboard.empty() && !canPasteAt(beat))
        menu.addItem(6, "Copied notes do not fit here", false);
    menu.addSeparator();
    menu.addItem(3, "Quantize to " + subdivision.getText(), !selected.empty());
    menu.addItem(4, "Delete Selected Notes", !selected.empty());
    menu.addItem(5, "Select All Notes");

    auto clipState = mc->state;
    menu.showMenuAsync({}, [safe = juce::Component::SafePointer<PianoRoll>(this), beat, clipState](int result)
    {
        if (!safe || safe->clip() == nullptr || safe->clip()->state != clipState)
            return;
        switch (result)
        {
            case 1: safe->copyNotes(); break;
            case 2: safe->pasteNotes(beat); break;
            case 3: safe->quantizeNotes(); break;
            case 4: safe->deleteNotes(); break;
            case 5: safe->selectAllNotes(); break;
            default: break;
        }
    });
}

void PianoRoll::selectAllNotes()
{
    selected.clear();
    if (auto* mc = clip())
    {
        const auto beats = clipBeats();
        for (auto* note : mc->getSequence().getNotes())
            if (note->getStartBeat().inBeats() < beats.getEnd() && note->getEndBeat().inBeats() > beats.getStart())
                selected.push_back(note->state);
    }
    updateSelectionControls();
    repaint();
}

juce::Range<double> PianoRoll::selectedBeatRange() const
{
    auto* mc = clip();
    if (mc == nullptr)
        return {};
    auto start = std::numeric_limits<double>::infinity();
    auto end = -std::numeric_limits<double>::infinity();
    for (const auto& state : selected)
        if (auto* note = mc->getSequence().getNoteFor(state))
        {
            start = juce::jmin(start, note->getStartBeat().inBeats());
            end = juce::jmax(end, note->getEndBeat().inBeats());
        }
    return start <= end ? juce::Range<double>(start, end) : juce::Range<double>();
}

std::vector<juce::ValueTree> PianoRoll::copySelectedNotes(double origin) const
{
    std::vector<juce::ValueTree> copies;
    if (auto* mc = clip())
        for (const auto& state : selected)
            if (auto* note = mc->getSequence().getNoteFor(state))
            {
                const auto relative = te::BeatPosition::fromBeats(note->getStartBeat().inBeats() - origin);
                copies.push_back(te::MidiNote::createNote(*note, relative, note->getLengthBeats()));
            }
    return copies;
}

void PianoRoll::copyNotes()
{
    auto copies = copySelectedNotes(selectedBeatRange().getStart());
    if (!copies.empty())
        clipboard = std::move(copies);
}

bool PianoRoll::canDuplicateNotes() const
{
    const auto selection = selectedBeatRange();
    return !selection.isEmpty() && selection.getEnd() + selection.getLength() <= clipBeats().getEnd() + epsilon;
}

void PianoRoll::nudgeNotes(double beats, int semitones)
{
    auto* mc = clip();
    const auto selection = selectedBeatRange();
    if (mc == nullptr || selection.isEmpty())
        return;
    const auto visible = clipBeats();
    const bool movingInTime = std::abs(beats) > epsilon;
    if (movingInTime && (selection.getStart() + beats < visible.getStart() - epsilon
                   || selection.getEnd() + beats > visible.getEnd() + epsilon))
        return;
    // With a scale chosen, a semitone up or down means the next note of the scale.
    const auto pitchFor = [&](int pitch) { return key.isSet() && std::abs(semitones) == 1 ? key.step(pitch, semitones) : pitch + semitones; };
    if (semitones != 0)
        for (const auto& state : selected)
            if (auto* note = mc->getSequence().getNoteFor(state))
                if (!juce::isPositiveAndBelow(pitchFor(note->getNoteNumber()), 128))
                    return;

    undo().beginNewTransaction("Move notes");
    for (const auto& state : selected)
        if (auto* note = mc->getSequence().getNoteFor(state))
        {
            if (movingInTime)
                note->setStartAndLength(note->getStartBeat() + te::BeatDuration::fromBeats(beats),
                                        note->getLengthBeats(), &undo());
            if (semitones != 0)
                note->setNoteNumber(pitchFor(note->getNoteNumber()), &undo());
        }
    undo().beginNewTransaction();
    project.markDirty();
    repaint();
}

double PianoRoll::latestPasteBeat() const
{
    double length = 0;
    for (const auto& state : clipboard)
        length = juce::jmax(length, te::MidiNote(state).getEndBeat().inBeats());
    return clipBeats().getEnd() - length;
}

bool PianoRoll::canPasteAt(double beat) const
{
    return !clipboard.empty() && beat >= clipBeats().getStart() - epsilon
        && beat <= latestPasteBeat() + epsilon;
}

double PianoRoll::pasteBeat() const
{
    if (insertionBeat)
        return *insertionBeat;
    const auto visible = clipBeats();
    auto* mc = clip();
    if (mc == nullptr)
        return visible.getStart();
    const auto playhead = engine.toTime(engine.getPosition());
    return mc->getPosition().time.contains(playhead)
        ? visible.clipValue(snap(mc->getContentBeatAtTime(playhead).inBeats(), {}))
        : visible.getStart();
}

void PianoRoll::pasteNotes(double beat)
{
    if (canPasteAt(beat))
        insertNotes(clipboard, beat, "Paste notes");
}

void PianoRoll::insertNotes(const std::vector<juce::ValueTree>& notes, double beat, const juce::String& undoName)
{
    auto* mc = clip();
    if (mc == nullptr || notes.empty())
        return;

    undo().beginNewTransaction(undoName);
    selected.clear();
    for (const auto& state : notes)
    {
        const te::MidiNote original(state);
        const auto start = te::BeatPosition::fromBeats(beat + original.getStartBeat().inBeats());
        const te::MidiNote copy(te::MidiNote::createNote(original, start, original.getLengthBeats()));
        if (auto* inserted = mc->getSequence().addNote(copy, &undo()))
            selected.push_back(inserted->state);
    }
    undo().beginNewTransaction();
    insertionBeat = beat;
    project.markDirty();
    updateSelectionControls();
    repaint();
}

void PianoRoll::deleteNotes()
{
    auto* mc = clip();
    if (mc == nullptr || selected.empty())
        return;
    undo().beginNewTransaction("Delete notes");
    for (const auto& state : selected)
        if (auto* note = mc->getSequence().getNoteFor(state))
            mc->getSequence().removeNote(*note, &undo());
    undo().beginNewTransaction();
    selected.clear();
    project.markDirty();
    updateSelectionControls();
    repaint();
}

void PianoRoll::quantizeNotes()
{
    auto* mc = clip();
    if (mc == nullptr || selected.empty())
        return;

    const double step = gridStep();
    const auto beats = clipBeats();
    const double first = std::ceil((beats.getStart() - epsilon) / step) * step;
    bool changed = false;
    undo().beginNewTransaction("Quantize notes");
    for (const auto& state : selected)
        if (auto* note = mc->getSequence().getNoteFor(state))
        {
            const auto length = note->getLengthBeats();
            const double last = std::floor((beats.getEnd() - length.inBeats() + epsilon) / step) * step;
            if (last < first)
                continue;

            const auto start = te::BeatPosition::fromBeats(juce::jlimit(first, last, snap(note->getStartBeat().inBeats(), {})));
            if (start != note->getStartBeat())
            {
                note->setStartAndLength(start, length, &undo());
                changed = true;
            }
        }
    undo().beginNewTransaction();
    if (changed)
        project.markDirty();
    repaint();
}

bool PianoRoll::keyPressed(const juce::KeyPress& press)
{
    if (const auto* binding = Shortcuts::find(Shortcuts::Context::PianoRoll, press);
        binding != nullptr && binding->context == Shortcuts::Context::PianoRoll)
    {
        performShortcut(binding->command);
        return true;
    }
    return false;
}

void PianoRoll::performShortcut(Shortcuts::Command command)
{
    using namespace Shortcuts;
    if (isExternalArrangerVisible() && command != cmdCloseEditor)
    {
        externalArranger->performShortcut(command);
        return;
    }
    if (engine.getState() == AudioEngine::State::Recording && command != cmdCloseEditor && command != cmdCopy)
        return;
    switch (static_cast<int>(command))
    {
        case cmdSelectAll: selectAllNotes(); break;
        case cmdCopy: copyNotes(); break;
        case cmdPaste: pasteNotesAtCursor(); break;
        case cmdCut: cutNotes(); break;
        case cmdDelete: deleteNotes(); break;
        case cmdQuantize: quantizeNotes(); break;
        case cmdDuplicate:
            if (canDuplicateNotes())
            {
                const auto selection = selectedBeatRange();
                insertNotes(copySelectedNotes(selection.getStart()), selection.getEnd(), "Duplicate notes");
            }
            break;
        case cmdPrevious: nudgeNotes(-gridStep(), 0); break;
        case cmdNext: nudgeNotes(gridStep(), 0); break;
        case cmdPitchUp: nudgeNotes(0, 1); break;
        case cmdPitchDown: nudgeNotes(0, -1); break;
        case cmdOctaveUp: nudgeNotes(0, 12); break;
        case cmdOctaveDown: nudgeNotes(0, -12); break;
        case cmdCloseEditor: if (onClose) onClose(); break;
        default: break;
    }
}

void PianoRoll::paintExpression(juce::Graphics& g, te::MidiClip& midi)
{
    const auto area = expressionArea();
    juce::Graphics::ScopedSaveState restore(g);
    auto wholeLane = area.withLeft(0);
    g.setColour(Theme::laneA);
    g.fillRect(wholeLane);
    g.setColour(Theme::outline);
    g.drawHorizontalLine(area.getY(), 0, static_cast<float>(area.getRight()));
    g.setFont(Theme::font(10));
    g.setColour(Theme::textDim);
    g.drawText("127", wholeLane.removeFromLeft(kKeyboardWidth).removeFromTop(18), juce::Justification::centred);
    g.drawText("0", juce::Rectangle<int>(0, area.getBottom() - 18, kKeyboardWidth, 18), juce::Justification::centred);
    g.reduceClipRegion(area);

    const auto beats = clipBeats();
    auto xAt = [&](double beat) { return xForBeat(beat); };
    const auto bottom = yForValue(0);
    const int cc = controllerNumber();
    if (cc < 0)
    {
        for (int pass = 0; pass < 2; ++pass)
            for (auto* note : midi.getSequence().getNotes())
            {
                const auto start = note->getStartBeat().inBeats();
                if (!beats.contains(start) || isSelected(note->state) != (pass == 1))
                    continue;
                const auto y = yForValue(note->getVelocity());
                g.setColour(pass == 1 ? Theme::accent : Theme::accent.withAlpha(0.55f));
                g.fillRect(xAt(start) - 2.5f, y, 5.0f, juce::jmax(2.0f, bottom - y));
            }
        return;
    }

    float x = static_cast<float>(area.getX()), y = yForValue(te::MidiControllerEvent::getControllerDefautValue(cc) >> 7);
    g.setColour(Theme::solo.withAlpha(0.8f));
    for (auto* event : midi.getSequence().getControllerEvents())
    {
        if (event->getType() != cc)
            continue;
        const double beat = event->getBeatPosition().inBeats();
        if (beat >= beats.getEnd())
            break;
        const auto nextY = yForValue(event->getControllerValue() >> 7);
        if (beat < beats.getStart())
        {
            y = nextY;
            continue;
        }
        const auto nextX = xAt(beat);
        g.drawLine(x, y, nextX, y, 1.25f);
        g.drawLine(nextX, y, nextX, nextY, 1.25f);
        g.fillEllipse(nextX - 3, nextY - 3, 6, 6);
        x = nextX;
        y = nextY;
    }
    g.drawLine(x, y, static_cast<float>(area.getRight()), y, 1.25f);
}

te::MidiControllerEvent* PianoRoll::controllerAt(juce::Point<float> position) const
{
    if (auto* mc = clip())
    {
        const int cc = controllerNumber();
        const auto beats = clipBeats();
        for (auto* event : mc->getSequence().getControllerEvents())
            if (event->getType() == cc && beats.contains(event->getBeatPosition().inBeats())
                && position.getDistanceFrom({ xForBeat(event->getBeatPosition().inBeats()),
                                              yForValue(event->getControllerValue() >> 7) }) <= 7)
                return event;
    }
    return nullptr;
}

void PianoRoll::expressionMouseDown(const juce::MouseEvent& e)
{
    auto* mc = clip();
    if (mc == nullptr)
        return;
    auto& sequence = mc->getSequence();
    const int cc = controllerNumber();
    if (cc < 0)
    {
        if (e.mods.isPopupMenu())
            return;
        te::MidiNote* hit = nullptr;
        float best = std::numeric_limits<float>::infinity();
        for (auto* note : sequence.getNotes())
        {
            const double beat = note->getStartBeat().inBeats();
            const float distance = std::abs(e.position.y - yForValue(note->getVelocity()));
            if (clipBeats().contains(beat) && std::abs(e.position.x - xForBeat(beat)) <= 6 && distance < best)
            {
                hit = note;
                best = distance;
            }
        }
        if (hit == nullptr)
            return;
        if (!isSelected(hit->state))
            selected = { hit->state };
        dragNote = hit->state;
        updateSelectionControls();
        undo().beginNewTransaction("Edit velocity");
        drag = Drag::Velocity;
        velocityDragStartY = e.position.y;
        velocityBeforeDrag.clear();
        for (const auto& state : selected)
            if (auto* note = sequence.getNoteFor(state))
                velocityBeforeDrag.emplace_back(state, note->getVelocity());
        repaint();
        return;
    }

    auto* hit = controllerAt(e.position);
    if (e.mods.isPopupMenu())
    {
        if (hit != nullptr)
        {
            undo().beginNewTransaction("Delete control change");
            sequence.removeControllerEvent(*hit, &undo());
            undo().beginNewTransaction();
            project.markDirty();
            repaint();
        }
        return;
    }

    undo().beginNewTransaction("Edit control change");
    if (hit == nullptr)
    {
        const auto end = clipBeats().getEnd();
        const auto beat = te::BeatPosition::fromBeats(juce::jmin(end - epsilon, editBeat(e.position.x, e.mods)));
        auto* existing = sequence.getControllerEventAt(beat, cc);
        if (existing != nullptr && existing->getBeatPosition() == beat)
        {
            hit = existing;
            hit->setControllerValue(valueAtY(e.position.y) << 7, &undo());
        }
        else
            hit = sequence.addControllerEvent(beat, cc, valueAtY(e.position.y) << 7, &undo());
        project.markDirty();
    }
    if (hit != nullptr)
    {
        dragController = hit->state;
        dragStartBeat = hit->getBeatPosition().inBeats();
        dragDownBeat = beatAtX(e.position.x);
        drag = Drag::Controller;
    }
    repaint();
}

void PianoRoll::editExpression(const juce::MouseEvent& e)
{
    auto* mc = clip();
    if (mc == nullptr)
        return;
    auto& sequence = mc->getSequence();
    if (drag == Drag::Velocity)
    {
        const auto delta = velocityDragStartY - e.position.y;
        const int amount = juce::roundToInt(delta * 127 / static_cast<float>(juce::jmax(1, expressionArea().reduced(0, 6).getHeight())));
        for (const auto& [state, velocity] : velocityBeforeDrag)
            if (auto* note = sequence.getNoteFor(state))
                note->setVelocity(juce::jlimit(1, 127, velocity + amount), &undo());
        if (auto* note = sequence.getNoteFor(dragNote))
        {
            juce::String detail = noteName(note->getNoteNumber());
            if (velocityBeforeDrag.size() > 1)
                detail << " and " << juce::String((int) velocityBeforeDrag.size() - 1) << " more";
            setDragLabel("Velocity " + juce::String(note->getVelocity()), detail, e.position);
        }
    }
    else
    {
        for (auto* point : sequence.getControllerEvents())
            if (point->state == dragController)
            {
                const auto visible = clipBeats();
                const auto beat = te::BeatPosition::fromBeats(juce::jlimit(visible.getStart(), visible.getEnd() - epsilon,
                    snap(dragStartBeat + beatAtX(e.position.x) - dragDownBeat, e.mods)));
                auto* existing = sequence.getControllerEventAt(beat, point->getType());
                point->setControllerValue(valueAtY(e.position.y) << 7, &undo());
                if (existing == nullptr || existing == point || existing->getBeatPosition() != beat)
                    point->setBeatPosition(beat, &undo());
                setDragLabel("CC " + juce::String(point->getType()) + ": " + juce::String(point->getControllerValue() >> 7),
                             "at " + positionText(point->getBeatPosition().inBeats()), e.position);
                break;
            }
    }
    project.markDirty();
    repaint();
}

void PianoRoll::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    // As in the arrangement: Cmd zooms in time (over the keyboard, the rows' height); Shift scrolls sideways.
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        if (keyboardArea().contains(e.getPosition()))
            zoomRows(e.position.y, wheelZoom(wheel));
        else
            zoomTime(e.position.x, wheelZoom(wheel));
        return;
    }
    double dx = wheel.deltaX, dy = wheel.deltaY;
    if (e.mods.isShiftDown() && std::abs(dx) < 0.0001)
        std::swap(dx, dy);
    if (std::abs(dx) > 0.0001 && zoomed)
    {
        const auto view = viewBeats();
        setViewBeats(view.getStart() - dx * 400.0 * view.getLength() / juce::jmax(1, gridArea().getWidth()), view.getLength());
    }
    if (std::abs(dy) > 0.0001)
    {
        const int step = (int) std::round(dy * 300.0 / rowHeight);
        scrollRows(topRow - (step != 0 ? step : (dy > 0 ? 1 : -1)));
    }
}

void PianoRoll::mouseMagnify(const juce::MouseEvent& e, float scale)
{
    zoomTime(e.position.x, 1.0 / juce::jmax(0.1f, scale));
}
