#include "TrackLanes.h"
#include "AutomationMenus.h"
#include "DrumSequencer.h"
#include "../Audio/DrumSampler.h"
#include "Ruler.h"

TrackLanes::TrackLanes(AudioEngine& e, Project& p, TimelineView& v) : engine(e), project(p), view(v)
{
    playheadSample = engine.getPosition();
    setWantsKeyboardFocus(false);
}

void TrackLanes::selectAll()
{
    selection.clear();
    for (auto& lane : project.getArrangement().tracks)
        for (auto& c : lane)
            selection.insert(c.id);
    repaint();
}

void TrackLanes::pruneSelection()
{
    const auto& arr = project.getArrangement();
    for (auto it = selection.begin(); it != selection.end();)
        it = arr.findClip(*it) == nullptr ? selection.erase(it) : std::next(it);
}

juce::int64 TrackLanes::snapped(juce::int64 s, const juce::ModifierKeys& mods) const
{
    if (!view.snapOn || mods.isCommandDown())
        return s;
    return Grid::make(engine, view).snap(s);
}

int TrackLanes::trackHeight(int track) const
{
    return rowHeight * (engine.areLanesOpen(track) ? 2 : 1);
}

int TrackLanes::trackTop(int track) const
{
    int y = 0;
    for (int t = 0; t < track; ++t)
        y += trackHeight(t);
    return y;
}

int TrackLanes::getContentHeight() const { return trackTop(kNumTracks); }

int TrackLanes::trackAtY(float y) const
{
    const float content = y + (float) scrollY;
    int top = 0;
    for (int t = 0; t < kNumTracks; ++t)
    {
        top += trackHeight(t);
        if (content < (float) top)
            return t;
    }
    return kNumTracks - 1;
}

int TrackLanes::laneAtY(int track, float y) const
{
    if (!engine.areLanesOpen(track))
        return -1;
    const float inTrack = y + (float) scrollY - (float) trackTop(track) - (float) rowHeight;
    return inTrack < 0.0f ? -1 : engine.getShownLane(track);
}

juce::Rectangle<float> TrackLanes::clipRect(const Clip& c, int track) const
{
    const float x0 = view.xFor(c.start);
    const float x1 = view.xFor(c.end());
    const float y = (float) (trackTop(track) - scrollY) + 3.0f;
    return { x0, y, juce::jmax(1.0f, x1 - x0), (float) rowHeight - 6.0f };
}

TrackLanes::Hit TrackLanes::findHit(juce::Point<float> p) const
{
    Hit hit;
    hit.track = trackAtY(p.y);
    const auto& arr = project.getArrangement();

    for (auto& c : arr.tracks[(size_t) hit.track])
    {
        auto r = clipRect(c, hit.track);
        if (!r.contains(p))
            continue;

        hit.clipId = c.id;
        const float edge = juce::jmin(6.0f, r.getWidth() / 4.0f);
        const float fadeInX = view.xFor(c.start + c.fadeIn);
        const float fadeOutX = view.xFor(c.end() - c.fadeOut);

        if (!c.midi && p.y < r.getY() + 12.0f && std::abs(p.x - fadeInX) <= 6.0f && p.x < r.getCentreX())
            hit.zone = Zone::FadeIn;
        else if (!c.midi && p.y < r.getY() + 12.0f && std::abs(p.x - fadeOutX) <= 6.0f && p.x > r.getCentreX())
            hit.zone = Zone::FadeOut;
        else if (p.x < r.getX() + edge)
            hit.zone = Zone::TrimStart;
        else if (p.x > r.getRight() - edge)
            hit.zone = Zone::TrimEnd;
        else
            hit.zone = Zone::Body;
        return hit;
    }
    return hit;
}

//==============================================================================
void TrackLanes::tickPlayhead()
{
    const auto old = view.xFor(playheadSample);
    playheadSample = engine.getPosition();
    const auto next = view.xFor(playheadSample);
    const bool recording = engine.getState() == AudioEngine::State::Recording;
    const auto pin = engine.punchIn.load(), pout = engine.punchOut.load();
    const auto range = engine.getRangeMode();
    if (recording || wasRecording || pin != lastIn || pout != lastOut || range != lastRange)
        repaint();
    else
    {
        // Use the same clock snapshot for invalidation and paint. Otherwise
        // a moving transport can leave a trail between timer and paint calls.
        if ((int) old != (int) next)
            for (const float x : { old, next })
                if (x >= -1.f && x <= (float) getWidth() + 1.f)
                    repaint((int) x - 1, 0, 3, getHeight());
        for (int t = 0; t < kNumTracks; ++t)
            if (engine.areLanesOpen(t))
                repaint(laneArea(t).getSmallestIntegerContainer());
    }
    wasRecording = recording;
    lastIn = pin;
    lastOut = pout;
    lastRange = range;
}

void TrackLanes::paint(juce::Graphics& g)
{
    const auto width = (float) getWidth();
    const auto& arr = preview ? *preview : project.getArrangement();
    const auto dirty = g.getClipBounds().toFloat().expanded(2.0f);

    // Lanes
    for (int t = 0; t < kNumTracks; ++t)
    {
        const float y = (float) (trackTop(t) - scrollY);
        auto lane = juce::Rectangle<float>(0.0f, y, width, (float) trackHeight(t));
        g.setColour(t % 2 == 0 ? Theme::laneA : Theme::laneB);
        g.fillRect(lane);
        if (editTargets[(size_t) t])
        {
            g.setColour(Theme::accent.withAlpha(0.07f));
            g.fillRect(lane);
        }
        if (engine.getTrack(t).armed.load())
        {
            g.setColour(Theme::record.withAlpha(0.06f));
            g.fillRect(lane);
        }
        g.setColour(Theme::bg);
        g.drawHorizontalLine((int) lane.getBottom() - 1, 0.0f, width);
    }

    const float contentBottom = (float) (getContentHeight() - scrollY);
    paintGrid(g, 0.0f, contentBottom);

    // Punch range overlay
    const auto pin = engine.punchIn.load(), pout = engine.punchOut.load();
    if (pout > pin)
    {
        auto r = juce::Rectangle<float>(view.xFor(pin), 0.0f, view.xFor(pout) - view.xFor(pin), contentBottom);
        const auto mode = engine.getRangeMode();
        const bool on = mode != AudioEngine::RangeMode::Off;
        const auto colour = mode == AudioEngine::RangeMode::Loop ? Theme::monitor : Theme::record;
        g.setColour(colour.withAlpha(on ? 0.08f : 0.03f));
        g.fillRect(r);
        g.setColour(colour.withAlpha(on ? 0.5f : 0.15f));
        g.drawVerticalLine((int) r.getX(), 0.0f, contentBottom);
        g.drawVerticalLine((int) r.getRight(), 0.0f, contentBottom);
    }

    // An external track's channels: every channel's clips as a thin stripe in its colour, so
    // the lane shows the whole part; the selected channel's clips are drawn over them to edit.
    for (int t = 0; t < kNumTracks; ++t)
        if (engine.isExternalTrack(t))
        {
            const auto& channels = project.getExternalLanes(t);
            const float top = (float) (trackTop(t) - scrollY) + 3.0f, height = (float) rowHeight - 6.0f;
            const float stripe = height / (float) juce::jmax(1, channels.laneCount());
            for (int lane = 0; lane < channels.laneCount(); ++lane)
                for (auto& c : channels.tracks[(size_t) lane])
                {
                    const float x0 = view.xFor(c.start), x1 = view.xFor(c.end());
                    if (x1 < 0.0f || x0 > width)
                        continue;
                    g.setColour(Theme::midiChannel(lane + 1).withAlpha(0.55f));
                    g.fillRect(juce::Rectangle<float>(x0, top + (float) lane * stripe, juce::jmax(1.0f, x1 - x0),
                                                      juce::jmax(1.0f, stripe - 0.5f)));
                }
        }

    // Clips
    for (int t = 0; t < kNumTracks; ++t)
        for (auto& c : arr.tracks[(size_t) t])
        {
            auto r = clipRect(c, t);
            if (!dirty.intersects(r))
                continue;
            const bool selected = previewCopies.empty() ? selection.count(c.id) > 0 : previewCopies.count(c.id) > 0;
            paintClip(g, c, t, selected, hover.clipId == c.id && !dragActive);

            if (auto button = dragActive ? juce::Rectangle<float>() : duplicateButton(c, t); !button.isEmpty())
            {
                const bool lit = hoverDuplicate && hover.clipId == c.id;
                g.setColour(lit ? Theme::text : Theme::panel.withAlpha(0.85f));
                g.fillRoundedRectangle(button, 3.0f);
                g.setColour(lit ? Theme::panel : Theme::text);
                const auto centre = button.getCentre();
                g.fillRect(juce::Rectangle<float>(8.0f, 1.6f).withCentre(centre));
                g.fillRect(juce::Rectangle<float>(1.6f, 8.0f).withCentre(centre));
            }
        }

    paintLiveTakes(g);

    if (marquee)
    {
        g.setColour(Theme::accent.withAlpha(0.12f));
        g.fillRect(*marquee);
        g.setColour(Theme::accent.withAlpha(0.8f));
        g.drawRect(*marquee, 1.0f);
    }

    for (int t = 0; t < kNumTracks; ++t)
        if (engine.areLanesOpen(t))
            paintLane(g, t, engine.getShownLane(t));

    if (midiDropPreview)
    {
        Clip shape;
        shape.start = engine.toSamples(midiDropPreview->range.getStart());
        shape.length = engine.toSamples(midiDropPreview->range.getEnd()) - shape.start;
        const auto bounds = clipRect(shape, midiDropPreview->track);
        g.setColour(Theme::accent.withAlpha(0.3f));
        g.fillRoundedRectangle(bounds, 4);
        g.setColour(Theme::accent);
        g.drawRoundedRectangle(bounds, 4, 1);
        g.setColour(Theme::text);
        g.setFont(Theme::font(13, true));
        g.drawText(midiDropPreview->name, bounds.reduced(6, 2), juce::Justification::centredLeft, true);
    }

    if (arr.isEmpty() && !midiDropPreview && engine.getState() != AudioEngine::State::Recording)
    {
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(14.0f));
        g.drawText("Arm a track (R) and press Record, or drop audio files here",
                   getLocalBounds().withHeight(juce::jmin(getHeight(), getContentHeight() - scrollY)),
                   juce::Justification::centred, false);
    }

    // Playhead
    const float px = view.xFor(playheadSample);
    if (px >= 0.0f && px <= width)
    {
        g.setColour(engine.getState() == AudioEngine::State::Recording ? Theme::record : Theme::playhead);
        g.drawVerticalLine((int) px, 0.0f, contentBottom);
    }
}

