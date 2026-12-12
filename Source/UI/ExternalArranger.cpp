#include "ExternalArranger.h"
#include "Theme.h"
#include <cmath>
#include <map>

namespace
{
    constexpr int kChannels = AudioEngine::kExternalParts;

    juce::Colour channelColour(int channel) { return Theme::midiChannel(channel); }

    juce::String clipName(const Clip& c)
    {
        return c.midiState.hasProperty(te::IDs::name) ? c.midiState[te::IDs::name].toString() : juce::String("MIDI");
    }
}

//==============================================================================
class ExternalArranger::Lanes final : public juce::Component
{
public:
    explicit Lanes(ExternalArranger& arranger) : owner(arranger) {}

    int laneAt(float y) const
    {
        return juce::jlimit(0, kChannels - 1, static_cast<int>(std::floor((y + static_cast<float>(owner.scrollY))
                                                                         / static_cast<float>(owner.rowHeight))));
    }

    float laneTop(int lane) const { return static_cast<float>(lane * owner.rowHeight - owner.scrollY); }

    juce::Rectangle<float> clipRect(const Clip& c, int lane) const
    {
        const float x0 = owner.view.xFor(c.start), x1 = owner.view.xFor(c.end());
        return { x0, laneTop(lane) + 2.0f, juce::jmax(1.0f, x1 - x0), static_cast<float>(owner.rowHeight) - 4.0f };
    }

    void paint(juce::Graphics& g) override
    {
        const auto width = static_cast<float>(getWidth());
        const auto& data = preview ? *preview : owner.lanesData();
        const int selectedLane = owner.selectedChannel() - 1;
        const float contentBottom = static_cast<float>(kChannels * owner.rowHeight - owner.scrollY);

        for (int lane = 0; lane < kChannels; ++lane)
        {
            const juce::Rectangle<float> row(0.0f, laneTop(lane), width, static_cast<float>(owner.rowHeight));
            g.setColour(lane % 2 == 0 ? Theme::laneA : Theme::laneB);
            g.fillRect(row);
            if (lane == selectedLane)
            {
                g.setColour(Theme::accent.withAlpha(0.07f));
                g.fillRect(row);
            }
            if (owner.engine.getExternalPart(owner.track, lane + 1).armed)
            {
                g.setColour(Theme::record.withAlpha(0.06f));
                g.fillRect(row);
            }
            g.setColour(Theme::bg);
            g.drawHorizontalLine(static_cast<int>(row.getBottom()) - 1, 0.0f, width);
        }
        paintGrid(g, contentBottom);

        const auto pin = owner.engine.punchIn.load(), pout = owner.engine.punchOut.load();
        if (pout > pin)
        {
            const auto mode = owner.engine.getRangeMode();
            const bool on = mode != AudioEngine::RangeMode::Off;
            const auto colour = mode == AudioEngine::RangeMode::Loop ? Theme::monitor : Theme::record;
            const juce::Rectangle<float> r(owner.view.xFor(pin), 0.0f, owner.view.xFor(pout) - owner.view.xFor(pin), contentBottom);
            g.setColour(colour.withAlpha(on ? 0.08f : 0.03f));
            g.fillRect(r);
            g.setColour(colour.withAlpha(on ? 0.5f : 0.15f));
            g.drawVerticalLine(static_cast<int>(r.getX()), 0.0f, contentBottom);
            g.drawVerticalLine(static_cast<int>(r.getRight()), 0.0f, contentBottom);
        }

        for (int lane = 0; lane < data.laneCount(); ++lane)
            for (const auto& c : data.tracks[static_cast<size_t>(lane)])
            {
                const auto r = clipRect(c, lane);
                if (r.getRight() < 0.0f || r.getX() > width || r.getBottom() < 0.0f || r.getY() > static_cast<float>(getHeight()))
                    continue;
                const bool isSelected = previewCopies.empty() ? owner.selection.count(c.id) > 0 : previewCopies.count(c.id) > 0;
                paintClip(g, c, lane, isSelected, hover.clipId == c.id && !dragActive);
            }

        if (drawing && drawEnd != drawStart)
        {
            Clip shape;
            shape.start = std::min(drawStart, drawEnd);
            shape.length = std::abs(drawEnd - drawStart);
            const auto r = clipRect(shape, downLane);
            g.setColour(channelColour(downLane + 1).withAlpha(0.3f));
            g.fillRoundedRectangle(r, 3.0f);
            g.setColour(channelColour(downLane + 1));
            g.drawRoundedRectangle(r, 3.0f, 1.0f);
        }

        if (owner.tool == Tool::Split && hover.clipId != 0 && splitHover >= 0)
            if (const auto* c = data.findClip(hover.clipId); c != nullptr && splitHover > c->start && splitHover < c->end())
            {
                const auto r = clipRect(*c, hover.lane);
                g.setColour(Theme::text);
                g.drawVerticalLine(static_cast<int>(owner.view.xFor(splitHover)), r.getY(), r.getBottom());
            }

        if (marquee)
        {
            g.setColour(Theme::accent.withAlpha(0.12f));
            g.fillRect(*marquee);
            g.setColour(Theme::accent.withAlpha(0.8f));
            g.drawRect(*marquee, 1.0f);
        }

        if (data.laneCount() > 0 && std::all_of(data.tracks.begin(), data.tracks.end(), [](const auto& lane) { return lane.empty(); })
            && !drawing)
        {
            g.setColour(Theme::textDim);
            g.setFont(Theme::font(13.0f));
            g.drawText("Arm channels (R) and record, or double-click a lane to add a clip",
                       getLocalBounds().withHeight(juce::jmin(getHeight(), static_cast<int>(contentBottom))),
                       juce::Justification::centred, false);
        }

        const float px = owner.view.xFor(owner.engine.getPosition());
        if (px >= 0.0f && px <= width)
        {
            g.setColour(owner.engine.getState() == AudioEngine::State::Recording ? Theme::record : Theme::playhead);
            g.drawVerticalLine(static_cast<int>(px), 0.0f, contentBottom);
        }
    }

