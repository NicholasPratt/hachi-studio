#pragma once

#include "Ruler.h"
#include "TrackLanes.h"
#include "TrackHeader.h"
#include "ZoomScrollBar.h"

class LyricEditorWindow;

/** Ruler on top, track headers on the left, clip lanes in the middle, scrollbars. */
class ArrangeView : public juce::Component,
                    public juce::DragAndDropContainer,
                    private juce::ScrollBar::Listener
{
public:
    std::function<void(int, TrackHeader::ExternalPage)> onOpenExternal;
    std::function<void()> onShowMidiSettings;   // a track asked for the MIDI Settings window
    ArrangeView(AudioEngine&, Project&);
    ~ArrangeView() override;

    void resized() override;
    void paint(juce::Graphics&) override;

    /** Call regularly (UI timer): redraws the moving parts and follows the playhead. */
    void tick();
    void viewChanged();
    void projectChanged();

    void mouseWheelMove(const juce::MouseEvent&, const juce::MouseWheelDetails&) override;

    void zoom(double factor);
    void zoomToFit();
    /** Sets the tracks' height (limited to what's allowed) and the vertical scroll position. */
    void setTrackHeight(int rowHeight, double scrollY);
    /** Makes the tracks as tall as fits them all in the view. */
    void fitTracks();
    void setInputs(const std::vector<AudioEngine::Input>& inputs);
    void setMeter(int track, float l, float r) { headers[(size_t) track]->setMeter(l, r); }

    int getSelectedTrack() const { return selectedTrack; }
    TrackLanes& getLanes() { return lanes; }
    Ruler& getRuler() { return ruler; }
    /** Shows or hides the Chords and Lyrics rows. */
    void showSongwriting(bool);
    TimelineView& getView() { return view; }

    static constexpr int kHeaderWidth = 236;


private:
    void scrollBarMoved(juce::ScrollBar*, double newRangeStart) override;
    void selectTrack(int t);
    /** Lights the headers and lanes of the tracks an edit (split, delete...) acts on: the
        tracks holding selected clips, or with none selected, the selected track. */
    void updateEditTargets();
    void layoutHeaders();
    void showLyricEditor();
    juce::int64 contentEndSample() const;

    AudioEngine& engine;
    Project& project;
    TimelineView view;

    Ruler ruler;
    juce::TextButton songwriting { "Show songwriting" }, chordPreview { "Preview off" }, lyricEditor { "Lyric Editor..." };
    std::unique_ptr<LyricEditorWindow> lyricWindow;
    TrackLanes lanes;
    juce::Component headerColumn;
    std::array<std::unique_ptr<TrackHeader>, kNumTracks> headers;
    int laidOutHeight = -1;
    ZoomScrollBar hScroll, vScroll { true };
    juce::ScrollBar lyricScroll { true };
    int selectedTrack = 0;
};