void TrackLanes::paintGrid(juce::Graphics& g, float top, float bottom)
{
    const auto grid = Grid::make(engine, view);
    const double first = std::floor(view.viewStart / grid.step) * grid.step;
    const double last = (double) view.sampleAt((float) getWidth());
    const double spBar = grid.samplesPerBar();

    for (double s = juce::jmax(0.0, first); s <= last; s += grid.step)
    {
        const bool isBar = std::fmod(s + 0.5, spBar) < 1.0;
        const bool isBeat = std::fmod(s + 0.5, grid.samplesPerBeat) < 1.0;
        g.setColour(isBar ? Theme::gridBar : isBeat ? Theme::gridBeat : Theme::gridBeat.withAlpha(0.5f));
        g.drawVerticalLine((int) view.xFor((juce::int64) s), top, bottom);
    }
}

te::SmartThumbnail& TrackLanes::thumbnailFor(const juce::File& file)
{
    auto& thumb = thumbnails[file.getFullPathName()];
    if (thumb == nullptr)
        thumb = std::make_unique<te::SmartThumbnail>(engine.getTracktion(), te::AudioFile(engine.getTracktion(), file),
                                                     *this, engine.getEdit());
    return *thumb;
}

juce::Rectangle<float> TrackLanes::takeControl(const Clip& c, int track) const
{
    if (c.takes.size() < 2 || !selection.count(c.id))
        return {};
    auto header = clipRect(c, track).withHeight(14).getIntersection(getLocalBounds().toFloat());
    if (header.getWidth() < 110)
        return {};
    return header.withTrimmedRight(8).removeFromRight(92);
}

juce::Rectangle<float> TrackLanes::duplicateButton(const Clip& c, int track) const
{
    if (hover.clipId != c.id && selection.count(c.id) == 0)
        return {};
    // In the visible part of the clip, so a clip running off the right still shows it.
    const auto r = clipRect(c, track).getIntersection(getLocalBounds().toFloat());
    if (r.getWidth() < 40.0f || r.getHeight() < 36.0f)
        return {};
    // Clear of the trim edge (the last 6 pixels).
    return juce::Rectangle<float>(16.0f, 16.0f).withPosition(r.getRight() - 8.0f - 16.0f, r.getBottom() - 4.0f - 16.0f);
}

void TrackLanes::paintClip(juce::Graphics& g, const Clip& c, int track, bool selected, bool hovered)
{
    auto r = clipRect(c, track);
    const auto base = juce::Colour(engine.getTrack(track).colour);

    g.setColour(base.withAlpha(0.22f));
    g.fillRoundedRectangle(r, 4.0f);

    auto header = r.withHeight(14.0f);
    g.setColour(base.withAlpha(0.55f));
    g.fillRoundedRectangle(header, 4.0f);
    g.fillRect(header.withTop(header.getY() + 7.0f));

    if (r.getWidth() > 40.0f)
    {
        g.setColour(juce::Colours::black.withAlpha(0.75f));
        g.setFont(Theme::font(10.0f, true));
        g.drawText(c.midi ? (c.midiState.hasProperty(te::IDs::name) ? c.midiState[te::IDs::name].toString() : juce::String("MIDI"))
                          : c.file.getFileNameWithoutExtension(),
                   header.reduced(5.0f, 0.0f).withX(juce::jmax(header.getX() + 5.0f, 2.0f)),
                   juce::Justification::centredLeft, true);
    }

    auto control = takeControl(c, track);
    if (!control.isEmpty())
    {
        g.setColour(Theme::panel);
        g.fillRoundedRectangle(control, 3);
        g.setColour(Theme::text);
        g.drawText("<  Take " + juce::String(c.activeTake + 1) + " of " + juce::String(c.takes.size()) + "  >",
                   control, juce::Justification::centred);
    }
    auto waveArea = r.withTrimmedTop(15.0f).reduced(0.0f, 2.0f);
    if (c.midi)
    {
        paintNotes(g, c, waveArea.reduced(0.0f, 2.0f), base.brighter(0.5f));
        g.setColour(selected ? Theme::text : base.withAlpha(0.7f));
        g.drawRoundedRectangle(r, 4.0f, selected ? 1.6f : 1.0f);
        return;
    }

    // Waveform: only the visible part of the clip, mapped to the matching part of the file.
    const auto visible = waveArea.getIntersection(g.getClipBounds().expanded(1).getIntersection(getLocalBounds()).toFloat());
    if (visible.getWidth() >= 1.0f && c.file.existsAsFile())
    {
        const double sr = engine.getSampleRate();
        auto sourceTime = [&](float x)
        {
            const auto s = juce::jlimit<juce::int64>(c.start, c.end(), view.sampleAt(x));
            return (double) (c.sourceOffset + (s - c.start)) / sr;
        };
        auto& thumb = thumbnailFor(c.file);
        g.setColour(base.brighter(0.5f).withAlpha(0.9f));
        thumb.drawChannels(g, visible.withY(waveArea.getY()).withHeight(waveArea.getHeight()).toNearestInt(),
                           { te::TimePosition::fromSeconds(sourceTime(visible.getX())),
                             te::TimePosition::fromSeconds(sourceTime(visible.getRight())) },
                           c.gain);
    }

    // Fades: shade the attenuated area and draw the fade line
    auto drawFade = [&](float xFrom, float xTo, bool fadeIn)
    {
        if (std::abs(xTo - xFrom) < 1.0f)
            return;
        juce::Path shade;
        if (fadeIn)
            shade.addTriangle(xFrom, waveArea.getY(), xTo, waveArea.getY(), xFrom, waveArea.getBottom());
        else
            shade.addTriangle(xFrom, waveArea.getY(), xTo, waveArea.getY(), xTo, waveArea.getBottom());
        g.setColour(Theme::bg.withAlpha(0.45f));
        g.fillPath(shade);
        g.setColour(Theme::text.withAlpha(0.6f));
        if (fadeIn) g.drawLine(xFrom, waveArea.getBottom(), xTo, waveArea.getY(), 1.0f);
        else        g.drawLine(xFrom, waveArea.getY(), xTo, waveArea.getBottom(), 1.0f);
    };
    const float fadeInX = view.xFor(c.start + c.fadeIn);
    const float fadeOutX = view.xFor(c.end() - c.fadeOut);
    drawFade(r.getX(), fadeInX, true);
    drawFade(fadeOutX, r.getRight(), false);

    if ((hovered || selected) && r.getWidth() > 24.0f)
    {
        g.setColour(Theme::text);
        g.fillRect(juce::Rectangle<float>(6.0f, 6.0f).withCentre({ juce::jmax(fadeInX, r.getX() + 3.0f), r.getY() + 3.0f }));
        g.fillRect(juce::Rectangle<float>(6.0f, 6.0f).withCentre({ juce::jmin(fadeOutX, r.getRight() - 3.0f), r.getY() + 3.0f }));
    }

    g.setColour(selected ? Theme::text : base.withAlpha(0.7f));
    g.drawRoundedRectangle(r, 4.0f, selected ? 1.6f : 1.0f);
}