    void mouseMove(const juce::MouseEvent& e) override
    {
        const auto hit = findHit(e.position);
        const auto split = owner.tool == Tool::Split && hit.clipId != 0 ? owner.snapped(owner.view.sampleAt(e.position.x), e.mods) : -1;
        if (hit.clipId != hover.clipId || hit.zone != hover.zone || split != splitHover)
        {
            hover = hit;
            splitHover = split;
            repaint();
        }
        if (owner.tool == Tool::Split && hit.clipId != 0)
            setMouseCursor(juce::MouseCursor::IBeamCursor);
        else if (hit.zone == Zone::TrimStart || hit.zone == Zone::TrimEnd)
            setMouseCursor(juce::MouseCursor::LeftRightResizeCursor);
        else if (owner.tool == Tool::Draw && hit.clipId == 0)
            setMouseCursor(juce::MouseCursor::CrosshairCursor);
        else
            setMouseCursor(juce::MouseCursor::NormalCursor);
    }

    void mouseExit(const juce::MouseEvent&) override
    {
        hover = {};
        splitHover = -1;
        repaint();
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        owner.grabKeyboardFocus();
        downHit = findHit(e.position);
        dragActive = dragCopy = drawing = false;
        downSample = owner.view.sampleAt(e.position.x);
        downLane = laneAt(e.position.y);
        const bool editable = owner.isEditable();
        if (editable)
            owner.selectChannel(downLane + 1);

        if (downHit.clipId == 0)
        {
            if (!e.mods.isShiftDown())
                owner.selection.clear();
            marqueeBase = owner.selection;
            const auto at = std::max<juce::int64>(0, owner.snapped(downSample, e.mods));
            if (e.mods.isPopupMenu())
                showEmptyMenu(downLane, at);
            else if (owner.tool == Tool::Draw && editable)
            {
                drawing = true;
                drawStart = drawEnd = at;
            }
            else
                owner.engine.setPosition(at);
            owner.updateButtons();
            repaint();
            return;
        }

        if (owner.tool == Tool::Split && !e.mods.isPopupMenu())
        {
            if (editable)
                owner.splitAt(downHit.clipId, owner.snapped(downSample, e.mods));
            downHit = {};
            return;
        }

        if (e.mods.isShiftDown() && !e.mods.isPopupMenu())
        {
            if (owner.selection.count(downHit.clipId) != 0) owner.selection.erase(downHit.clipId);
            else                                             owner.selection.insert(downHit.clipId);
        }
        else if (owner.selection.count(downHit.clipId) == 0)
            owner.selection = { downHit.clipId };
        owner.updateButtons();
        repaint();

        if (e.mods.isPopupMenu())
        {
            showClipMenu(downHit.clipId, downLane, std::max<juce::int64>(0, owner.snapped(downSample, e.mods)));
            downHit = {};
        }
    }

    void mouseDrag(const juce::MouseEvent& e) override
    {
        if (drawing)
        {
            drawEnd = std::max<juce::int64>(0, owner.snapped(owner.view.sampleAt(e.position.x), e.mods));
            repaint();
            return;
        }
        if (downHit.clipId == 0)
        {
            if (e.mods.isPopupMenu() || (!marquee && e.getDistanceFromDragStart() < 4))
                return;
            marquee = juce::Rectangle<float>(e.mouseDownPosition, e.position);
            owner.selection = marqueeBase;
            const auto& data = owner.lanesData();
            for (int lane = 0; lane < data.laneCount(); ++lane)
                for (const auto& c : data.tracks[static_cast<size_t>(lane)])
                    if (clipRect(c, lane).intersects(*marquee))
                        owner.selection.insert(c.id);
            owner.updateButtons();
            repaint();
            return;
        }
        if (!owner.isEditable())
            return;
        if (!dragActive)
        {
            if (e.getDistanceFromDragStart() < 3)
                return;
            dragActive = true;
            dragCopy = downHit.zone == Zone::Body && e.mods.isCommandDown();
        }
        preview = owner.lanesData();
        previewCopies.clear();
        if (auto edit = editForDrag(e, previewCopies))
            edit(*preview);
        if (dragCopy)
            setMouseCursor(previewCopies.empty() ? juce::MouseCursor::NormalCursor : juce::MouseCursor::CopyingCursor);
        repaint();
    }

    void mouseUp(const juce::MouseEvent& e) override
    {
        if (drawing)
        {
            drawing = false;
            const auto start = std::min(drawStart, drawEnd), end = std::max(drawStart, drawEnd);
            if (end - start >= Arrangement::kMinClipLength)
                if (const auto id = owner.project.createExternalClip(owner.track, downLane + 1, start, end - start))
                    owner.selection = { id };
            owner.updateButtons();
            repaint();
            return;
        }
        if (marquee)
        {
            marquee.reset();
            downHit = {};
            repaint();
            return;
        }
        if (dragActive && downHit.clipId != 0)
        {
            DragCopies copies;
            if (auto edit = editForDrag(e, copies))
            {
                std::vector<std::pair<int, juce::int64>> placed;
                const bool done = owner.project.performExternal(owner.track, [&](Arrangement& a)
                {
                    if (!edit(a))
                        return false;
                    for (const auto& [id, source] : copies)
                    {
                        int lane = 0;
                        if (const auto* clip = a.findClip(id, &lane))
                            placed.emplace_back(lane, clip->start);
                    }
                    return true;
                });
                if (done && !copies.empty())
                {
                    // Tracktion gives the copies their own ids when it writes them to the Edit.
                    // A repeat keeps the original selected too, so it can be repeated again.
                    if (!dragCopy)
                        owner.selection = { downHit.clipId };
                    else
                        owner.selection.clear();
                    for (const auto& [lane, start] : placed)
                        for (const auto& clip : owner.lanesData().tracks[static_cast<size_t>(lane)])
                            if (clip.start == start)
                                owner.selection.insert(clip.id);
                }
            }
        }
        dragActive = dragCopy = false;
        downHit = {};
        preview.reset();
        previewCopies.clear();
        owner.pruneSelection();
        owner.updateButtons();
        mouseMove(e);
        repaint();
    }

