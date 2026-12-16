#pragma once

#include "TimelineView.h"
#include "../Project/Project.h"
#include "../Audio/AutomationLanes.h"
#include <array>
#include <map>
#include <optional>
#include <set>

/**
    The clip area: one horizontal lane per track.

    Mouse:
      click a clip            select it (shift-click adds to the selection)
      click a clip's +        (bottom right, on a hovered or selected clip) duplicate it straight after
                              itself; with several selected, the whole selection
      drag a clip             move it, in time and onto other tracks (snaps to the grid)
      cmd-drag a clip         copy it, or copy the selection if the clip is selected
      drag a clip's edge      trim it
      drag a top corner       adjust the fade-in or fade-out
      click empty space       move the playhead there
      drag on empty space     draw a rectangle: selects the clips it touches (shift adds to the
                              selection), then offers join / normalise / transpose and more
      right-click a clip      cut / copy / paste / duplicate / split / delete / fades / gain /
                              join / normalise / transpose
      right-click empty space paste the copied clips there; on a MIDI track, add a one-bar clip
      wheel / trackpad        scroll;  cmd + wheel or pinch to zoom
      press cmd during a move to bypass snapping; hold cmd to bypass snapping when trimming
      drop audio files        import them at the drop point
      double-click            on a MIDI clip: edit its notes; on an empty MIDI lane: add a one-bar clip

    The A button in a track's header opens a row under the track's clips, as tall as they
    are. It shows one of the track's automation lanes at a time; the tabs in the header
    choose which. Each lane has one control. A knob's lane is a curve with the knob's taper: click
    to add a point, drag to move it, double-click to delete it. A control with states (a
    filter type, a switch) is a row of named blocks that only ever holds one state: click a
    block to choose its state (for the whole block, or from where you clicked), drag a
    change to move it, double-click a change to remove it. Right-click a lane to clear it.

    During a drag the edit is applied to a preview copy of the arrangement. It's
    committed as one undo step on mouse-up.
*/
class TrackLanes : public juce::Component,
                   public juce::FileDragAndDropTarget,
                   public juce::DragAndDropTarget
{
public:
    TrackLanes(AudioEngine&, Project&, TimelineView&);

    static constexpr int kTrackHeight = 84;   // the clips' row at the default zoom; an open automation lane adds a row below
    static constexpr int kLaneHeight = kTrackHeight;   // the automation lane's row at the default zoom
    static constexpr int kMinTrackHeight = 56, kMaxTrackHeight = 260;
    /** The height of each track's clip row, and of an open automation lane: the vertical zoom. */
    int rowHeight = kTrackHeight;
    int scrollY = 0;
    void tickPlayhead();
    int getContentHeight() const;
    /** A track's top and height in the content (not scrolled), including an open lane. */
    int trackTop(int track) const;
    int trackHeight(int track) const;
    int trackAtY(float y) const;
    /** The automation lane under a point (in this component), or -1 for the clips. */
    int laneAtY(int track, float y) const;

    const std::set<juce::int64>& getSelection() const { return selection; }
    bool canCopyAutomationRange() const;
    bool canPasteAutomationRange() const;
    bool copyAutomationRange();
    bool pasteAutomationRange();
    void selectAll();
    void clearSelection() { selection.clear(); repaint(); }
    void setSelection(std::set<juce::int64> ids) { selection = std::move(ids); repaint(); }
    void pruneSelection();
    /** The tracks an edit acts on, tinted so they stand out. */
    void setEditTargets(const std::array<bool, kNumTracks>& t) { if (t != editTargets) { editTargets = t; repaint(); } }
    /** What Join acts on: the selected clips, or with one clip selected, it and the next
        clip on its track. Empty when there's nothing to join. */
    std::set<juce::int64> joinTargets() const;
    /** Joins joinTargets(), selects the result, and reports any problem. */
    void joinSelection();

    std::function<void()> onViewChanged;    // scrolled or zoomed
    std::function<void(int)> onTrackClicked;
    std::function<void(juce::int64)> onEditMidiClip;   // open the note editor for this clip
    std::function<void()> onDetectChords;               // write the selected clips' chords to the Chords lane

    // The clipboard lives with the Edit menu; the right-click menus use it through these.
    std::function<void()> onCut, onCopy, onDuplicate;
    std::function<void()> onDuplicateOnce;   // one copy of the selection, straight after it (the clip's + button)
    std::function<void(int track, juce::int64 position)> onPaste;
    std::function<bool()> canPaste;

    void paint(juce::Graphics&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify(const juce::MouseEvent&, float scale) override;

    bool isInterestedInFileDrag(const juce::StringArray& files) override;
    void filesDropped(const juce::StringArray& files, int x, int y) override;

    bool isInterestedInDragSource(const SourceDetails&) override;
    void itemDragEnter(const SourceDetails&) override;
    void itemDragMove(const SourceDetails&) override;
    void itemDragExit(const SourceDetails&) override;
    void itemDropped(const SourceDetails&) override;

private:
    enum class Zone { None, Body, TrimStart, TrimEnd, FadeIn, FadeOut };
    struct Hit { juce::int64 clipId = 0; int track = -1; Zone zone = Zone::None; };
    using DragCopies = std::map<juce::int64, juce::int64>; // preview clip ID -> source clip ID

    Hit findHit(juce::Point<float> p) const;
    juce::Rectangle<float> clipRect(const Clip& c, int track) const;
    juce::int64 snapped(juce::int64 s, const juce::ModifierKeys& mods) const;
    std::function<bool(Arrangement&)> editForDrag(const juce::MouseEvent&, DragCopies&) const;
    juce::Rectangle<float> takeControl(const Clip&, int track) const;
    /** The + button in a hovered or selected clip's bottom-right corner, or empty when the clip is too small. */
    juce::Rectangle<float> duplicateButton(const Clip&, int track) const;
    void showClipMenu(juce::int64 clipId, int track, juce::int64 position);
    /** position is snapped, for pasting; clicked is exactly where the mouse was. */
    void addTakeHistory(juce::PopupMenu&, int track, juce::int64 sample);
    void showEmptyMenu(int track, juce::int64 position, juce::int64 clicked);
    /** Join, normalise and transpose, for the selection. */
    void addSelectionActions(juce::PopupMenu&) const;
    /** Runs a menu result from addSelectionActions; false if it wasn't one of those. */
    bool performSelectionAction(int result);
    void updateMarquee(const juce::MouseEvent&);

    void paintGrid(juce::Graphics&, float top, float bottom);
    void paintClip(juce::Graphics&, const Clip&, int track, bool selected, bool hovered);
    void paintLiveTakes(juce::Graphics&);
    void paintNotes(juce::Graphics&, const Clip&, juce::Rectangle<float> area, juce::Colour);

    // Automation lanes
    struct AutomationRange
    {
        juce::ValueTree editState;
        juce::String key;
        int track = -1, lane = -1;
        juce::int64 anchor = 0, cursor = 0;
    } automationRange, copiedAutomationRange;
    std::vector<Automation::RangePoint> copiedAutomation;
    bool selectingAutomationRange = false;
    te::AutomatableParameter* automationRangeTarget() const;
    juce::Rectangle<float> midiWriteButton(int track) const;
    juce::Rectangle<float> laneRow(int track) const;    // the whole row
    juce::Rectangle<float> laneArea(int track) const;   // where the curve is drawn
    float yForValue(const Automation::Shape&, float value, juce::Rectangle<float> area) const;
    float valueAtY(const Automation::Shape&, float y, juce::Rectangle<float> area) const;
    int automationPointAt(const te::AutomatableParameter&, const Automation::Shape&, juce::Rectangle<float>, juce::Point<float>) const;
    /** The block boundary (a block index > 0) within a few pixels of x, or -1. */
    int boundaryAt(const te::AutomatableParameter&, float x) const;
    void paintLane(juce::Graphics&, int track, int lane);
    void paintCurve(juce::Graphics&, te::AutomatableParameter&, const Automation::Shape&, juce::Rectangle<float>);
    void paintBlocks(juce::Graphics&, te::AutomatableParameter&, const Automation::Shape&, juce::Rectangle<float>);
    void laneMouseDown(const juce::MouseEvent&, int track, int lane);
    void showStateMenu(int track, int lane, te::AutomatableParameter&, double time);
    void showLaneMenu(int track, int lane);
    struct AutomationDrag
    {
        int track = -1, lane = -1, index = -1, boundary = -1;   // a curve point, or a block boundary
        te::AutomatableParameter::Ptr param;
    } autoDrag;
    te::SmartThumbnail& thumbnailFor(const juce::File&);

    AudioEngine& engine;
    Project& project;
    TimelineView& view;

    std::set<juce::int64> selection;
    std::array<bool, kNumTracks> editTargets {};
    Hit hover;
    bool hoverDuplicate = false;   // the pointer is on the hovered clip's + button

    struct MidiDrop
    {
        int track;
        te::TimeRange range;
        juce::String name;
        int patternSlot = -1;
        te::BeatPosition patternStart;
    };
    std::optional<MidiDrop> midiDropAt(const SourceDetails&);
    void selectDroppedClip(te::MidiClip*, int track);
    std::optional<MidiDrop> midiDropPreview;

    // Drag state
    Hit dragHit;
    bool dragActive = false, dragCopy = false;
    juce::int64 dragDownSample = 0;
    int dragDownTrack = 0;
    std::optional<Arrangement> preview;
    DragCopies previewCopies;

    // Rectangle selection, while dragging on empty space
    std::optional<juce::Rectangle<float>> marquee;
    std::set<juce::int64> marqueeBase;   // the selection it adds to

    // Waveforms, built and cached by Tracktion. Keyed by file path.
    juce::int64 playheadSample = 0, lastIn = 0, lastOut = 0;
    AudioEngine::RangeMode lastRange = AudioEngine::RangeMode::Off;
    bool wasRecording = false;
    std::map<juce::String, std::unique_ptr<te::SmartThumbnail>> thumbnails;
    std::map<juce::String, te::RecordingThumbnailManager::Thumbnail::Ptr> recordingThumbs;
};