void TrackLanes::paintNotes(juce::Graphics& g, const Clip& c, juce::Rectangle<float> area, juce::Colour colour)
{
    const auto source = previewCopies.find(c.id);
    auto* mc = project.getMidiClip(source == previewCopies.end() ? c.id : source->second);
    if (mc == nullptr || area.getHeight() < 4.0f)
        return;
    auto& notes = mc->getSequence().getNotes();
    if (notes.isEmpty())
        return;

    int lo = 127, hi = 0;
    for (auto* n : notes)
    {
        lo = juce::jmin(lo, n->getNoteNumber());
        hi = juce::jmax(hi, n->getNoteNumber());
    }
    const int mid = (lo + hi) / 2;
    lo = juce::jmin(lo, mid - 6);
    hi = juce::jmax(hi, mid + 6);
    const float rowH = area.getHeight() / (float) (hi - lo + 1);

    // Notes come from the Edit's clip; the arrangement clip may be mid-drag elsewhere. Place
    // them from where the content starts (start - offset), not the clip's left edge, so
    // trimming the start uncovers or hides notes instead of sliding them along with it.
    const auto pos = mc->getPosition();
    const auto teContentStart = pos.getStart() - pos.getOffset();
    const auto contentStart = c.start - c.sourceOffset;
    g.setColour(colour);
    for (auto* n : notes)
    {
        const auto range = n->getEditTimeRange(*mc);
        const auto from = contentStart + engine.toSamples(range.getStart() - teContentStart);
        const auto to = contentStart + engine.toSamples(range.getEnd() - teContentStart);
        if (to <= c.start || from >= c.end())
            continue;
        const float x0 = view.xFor(juce::jmax(from, c.start));
        const float x1 = view.xFor(juce::jmin(to, c.end()));
        if (x1 < 0.0f || x0 > (float) getWidth())
            continue;
        const float y = area.getBottom() - (float) (n->getNoteNumber() - lo + 1) * rowH;
        g.fillRect(juce::Rectangle<float>(x0, y, juce::jmax(1.5f, x1 - x0 - 1.0f), juce::jmax(1.5f, rowH - 1.0f)));
    }
}

void TrackLanes::paintLiveTakes(juce::Graphics& g)
{
    const auto takes = engine.getLiveTakes();
    if (takes.empty())
    {
        recordingThumbs.clear();
        return;
    }

    const double rate = engine.getSampleRate();
    for (auto& take : takes)
    {
        if (take.file == juce::File())
            continue;
        auto& thumb = recordingThumbs[take.file.getFullPathName()];
        if (thumb == nullptr)
            thumb = engine.getTracktion().getRecordingThumbnailManager().getThumbnailFor(take.file);

        const auto written = thumb->thumb->getNumSamplesFinished();
        if (written <= 0)
            continue;
        auto sourceStart = take.start;
        auto end = take.start + written;
        const auto in = engine.punchIn.load(), out = engine.punchOut.load();
        if (engine.loopOn.load() && out > in && end > out)
        {
            // The file is continuous across passes. At the exact wrap show the completed pass.
            const auto pass = 1 + (end - out - 1) / (out - in);
            sourceStart -= pass * (out - in);
            end -= pass * (out - in);
        }

        Clip shape;
        shape.start = sourceStart;
        if ((engine.loopOn.load() || engine.punchOn.load()) && out > in)
        {
            shape.start = juce::jmax(shape.start, in);
            end = juce::jmin(end, out);
        }
        shape.length = end - shape.start;
        if (shape.length <= 0)
            continue;
        auto r = clipRect(shape, take.track);

        g.setColour(Theme::record.withAlpha(0.25f));
        g.fillRoundedRectangle(r, 4.0f);
        g.setColour(Theme::record.withAlpha(0.8f));
        g.fillRoundedRectangle(r.withHeight(14.0f), 4.0f);
        g.setColour(juce::Colours::white);
        g.setFont(Theme::font(10.0f, true));
        g.drawText("Recording", r.withHeight(14.0f).reduced(5.0f, 0.0f), juce::Justification::centredLeft, true);

        const auto visible = r.withTrimmedTop(15.0f).reduced(0.0f, 2.0f)
                              .getIntersection(getLocalBounds().toFloat());
        if (visible.getWidth() >= 1.0f)
        {
            auto fileTime = [&](float x)
            {
                return (double) (juce::jlimit(shape.start, end, view.sampleAt(x)) - sourceStart) / rate;
            };
            g.setColour(Theme::record.brighter(0.6f));
            thumb->thumb->drawChannels(g, visible.toNearestInt(), fileTime(visible.getX()),
                                       fileTime(visible.getRight()), 1.0f);
        }

        g.setColour(Theme::record);
        g.drawRoundedRectangle(r, 4.0f, 1.2f);
    }
}

//==============================================================================
void TrackLanes::mouseMove(const juce::MouseEvent& e)
{
    const int track = trackAtY(e.position.y);
    if (const int lane = laneAtY(track, e.position.y); lane >= 0)
    {
        if (hover.clipId != 0)
        {
            hover = {};
            repaint();
        }
        auto cursor = juce::MouseCursor::PointingHandCursor;
        if (auto* param = engine.getLaneTarget(track, lane))
        {
            const auto shape = Automation::shapeOf(*param);
            if (shape.states)
                cursor = boundaryAt(*param, e.position.x) > 0 ? juce::MouseCursor::LeftRightResizeCursor : juce::MouseCursor::PointingHandCursor;
            else
                cursor = automationPointAt(*param, shape, laneArea(track), e.position) >= 0 ? juce::MouseCursor::DraggingHandCursor
                                                                                                  : juce::MouseCursor::CrosshairCursor;
        }
        setMouseCursor(cursor);
        return;
    }

    const auto hit = findHit(e.position);
    if (hit.clipId != hover.clipId || hit.zone != hover.zone)
    {
        hover = hit;
        repaint();
    }
    const auto* hovered = hit.clipId != 0 ? project.getArrangement().findClip(hit.clipId) : nullptr;
    const bool onPlus = hovered != nullptr && duplicateButton(*hovered, hit.track).contains(e.position);
    if (onPlus != hoverDuplicate)
    {
        hoverDuplicate = onPlus;
        repaint();
    }
    if (onPlus)
    {
        setMouseCursor(juce::MouseCursor::PointingHandCursor);
        return;
    }

    switch (hit.zone)
    {
        case Zone::TrimStart:
        case Zone::TrimEnd:  setMouseCursor(juce::MouseCursor::LeftRightResizeCursor); break;
        case Zone::FadeIn:
        case Zone::FadeOut:  setMouseCursor(juce::MouseCursor::CrosshairCursor); break;
        case Zone::Body:     setMouseCursor(juce::MouseCursor::DraggingHandCursor); break;
        case Zone::None:     setMouseCursor(juce::MouseCursor::NormalCursor); break;
    }
}

void TrackLanes::mouseExit(const juce::MouseEvent&)
{
    hover = {};
    hoverDuplicate = false;
    repaint();
}

void TrackLanes::mouseDown(const juce::MouseEvent& e)
{
    autoDrag = {};
    if (const int track = trackAtY(e.position.y), lane = laneAtY(track, e.position.y); lane >= 0)
    {
        if (onTrackClicked)
            onTrackClicked(track);
        laneMouseDown(e, track, lane);
        return;
    }

    automationRange = {};
    repaint();
    dragHit = findHit(e.position);
    dragActive = false;
    dragCopy = false;
    dragDownSample = view.sampleAt(e.position.x);
    dragDownTrack = trackAtY(e.position.y);

    if (onTrackClicked)
        onTrackClicked(dragDownTrack);

    if (dragHit.clipId == 0)
    {
        if (!e.mods.isShiftDown())
            selection.clear();
        marqueeBase = selection;
        if (!e.mods.isPopupMenu())
            engine.setPosition(std::max<juce::int64>(0, snapped(dragDownSample, e.mods)));
        repaint();
        if (onViewChanged) onViewChanged();
        if (e.mods.isPopupMenu())
            showEmptyMenu(dragDownTrack, std::max<juce::int64>(0, snapped(dragDownSample, e.mods)), dragDownSample);
        return;
    }

    if (!e.mods.isPopupMenu())
        if (auto* clip = project.getArrangement().findClip(dragHit.clipId))
        {
            auto control = takeControl(*clip, dragDownTrack);
            if (control.contains(e.position))
            {
                const int n = clip->takes.size();
                project.chooseTake(clip->id, (clip->activeTake + (e.position.x < control.getCentreX() ? n - 1 : 1)) % n);
                dragHit = {};
                repaint();
                return;
            }
            if (duplicateButton(*clip, dragDownTrack).contains(e.position))
            {
                // The clip on its own, unless it's one of several selected: then all of them.
                if (selection.count(clip->id) == 0)
                    selection = { clip->id };
                dragHit = {};
                if (onDuplicateOnce)
                    onDuplicateOnce();
                repaint();
                return;
            }
        }
    if (e.mods.isShiftDown())
    {
        if (selection.count(dragHit.clipId)) selection.erase(dragHit.clipId);
        else                                 selection.insert(dragHit.clipId);
    }
    else if (selection.count(dragHit.clipId) == 0)
    {
        selection = { dragHit.clipId };
    }
    repaint();

    if (e.mods.isPopupMenu())
    {
        // Right-clicking one of several selected clips keeps them all selected, for copying.
        if (selection.count(dragHit.clipId) == 0)
            selection = { dragHit.clipId };
        repaint();
        showClipMenu(dragHit.clipId, dragDownTrack, std::max<juce::int64>(0, snapped(dragDownSample, e.mods)));
        dragHit = {};
    }
}