    void mouseDoubleClick(const juce::MouseEvent& e) override
    {
        if (e.mods.isPopupMenu())
            return;
        const auto hit = findHit(e.position);
        if (hit.clipId != 0)
        {
            if (owner.tool != Tool::Split && owner.onEditClip)
                owner.onEditClip(hit.lane + 1, hit.clipId);
            return;
        }
        if (owner.isEditable())
            if (const auto id = owner.addBar(laneAt(e.position.y) + 1, owner.view.sampleAt(e.position.x)))
            {
                owner.selection = { id };
                owner.updateButtons();
            }
    }

    void mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel) override
    {
        if (e.mods.isCommandDown() || e.mods.isCtrlDown())
            owner.view.zoomAround(e.position.x, std::pow(0.85, wheel.deltaY * 6.0));
        else if (e.mods.isAltDown())
        {
            const int lane = laneAt(e.position.y);
            const int height = juce::jlimit(kMinRowHeight, kMaxRowHeight,
                                            juce::roundToInt(owner.rowHeight * std::pow(1.15, wheel.deltaY * 6.0)));
            owner.setRowHeight(height, lane * height - juce::roundToInt(laneTop(lane)));
            return;
        }
        else
        {
            double dx = wheel.deltaX, dy = wheel.deltaY;
            if (e.mods.isShiftDown() && std::abs(dx) < 0.0001)
                std::swap(dx, dy);
            owner.view.viewStart = juce::jmax(0.0, owner.view.viewStart - dx * 400.0 * owner.view.samplesPerPixel);
            owner.scrollY -= static_cast<int>(std::round(dy * 300.0));
        }
        owner.viewChanged();
    }

    void mouseMagnify(const juce::MouseEvent& e, float scale) override
    {
        owner.view.zoomAround(e.position.x, 1.0 / juce::jmax(0.1f, scale));
        owner.viewChanged();
    }

