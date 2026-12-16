#include "ArrangeView.h"
#include "LyricEditorWindow.h"

ArrangeView::ArrangeView(AudioEngine& e, Project& p)
    : engine(e), project(p), ruler(e, p, view), lanes(e, p, view)
{
    addAndMakeVisible(ruler);
    addAndMakeVisible(songwriting);
    songwriting.setTooltip("Show or hide chords and lyrics");
    songwriting.onClick = [this] { showSongwriting(!ruler.isSongwritingExpanded()); };
    addChildComponent(chordPreview);
    chordPreview.setTooltip("Play a short chord when you click its symbol");
    chordPreview.setClickingTogglesState(true);
    chordPreview.onClick = [this]
    {
        const bool enabled = chordPreview.getToggleState();
        engine.setChordPreviewEnabled(enabled);
        chordPreview.setButtonText(enabled ? "Preview on" : "Preview off");
    };
    lyricEditor.setTooltip("Edit song details, chords and lyrics on a bar grid");
    lyricEditor.onClick = [this] { showLyricEditor(); };
    addChildComponent(lyricEditor);
    addAndMakeVisible(lanes);
    addAndMakeVisible(headerColumn);
    headerColumn.setInterceptsMouseClicks(false, true);

    for (int t = 0; t < kNumTracks; ++t)
    {
        headers[(size_t) t] = std::make_unique<TrackHeader>(e, p, t);
        headers[(size_t) t]->onChanged = [this] { lanes.repaint(); };
        headers[(size_t) t]->onClicked = [this, t] { selectTrack(t); };
        headers[(size_t) t]->onOpenExternal = [this, t](TrackHeader::ExternalPage page) { if (onOpenExternal) onOpenExternal(t, page); };
        headers[(size_t) t]->onShowMidiSettings = [this] { if (onShowMidiSettings) onShowMidiSettings(); };
        headerColumn.addAndMakeVisible(*headers[(size_t) t]);
    }

    ruler.onViewChanged = [this] { viewChanged(); };
    ruler.onPunchChanged = [this] { lanes.repaint(); };
    lanes.onViewChanged = [this] { viewChanged(); };
    lanes.onTrackClicked = [this](int t) { selectTrack(t); };

    hScroll.onScroll = [this](double start) { view.viewStart = start; viewChanged(); };
    hScroll.onZoom = [this](double start, double visible)
    {
        view.samplesPerPixel = juce::jlimit(TimelineView::kMinSamplesPerPixel, TimelineView::kMaxSamplesPerPixel,
                                            visible / juce::jmax(1, lanes.getWidth()));
        view.viewStart = start;
        viewChanged();
    };
    hScroll.onFit = [this] { zoomToFit(); };
    hScroll.onDragEnd = [this] { viewChanged(); };
    addAndMakeVisible(hScroll);

    // The vertical bar works in pixels at the default track height, so zooming doesn't
    // change its total: its handles zoom the tracks' height.
    const auto atDefault = [this] { return (double) TrackLanes::kTrackHeight / lanes.rowHeight; };
    vScroll.onScroll = [this, atDefault](double start) { lanes.scrollY = juce::roundToInt(start / atDefault()); viewChanged(); };
    vScroll.onZoom = [this](double start, double visible)
    {
        const double rowHeight = (double) TrackLanes::kTrackHeight * juce::jmax(1, lanes.getHeight()) / juce::jmax(1.0, visible);
        setTrackHeight(juce::roundToInt(rowHeight), start * rowHeight / TrackLanes::kTrackHeight);
    };
    vScroll.onFit = [this] { fitTracks(); };
    vScroll.onDragEnd = [this] { viewChanged(); };
    addAndMakeVisible(vScroll);
    lyricScroll.addListener(this);
    lyricScroll.setSingleStepSize(1);
    lyricScroll.setWantsKeyboardFocus(false);
    addChildComponent(lyricScroll);
    selectTrack(0);
}

ArrangeView::~ArrangeView()
{
    lyricScroll.removeListener(this);
}

void ArrangeView::showLyricEditor()
{
    if (lyricWindow == nullptr)
    {
        const auto anchor = lyricEditor.getScreenBounds().withBottom(ruler.getScreenBounds().getBottom());
        lyricWindow = std::make_unique<LyricEditorWindow>(project, anchor);
    }
    lyricWindow->refreshProject();
    lyricWindow->setVisible(true);
    lyricWindow->toFront(true);
}

void ArrangeView::selectTrack(int t)
{
    selectedTrack = t;
    updateEditTargets();
}