std::function<bool(Arrangement&)> TrackLanes::editForDrag(const juce::MouseEvent& e, DragCopies& copies) const
{
    const auto& arr = project.getArrangement();
    const Clip* found = arr.findClip(dragHit.clipId);
    if (found == nullptr)
        return {};

    const Clip orig = *found;
    const auto id = orig.id;
    const auto mouse = view.sampleAt(e.position.x);
    const auto delta = mouse - dragDownSample;

    switch (dragHit.zone)
    {
        case Zone::Body:
        {
            const auto shift = std::max<juce::int64>(0, snapped(orig.start + delta, dragCopy ? juce::ModifierKeys{} : e.mods)) - orig.start;
            const int trackShift = trackAtY(e.position.y) - dragDownTrack;
            auto ids = selection;
            ids.insert(id);
            std::array<bool, kNumTracks> midiTrack {};
            for (int t = 0; t < kNumTracks; ++t)
                midiTrack[(size_t) t] = engine.getTrack(t).midi.load();

            return [ids, shift, trackShift, midiTrack, copying = dragCopy, &copies](Arrangement& a)
            {
                std::vector<std::pair<int, Clip>> moving;
                int minTrack = kNumTracks, maxTrack = -1;
                juce::int64 allowedShift = shift;
                for (auto clipId : ids)
                {
                    int t = -1;
                    if (auto* m = a.findClip(clipId, &t))
                    {
                        moving.push_back({ t, *m });
                        minTrack = juce::jmin(minTrack, t);
                        maxTrack = juce::jmax(maxTrack, t);
                        allowedShift = juce::jmax(allowedShift, -m->start);   // nothing before zero
                    }
                }
                if (moving.empty())
                    return false;

                int ts = juce::jlimit(-minTrack, kNumTracks - 1 - maxTrack, trackShift);
                for (auto& m : moving)   // audio clips stay on audio tracks, MIDI clips on MIDI tracks
                    if (midiTrack[(size_t) (m.first + ts)] != m.second.midi)
                    {
                        if (copying)
                            return false;
                        ts = 0;
                    }
                if (allowedShift == 0 && ts == 0)
                    return false;

                if (copying)
                {
                    for (const auto& [track, clip] : moving)
                    {
                        if (clip.length <= 0 || clip.sourceLength <= 0)
                            return false;
                        // A copy must leave all of its source clips intact on non-overlapping lanes.
                        const auto start = clip.start + allowedShift, end = start + clip.length;
                        for (const auto& [sourceTrack, source] : moving)
                            if (sourceTrack == track + ts && start < source.end() && end > source.start)
                                return false;
                    }
                }
                else
                    for (const auto& [track, clip] : moving)
                        a.removeClip(clip.id);

                for (auto& [track, clip] : moving)
                {
                    const auto source = clip.id;
                    clip.start += allowedShift;
                    if (copying)
                        clip.id = 0;
                    const auto inserted = a.insertClip(track + ts, clip);
                    if (copying)
                        copies.emplace(inserted, source);
                }
                return true;
            };
        }
        case Zone::TrimStart:
        {
            const auto newStart = snapped(orig.start + delta, e.mods);
            return [id, newStart](Arrangement& a) { return a.trimStart(id, newStart); };
        }
        case Zone::TrimEnd:
        {
            const auto newEnd = snapped(orig.end() + delta, e.mods);
            return [id, newEnd](Arrangement& a) { return a.trimEnd(id, newEnd); };
        }
        case Zone::FadeIn:
        {
            const auto fade = std::max<juce::int64>(0, mouse - orig.start);
            const auto out = orig.fadeOut;
            return [id, fade, out](Arrangement& a) { return a.setFades(id, fade, out); };
        }
        case Zone::FadeOut:
        {
            const auto fade = std::max<juce::int64>(0, orig.end() - mouse);
            const auto in = orig.fadeIn;
            return [id, fade, in](Arrangement& a) { return a.setFades(id, in, fade); };
        }
        case Zone::None:
            break;
    }
    return {};
}

void TrackLanes::mouseDrag(const juce::MouseEvent& e)
{
    if (selectingAutomationRange)
    {
        automationRange.cursor = std::max<juce::int64>(0, snapped(view.sampleAt(e.position.x), e.mods));
        repaint();
        return;
    }

    if (autoDrag.param != nullptr)
    {
        auto& param = *autoDrag.param;
        auto& um = project.getEdit().getUndoManager();
        const auto time = engine.toTime(std::max<juce::int64>(0, snapped(view.sampleAt(e.position.x), e.mods)));
        if (autoDrag.boundary > 0)
        {
            Automation::moveBoundary(param, autoDrag.boundary, time.inSeconds(), &um);
        }
        else
        {
            auto& curve = param.getCurve();
            if (autoDrag.index < 0 || autoDrag.index >= curve.getNumPoints())
                return;
            const auto shape = Automation::shapeOf(param);
            const float value = shape.snap(valueAtY(shape, e.position.y, laneArea(autoDrag.track)));
            autoDrag.index = curve.movePoint(param, autoDrag.index, time, value, false, &um);
        }
        project.markDirty();
        repaint();
        return;
    }

    if (dragHit.clipId == 0)
    {
        // Dragging on empty space draws a selection rectangle.
        if (e.mods.isPopupMenu() || (!marquee && e.getDistanceFromDragStart() < 4))
            return;
        updateMarquee(e);
        return;
    }

    if (!dragActive)
    {
        if (e.getDistanceFromDragStart() < 3)
            return;
        dragActive = true;
        dragCopy = dragHit.zone == Zone::Body && e.mods.isCommandDown();
    }

    preview = project.getArrangement();
    previewCopies.clear();
    if (auto edit = editForDrag(e, previewCopies))
        edit(*preview);
    if (dragCopy)
        setMouseCursor(previewCopies.empty() ? juce::MouseCursor::NormalCursor : juce::MouseCursor::CopyingCursor);
    repaint();
}

void TrackLanes::mouseUp(const juce::MouseEvent& e)
{
    if (selectingAutomationRange)
    {
        selectingAutomationRange = false;
        return;
    }

    if (autoDrag.param != nullptr)
    {
        autoDrag = {};
        project.getEdit().getUndoManager().beginNewTransaction();
        repaint();
        return;
    }

    if (marquee)
    {
        marquee.reset();
        dragHit = {};
        repaint();
        return;
    }

    if (dragActive && dragHit.clipId != 0)
    {
        DragCopies copies;
        if (auto edit = editForDrag(e, copies))
        {
            std::vector<std::pair<int, juce::int64>> placed;
            if (project.perform([&](Arrangement& a)
                {
                    if (!edit(a))
                        return false;
                    for (const auto& [id, source] : copies)
                    {
                        int track = 0;
                        if (const auto* clip = a.findClip(id, &track))
                            placed.emplace_back(track, clip->start);
                    }
                    return true;
                }) && dragCopy)
            {
                // Tracktion assigns new IDs when it writes the copies to the Edit.
                selection.clear();
                for (const auto& [track, start] : placed)
                    for (const auto& clip : project.getArrangement().tracks[(size_t) track])
                        if (clip.start == start)
                            selection.insert(clip.id);
            }
        }
    }
    dragActive = false;
    dragCopy = false;
    dragHit = {};
    preview.reset();
    previewCopies.clear();
    pruneSelection();
    mouseMove(e);
    repaint();
}

void TrackLanes::updateMarquee(const juce::MouseEvent& e)
{
    marquee = juce::Rectangle<float>(e.mouseDownPosition, e.position);
    selection = marqueeBase;
    const auto& arr = project.getArrangement();
    for (int t = 0; t < kNumTracks; ++t)
        for (auto& c : arr.tracks[(size_t) t])
            if (clipRect(c, t).intersects(*marquee))
                selection.insert(c.id);
    repaint();
}

namespace
{
    enum SelectionAction { kJoin = 20, kNormalise, kTransposeUp, kTransposeDown, kOctaveUp, kOctaveDown, kDetectChords };
}

std::set<juce::int64> TrackLanes::joinTargets() const
{
    if (selection.size() != 1)
        return project.canJoin(selection) ? selection : std::set<juce::int64> {};
    const auto& arrangement = project.getArrangement();
    for (auto& lane : arrangement.tracks)
        for (auto& c : lane)
            if (c.id == *selection.begin())
            {
                const Clip* next = nullptr;
                for (auto& other : lane)
                    if (other.start > c.start && (next == nullptr || other.start < next->start))
                        next = &other;
                if (next == nullptr || next->midi != c.midi)
                    return {};
                std::set<juce::int64> ids { c.id, next->id };
                return project.canJoin(ids) ? ids : std::set<juce::int64> {};
            }
    return {};
}

void TrackLanes::joinSelection()
{
    const auto ids = joinTargets();
    if (ids.empty())
        return;
    juce::String error;
    auto joined = project.joinClips(ids, error);
    if (joined.empty())
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Join Clips", error);
    else
        selection = std::move(joined);
    pruneSelection();
    repaint();
}