private:
    enum class Zone { None, Body, TrimStart, TrimEnd };
    struct Hit { juce::int64 clipId = 0; int lane = -1; Zone zone = Zone::None; };
    using DragCopies = std::map<juce::int64, juce::int64>;   // preview clip id -> the clip it copies

    Hit findHit(juce::Point<float> p) const
    {
        Hit hit;
        hit.lane = laneAt(p.y);
        const auto& data = owner.lanesData();
        if (hit.lane >= data.laneCount())
            return hit;
        for (const auto& c : data.tracks[static_cast<size_t>(hit.lane)])
        {
            const auto r = clipRect(c, hit.lane);
            if (!r.contains(p))
                continue;
            hit.clipId = c.id;
            const float edge = juce::jmin(6.0f, r.getWidth() / 4.0f);
            hit.zone = p.x < r.getX() + edge ? Zone::TrimStart : p.x > r.getRight() - edge ? Zone::TrimEnd : Zone::Body;
            return hit;
        }
        return hit;
    }

    std::function<bool(Arrangement&)> editForDrag(const juce::MouseEvent& e, DragCopies& copies) const
    {
        const auto* found = owner.lanesData().findClip(downHit.clipId);
        if (found == nullptr)
            return {};
        const Clip orig = *found;
        const auto id = orig.id;
        const auto delta = owner.view.sampleAt(e.position.x) - downSample;

        switch (downHit.zone)
        {
            case Zone::Body:
            {
                const auto shift = std::max<juce::int64>(0, owner.snapped(orig.start + delta, dragCopy ? juce::ModifierKeys {} : e.mods))
                                 - orig.start;
                const int laneShift = laneAt(e.position.y) - downLane;
                auto ids = owner.selection;
                ids.insert(id);
                return [ids, shift, laneShift, copying = dragCopy, &copies](Arrangement& a)
                {
                    std::vector<std::pair<int, Clip>> moving;
                    int minLane = a.laneCount(), maxLane = -1;
                    juce::int64 allowedShift = shift;
                    for (auto clipId : ids)
                    {
                        int lane = -1;
                        if (const auto* m = a.findClip(clipId, &lane))
                        {
                            moving.push_back({ lane, *m });
                            minLane = juce::jmin(minLane, lane);
                            maxLane = juce::jmax(maxLane, lane);
                            allowedShift = juce::jmax(allowedShift, -m->start);   // nothing before zero
                        }
                    }
                    if (moving.empty())
                        return false;
                    const int ls = juce::jlimit(-minLane, a.laneCount() - 1 - maxLane, laneShift);
                    if (allowedShift == 0 && ls == 0)
                        return false;
                    if (copying)
                    {
                        // A copy must leave all of its source clips intact.
                        for (const auto& [lane, clip] : moving)
                        {
                            const auto start = clip.start + allowedShift, end = start + clip.length;
                            for (const auto& [sourceLane, source] : moving)
                                if (sourceLane == lane + ls && start < source.end() && end > source.start)
                                    return false;
                        }
                    }
                    else
                        for (const auto& [lane, clip] : moving)
                            a.removeClip(clip.id);

                    for (auto& [lane, clip] : moving)
                    {
                        const auto source = clip.id;
                        clip.start += allowedShift;
                        if (copying)
                        {
                            clip.id = 0;
                            if (clip.midiState.isValid())
                                clip.midiState = clip.midiState.createCopy();
                        }
                        const auto inserted = a.insertClip(lane + ls, clip);
                        if (copying)
                            copies.emplace(inserted, source);
                    }
                    return true;
                };
            }
            case Zone::TrimStart:
            {
                const auto newStart = owner.snapped(orig.start + delta, e.mods);
                return [id, newStart](Arrangement& a) { return a.trimStart(id, newStart); };
            }
            case Zone::TrimEnd:
            {
                const auto newEnd = owner.snapped(orig.end() + delta, e.mods);
                if (!e.mods.isAltDown())
                    return [id, newEnd](Arrangement& a) { return a.trimEnd(id, newEnd); };

                // Alt: repeat the clip after itself up to the mouse, the last copy cut short.
                return [orig, newEnd, &copies](Arrangement& a)
                {
                    int lane = -1;
                    if (a.findClip(orig.id, &lane) == nullptr || orig.length < Arrangement::kMinClipLength)
                        return false;
                    bool any = false;
                    for (auto at = orig.end(); newEnd - at >= Arrangement::kMinClipLength; at += orig.length)
                    {
                        Clip copy = orig;
                        copy.id = 0;
                        copy.start = at;
                        copy.length = std::min(orig.length, newEnd - at);
                        if (copy.midiState.isValid())
                            copy.midiState = copy.midiState.createCopy();
                        if (const auto inserted = a.insertClip(lane, copy))
                        {
                            copies.emplace(inserted, orig.id);
                            any = true;
                        }
                    }
                    return any;
                };
            }
            case Zone::None:
                break;
        }
        return {};
    }

    void paintGrid(juce::Graphics& g, float bottom)
    {
        const auto grid = Grid::make(owner.engine, owner.view);
        const double first = std::floor(owner.view.viewStart / grid.step) * grid.step;
        const double last = static_cast<double>(owner.view.sampleAt(static_cast<float>(getWidth())));
        const double spBar = grid.samplesPerBar();
        for (double s = juce::jmax(0.0, first); s <= last; s += grid.step)
        {
            const bool isBar = std::fmod(s + 0.5, spBar) < 1.0;
            const bool isBeat = std::fmod(s + 0.5, grid.samplesPerBeat) < 1.0;
            g.setColour(isBar ? Theme::gridBar : isBeat ? Theme::gridBeat : Theme::gridBeat.withAlpha(0.5f));
            g.drawVerticalLine(static_cast<int>(owner.view.xFor(static_cast<juce::int64>(s))), 0.0f, bottom);
        }
    }

    void paintClip(juce::Graphics& g, const Clip& c, int lane, bool isSelected, bool hovered)
    {
        const auto r = clipRect(c, lane);
        const auto base = channelColour(lane + 1);
        g.setColour(base.withAlpha(hovered ? 0.3f : 0.22f));
        g.fillRoundedRectangle(r, 3.0f);

        auto noteArea = r.reduced(0.0f, 2.0f);
        if (r.getHeight() >= 28.0f)
        {
            const auto header = r.withHeight(12.0f);
            g.setColour(base.withAlpha(0.55f));
            g.fillRoundedRectangle(header, 3.0f);
            g.fillRect(header.withTop(header.getY() + 6.0f));
            if (r.getWidth() > 30.0f)
            {
                g.setColour(juce::Colours::black.withAlpha(0.75f));
                g.setFont(Theme::font(9.5f, true));
                g.drawText(clipName(c), header.reduced(4.0f, 0.0f).withX(juce::jmax(header.getX() + 4.0f, 2.0f)),
                           juce::Justification::centredLeft, true);
            }
            noteArea = r.withTrimmedTop(13.0f).reduced(0.0f, 2.0f);
        }
        paintNotes(g, c, noteArea, base.brighter(0.5f));
        g.setColour(isSelected ? Theme::text : base.withAlpha(0.7f));
        g.drawRoundedRectangle(r, 3.0f, isSelected ? 1.6f : 1.0f);
    }

    void paintNotes(juce::Graphics& g, const Clip& c, juce::Rectangle<float> area, juce::Colour colour)
    {
        const auto source = previewCopies.find(c.id);
        auto* mc = owner.project.getMidiClip(source == previewCopies.end() ? c.id : source->second);
        if (mc == nullptr || area.getHeight() < 3.0f)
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
        const float rowH = area.getHeight() / static_cast<float>(hi - lo + 1);

        // Placed from where the content starts, so trimming uncovers or hides notes rather than sliding them.
        const auto pos = mc->getPosition();
        const auto teContentStart = pos.getStart() - pos.getOffset();
        const auto contentStart = c.start - c.sourceOffset;
        g.setColour(colour);
        for (auto* n : notes)
        {
            const auto range = n->getEditTimeRange(*mc);
            const auto from = contentStart + owner.engine.toSamples(range.getStart() - teContentStart);
            const auto to = contentStart + owner.engine.toSamples(range.getEnd() - teContentStart);
            if (to <= c.start || from >= c.end())
                continue;
            const float x0 = owner.view.xFor(juce::jmax(from, c.start));
            const float x1 = owner.view.xFor(juce::jmin(to, c.end()));
            if (x1 < 0.0f || x0 > static_cast<float>(getWidth()))
                continue;
            const float y = area.getBottom() - static_cast<float>(n->getNoteNumber() - lo + 1) * rowH;
            g.fillRect(juce::Rectangle<float>(x0, y, juce::jmax(1.5f, x1 - x0 - 1.0f), juce::jmax(1.0f, rowH - 0.5f)));
        }
    }

    void showClipMenu(juce::int64 clipId, int lane, juce::int64 position)
    {
        const bool editable = owner.isEditable();
        const auto* clip = owner.lanesData().findClip(clipId);
        const bool canSplitHere = clip != nullptr && position > clip->start && position < clip->end();
        juce::PopupMenu menu;
        menu.addItem(1, "Edit Notes");
        menu.addSeparator();
        menu.addItem(2, "Cut", editable);
        menu.addItem(3, "Copy");
        menu.addItem(4, "Paste Here", editable && owner.canPaste());
        menu.addItem(5, "Duplicate", editable);
        menu.addSeparator();
        menu.addItem(6, "Split Here", editable && canSplitHere);
        menu.addItem(7, "Split at Playhead", editable);
        menu.addItem(8, owner.selection.size() == 1 ? "Join with Next Clip" : "Join Clips", editable && !owner.joinTargets().empty());
        menu.addSeparator();
        menu.addItem(9, "Delete", editable);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
            [safe = juce::Component::SafePointer<ExternalArranger>(&owner), clipId, lane, position](int result)
            {
                if (safe == nullptr)
                    return;
                switch (result)
                {
                    case 1: if (safe->onEditClip) safe->onEditClip(lane + 1, clipId); break;
                    case 2: safe->cutSelection(); break;
                    case 3: safe->copySelection(); break;
                    case 4: safe->pasteAt(lane + 1, position); break;
                    case 5: safe->duplicateSelection(); break;
                    case 6: safe->splitAt(clipId, position); break;
                    case 7: safe->splitAtPlayhead(); break;
                    case 8: safe->joinSelection(); break;
                    case 9: safe->deleteSelection(); break;
                    default: break;
                }
            });
    }

    void showEmptyMenu(int lane, juce::int64 position)
    {
        const bool editable = owner.isEditable();
        juce::PopupMenu menu;
        menu.addItem(1, "Paste Here", editable && owner.canPaste());
        menu.addItem(2, "Add Clip (One Bar)", editable);
        menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this).withMousePosition(),
            [safe = juce::Component::SafePointer<ExternalArranger>(&owner), lane, position](int result)
            {
                if (safe == nullptr)
                    return;
                if (result == 1)
                    safe->pasteAt(lane + 1, position);
                else if (result == 2)
                    if (const auto id = safe->addBar(lane + 1, position))
                        safe->setSelection({ id });
            });
    }

    ExternalArranger& owner;
    Hit hover, downHit;
    juce::int64 splitHover = -1;
    bool dragActive = false, dragCopy = false, drawing = false;
    juce::int64 downSample = 0, drawStart = 0, drawEnd = 0;
    int downLane = 0;
    std::optional<Arrangement> preview;
    DragCopies previewCopies;
    std::optional<juce::Rectangle<float>> marquee;
    std::set<juce::int64> marqueeBase;
};

