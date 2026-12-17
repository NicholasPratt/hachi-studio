#pragma once

#include "ExternalMidiPanel.h"
#include "ExternalArranger.h"

#include "Widgets.h"
#include "Shortcuts.h"
#include "ZoomScrollBar.h"
#include "../Project/Project.h"

/**
    Note editor for one MIDI clip, shown in the bottom panel.

    Mouse:
      click empty space        add a note (then drag to set its length)
      drag a note              move it in time and pitch (a label shows where it is going)
      drag a note's right end  change its length
      double-click a note      delete it (or select it and press Delete)
      right-click a note       select it and open its edit menu
      right-drag               select notes in a rectangle (Shift adds to the selection)
      click a key              play that note on the track (drag to play others)
      wheel                    scroll up and down (Shift: along the clip); hold Cmd while dragging for free placement
      Cmd-wheel or pinch       zoom in time; over the keyboard, Cmd-wheel makes the rows taller or shorter
      scroll bars              as in the arrangement: drag an end to zoom, double-click to fit

    The grid selector controls snapping and quantize. Choosing a scale automatically folds the
    keyboard to its notes. Turn Fold off to see every pitch. Each gesture is one undo step in the Edit's undo history.
*/
class PianoRoll : public juce::Component,
                  private juce::Timer
{
public:
    PianoRoll(AudioEngine&, Project&);
    ~PianoRoll() override;

    /** Shows this clip (an Arrangement clip id). */
    void setClip(juce::int64 clipId);
    /** Opens an external track's sequencer on one of its pages (0 notes, 1 patches, 2 mixer, 3 arranger). */
    void setExternalTrack(int track, int page = 0);
    juce::int64 getClipId() const { return clipId; }

    /** Call after the project changes: closes if the clip has gone. */
    void refresh();

    std::function<void()> onClose;
    std::function<void()> onExternalPageChanged;
    bool isExternalArrangerVisible() const { return externalTrack >= 0 && externalPage == 3; }
    /** The external track's channel arranger while it's showing, else nullptr. */
    ExternalArranger* getExternalArranger() const { return isExternalArrangerVisible() ? externalArranger.get() : nullptr; }
    /** The arrangement's view, whose snap setting the channel arranger follows. */
    void setArrangeView(const TimelineView* view) { arrangeView = view; }
    /** Opens the drum editor instead. The button for it shows while canShowDrums says so. */
    std::function<void(juce::int64)> onShowDrums;
    std::function<bool(juce::int64)> canShowDrums;

    bool hasSelectedNotes() const { return !selected.empty(); }
    bool canPasteNotesAtCursor() const { return canPasteAt(pasteBeat()); }
    void selectAllNotes();
    void copyNotes();
    void pasteNotesAtCursor() { pasteNotes(pasteBeat()); }
    void deleteNotes();
    void cutNotes() { copyNotes(); deleteNotes(); }
    void performShortcut(Shortcuts::Command);
    bool canDuplicateNotes() const;

    void paint(juce::Graphics&) override;
    void resized() override;
    void visibilityChanged() override;
    void mouseDown(const juce::MouseEvent&) override;
    void mouseDrag(const juce::MouseEvent&) override;
    void mouseUp(const juce::MouseEvent&) override;
    void mouseDoubleClick(const juce::MouseEvent&) override;
    void mouseMove(const juce::MouseEvent&) override;
    void mouseExit(const juce::MouseEvent&) override;
    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;
    void mouseMagnify(const juce::MouseEvent&, float scale) override;
    bool keyPressed(const juce::KeyPress&) override;

    /** Where things are drawn: a note's row (its top edge), a beat across the clip, a velocity or
        controller value in the lane below the notes. */
    float yForNote(int note) const;
    float xForBeat(double beat) const;
    float yForValue(int value) const;

    /** The visible part of the clip, in the clip's content beats. */
    juce::Range<double> viewBeats() const;
    /** Shows these content beats (limited to the clip); the whole clip shows it all again. */
    void setViewBeats(double start, double length);
    int getRowHeight() const { return rowHeight; }
    void setRowHeight(int height);

    static constexpr int kKeyboardWidth = 64, kHeaderHeight = 26, kRulerHeight = 16, kExpressionHeight = 76;
    static constexpr int kDefaultRowHeight = 12, kMinRowHeight = 5, kMaxRowHeight = 30;
    static constexpr int kMinHeight = 200;
    static constexpr int kMaxHeight = kHeaderHeight + kRulerHeight + kExpressionHeight + ZoomScrollBar::kHeight
                                    + 128 * kDefaultRowHeight;   // every note

private:
    void showClip(juce::int64);
    void followExternalPart();
    void refreshExternalControls();
    void setExternalPage(int page);
    int editorTop() const { return externalTrack >= 0 ? kHeaderHeight : 0; }
    te::MidiClip* clip() const { return project.getMidiClip(clipId); }
    juce::UndoManager& undo() { return project.getEdit().getUndoManager(); }

    juce::Rectangle<int> gridArea() const;
    juce::Rectangle<int> expressionArea() const;
    juce::Rectangle<int> keyboardArea() const;
    void pressKey(float y);   // plays the key at this height, releasing any other
    void releaseKey();
    int controllerNumber() const { return expression.getSelectedId() - 2; }
    int valueAtY(float y) const;
    void paintExpression(juce::Graphics&, te::MidiClip&);
    void paintKeyboard(juce::Graphics&);
    void paintRuler(juce::Graphics&, te::MidiClip&);
    void paintDragLabel(juce::Graphics&);
    void expressionMouseDown(const juce::MouseEvent&);
    void editExpression(const juce::MouseEvent&);
    te::MidiControllerEvent* controllerAt(juce::Point<float>) const;
    juce::Range<double> clipBeats() const;   // content beats from the clip's start to its end
    double beatAtX(float x) const;
    int noteAtY(float y) const;
    int rowOf(int note) const;   // the row showing this note, or the one it would be next to
    double songBeatOffset() const;   // song beat minus content beat
    juce::String positionText(double contentBeat) const;   // bar.beat.sixteenth in the song
    juce::String lengthText(double beats) const;
    double snap(double beat, const juce::ModifierKeys&) const;
    juce::Rectangle<float> noteBounds(const te::MidiNote&) const;
    te::MidiNote* noteAt(juce::Point<float>, bool& onRightEdge) const;
    double gridStep() const;
    double editBeat(float x, const juce::ModifierKeys&) const;
    double pasteBeat() const;
    double latestPasteBeat() const;
    bool canPasteAt(double beat) const;
    juce::Range<double> selectedBeatRange() const;
    std::vector<juce::ValueTree> copySelectedNotes(double origin) const;
    void insertNotes(const std::vector<juce::ValueTree>&, double beat, const juce::String& undoName);
    void nudgeNotes(double beats, int semitones);
    bool isSelected(const juce::ValueTree&) const;
    void updateSelectionControls();
    void updateMarquee(const juce::MouseEvent&);
    void showNoteMenu(const juce::MouseEvent&);
    void pasteNotes(double beat);
    void quantizeNotes();
    void centreOnNotes();
    void fitNotes();
    std::optional<juce::Range<int>> visiblePitchRange() const;
    bool pitchVisible(int pitch) const { return !fold.getToggleState() || key.contains(pitch); }
    void updateRows();   // after the key, Fold or the clip's notes change
    void updateScrollBars();
    void scrollRows(int top);
    void zoomTime(float x, double factor);
    void zoomRows(float y, double factor);
    void keyChanged();   // the key or scale menu changed
    void loadKey();      // shows the song's key
    double minViewLength() const;
    void setDragLabel(juce::String name, juce::String detail, juce::Point<float> at);

    AudioEngine& engine;
    Project& project;
    juce::int64 clipId = 0;
    int externalTrack = -1, externalChannel = 0, externalPage = 0;
    juce::int64 externalAnchor = 0;
    juce::ComboBox partSelector, clipSelector;
    juce::TextButton notesPage { "Notes & CC" }, patchesPage { "Patches" },
                     mixerPage { "MIDI Mixer" }, arrangerPage { "Arranger" }, addPartClip { "Add Clip" };
    std::vector<juce::int64> partClips;
    std::unique_ptr<ExternalMidiPanel> externalPanel;
    std::unique_ptr<ExternalArranger> externalArranger;
    const TimelineView* arrangeView = nullptr;

    // Vertical layout: the notes shown, top to bottom (all 128, or with Fold only those in the
    // scale), the first one visible, and how tall each row is.
    std::vector<int> rows;
    int topRow = 127 - 84;
    int rowHeight = kDefaultRowHeight;
    int visibleRowCount() const;
    // Horizontal: the whole clip, unless zoomed in on part of it.
    bool zoomed = false;
    double viewStart = 0, viewLength = 4;
    ZoomScrollBar hScroll, vScroll { true };
    static constexpr double kTicksPerBeat = 960;   // the horizontal bar's units

    Scales::Key key;
    int hoverNote = -1;
    struct DragLabel { juce::String name, detail; juce::Point<float> at; };
    std::optional<DragLabel> dragLabel;

    void updateDrumsButton();
    juce::TextButton closeButton { "Close" }, drums { "Drum Editor" }, quantize { "Quantize" }, fold { "Fold" };
    juce::ComboBox subdivision, expression, keyRoot, keyScale;

    // Drag state
    enum class Drag { None, Move, Resize, Select, Velocity, Controller, Keys };
    Drag drag = Drag::None;
    juce::ValueTree dragController;
    juce::ValueTree dragNote;   // the note's state: survives the MidiList rebuilding its objects
    double dragStartBeat = 0, dragLength = 1, dragDownBeat = 0;
    int dragDownNote = 60;
    struct DraggedNote { juce::ValueTree state; double start, length; int pitch; };
    std::vector<DraggedNote> movingNotes;
    std::vector<juce::ValueTree> selected, selectionBeforeDrag, clipboard;
    std::optional<juce::Rectangle<float>> marquee;
    std::optional<double> insertionBeat;
    float velocityDragStartY = 0;
    std::vector<std::pair<juce::ValueTree, int>> velocityBeforeDrag;
    double lastLength = 1.0;

    // Keys played on the keyboard. A key sounds for at least kMinKeyMs: live notes are all
    // stamped at the start of an audio block, where note-offs are sorted before note-ons, so
    // a key pressed and released within one block would never stop.
    struct Key { int note, track, channel; juce::uint32 pressedAt; bool held; };
    std::vector<Key> keys;
    static constexpr juce::uint32 kMinKeyMs = 100;
    int heldKey = -1;   // the one under the mouse (or the note being dragged), or -1
    void playKey(int note);   // also used to hear a note as it's added or dragged
    void timerCallback() override { releaseKeys(false); }
    void releaseKeys(bool now);   // sends the note-offs that are due, or all of them
    void sendKey(const Key&, bool on);
};