void TrackLanes::addSelectionActions(juce::PopupMenu& menu) const
{
    bool anyAudio = false, anyMidi = false;
    for (auto id : selection)
        if (auto* c = project.getArrangement().findClip(id))
            (c->midi ? anyMidi : anyAudio) = true;

    menu.addItem(kJoin, selection.size() == 1 ? "Join with Next Clip" : "Join Clips", !joinTargets().empty());
    menu.addItem(kNormalise, "Normalise", anyAudio);
    juce::PopupMenu transpose;
    transpose.addItem(kTransposeUp, "+1 Semitone", anyMidi);
    transpose.addItem(kTransposeDown, "-1 Semitone", anyMidi);
    transpose.addItem(kOctaveUp, "+1 Octave", anyMidi);
    transpose.addItem(kOctaveDown, "-1 Octave", anyMidi);
    menu.addSubMenu("Transpose", transpose, anyMidi);
    menu.addItem(kDetectChords, "Detect Chords", (anyAudio || anyMidi) && onDetectChords != nullptr);
}

bool TrackLanes::performSelectionAction(int result)
{
    switch (result)
    {
        case kJoin:          joinSelection(); break;
        case kNormalise:     project.normaliseClips(selection); break;
        case kTransposeUp:   project.transposeClips(selection, 1); break;
        case kTransposeDown: project.transposeClips(selection, -1); break;
        case kOctaveUp:      project.transposeClips(selection, 12); break;
        case kOctaveDown:    project.transposeClips(selection, -12); break;
        case kDetectChords:  if (onDetectChords) onDetectChords(); return true;
        default: return false;
    }
    pruneSelection();
    repaint();
    return true;
}

void TrackLanes::addTakeHistory(juce::PopupMenu& menu, int track, juce::int64 sample)
{
    juce::PopupMenu history;
    for (const auto& take : project.takesAt(track, sample))
    {
        auto label = take.file.getFileNameWithoutExtension() + "  (from "
                   + juce::String(engine.toDuration(take.sourceOffset).inSeconds(), 3) + " s)";
        history.addItem(label, [safe = juce::Component::SafePointer<TrackLanes>(this), track, sample, take]
        {
            if (safe != nullptr && !safe->project.restoreTake(track, sample, take))
                juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Restore Take",
                    "This take is no longer available here. Stop recording and check the track again.");
        });
    }
    if (history.getNumItems() > 0)
        menu.addSubMenu("Restore take here", history, engine.getState() != AudioEngine::State::Recording);
}

void TrackLanes::showEmptyMenu(int track, juce::int64 position, juce::int64 clicked)
{
    juce::PopupMenu menu;
    if (engine.isTrackMidi(track))
    {
        menu.addItem(2, "Add MIDI Clip", engine.getState() != AudioEngine::State::Recording);
        menu.addSeparator();
    }
    addTakeHistory(menu, track, clicked);
    menu.addItem(1, "Paste Here", canPaste != nullptr && canPaste());
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe = juce::Component::SafePointer<TrackLanes>(this), track, position, clicked](int result)
    {
        if (safe == nullptr)
            return;
        if (result == 1 && safe->onPaste)
            safe->onPaste(track, position);
        else if (result == 2)
            safe->selectDroppedClip(safe->project.addMidiBar(track, clicked), track);
    });
}

void TrackLanes::showClipMenu(juce::int64 clipId, int track, juce::int64 position)
{
    const auto* c = project.getArrangement().findClip(clipId);
    if (c == nullptr)
        return;

    const auto playhead = engine.getPosition();
    const bool canSplit = playhead > c->start && playhead < c->end();

    const bool several = selection.size() > 1;
    juce::PopupMenu menu;
    if (!several && c->takes.size() > 1)
    {
        juce::PopupMenu takes;
        for (int i = 0; i < c->takes.size(); ++i)
            takes.addItem(1000 + i, "Take " + juce::String(i + 1) + "  " + c->takes[i].getFileNameWithoutExtension(),
                          c->takes[i].existsAsFile(), i == c->activeTake);
        menu.addSubMenu("Choose take", takes);
    }
    if (!c->midi && !several)
    {
        addTakeHistory(menu, track, dragDownSample);
        juce::PopupMenu modes;
        const te::TimeRange range(engine.toTime(c->start), engine.toTime(c->end()));
        for (bool poly : { false, true })
        {
            juce::PopupMenu destinations;
            for (int t = 0; t < kNumTracks; ++t)
            {
                if (t == track || !project.canPlaceChord(t, range))
                    continue;
                const auto label = juce::String(t + 1) + "  " + engine.getTrack(t).name
                                 + (engine.isTrackMidi(t) ? "" : " (convert to MIDI)");
                destinations.addItem(label, [safe = juce::Component::SafePointer<TrackLanes>(this), clipId, t, poly]
                {
                    if (!safe) return;
                    juce::String error;
                    auto* result = safe->project.transcribe(clipId, t, poly, error);
                    if (result && safe)
                        safe->selectDroppedClip(result, t);
                    else if (error.isNotEmpty())
                        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Audio to MIDI", error);
                });
            }
            if (destinations.getNumItems() == 0)
                destinations.addItem(1, "No free destination", false);
            modes.addSubMenu(poly ? "Poly (experimental)" : "Mono", destinations);
        }
        menu.addSubMenu("Audio to MIDI", modes, engine.getState() != AudioEngine::State::Recording);
    }
    if (c->midi && !several)
    {
        menu.addItem(7, dynamic_cast<DrumSampler*>(engine.getInstrument(track)) != nullptr ? "Edit Drums..." : "Edit Notes...");
        menu.addSeparator();
    }
    menu.addItem(10, several ? "Cut Clips" : "Cut");
    menu.addItem(11, several ? "Copy Clips" : "Copy");
    menu.addItem(12, "Paste Here", canPaste != nullptr && canPaste());
    menu.addItem(13, several ? "Duplicate Clips..." : "Duplicate...");
    menu.addSeparator();
    addSelectionActions(menu);
    menu.addSeparator();
    menu.addItem(1, "Split at Playhead", canSplit);
    menu.addItem(2, several ? "Delete Clips" : "Delete");
    if (!c->midi)
    {
        menu.addItem(3, "Reset Fades");
        menu.addSeparator();
        menu.addItem(4, "Gain +3 dB");
        menu.addItem(5, "Gain -3 dB");
        menu.addItem(6, "Reset Gain", std::abs(c->gain - 1.0f) > 0.0001f);
    }

    juce::Component::SafePointer<TrackLanes> safe(this);
    menu.showMenuAsync(juce::PopupMenu::Options(), [safe, clipId, playhead, track, position](int result)
    {
        if (safe == nullptr || result == 0 || safe->performSelectionAction(result))
            return;

        if (result >= 1000)
        {
            safe->project.chooseTake(clipId, result - 1000);
            return;
        }

        // These act on the whole selection.
        auto call = [](const std::function<void()>& f) { if (f) f(); };
        switch (result)
        {
            case 10: call(safe->onCut); return;
            case 11: call(safe->onCopy); return;
            case 12: if (safe->onPaste) safe->onPaste(track, position); return;
            case 13: call(safe->onDuplicate); return;
            case 2:
            {
                const auto ids = safe->selection;
                safe->project.perform([ids](Arrangement& a)
                {
                    bool any = false;
                    for (auto id : ids)
                        any = a.removeClip(id) || any;
                    return any;
                });
                safe->pruneSelection();
                safe->repaint();
                return;
            }
            default: break;
        }

        auto& proj = safe->project;
        const auto* clip = proj.getArrangement().findClip(clipId);
        if (clip == nullptr)
            return;
        const float gain = clip->gain;

        switch (result)
        {
            case 1: proj.perform([=](Arrangement& a) { return a.splitClip(clipId, playhead); }); break;
            case 3: proj.perform([=](Arrangement& a) { return a.setFades(clipId, Arrangement::kEdgeFade, Arrangement::kEdgeFade); }); break;
            case 4: proj.perform([=](Arrangement& a) { return a.setGain(clipId, gain * 1.4125f); }); break;
            case 5: proj.perform([=](Arrangement& a) { return a.setGain(clipId, gain / 1.4125f); }); break;
            case 6: proj.perform([=](Arrangement& a) { return a.setGain(clipId, 1.0f); }); break;
            case 7: if (safe->onEditMidiClip) safe->onEditMidiClip(clipId); break;
            default: break;
        }
        safe->pruneSelection();
        safe->repaint();
    });
}

void TrackLanes::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (e.mods.isCommandDown() || e.mods.isCtrlDown())
    {
        view.zoomAround(e.position.x, std::pow(0.85, wheel.deltaY * 6.0));
    }
    else
    {
        double dx = wheel.deltaX;
        double dy = wheel.deltaY;
        if (e.mods.isShiftDown() && std::abs(dx) < 0.0001)
        {
            dx = dy;
            dy = 0.0;
        }
        view.viewStart = juce::jmax(0.0, view.viewStart - dx * 400.0 * view.samplesPerPixel);
        scrollY -= (int) std::round(dy * 300.0);
    }
    if (onViewChanged) onViewChanged();
}

void TrackLanes::mouseMagnify(const juce::MouseEvent& e, float scale)
{
    view.zoomAround(e.position.x, 1.0 / juce::jmax(0.1f, scale));
    if (onViewChanged) onViewChanged();
}