//==============================================================================
ExternalArranger::ExternalArranger(AudioEngine& e, Project& p)
    : engine(e), project(p), ruler(e, p, view), lanes(std::make_unique<Lanes>(*this))
{
    setWantsKeyboardFocus(true);
    addAndMakeVisible(ruler);
    addAndMakeVisible(*lanes);
    ruler.onViewChanged = [this] { viewChanged(); };
    ruler.onPunchChanged = [this] { lanes->repaint(); };

    const std::array tools { std::pair { &selectTool, Tool::Select }, std::pair { &drawTool, Tool::Draw },
                             std::pair { &splitTool, Tool::Split } };
    for (auto [button, which] : tools)
    {
        button->setClickingTogglesState(false);
        button->setColour(juce::TextButton::buttonOnColourId, Theme::accent.withAlpha(0.6f));
        button->onClick = [this, which] { setTool(which); };
        addAndMakeVisible(*button);
    }
    selectTool.setTooltip("Select tool: click to select, drag clips to move them, drag an edge to trim");
    drawTool.setTooltip("Draw tool: drag on an empty lane to draw a new clip");
    splitTool.setTooltip("Split tool: click a clip to cut it there");
    join.setTooltip("Join the selected clips (one clip: join it with the next on its channel)");
    join.onClick = [this] { joinSelection(); };
    addAndMakeVisible(join);
    fit.setTooltip("Fit every channel and the whole song in view");
    fit.onClick = [this] { fitRows(); zoomToFit(); };
    addAndMakeVisible(fit);

    hScroll.onScroll = [this](double start) { view.viewStart = start; viewChanged(); };
    hScroll.onZoom = [this](double start, double visible)
    {
        view.samplesPerPixel = juce::jlimit(TimelineView::kMinSamplesPerPixel, TimelineView::kMaxSamplesPerPixel,
                                            visible / juce::jmax(1, lanes->getWidth()));
        view.viewStart = start;
        viewChanged();
    };
    hScroll.onFit = [this] { zoomToFit(); };
    addAndMakeVisible(hScroll);
    vScroll.onScroll = [this](double start) { scrollY = juce::roundToInt(start); viewChanged(); };
    vScroll.onZoom = [this](double start, double visible)
    {
        const double height = rowHeight * juce::jmax(1, lanes->getHeight()) / juce::jmax(1.0, visible);
        setRowHeight(juce::roundToInt(height), juce::roundToInt(start * height / rowHeight));
    };
    vScroll.onFit = [this] { fitRows(); };
    addAndMakeVisible(vScroll);
    setTool(Tool::Select);
    startTimerHz(30);
}

ExternalArranger::~ExternalArranger() = default;

juce::Component& ExternalArranger::getLanes() { return *lanes; }

void ExternalArranger::setTrack(int nextTrack)
{
    if (track != nextTrack)
    {
        selection.clear();
        if (!rowsFitted && lanes->getHeight() > 0)
            fitRows();
    }
    track = nextTrack;
    refresh();
}

void ExternalArranger::refresh()
{
    if (document != project.getEdit().state)
    {
        document = project.getEdit().state;
        clipboard.clear();
        selection.clear();
    }
    pruneSelection();
    updateButtons();
    viewChanged();
}

