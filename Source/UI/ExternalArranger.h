#pragma once

#include "Ruler.h"
#include "Shortcuts.h"
#include "TimelineView.h"
#include "ZoomScrollBar.h"
#include "../Project/Project.h"

/**
    An external MIDI track's 16 channels, one lane each: a view of the clips in the
    arrangement, edited in place. There's nothing to export: every edit is made to the
    channels' clips in the Edit, as one undo step, so the arrangement shows it at once.

    The ruler is the arrangement's (bars, sections, loop and punch range, playhead) with its
    own zoom and scroll; snapping follows the arrangement's snap setting.

    Row header:  click to select the channel (where paste and the piano roll go);
                 R arms the channel for recording. Any number of channels can be armed.

    Tools (top left): Select, Draw and Split.
      click a clip            select it (shift-click adds to the selection)
      drag a clip             move it in time and onto other channels (snaps to the grid);
                              cmd-drag copies it; the selection moves together
      drag a clip's edge      trim it; alt-drag the right edge to repeat the clip up to there
      drag on empty space     Select: select the clips in a rectangle;  Draw: draw a new clip
      click empty space       move the playhead there
      Split tool: click       cut the clip there (with several selected, all of them under it)
      double-click            on a clip: edit its notes;  on empty space: add a one-bar clip
      right-click             clip and lane menus
      wheel                   scroll;  cmd + wheel or pinch to zoom;  alt + wheel for row height
*/
class ExternalArranger final : public juce::Component, private juce::Timer
{
public:
    ExternalArranger(AudioEngine&, Project&);
    ~ExternalArranger() override;

    /** Shows this external track's channels. */
    void setTrack(int track);
    /** Call after the project changes. */
    void refresh();
    /** Snapping follows this view's setting (the arrangement's), when set. */
    void setSnapSource(const TimelineView* source) { snapSource = source; }

    std::function<void(int channel)> onSelectChannel;
    std::function<void(int channel, juce::int64 clipId)> onEditClip;

    enum class Tool { Select, Draw, Split };
    void setTool(Tool);
    Tool getTool() const { return tool; }

    const std::set<juce::int64>& getSelection() const { return selection; }
    void setSelection(std::set<juce::int64>);
    bool hasSelection() const { return !selection.empty(); }
    bool canPaste() const { return !clipboard.empty(); }
    bool isEditable() const;
    /** What Join acts on: the selected clips, or with one selected, it and the next on its channel. */
    std::set<juce::int64> joinTargets() const;

    void copySelection();
    void cutSelection();
    void pasteAtPlayhead();
    void pasteAt(int channel, juce::int64 position);
    void duplicateSelection();
    void deleteSelection();
    void splitAtPlayhead();
    void splitAt(juce::int64 clipId, juce::int64 position);
    void joinSelection();
    void selectAll();
    void toggleArm(int channel);
    /** Adds a clip filling the bar at this position on the channel, or the free part of it. Returns its id or 0. */
    juce::int64 addBar(int channel, juce::int64 position);
    void performShortcut(Shortcuts::Command);

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    static constexpr int kHeaderWidth = 132;
    static constexpr int kDefaultRowHeight = 26, kMinRowHeight = 16, kMaxRowHeight = 120;

    /** The clip area, for tests. */
    juce::Component& getLanes();
    juce::Rectangle<int> armButton(int channel) const;   // in this component
    int getRowHeight() const { return rowHeight; }
    TimelineView& getView() { return view; }

private:
    class Lanes;
    friend class Lanes;

    int selectedChannel() const;
    void selectChannel(int channel);
    const Arrangement& lanesData() const { return project.getExternalLanes(track); }
    juce::int64 snapped(juce::int64, const juce::ModifierKeys&) const;
    void selectPlaced(const std::vector<std::pair<int, juce::int64>>& placed);
    void pruneSelection();
    void viewChanged();
    void updateButtons();
    void setRowHeight(int height, int newScrollY);
    void fitRows();
    void zoomToFit();
    void movePlayhead(int direction, bool byBar);
    juce::Rectangle<int> headerArea() const;
    juce::Rectangle<int> rowHeader(int channel) const;
    void timerCallback() override;

    AudioEngine& engine;
    Project& project;
    const TimelineView* snapSource = nullptr;
    TimelineView view;
    int track = -1;
    int rowHeight = kDefaultRowHeight, scrollY = 0;
    bool rowsFitted = false;
    Tool tool = Tool::Select;
    std::set<juce::int64> selection;
    std::vector<ClipboardClip> clipboard;
    juce::ValueTree document;
    juce::int64 lastPosition = -1;

    Ruler ruler;
    std::unique_ptr<Lanes> lanes;
    ZoomScrollBar hScroll, vScroll { true };
    juce::TextButton selectTool { "Select" }, drawTool { "Draw" }, splitTool { "Split" },
                     join { "Join" }, fit { "Fit" };
};