void TrackLanes::mouseDoubleClick(const juce::MouseEvent& e)
{
    // A quick second click on a clip's + is just another copy (mouseDown made it).
    if (const auto hit = findHit(e.position); hit.clipId != 0)
        if (auto* clip = project.getArrangement().findClip(hit.clipId); clip != nullptr && duplicateButton(*clip, hit.track).contains(e.position))
            return;

    if (const int track = trackAtY(e.position.y), lane = laneAtY(track, e.position.y); lane >= 0)
    {
        auto* param = engine.getLaneTarget(track, lane);
        if (param == nullptr || e.mods.isShiftDown()
            || (midiWriteButton(track).contains(e.position) && engine.getMidiAssignment(engine.getLaneKey(track, lane))))
            return;
        auto& um = project.getEdit().getUndoManager();
        const auto shape = Automation::shapeOf(*param);
        if (shape.states)
        {
            // A double-click on a change removes it: the block before carries on.
            if (const int b = boundaryAt(*param, e.position.x); b > 0)
            {
                auto list = Automation::blocks(*param);
                list.erase(list.begin() + b);
                um.beginNewTransaction("Remove automation change");
                Automation::writeBlocks(*param, std::move(list), &um);
                um.beginNewTransaction();
                project.markDirty();
            }
        }
        else if (const int i = automationPointAt(*param, shape, laneArea(track), e.position); i >= 0)
        {
            // mouseDown already added a point if the click missed one; a double-click on a point removes it.
            um.beginNewTransaction("Delete automation point");
            param->getCurve().removePoint(i, &um);
            um.beginNewTransaction();
            project.markDirty();
        }
        repaint();
        return;
    }

    const auto hit = findHit(e.position);
    const int track = trackAtY(e.position.y);
    if (!engine.getTrack(track).midi.load() || onEditMidiClip == nullptr)
        return;

    if (hit.clipId != 0)
    {
        onEditMidiClip(hit.clipId);
        return;
    }

    // A one-bar clip at the bar that was clicked.
    if (auto* clip = project.addMidiBar(track, view.sampleAt(e.position.x)))
    {
        const auto id = (juce::int64) clip->itemID.getRawID();
        selection = { id };
        onEditMidiClip(id);
    }
    repaint();
}

//==============================================================================
juce::Rectangle<float> TrackLanes::laneRow(int track) const
{
    const float y = (float) (trackTop(track) - scrollY + rowHeight);
    return { 0.0f, y, (float) getWidth(), (float) rowHeight };
}

juce::Rectangle<float> TrackLanes::laneArea(int track) const
{
    return laneRow(track).reduced(0.0f, 6.0f);
}

float TrackLanes::yForValue(const Automation::Shape& shape, float value, juce::Rectangle<float> area) const
{
    return area.getBottom() - shape.proportionOf(value) * area.getHeight();
}

float TrackLanes::valueAtY(const Automation::Shape& shape, float y, juce::Rectangle<float> area) const
{
    return shape.valueAt((area.getBottom() - y) / juce::jmax(1.0f, area.getHeight()));
}

int TrackLanes::automationPointAt(const te::AutomatableParameter& param, const Automation::Shape& shape,
                                  juce::Rectangle<float> area, juce::Point<float> p) const
{
    auto& curve = param.getCurve();
    for (int i = curve.getNumPoints(); --i >= 0;)
    {
        const juce::Point<float> point { view.xFor(engine.toSamples(curve.getPointTime(i))), yForValue(shape, curve.getPointValue(i), area) };
        if (point.getDistanceFrom(p) <= 7.0f)
            return i;
    }
    return -1;
}

int TrackLanes::boundaryAt(const te::AutomatableParameter& param, float x) const
{
    const auto list = Automation::blocks(param);
    for (int i = (int) list.size(); --i >= 1;)
        if (std::abs(view.xFor(engine.toSamples(te::TimePosition::fromSeconds(list[(size_t) i].start))) - x) <= 4.0f)
            return i;
    return -1;
}

namespace
{
    const juce::Colour kAutomationColour { 0xfff2b84b };

    /** One colour per state, so repeats of a state are easy to spot. */
    juce::Colour stateColour(int state)
    {
        static const juce::Colour colours[] { juce::Colour(0xff4f9dff), juce::Colour(0xff34c79a), juce::Colour(0xfff2b84b),
                                              juce::Colour(0xffb084ff), juce::Colour(0xffe5484d), juce::Colour(0xff4fd1e0),
                                              juce::Colour(0xffff8a4c), juce::Colour(0xffff7eb6) };
        return colours[(size_t) state % std::size(colours)];
    }
}

te::AutomatableParameter* TrackLanes::automationRangeTarget() const
{
    if (engine.getEdit() == nullptr || automationRange.editState != engine.getEdit()->state
        || automationRange.track < 0 || automationRange.key.isEmpty() || engine.getShownLane(automationRange.track) != automationRange.lane
        || !engine.areLanesOpen(automationRange.track)
        || engine.getLaneKey(automationRange.track, automationRange.lane) != automationRange.key)
        return nullptr;
    return engine.getLaneTarget(automationRange.track, automationRange.lane);
}

bool TrackLanes::canCopyAutomationRange() const
{
    return automationRange.anchor != automationRange.cursor && automationRangeTarget() != nullptr;
}

bool TrackLanes::canPasteAutomationRange() const
{
    return !copiedAutomation.empty() && automationRangeTarget() != nullptr
        && copiedAutomationRange.editState == automationRange.editState
        && copiedAutomationRange.track == automationRange.track
        && copiedAutomationRange.lane == automationRange.lane && copiedAutomationRange.key == automationRange.key;
}

bool TrackLanes::copyAutomationRange()
{
    if (!canCopyAutomationRange())
        return false;
    const auto [start, end] = std::minmax(automationRange.anchor, automationRange.cursor);
    copiedAutomation = Automation::copyRange(*automationRangeTarget(), engine.toTime(start).inSeconds(), engine.toTime(end).inSeconds());
    copiedAutomationRange = automationRange;
    return true;
}

bool TrackLanes::pasteAutomationRange()
{
    if (!canPasteAutomationRange() || engine.getState() == AudioEngine::State::Recording)
        return false;
    auto& parameter = *automationRangeTarget();
    const auto position = std::max<juce::int64>(0, engine.getPosition());
    const double start = engine.toTime(position).inSeconds();
    const double end = start + copiedAutomation.back().offset;
    auto& undo = project.getEdit().getUndoManager();
    undo.beginNewTransaction("Paste automation range");
    Automation::replaceRange(parameter, start, end, copiedAutomation, parameter.getCurrentBaseValue(), undo);
    undo.beginNewTransaction();
    project.markDirty();
    automationRange.anchor = position;
    automationRange.cursor = engine.toSamples(te::TimePosition::fromSeconds(end));
    repaint();
    return true;
}

juce::Rectangle<float> TrackLanes::midiWriteButton(int track) const
{
    return laneRow(track).removeFromTop(22.0f).removeFromRight(69.0f).reduced(4.0f, 2.0f);
}

void TrackLanes::paintLane(juce::Graphics& g, int track, int lane)
{
    const auto row = laneRow(track);
    if (row.getBottom() < 0.0f || row.getY() > (float) getHeight())
        return;
    g.setColour(Theme::bg.withAlpha(0.35f));
    g.fillRect(row);
    g.setColour(Theme::bg);
    g.drawHorizontalLine((int) row.getY(), 0.0f, row.getRight());

    auto* param = engine.getLaneTarget(track, lane);
    if (param == nullptr)
    {
        g.setColour(Theme::textDim.withAlpha(0.6f));
        g.setFont(Theme::font(11.0f));
        g.drawText("Lane " + juce::String(lane + 1) + " is empty: click to choose a control, or right-click a control in an effect window",
                   row.reduced(10.0f, 0.0f), juce::Justification::centredLeft, true);
        return;
    }

    const auto shape = Automation::shapeOf(*param);
    const auto area = laneArea(track);
    if (shape.states)
        paintBlocks(g, *param, shape, area);
    else
        paintCurve(g, *param, shape, area);

    if (automationRange.track == track && automationRange.lane == lane && canCopyAutomationRange())
    {
        const float left = view.xFor(std::min(automationRange.anchor, automationRange.cursor));
        const float right = view.xFor(std::max(automationRange.anchor, automationRange.cursor));
        const auto selected = row.getIntersection({ left, row.getY(), right - left, row.getHeight() });
        g.setColour(kAutomationColour.withAlpha(0.20f));
        g.fillRect(selected);
        g.setColour(kAutomationColour.withAlpha(0.7f));
        g.drawRect(selected);
    }

    // A control that does nothing with the current settings (Time while Sync is on).
    if (auto* effect = dynamic_cast<EffectPlugin*>(param->getPlugin()); effect != nullptr && !effect->isControlActive(*param))
    {
        g.setColour(Theme::bg.withAlpha(0.55f));
        g.fillRect(row.withTrimmedTop(1.0f));
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(11.0f, true));
        g.drawText(param->getParameterName() + " has no effect with " + effect->getName() + "'s current settings",
                   row.reduced(10.0f, 0.0f), juce::Justification::centredRight, true);
    }
    const auto key = engine.getLaneKey(track, lane);
    if (engine.getMidiAssignment(key))
    {
        const auto button = midiWriteButton(track);
        const bool armed = engine.isMidiLaneArmed(key);
        const auto preview = engine.getMidiWritePreview(key);
        if (preview)
        {
            const auto xForSeconds = [this](double seconds)
            {
                return view.xFor(engine.toSamples(te::TimePosition::fromSeconds(seconds)));
            };
            juce::Graphics::ScopedSaveState clipToLane(g);
            g.reduceClipRegion(row.getSmallestIntegerContainer());
            juce::Path path;
            float y = yForValue(shape, preview->points.front().value, area);
            path.startNewSubPath(xForSeconds(preview->start), y);
            for (const auto& point : preview->points)
            {
                const auto x = xForSeconds(preview->start + point.offset);
                if (shape.states)
                    path.lineTo(x, y);
                y = yForValue(shape, point.value, area);
                path.lineTo(x, y);
            }
            path.lineTo(xForSeconds(preview->end), y);
            g.setColour(Theme::record);
            g.strokePath(path, juce::PathStrokeType(2.0f));
        }
        g.setColour(armed ? Theme::record : Theme::control);
        g.fillRoundedRectangle(button, 4.0f);
        g.setColour(Theme::text);
        g.setFont(Theme::font(10.0f, true));
        g.drawText(preview ? "Writing" : armed ? "Write" : "Read", button, juce::Justification::centred);
    }
}