bool ExternalArranger::isEditable() const
{
    return engine.isExternalTrack(track) && engine.getState() != AudioEngine::State::Recording;
}

int ExternalArranger::selectedChannel() const
{
    return engine.isExternalTrack(track) ? engine.getExternalChannel(track) : 1;
}

void ExternalArranger::selectChannel(int channel)
{
    if (channel != selectedChannel() && isEditable() && onSelectChannel)
        onSelectChannel(channel);
    repaint();
}

void ExternalArranger::setTool(Tool next)
{
    tool = next;
    selectTool.setToggleState(tool == Tool::Select, juce::dontSendNotification);
    drawTool.setToggleState(tool == Tool::Draw, juce::dontSendNotification);
    splitTool.setToggleState(tool == Tool::Split, juce::dontSendNotification);
    lanes->repaint();
}

void ExternalArranger::setSelection(std::set<juce::int64> ids)
{
    selection = std::move(ids);
    pruneSelection();
    updateButtons();
    lanes->repaint();
}

void ExternalArranger::pruneSelection()
{
    const auto& data = lanesData();
    for (auto it = selection.begin(); it != selection.end();)
        it = data.findClip(*it) == nullptr ? selection.erase(it) : std::next(it);
}

juce::int64 ExternalArranger::snapped(juce::int64 s, const juce::ModifierKeys& mods) const
{
    const bool snapOn = snapSource != nullptr ? snapSource->snapOn : view.snapOn;
    if (!snapOn || mods.isCommandDown())
        return s;
    return Grid::make(engine, view).snap(s);
}

std::set<juce::int64> ExternalArranger::joinTargets() const
{
    const auto& data = lanesData();
    if (selection.size() == 1)
    {
        int lane = -1;
        if (const auto* clip = data.findClip(*selection.begin(), &lane))
        {
            const auto& clips = data.tracks[static_cast<size_t>(lane)];
            const auto next = std::find_if(clips.begin(), clips.end(), [clip](const Clip& c) { return c.start >= clip->end(); });
            if (next != clips.end())
                return { clip->id, next->id };
        }
        return {};
    }
    for (const auto& lane : data.tracks)
        if (std::count_if(lane.begin(), lane.end(), [this](const Clip& c) { return selection.count(c.id) != 0; }) >= 2)
            return selection;
    return {};
}

void ExternalArranger::selectPlaced(const std::vector<std::pair<int, juce::int64>>& placed)
{
    selection.clear();
    const auto& data = lanesData();
    for (const auto& [lane, start] : placed)
        if (juce::isPositiveAndBelow(lane, data.laneCount()))
            for (const auto& clip : data.tracks[static_cast<size_t>(lane)])
                if (clip.start == start)
                    selection.insert(clip.id);
    updateButtons();
    lanes->repaint();
}

void ExternalArranger::copySelection()
{
    auto copied = lanesData().copyClips(selection);
    if (!copied.empty())
        clipboard = std::move(copied);
    updateButtons();
}

void ExternalArranger::cutSelection()
{
    if (!isEditable())
        return;
    copySelection();
    deleteSelection();
}

void ExternalArranger::pasteAt(int channel, juce::int64 position)
{
    if (clipboard.empty() || !isEditable())
        return;
    std::vector<std::pair<int, juce::int64>> placed;
    project.performExternal(track, [&](Arrangement& a)
    {
        for (const auto id : a.pasteToLanes(clipboard, channel - 1, position))
        {
            int lane = 0;
            if (const auto* clip = a.findClip(id, &lane))
                placed.emplace_back(lane, clip->start);
        }
        return !placed.empty();
    });
    selectPlaced(placed);
}

void ExternalArranger::pasteAtPlayhead()
{
    // The topmost copied clip goes on the selected channel, the earliest at the playhead.
    if (clipboard.empty() || !isEditable())
        return;
    const auto position = engine.getPosition();
    pasteAt(selectedChannel(), position);
    if (!selection.empty())
        engine.setPosition(position + Arrangement::lengthOf(clipboard));
}

void ExternalArranger::duplicateSelection()
{
    // A copy straight after the selection, on the same channels.
    if (!isEditable())
        return;
    const auto& data = lanesData();
    const auto copied = data.copyClips(selection);
    if (copied.empty())
        return;
    juce::int64 end = 0;
    int top = kChannels;
    for (int lane = 0; lane < data.laneCount(); ++lane)
        for (const auto& c : data.tracks[static_cast<size_t>(lane)])
            if (selection.count(c.id) != 0)
            {
                end = std::max(end, c.end());
                top = std::min(top, lane);
            }
    const auto saved = std::exchange(clipboard, copied);
    pasteAt(top + 1, end);
    clipboard = saved;
    updateButtons();
}

void ExternalArranger::deleteSelection()
{
    if (!isEditable())
        return;
    const auto ids = selection;
    project.performExternal(track, [ids](Arrangement& a)
    {
        bool any = false;
        for (const auto id : ids)
            any = a.removeClip(id) || any;
        return any;
    });
    selection.clear();
    updateButtons();
    lanes->repaint();
}

void ExternalArranger::splitAt(juce::int64 clipId, juce::int64 position)
{
    if (!isEditable())
        return;
    // A clip that's one of several selected splits them all, where they cross the position.
    std::set<juce::int64> ids { clipId };
    if (selection.count(clipId) != 0)
        ids = selection;
    project.performExternal(track, [ids, position](Arrangement& a)
    {
        bool any = false;
        for (const auto id : ids)
            any = a.splitClip(id, position) || any;
        return any;
    });
    pruneSelection();
    updateButtons();
}