void ArrangeView::updateEditTargets()
{
    std::array<bool, kNumTracks> targets {};
    const auto& selection = lanes.getSelection();
    if (selection.empty())
        targets[(size_t) selectedTrack] = true;
    else
    {
        const auto& tracks = project.getArrangement().tracks;
        for (int t = 0; t < kNumTracks; ++t)
            for (auto& c : tracks[(size_t) t])
                if (selection.count(c.id) != 0)
                {
                    targets[(size_t) t] = true;
                    break;
                }
    }

    for (int t = 0; t < kNumTracks; ++t)
        headers[(size_t) t]->setSelected(targets[(size_t) t]);
    lanes.setEditTargets(targets);
}

void ArrangeView::paint(juce::Graphics& g)
{
    g.fillAll(Theme::bg);
    auto corner = juce::Rectangle<int>(0, 0, kHeaderWidth, ruler.timelineHeight());
    g.setColour(Theme::panel);
    g.fillRect(corner);
    g.setColour(Theme::textDim);
    g.setFont(Theme::font(11.0f, true));
    g.drawText("TRACKS", corner.withHeight(34).reduced(10, 0), juce::Justification::centredLeft, false);
    if (ruler.isSongwritingExpanded())
    {
        g.drawText("Chords", 10, Ruler::baseHeight, 90, Ruler::chordHeight, juce::Justification::centredLeft);
        g.drawText("Lyrics", 10, Ruler::baseHeight + Ruler::chordHeight, 90, Ruler::lyricRowHeight,
                   juce::Justification::centredLeft);
    }
    g.setColour(Theme::outline);
    g.drawHorizontalLine(ruler.timelineHeight() - 1, 0.0f, (float) kHeaderWidth);
}

void ArrangeView::resized()
{
    viewChanged();
}

void ArrangeView::viewChanged()
{
    view.viewStart = juce::jmax(0.0, view.viewStart);
    auto r = getLocalBounds();
    auto bottom = r.removeFromBottom(ZoomScrollBar::kHeight);
    const int lyricHeight = r.getHeight() - Ruler::baseHeight - Ruler::chordHeight - 144;
    ruler.layoutLyrics(r.getWidth() - kHeaderWidth - 12, juce::jmax(1, lyricHeight / Ruler::lyricRowHeight));
    const int visibleRows = ruler.getVisibleLyricRows();
    lyricScroll.setVisible(ruler.isSongwritingExpanded() && ruler.getLyricRowCount() > visibleRows);
    lyricScroll.setBounds(kHeaderWidth - 16, Ruler::baseHeight + Ruler::chordHeight + 2, 10,
                          visibleRows * Ruler::lyricRowHeight - 4);
    lyricScroll.setRangeLimits(0, ruler.getLyricRowCount(), juce::dontSendNotification);
    lyricScroll.setCurrentRange(ruler.getFirstLyricRow(), visibleRows, juce::dontSendNotification);
    vScroll.setBounds(r.removeFromRight(ZoomScrollBar::kHeight).withTrimmedTop(ruler.timelineHeight()));
    bottom.removeFromLeft(kHeaderWidth);
    bottom.removeFromRight(ZoomScrollBar::kHeight);
    hScroll.setBounds(bottom);

    auto top = r.removeFromTop(ruler.timelineHeight());
    top.removeFromLeft(kHeaderWidth);
    ruler.setBounds(top);
    songwriting.setBounds(10, 34, kHeaderWidth - 20, Ruler::baseHeight - 34);
    chordPreview.setBounds(kHeaderWidth - 119, Ruler::baseHeight + 3, 95, Ruler::chordHeight - 6);
    lyricEditor.setBounds(kHeaderWidth - 119, Ruler::baseHeight + Ruler::chordHeight + 2, 95, Ruler::lyricRowHeight - 4);

    headerColumn.setBounds(r.removeFromLeft(kHeaderWidth));
    lanes.setBounds(r);

    const int maxScrollY = juce::jmax(0, lanes.getContentHeight() - lanes.getHeight());
    lanes.scrollY = juce::jlimit(0, maxScrollY, lanes.scrollY);
    const double sr = engine.getSampleRate();
    const double visible = view.samplesPerPixel * juce::jmax(1, lanes.getWidth());
    const double contentEnd = juce::jmax((double) contentEndSample() + sr * 30.0,
                                         view.viewStart + visible, sr * 120.0);
    hScroll.setVisibleLimits(TimelineView::kMinSamplesPerPixel * juce::jmax(1, lanes.getWidth()),
                             TimelineView::kMaxSamplesPerPixel * juce::jmax(1, lanes.getWidth()));
    hScroll.setRange(contentEnd, view.viewStart, visible);
    const double toDefault = (double) TrackLanes::kTrackHeight / lanes.rowHeight;
    const double shownHeight = juce::jmax(1, lanes.getHeight()) * toDefault;
    vScroll.setVisibleLimits(juce::jmax(1, lanes.getHeight()) * (double) TrackLanes::kTrackHeight / TrackLanes::kMaxTrackHeight,
                             juce::jmax(1, lanes.getHeight()) * (double) TrackLanes::kTrackHeight / TrackLanes::kMinTrackHeight);
    vScroll.setRange(juce::jmax(lanes.getContentHeight() * toDefault, lanes.scrollY * toDefault + shownHeight),
                     lanes.scrollY * toDefault, shownHeight);

    layoutHeaders();
    lanes.tickPlayhead();
    ruler.repaint();
    lanes.repaint();
    repaint(0, 0, kHeaderWidth, ruler.timelineHeight());
}