void TrackLanes::paintCurve(juce::Graphics& g, te::AutomatableParameter& param, const Automation::Shape& shape, juce::Rectangle<float> area)
{
    const float width = (float) getWidth();

    // Guide lines at the bottom, middle and top, in the control's own units.
    g.setFont(Theme::font(9.5f));
    for (float p : { 0.0f, 0.5f, 1.0f })
    {
        const float y = area.getBottom() - p * area.getHeight();
        g.setColour(Theme::gridBar.withAlpha(0.6f));
        g.drawHorizontalLine((int) y, 0.0f, width);
        g.setColour(Theme::textDim.withAlpha(0.7f));
        const auto text = param.valueToString(shape.valueAt(p));
        g.drawText(text, juce::Rectangle<float>(4.0f, juce::jlimit(area.getY() - 6.0f, area.getBottom() - 6.0f, y - 6.0f), 90.0f, 12.0f),
                   juce::Justification::centredLeft, false);
    }

    auto& curve = param.getCurve();
    const bool automated = curve.getNumPoints() > 0;
    const float fallback = param.getCurrentBaseValue();
    juce::Path line;
    for (float x = 0.0f; x <= width + 2.0f; x += 2.0f)
    {
        const auto time = engine.toTime(std::max<juce::int64>(0, view.sampleAt(x)));
        const float value = automated ? curve.getValueAt(time, fallback) : param.getCurrentValue();
        const float y = yForValue(shape, value, area);
        if (x == 0.0f) line.startNewSubPath(x, y);
        else           line.lineTo(x, y);
    }
    g.setColour(kAutomationColour.withAlpha(automated ? 1.0f : 0.45f));
    g.strokePath(line, juce::PathStrokeType(automated ? 1.8f : 1.2f));

    for (int i = 0; i < curve.getNumPoints(); ++i)
    {
        const float x = view.xFor(engine.toSamples(curve.getPointTime(i)));
        if (x < -6.0f || x > width + 6.0f)
            continue;
        const float y = yForValue(shape, curve.getPointValue(i), area);
        const bool active = autoDrag.param.get() == &param && autoDrag.index == i;
        g.setColour(Theme::bg);
        g.fillEllipse(x - 4.5f, y - 4.5f, 9.0f, 9.0f);
        g.setColour(kAutomationColour);
        if (active)
        {
            g.fillEllipse(x - 4.0f, y - 4.0f, 8.0f, 8.0f);
            // The dragged point's value, as the control shows it.
            const auto text = param.valueToString(curve.getPointValue(i));
            g.setFont(Theme::font(11.0f, true));
            const float w = juce::GlyphArrangement::getStringWidth(g.getCurrentFont(), text) + 10.0f;
            const auto bubble = juce::Rectangle<float>(x + 8.0f, juce::jlimit(area.getY() - 4.0f, area.getBottom() - 12.0f, y - 8.0f), w, 16.0f);
            g.setColour(Theme::bg.withAlpha(0.9f));
            g.fillRoundedRectangle(bubble, 3.0f);
            g.setColour(kAutomationColour);
            g.drawText(text, bubble, juce::Justification::centred, false);
        }
        else
        {
            g.drawEllipse(x - 3.5f, y - 3.5f, 7.0f, 7.0f, 1.6f);
        }
    }

    if (!automated)
    {
        g.setColour(Theme::textDim.withAlpha(0.7f));
        g.setFont(Theme::font(11.0f));
        g.drawText("Click to add a point", area.withTrimmedLeft(100.0f), juce::Justification::centredLeft, false);
    }
}

void TrackLanes::paintBlocks(juce::Graphics& g, te::AutomatableParameter& param, const Automation::Shape& shape, juce::Rectangle<float> area)
{
    const float width = (float) getWidth();
    const bool automated = param.getCurve().getNumPoints() > 0;
    const auto list = Automation::blocks(param);
    auto xOf = [this](double seconds) { return view.xFor(engine.toSamples(te::TimePosition::fromSeconds(seconds))); };

    for (size_t i = 0; i < list.size(); ++i)
    {
        const float x0 = juce::jmax(-4.0f, xOf(list[i].start));
        const float x1 = i + 1 < list.size() ? xOf(list[i + 1].start) : width + 4.0f;
        if (x1 < 0.0f || x0 > width)
            continue;
        const int state = shape.stateOf(list[i].value);
        auto block = juce::Rectangle<float>(x0, area.getY(), x1 - x0, area.getHeight()).reduced(1.0f, 0.0f);
        const auto colour = shape.toggle ? (state == 1 ? Theme::accent : Theme::textDim) : stateColour(state);
        const float alpha = automated ? 1.0f : 0.5f;
        if (!shape.toggle || state == 1)
        {
            g.setColour(colour.withAlpha(0.32f * alpha));
            g.fillRoundedRectangle(block, 3.0f);
        }
        g.setColour(colour.withAlpha(0.85f * alpha));
        g.drawRoundedRectangle(block, 3.0f, 1.0f);

        const auto name = shape.stateNames[state];
        g.setFont(Theme::font(11.0f, true));
        g.setColour(Theme::text.withAlpha(alpha));
        if (block.getWidth() > 18.0f)
            g.drawText(name, block.reduced(6.0f, 0.0f), juce::Justification::centredLeft, true);
    }

    // The changes, as handles to drag.
    for (size_t i = 1; i < list.size(); ++i)
    {
        const float x = xOf(list[i].start);
        if (x < -4.0f || x > width + 4.0f)
            continue;
        const bool active = autoDrag.param.get() == &param && autoDrag.boundary == (int) i;
        g.setColour(active ? kAutomationColour : Theme::text.withAlpha(0.7f));
        g.fillRect(x - 1.0f, area.getY() - 2.0f, 2.0f, area.getHeight() + 4.0f);
    }

    if (!automated)
    {
        g.setColour(Theme::textDim.withAlpha(0.8f));
        g.setFont(Theme::font(11.0f));
        g.drawText("Click to change the state from here", area.withTrimmedLeft(140.0f), juce::Justification::centredLeft, false);
    }
}

void TrackLanes::laneMouseDown(const juce::MouseEvent& e, int track, int lane)
{
    auto* param = engine.getLaneTarget(track, lane);
    if (param == nullptr)
    {
        AutomationMenus::chooseLaneTarget(engine, project, track, lane, nullptr);
        return;
    }
    const auto key = engine.getLaneKey(track, lane);
    if (automationRangeTarget() != param || !e.mods.isPopupMenu())
        automationRange = { project.getEdit().state, key, track, lane };
    if (e.mods.isPopupMenu())
    {
        showLaneMenu(track, lane);
        return;
    }

    if (engine.getMidiAssignment(key) && midiWriteButton(track).contains(e.position))
    {
        engine.setMidiLaneArmed(track, lane, !engine.isMidiLaneArmed(key));
        repaint();
        return;
    }
    if (e.mods.isShiftDown())
    {
        automationRange.anchor = automationRange.cursor = std::max<juce::int64>(0, snapped(view.sampleAt(e.position.x), e.mods));
        selectingAutomationRange = true;
        repaint();
        return;
    }
    repaint();
    auto& um = project.getEdit().getUndoManager();
    const auto shape = Automation::shapeOf(*param);
    const auto time = engine.toTime(std::max<juce::int64>(0, snapped(view.sampleAt(e.position.x), e.mods)));
    if (shape.states)
    {
        if (const int b = boundaryAt(*param, e.position.x); b > 0)
        {
            um.beginNewTransaction("Move automation change");
            autoDrag = { track, lane, -1, b, param };
        }
        else
        {
            showStateMenu(track, lane, *param, time.inSeconds());
        }
        repaint();
        return;
    }

    um.beginNewTransaction("Edit automation");
    const auto area = laneArea(track);
    int index = automationPointAt(*param, shape, area, e.position);
    if (index < 0)
    {
        index = param->getCurve().addPoint(time, shape.snap(valueAtY(shape, e.position.y, area)), 0.0f, &um);
        project.markDirty();
    }
    autoDrag = { track, lane, index, -1, param };
    repaint();
}