void ExternalArranger::splitAtPlayhead()
{
    if (!isEditable())
        return;
    const auto playhead = engine.getPosition();
    auto ids = selection;
    // Nothing selected: whatever is under the playhead on the selected channel.
    if (ids.empty())
        for (const auto& c : lanesData().tracks[static_cast<size_t>(selectedChannel() - 1)])
            if (playhead > c.start && playhead < c.end())
                ids.insert(c.id);
    project.performExternal(track, [ids, playhead](Arrangement& a)
    {
        bool any = false;
        for (const auto id : ids)
            any = a.splitClip(id, playhead) || any;
        return any;
    });
    pruneSelection();
    updateButtons();
}

void ExternalArranger::joinSelection()
{
    if (!isEditable())
        return;
    const auto targets = joinTargets();
    if (targets.empty())
        return;
    const auto joined = project.joinExternalClips(track, targets);
    if (!joined.empty())
        selection = joined;
    pruneSelection();
    updateButtons();
    lanes->repaint();
}

void ExternalArranger::selectAll()
{
    selection.clear();
    for (const auto& lane : lanesData().tracks)
        for (const auto& c : lane)
            selection.insert(c.id);
    updateButtons();
    lanes->repaint();
}

void ExternalArranger::toggleArm(int channel)
{
    if (!isEditable() || !juce::isPositiveAndBelow(channel - 1, kChannels))
        return;
    auto part = engine.getExternalPart(track, channel);
    part.armed = !part.armed;
    engine.setExternalPart(track, channel, part);
    repaint();
}

juce::int64 ExternalArranger::addBar(int channel, juce::int64 position)
{
    if (!isEditable() || !juce::isPositiveAndBelow(channel - 1, kChannels))
        return 0;
    position = std::max<juce::int64>(0, position);
    const double bar = engine.getSamplesPerBeat() * juce::jmax(1, engine.beatsPerBar.load());
    const double index = std::floor(static_cast<double>(position) / bar);
    auto start = static_cast<juce::int64>(std::llround(index * bar));
    auto end = static_cast<juce::int64>(std::llround((index + 1.0) * bar));
    for (const auto& c : lanesData().tracks[static_cast<size_t>(channel - 1)])
    {
        if (c.end() <= position)
            start = juce::jmax(start, c.end());
        else if (c.start > position)
            end = juce::jmin(end, c.start);
        else
            return 0;
    }
    if (end - start < Arrangement::kMinClipLength)
        return 0;
    return project.createExternalClip(track, channel, start, end - start);
}

void ExternalArranger::movePlayhead(int direction, bool byBar)
{
    const auto grid = Grid::make(engine, view);
    const auto step = static_cast<juce::int64>(byBar ? grid.samplesPerBar() : grid.step);
    engine.setPosition(std::max<juce::int64>(0, grid.snap(engine.getPosition()) + direction * step));
    viewChanged();
}

void ExternalArranger::performShortcut(Shortcuts::Command command)
{
    using namespace Shortcuts;
    switch (command)
    {
        case cmdCopy: copySelection(); break;
        case cmdCut: cutSelection(); break;
        case cmdPaste: pasteAtPlayhead(); break;
        case cmdDuplicate: duplicateSelection(); break;
        case cmdDelete: deleteSelection(); break;
        case cmdSplit: splitAtPlayhead(); break;
        case cmdJoin: joinSelection(); break;
        case cmdSelectAll: selectAll(); break;
        case cmdPrevious: movePlayhead(-1, false); break;
        case cmdNext: movePlayhead(1, false); break;
        case cmdPreviousBar: movePlayhead(-1, true); break;
        case cmdNextBar: movePlayhead(1, true); break;
        default: break;
    }
}

void ExternalArranger::updateButtons()
{
    const bool editable = isEditable();
    for (auto* button : { &selectTool, &drawTool, &splitTool })
        button->setEnabled(engine.isExternalTrack(track));
    join.setEnabled(editable && !joinTargets().empty());
}

//==============================================================================
juce::Rectangle<int> ExternalArranger::headerArea() const
{
    return { 0, lanes->getY(), kHeaderWidth, lanes->getHeight() };
}

juce::Rectangle<int> ExternalArranger::rowHeader(int channel) const
{
    return { 0, lanes->getY() + (channel - 1) * rowHeight - scrollY, kHeaderWidth, rowHeight };
}

juce::Rectangle<int> ExternalArranger::armButton(int channel) const
{
    const auto row = rowHeader(channel);
    const int size = juce::jlimit(10, 20, rowHeight - 6);
    return { row.getRight() - size - 8, row.getCentreY() - size / 2, size, size };
}

void ExternalArranger::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    g.setColour(Theme::bg);
    g.drawHorizontalLine(Ruler::baseHeight - 1, 0.0f, static_cast<float>(kHeaderWidth));

    const auto area = headerArea();
    g.saveState();
    g.reduceClipRegion(area);
    const int selected = selectedChannel();
    for (int ch = 1; ch <= kChannels; ++ch)
    {
        const auto row = rowHeader(ch);
        if (!row.intersects(area))
            continue;
        g.setColour(ch == selected ? Theme::accent.withAlpha(0.22f) : ch % 2 == 1 ? Theme::panelLight : Theme::panel);
        g.fillRect(row);
        g.setColour(channelColour(ch));
        g.fillRect(row.withWidth(4).reduced(0, 1));
        g.setColour(ch == selected ? Theme::text : Theme::textDim);
        g.setFont(Theme::font(static_cast<float>(juce::jlimit(9, 13, rowHeight - 6)), ch == selected));
        g.drawText("MIDI " + juce::String(ch), row.withTrimmedLeft(10).withTrimmedRight(36), juce::Justification::centredLeft, true);

        const auto arm = armButton(ch).toFloat();
        const bool armed = engine.isExternalTrack(track) && engine.getExternalPart(track, ch).armed;
        g.setColour(armed ? Theme::record : Theme::control);
        g.fillEllipse(arm);
        g.setColour(armed ? Theme::text : Theme::record.withAlpha(0.8f));
        g.drawEllipse(arm.reduced(0.5f), 1.0f);
        g.setFont(Theme::font(arm.getHeight() * 0.6f, true));
        g.drawText("R", arm, juce::Justification::centred, false);

        g.setColour(Theme::bg);
        g.drawHorizontalLine(row.getBottom() - 1, 0.0f, static_cast<float>(kHeaderWidth));
    }
    g.restoreState();
}