void ArrangeView::setTrackHeight(int rowHeight, double scrollY)
{
    lanes.rowHeight = juce::jlimit(TrackLanes::kMinTrackHeight, TrackLanes::kMaxTrackHeight, rowHeight);
    lanes.scrollY = juce::roundToInt(scrollY);
    viewChanged();
}

void ArrangeView::fitTracks()
{
    int rows = 0;
    for (int t = 0; t < kNumTracks; ++t)
        rows += engine.areLanesOpen(t) ? 2 : 1;
    setTrackHeight(lanes.getHeight() / juce::jmax(1, rows), 0.0);
}

void ArrangeView::layoutHeaders()
{
    for (int t = 0; t < kNumTracks; ++t)
        headers[(size_t) t]->setRowHeight(lanes.rowHeight);
    for (int t = 0; t < kNumTracks; ++t)
        headers[(size_t) t]->setBounds(0, lanes.trackTop(t) - lanes.scrollY, kHeaderWidth, lanes.trackHeight(t));
}

void ArrangeView::scrollBarMoved(juce::ScrollBar* sb, double newRangeStart)
{
    if (sb == &lyricScroll)
        ruler.setFirstLyricRow(juce::roundToInt(newRangeStart));
}

void ArrangeView::projectChanged()
{
    if (lyricWindow != nullptr)
        lyricWindow->refreshProject();
    lanes.pruneSelection();
    for (auto& h : headers)
        h->refresh();
    viewChanged();
}

void ArrangeView::zoom(double factor)
{
    // Zoom around the playhead if it's on screen, otherwise around the centre.
    float anchor = view.xFor(engine.getPosition());
    if (anchor < 0.0f || anchor > (float) lanes.getWidth())
        anchor = (float) lanes.getWidth() * 0.5f;
    view.zoomAround(anchor, factor);
    viewChanged();
}

juce::int64 ArrangeView::contentEndSample() const
{
    auto end = juce::jmax(engine.toSamples(project.getEdit().getLength()), project.songNotesEnd());
    if (auto* sections = project.getEdit().getArrangerTrack())
        for (auto* clip : sections->getClips())
            end = juce::jmax(end, engine.toSamples(clip->getPosition().getEnd()));
    return end;
}

void ArrangeView::zoomToFit()
{
    const auto end = contentEndSample();
    const double length = end > 0 ? (double) end * 1.05 : engine.getSampleRate() * 60.0;
    view.samplesPerPixel = juce::jlimit(TimelineView::kMinSamplesPerPixel, TimelineView::kMaxSamplesPerPixel, length / juce::jmax(100, lanes.getWidth()));
    view.viewStart = 0.0;
    viewChanged();
}

void ArrangeView::setInputs(const std::vector<AudioEngine::Input>& inputs)
{
    for (auto& h : headers)
        h->setInputs(inputs);
}

void ArrangeView::tick()
{
    for (auto& h : headers)
        h->refresh();
    updateEditTargets();

    // Automation lanes opened or closed (the A button, a lane menu, undo): lay out again.
    if (const int height = lanes.getContentHeight(); height != laidOutHeight)
    {
        laidOutHeight = height;
        resized();
    }

    if (engine.getState() != AudioEngine::State::Stopped)
    {
        // Page the view along with the playhead.
        const float x = view.xFor(engine.getPosition());
        const float w = (float) lanes.getWidth();
        if (x > w - 30.0f || x < 0.0f)
        {
            view.viewStart = juce::jmax(0.0, (double) engine.getPosition() - (double) w * 0.1 * view.samplesPerPixel);
            viewChanged();
            return;
        }
    }

    ruler.repaint();
    lanes.tickPlayhead();
}

void ArrangeView::mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails& wheel)
{
    // Wheel over the track headers scrolls the tracks vertically.
    lanes.scrollY -= (int) std::round(wheel.deltaY * 300.0);
    viewChanged();
}

void ArrangeView::showSongwriting(bool show)
{
    ruler.setSongwritingExpanded(show);
    songwriting.setToggleState(show, juce::dontSendNotification);
    songwriting.setButtonText(show ? "Hide songwriting" : "Show songwriting");
    chordPreview.setVisible(show);
    lyricEditor.setVisible(show);
    viewChanged();
}
