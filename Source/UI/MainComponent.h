#pragma once

#include "ArrangeView.h"
#include "../Audio/MonitorBuffer.h"
#include "MixerPanel.h"
#include "MiniMixer.h"
#include "PianoRoll.h"
#include "DrumClipEditor.h"
#include "PluginWindows.h"
#include "TransportBar.h"
#include "../Project/SongLibrary.h"

/** The edge between the arrangement and the bottom panel: drag it to resize the panel,
    double-click it for the usual height. */
class PanelDivider : public juce::Component
{
public:
    PanelDivider() { setMouseCursor(juce::MouseCursor::UpDownResizeCursor); }

    std::function<int()> panelHeight;           // the panel's height now
    std::function<void(int height)> onDrag;
    std::function<void()> onDragEnd, onReset;

    void paint(juce::Graphics&) override;
    void mouseEnter(const juce::MouseEvent&) override { repaint(); }
    void mouseExit(const juce::MouseEvent&) override { repaint(); }
    void mouseDown(const juce::MouseEvent&) override { heightAtStart = panelHeight(); repaint(); }
    void mouseDrag(const juce::MouseEvent& e) override;
    void mouseUp(const juce::MouseEvent& e) override;
    void mouseDoubleClick(const juce::MouseEvent&) override { onReset(); }

    static constexpr int kThickness = 6;

private:
    int heightAtStart = 0;
};

class MainComponent : public juce::Component,
                      public juce::MenuBarModel,
                      public juce::KeyListener,
                      private juce::Timer,
                      private juce::ChangeListener,
                      private juce::FocusChangeListener
{
public:
    MainComponent();
    ~MainComponent() override;

    void paint(juce::Graphics&) override;
    void resized() override;
    void mouseDown(const juce::MouseEvent&) override;
    void parentHierarchyChanged() override;

    /** Asks to save unsaved changes (in appliance mode, to shut down), then calls `quit` unless the user cancels. */
    void requestQuit(std::function<void()> quit);

   #if JUCE_DEBUG
    /** Dev aid: `Hachi Studio --snapshot out.png [--import file.wav ...] [--mixer]` renders the UI to a PNG and quits. */
    void runDebugSnapshot(const juce::StringArray& args);
    /** Dev aid: `Hachi Studio --diagnose` prints the audio device setup and input levels, then quits. */
    void runDiagnostics();
   #endif

    // MenuBarModel
    juce::StringArray getMenuBarNames() override;
    juce::PopupMenu getMenuForIndex(int index, const juce::String& name) override;
    void menuItemSelected(int itemId, int topLevelMenuIndex) override;

    // KeyListener for keys that reach the main editor.
    bool keyPressed(const juce::KeyPress&, juce::Component*) override;
    using juce::Component::keyPressed;

private:
    void perform(int command);
    void perform(int command, Shortcuts::Context);
    Shortcuts::Context shortcutContext() const;
    void globalFocusChanged(juce::Component*) override;
    void movePlayhead(int direction, bool byBar);
    void showShortcutHelp();
    void timerCallback() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    void togglePlay();
    void toggleRecord();
    void recordArmedTracks();
    void splitSelection();
    void deleteSelection();
    void copySelection();
    void paste();
    /** Copies the selection straight after itself, `times` times in a row, as one undo step. */
    void duplicateSelection(int times = 1);
    /** Asks how many copies to make, then duplicates. */
    void askToDuplicate();
    int lastDuplicateCount = 2;
    /** Pastes the clips at position; times > 1 pastes them that many times end to end. */
    void pasteClips(const std::vector<ClipboardClip>&, int track, juce::int64 position, bool movePlayhead, int times = 1);
    void setPunchPoint(bool in);
    void setRangeMode(AudioEngine::RangeMode);
    void toggleMixer();
    DrumSampler* selectedDrumSampler() const;
    void openDrumPatterns();
    /** Opens a MIDI clip in the editor that suits its track: drum steps or the piano roll. */
    void openClipEditor(juce::int64 clipId);
    void openPianoRoll(juce::int64 clipId);
    void openDrumEditor(juce::int64 clipId);
    void showNoteEditor(bool roll, bool drums);
    void closeNoteEditor();
    bool noteEditorVisible() const { return pianoRollVisible || drumEditorVisible; }

    /** The bottom panel's height: the note editors (which share one) and the mixer each keep their own, which is
        remembered, and gives way while the window is too short for it. */
    int& wantedPanelHeight() { return noteEditorVisible() ? pianoRollHeight : mixerHeight; }
    int limitPanelHeight(int height) const;
    void setPanelHeight(int height);
    void savePanelHeights();

    void confirmDiscard(std::function<void()> proceed);
    void saveProject(bool chooseLocation, std::function<void(bool saved)> then = {});   // `then` isn't called if the user cancels
    void openProject();
    void openProject(const juce::File& folderOrFile);
    void setArtist();
    /** The song's name and artist; saves the song if it hasn't been yet. */
    void showSongDetails();
    void showSongDialog(std::unique_ptr<class SongDialog>, const juce::String& title);
    juce::PopupMenu recentMenu(bool enabled);
    juce::PopupMenu artistsMenu(bool enabled);
    juce::PopupMenu::Item songItem(const SongLibrary::Song&, const juce::String& text, bool enabled);
    void importAudio();
    void showBounce();
    /** Asks for the format, then where to save: one file for the mix, or a folder of stems. */
    void exportMix(bool stems = false);
    void chooseExportFile(Project::ExportSettings);
    void chooseStemsFolder(Project::ExportSettings);
    void showExportReview(const juce::Array<juce::File>&, bool stems);
    void showAudioSettings();
    void showMidiSettings();
    void projectChanged();
    void showError(const juce::String& title, const juce::String& message);
    /** Writes the song's recovery copy every so often while it has unsaved changes. */
    void autosaveIfDue();
    /** At startup: offers to open the recovery copy a crash or power cut left behind. */
    void offerRecovery();

    MonitorBuffer monitorBuffer;
    AudioEngine engine { std::make_unique<PluginWindowBehaviour>() };
    Project project { engine };
    std::unique_ptr<SongLibrary> library;
    juce::uint32 lastLibraryRefresh = 0;
    static constexpr juce::uint32 kAutosaveMs = 60 * 1000;
    juce::uint32 autosaveDue = 0;   // when unsaved changes are next written to the recovery copy
    bool autosaveFailed = false;    // said so once; quiet until it works again

    std::unique_ptr<ArrangeView> arrange;
    std::unique_ptr<TransportBar> transport;
    std::unique_ptr<MixerPanel> mixer;
    std::unique_ptr<MiniMixer> miniMixer;   // under the arrange view while no bottom panel is open
    std::unique_ptr<PianoRoll> pianoRoll;   // replaces the mixer in the bottom panel while open
    std::unique_ptr<DrumClipEditor> drumEditor;   // and so does this
    PanelDivider divider;
    std::unique_ptr<juce::MenuBarComponent> menuBar;   // non-mac only
    juce::TooltipWindow tooltips { this, 600 };
    std::shared_ptr<juce::FileChooser> chooser;

    std::vector<ClipboardClip> clipboard;

    bool autoFreeze = false;
    int stoppedTicks = 0;
    bool mixerVisible = false;
    bool pianoRollVisible = false, drumEditorVisible = false;   // one at most
    int mixerHeight = MixerPanel::kHeight, pianoRollHeight = MixerPanel::kHeight;
    juce::Component::SafePointer<juce::Component> shortcutHost;

    JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(MainComponent)
};