void ExternalArranger::mouseDown(const juce::MouseEvent& e)
{
    grabKeyboardFocus();
    if (!headerArea().contains(e.getPosition()))
        return;
    const int channel = juce::jlimit(1, kChannels, (e.y - lanes->getY() + scrollY) / juce::jmax(1, rowHeight) + 1);
    if (armButton(channel).expanded(2).contains(e.getPosition()))
        toggleArm(channel);
    else
        selectChannel(channel);
}

void ExternalArranger::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& wheel)
{
    if (headerArea().contains(e.getPosition()))
    {
        scrollY -= static_cast<int>(std::round(wheel.deltaY * 300.0));
        viewChanged();
    }
}

void ExternalArranger::resized()
{
    auto r = getLocalBounds();
    auto corner = juce::Rectangle<int>(0, 0, kHeaderWidth, Ruler::baseHeight).reduced(4, 3);
    auto toolRow = corner.removeFromTop(corner.getHeight() / 2);
    const int toolWidth = toolRow.getWidth() / 3;
    selectTool.setBounds(toolRow.removeFromLeft(toolWidth).reduced(1));
    drawTool.setBounds(toolRow.removeFromLeft(toolWidth).reduced(1));
    splitTool.setBounds(toolRow.reduced(1));
    join.setBounds(corner.removeFromLeft(corner.getWidth() / 2).reduced(1));
    fit.setBounds(corner.reduced(1));

    auto bottom = r.removeFromBottom(ZoomScrollBar::kHeight);
    bottom.removeFromLeft(kHeaderWidth);
    bottom.removeFromRight(ZoomScrollBar::kHeight);
    hScroll.setBounds(bottom);
    auto top = r.removeFromTop(Ruler::baseHeight);
    top.removeFromLeft(kHeaderWidth);
    top.removeFromRight(ZoomScrollBar::kHeight);
    ruler.setBounds(top);
    r.removeFromLeft(kHeaderWidth);
    vScroll.setBounds(r.removeFromRight(ZoomScrollBar::kHeight));
    lanes->setBounds(r);
    // Rows fill the panel until they're zoomed taller than fits.
    if (lanes->getHeight() > 0 && engine.isExternalTrack(track)
        && (!rowsFitted || kChannels * rowHeight < lanes->getHeight()))
        fitRows();
    viewChanged();
}

void ExternalArranger::setRowHeight(int height, int newScrollY)
{
    rowHeight = juce::jlimit(kMinRowHeight, kMaxRowHeight, height);
    scrollY = newScrollY;
    viewChanged();
}

void ExternalArranger::fitRows()
{
    rowsFitted = true;
    setRowHeight(juce::jlimit(kMinRowHeight, kMaxRowHeight, lanes->getHeight() / kChannels), 0);
}

void ExternalArranger::zoomToFit()
{
    auto end = engine.toSamples(project.getEdit().getLength());
    for (const auto& lane : lanesData().tracks)
        for (const auto& c : lane)
            end = std::max(end, c.end());
    const double length = end > 0 ? static_cast<double>(end) * 1.05 : engine.getSampleRate() * 60.0;
    view.samplesPerPixel = juce::jlimit(TimelineView::kMinSamplesPerPixel, TimelineView::kMaxSamplesPerPixel,
                                        length / juce::jmax(100, lanes->getWidth()));
    view.viewStart = 0.0;
    viewChanged();
}

void ExternalArranger::viewChanged()
{
    const int content = kChannels * rowHeight;
    scrollY = juce::jlimit(0, juce::jmax(0, content - lanes->getHeight()), scrollY);
    const int shown = juce::jmax(1, lanes->getHeight());
    vScroll.setVisibleLimits(static_cast<double>(shown) * rowHeight / kMaxRowHeight,
                             static_cast<double>(shown) * rowHeight / kMinRowHeight);
    vScroll.setRange(juce::jmax(content, scrollY + shown), scrollY, shown);

    const double sr = engine.getSampleRate();
    const double visible = view.samplesPerPixel * juce::jmax(1, lanes->getWidth());
    const double end = juce::jmax(static_cast<double>(engine.toSamples(project.getEdit().getLength())) + sr * 30.0,
                                  view.viewStart + visible, sr * 120.0);
    hScroll.setVisibleLimits(TimelineView::kMinSamplesPerPixel * juce::jmax(1, lanes->getWidth()),
                             TimelineView::kMaxSamplesPerPixel * juce::jmax(1, lanes->getWidth()));
    hScroll.setRange(end, view.viewStart, visible);
    ruler.repaint();
    lanes->repaint();
    repaint(headerArea());
}

void ExternalArranger::timerCallback()
{
    if (!isShowing())
        return;
    if (snapSource != nullptr)
        view.snapOn = snapSource->snapOn;
    const auto position = engine.getPosition();
    if (position == lastPosition)
        return;
    lastPosition = position;
    if (engine.getState() != AudioEngine::State::Stopped)
    {
        // Page the view along with the playhead, as the arrangement does.
        const float x = view.xFor(position);
        const float w = static_cast<float>(lanes->getWidth());
        if (x > w * 0.9f || x < 0.0f)
        {
            view.viewStart = juce::jmax(0.0, static_cast<double>(position) - w * 0.1 * view.samplesPerPixel);
            viewChanged();
            return;
        }
    }
    ruler.repaint();
    lanes->repaint();
}