void TrackLanes::showStateMenu(int track, int lane, te::AutomatableParameter& param, double time)
{
    const auto shape = Automation::shapeOf(param);
    const auto list = Automation::blocks(param);
    size_t k = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].start <= time + 1.0e-9)
            k = i;
    const int current = shape.stateOf(list[k].value);
    const bool inside = time - list[k].start > 1.0e-3;

    juce::PopupMenu whole, fromHere;
    for (int s = 0; s < shape.stateNames.size(); ++s)
    {
        whole.addItem(100 + s, shape.stateNames[s], true, s == current);
        fromHere.addItem(200 + s, shape.stateNames[s], s != current);
    }
    juce::PopupMenu menu;
    menu.addSectionHeader(param.getParameterName());
    if (inside)
    {
        menu.addSubMenu("From Here", fromHere);
        menu.addSubMenu("This Whole Block", whole);
    }
    else
    {
        menu.addSectionHeader("This block");
        for (int s = 0; s < shape.stateNames.size(); ++s)
            menu.addItem(100 + s, shape.stateNames[s], true, s == current);
    }

    menu.showMenuAsync(juce::PopupMenu::Options(),
                       [safe = juce::Component::SafePointer<TrackLanes>(this), ref = te::AutomatableParameter::Ptr(&param), shape, k, time](int result)
    {
        if (safe == nullptr || result < 100)
            return;
        auto& um = safe->project.getEdit().getUndoManager();
        um.beginNewTransaction("Change automation state");
        const int s = result % 100;
        const float value = shape.stateValues[(size_t) s];
        if (result >= 200)
        {
            Automation::setStateFrom(*ref, time, value, &um);
        }
        else
        {
            auto latest = Automation::blocks(*ref);
            if (k < latest.size())
                latest[k].value = value;
            Automation::writeBlocks(*ref, std::move(latest), &um);
        }
        um.beginNewTransaction();
        safe->project.markDirty();
        safe->repaint();
    });
}

void TrackLanes::showLaneMenu(int track, int lane)
{
    auto* param = engine.getLaneTarget(track, lane);
    juce::PopupMenu menu;
    menu.addSectionHeader("Lane " + juce::String(lane + 1) + ": " + AutomationMenus::laneTitle(engine, track, lane));
    menu.addItem(1, "Choose Control...");
    menu.addItem(2, "Clear Automation", param != nullptr && param->hasAutomationPoints());
    menu.addItem(3, "Empty This Lane");
    menu.addSeparator();
    menu.addItem(4, "Hide Automation Lanes");
    menu.addSeparator();
    menu.addItem(5, "Copy Automation Range (Shift-drag to select)", canCopyAutomationRange());
    menu.addItem(6, "Paste Automation at Playhead",
                 canPasteAutomationRange() && engine.getState() != AudioEngine::State::Recording);
    const auto key = engine.getLaneKey(track, lane);
    if (const auto assignment = engine.getMidiAssignment(key))
    {
        const auto mode = assignment->writeMode == AudioEngine::MidiWriteMode::Touch ? "Touch" : "Latch";
        menu.addItem(7, engine.isMidiLaneArmed(key) ? "Switch to Read" : "Arm Write (" + juce::String(mode) + ")");
    }
    menu.showMenuAsync(juce::PopupMenu::Options(),
                       [safe = juce::Component::SafePointer<TrackLanes>(this), track, lane](int result)
    {
        if (safe == nullptr)
            return;
        auto& eng = safe->engine;
        if (result == 1)
            AutomationMenus::chooseLaneTarget(eng, safe->project, track, lane, nullptr);
        else if (result == 2)
        {
            if (auto* p = eng.getLaneTarget(track, lane))
            {
                auto& um = safe->project.getEdit().getUndoManager();
                um.beginNewTransaction("Clear automation");
                Automation::clear(*p, &um);
                um.beginNewTransaction();
                safe->project.markDirty();
            }
        }
        else if (result == 3)
            AutomationMenus::assign(eng, safe->project, track, lane, {});
        else if (result == 4)
            eng.setLanesOpen(track, false);
        else if (result == 5)
            safe->copyAutomationRange();
        else if (result == 6)
            safe->pasteAutomationRange();
        else if (result == 7)
            eng.setMidiLaneArmed(track, lane, !eng.isMidiLaneArmed(eng.getLaneKey(track, lane)));
        safe->repaint();
    });
}

bool TrackLanes::isInterestedInDragSource(const SourceDetails& source)
{
    if (DrumSequencer::draggedSlot(source))
        return true;
    const auto* payload = source.description.getArray();
    return dynamic_cast<Ruler*>(source.sourceComponent.get()) != nullptr
        && payload != nullptr && payload->size() == 2 && (*payload)[0].isString() && (*payload)[1].isDouble();
}

std::optional<TrackLanes::MidiDrop> TrackLanes::midiDropAt(const SourceDetails& source)
{
    if (!isInterestedInDragSource(source) || !getLocalBounds().contains(source.localPosition)
        || source.localPosition.y + scrollY >= getContentHeight())
        return {};

    const auto mods = juce::ModifierKeys::getCurrentModifiers();
    const auto position = view.sampleAt(static_cast<float>(source.localPosition.x));
    const auto& tempo = project.getEdit().tempoSequence;
    const int track = trackAtY(static_cast<float>(source.localPosition.y));

    if (const auto slot = DrumSequencer::draggedSlot(source))
    {
        double beat = tempo.toBeats(engine.toTime(std::max<juce::int64>(0, position))).inBeats();
        if (view.snapOn && !mods.isCommandDown())
        {
            const double step = project.getDrumPattern(*slot).stepBeats();   // on the pattern's own grid
            beat = std::round(beat / step) * step;
        }
        const auto start = te::BeatPosition::fromBeats(beat);
        if (const auto range = project.drumPatternDropRange(track, *slot, start))
            return MidiDrop { track, *range, Project::drumPatternName(*slot), *slot, start };
        return {};
    }

    const auto& payload = *source.description.getArray();
    const auto originalBeat = te::BeatPosition::fromBeats(static_cast<double>(payload[1]));
    const auto start = engine.toTime(std::max<juce::int64>(0, snapped(position, mods)));
    const auto end = tempo.toTime(tempo.toBeats(start) + project.chordDuration(originalBeat));
    const te::TimeRange range(start, end);
    if (!project.canPlaceChord(track, range))
        return {};
    return MidiDrop { track, range, payload[0].toString(), -1, {} };
}

void TrackLanes::itemDragEnter(const SourceDetails& source)
{
    itemDragMove(source);
}

void TrackLanes::itemDragMove(const SourceDetails& source)
{
    midiDropPreview = midiDropAt(source);
    repaint();
}

void TrackLanes::itemDragExit(const SourceDetails&)
{
    midiDropPreview.reset();
    repaint();
}

void TrackLanes::itemDropped(const SourceDetails& source)
{
    midiDropPreview.reset();
    repaint();
    const auto drop = midiDropAt(source);
    if (!drop)
        return;

    if (drop->patternSlot >= 0)
    {
        selectDroppedClip(project.placeDrumPattern(drop->track, drop->patternSlot, drop->patternStart), drop->track);
        return;
    }
    if (engine.isTrackMidi(drop->track))
    {
        selectDroppedClip(project.placeChord(drop->track, drop->range, drop->name, false), drop->track);
        return;
    }

    const auto editState = project.getEdit().state;
    const auto options = juce::MessageBoxOptions()
        .withIconType(juce::MessageBoxIconType::QuestionIcon)
        .withTitle("Convert to a MIDI track?")
        .withMessage("Convert " + engine.getTrack(drop->track).name + " to MIDI and place " + drop->name + " there.")
        .withButton("Convert and place", 1)
        .withButton("Cancel", 0)
        .withAssociatedComponent(this);
    juce::AlertWindow::showAsync(options, [safe = juce::Component::SafePointer<TrackLanes>(this), drop, editState](int result)
    {
        if (safe && result == 1 && safe->project.getEdit().state == editState)
            safe->selectDroppedClip(safe->project.placeChord(drop->track, drop->range, drop->name, true), drop->track);
    });
}

void TrackLanes::selectDroppedClip(te::MidiClip* clip, int track)
{
    if (clip != nullptr)
    {
        selection = { static_cast<juce::int64>(clip->itemID.getRawID()) };
        if (onTrackClicked) onTrackClicked(track);
        repaint();
    }
}

bool TrackLanes::isInterestedInFileDrag(const juce::StringArray& files)
{
    for (auto& f : files)
        if (juce::File(f).hasFileExtension("wav;aif;aiff;flac;ogg;mp3"))
            return true;
    return false;
}

void TrackLanes::filesDropped(const juce::StringArray& files, int x, int y)
{
    int track = trackAtY((float) y);
    const auto position = std::max<juce::int64>(0, snapped(view.sampleAt((float) x), {}));
    juce::StringArray errors;

    for (auto& path : files)
    {
        juce::String error;
        if (!project.importAudio(juce::File(path), track, position, error))
            errors.add(error);
        track = juce::jmin(kNumTracks - 1, track + 1);   // several files go on consecutive tracks
    }

    if (!errors.isEmpty())
        juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, "Import", errors.joinIntoString("\n"));
}
