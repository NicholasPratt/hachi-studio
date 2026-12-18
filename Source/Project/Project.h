#pragma once

#include "../Audio/AudioEngine.h"
#include "../Audio/ExportAnalysis.h"
#include "../Model/Arrangement.h"
#include "../Model/DrumPattern.h"
#include "../Model/Scales.h"
#include <functional>
#include <map>
#include <optional>
#include <set>

/**
    The open project: a Tracktion Edit plus the folder it lives in.

    On disk a project is a folder:
        MySong/
          project.hachi   (a Tracktion Edit file: clips, mixer, tempo, punch range)
          Audio/           (one file per recorded take or imported file)

    Songs from before the app was called Hachi Studio (project.8track, project.4track) are
    converted when opened: project.hachi is written beside the old file, which is kept. The
    oldest, in the app's own XML format from before Tracktion, are imported.

    The UI sees the clips as an Arrangement (samples, one lane per track). Edits are
    made on a copy of that Arrangement with its tested operations (move, trim, split,
    fade, gain), then written back to the Edit as one undo step. The Edit is the
    single source of truth: the Arrangement is rebuilt from it after every change,
    including undo, redo and recording.

    Audio files are never modified or deleted by edits, so undo can always restore anything.
*/
class Project : private juce::ValueTree::Listener,
                private juce::AsyncUpdater,
                private juce::ChangeListener
{
public:
    explicit Project(AudioEngine& engine);
    ~Project() override;

    const Arrangement& getArrangement() const { return arrangement; }
    te::Edit& getEdit() { return *edit; }

    /** Runs an edit on the arrangement as a single undo step. The edit returns false if it changed nothing. */
    bool perform(const std::function<bool(Arrangement&)>& edit);
    bool undo();
    bool redo();
    bool canUndo() const;
    bool canRedo() const;

    /** Makes sure the project folder and its Edit file exist on disk. Tracktion stores
        clip paths relative to the Edit file, and can only do that correctly once the file
        exists, so call this before audio is recorded into the project. */
    bool prepareFolder(juce::String& error);

    /** Adds an empty MIDI clip to a MIDI track, as one undo step. Returns its Tracktion clip, or nullptr. */
    te::MidiClip* createMidiClip(int track, juce::int64 start, juce::int64 length);

    /** Adds an empty clip filling the bar at this position on a MIDI track, or as much of it as
        is free around the position: it never covers another clip. Returns nullptr if it can't. */
    te::MidiClip* addMidiBar(int track, juce::int64 position);

    /** The Tracktion MIDI clip for an Arrangement clip id, for editing its notes. */
    te::MidiClip* getMidiClip(juce::int64 clipId) const;

    DrumPattern getDrumPattern(int slot) const;
    void setDrumPattern(int slot, DrumPattern);
    /** Sets the time signature to beats/4 (2 to 7), as the tempo popup does. Only while stopped. */
    void setBeatsPerBar(int beats);
    /** Several slots at once, as one undo step. */
    void setDrumPatterns(const std::vector<std::pair<int, DrumPattern>>&, const juce::String& undoName);
    std::optional<te::TimeRange> drumPatternDropRange(int track, int slot, te::BeatPosition start) const;
    te::MidiClip* placeDrumPattern(int track, int slot, te::BeatPosition start);
    std::vector<int> getDrumArrangement() const;
    void setDrumArrangement(const std::vector<int>& slots);
    /** Exports the current block sequence as one undoable edit. Returns an error on failure. */
    juce::String exportDrumArrangement(int track, te::BeatPosition start);
    static juce::String drumPatternName(int slot) { return "Drum Pattern " + juce::String(slot + 1); }

    /** An external MIDI track's channels as an Arrangement with one lane per channel: lane i
        is MIDI channel i + 1. Empty (no lanes) for other tracks. Rebuilt with the arrangement. */
    const Arrangement& getExternalLanes(int track) const;
    /** Runs an edit on an external track's channel lanes as one undo step, like perform(). A
        clip moved to another lane is moved to that channel and plays on it. */
    bool performExternal(int track, const std::function<bool(Arrangement&)>& edit);
    /** Adds an empty MIDI clip on one channel (1..16) of an external track. Returns its id, or 0. */
    juce::int64 createExternalClip(int track, int channel, juce::int64 start, juce::int64 length);
    /** Joins the clips on each channel lane into one clip, as one undo step. Returns the joined clips. */
    std::set<juce::int64> joinExternalClips(int track, const std::set<juce::int64>& ids);

    // Clip operations on a selection, each one undo step.
    /** True if some track has two or more of these clips, so joinClips would do something. */
    bool canJoin(const std::set<juce::int64>& ids) const;
    /** Joins the clips on each track into one clip, from the first one's start to the last
        one's end. Audio clips are rendered (with their gain and fades, silence in any gaps)
        into a new file in the project's Audio folder; MIDI clips are merged. Returns the
        joined clips' ids, or nothing (with error set) if it couldn't. */
    std::set<juce::int64> joinClips(const std::set<juce::int64>& ids, juce::String& error);
    /** Sets each audio clip's gain so its loudest sample peaks at 0 dBFS (up to +40 dB).
        The audio file isn't changed. */
    bool normaliseClips(const std::set<juce::int64>& ids);
    /** Works out the chords the clips play together, a beat at a time, and writes them to the
        Chords lane, replacing the chords already under the clips, as one undo step. Audio
        is analysed by its spectrum, MIDI by its notes; drum tracks are left out. Returns
        how many chords it wrote. */
    int detectChords(const std::set<juce::int64>& ids, juce::String& error);
    /** Moves every note in these MIDI clips by this many semitones (kept within 0..127). */
    bool transposeClips(const std::set<juce::int64>& ids, int semitones);

    /** Copies an audio file into the project and places it as a clip. */
    bool importAudio(const juce::File& file, int track, juce::int64 position, juce::String& error);

    void chooseTake(juce::int64 clipID, int index);
    std::vector<Clip> takesAt(int track, juce::int64 sample) const;
    bool restoreTake(int track, juce::int64 sample, const Clip& take);
    bool canRecall(int track) const;
    bool canFreezeInstrument(int track) const;
    bool isInstrumentFrozen(int track) const;
    juce::Result freezeInstrument(int track, bool freeze);
    bool recall(int track, juce::String& error);
    juce::Result addSection(const juce::String&, te::TimeRange);
    void duplicateSection(te::ArrangerClip&);
    /** A song section's contents as they were when copied: the clips that overlap it (trimmed
        to it when pasted), its automation, chords and lyrics. */
    struct SectionCopy
    {
        struct ClipState { int track, channel; bool midi, external; te::ClipCopy clip; te::TimeRange position; };
        juce::String name;
        te::TimeRange range;
        double beatLength = 0;
        std::vector<ClipState> clips;   // channel 0: the track itself, else an external track's channel
        std::vector<std::pair<te::AutomatableParameter::Ptr, te::AutomationCurve>> automation;
        std::vector<std::pair<double, juce::ValueTree>> songEntries;   // beats from the section's start
    };
    std::shared_ptr<const SectionCopy> copySection(const te::ArrangerClip&);
    /** Puts a copied section at `at`, as one undo step. Insert moves everything from there on
        later to make room; otherwise the section replaces what's there. Clips that cross the
        section's start or end are cut there. */
    void pasteSection(const SectionCopy&, te::TimePosition at, bool insert);

    enum class SongEntry { Chord, Lyric };
    struct SongNote { te::BeatPosition beat; juce::String text; juce::ValueTree entry; };
    std::vector<SongNote> songNotes(SongEntry) const;
    // An existing lyric is edited by identity, so other lines at the same beat stay intact.
    void setSongNote(SongEntry, te::BeatPosition, const juce::String&, juce::ValueTree entry = {});
    void moveLyric(juce::ValueTree lyric, te::BeatPosition);
    /** Moves a chord to another beat, as one undo step. A chord already on that beat is replaced. */
    void moveChord(juce::ValueTree chord, te::BeatPosition);
    juce::ValueTree adjacentLyric(juce::ValueTree lyric, int direction) const;
    void reorderLyric(juce::ValueTree lyric, int direction);
    void mergeLyric(juce::ValueTree lyric, int direction);
    juce::String getLyricDraft() const;
    void setLyricDraft(const juce::String&);
    juce::String timelineLyricText() const;
    struct LyricSheetRow
    {
        te::BeatPosition beat;
        juce::String chord;
        juce::StringArray lyrics;
    };
    std::vector<LyricSheetRow> lyricSheetRows() const;
    te::tempo::BarsAndBeats lyricPosition(te::BeatPosition) const;
    void setLyricsAtBeat(te::BeatPosition, const juce::String&);
    juce::String lyricSheetText() const;
    juce::int64 songNotesEnd() const;
    te::BeatDuration chordDuration(te::BeatPosition source) const;
    bool canPlaceChord(int track, te::TimeRange) const;
    te::MidiClip* transcribe(juce::int64 source, int track, bool poly, juce::String& error);
    te::MidiClip* placeChord(int track, te::TimeRange, const juce::String& symbol, bool allowConversion);

    // Files
    bool isUntitled() const { return untitled; }
    bool isDirty() const { return dirty; }
    juce::File getFolder() const { return folder; }
    juce::String getName() const { return untitled ? juce::String("Untitled") : folder.getFileName(); }
    juce::String getSongTitle() const;
    void setSongTitle(const juce::String&);
    /** Who the song is by, saved with it. Like the lyric draft, changing it isn't an undo step. */
    juce::String getArtist() const { return edit->state[artistID].toString(); }
    void setArtist(const juce::String&);
    /** The song's key and scale, as the piano roll shows it. Saved with the song, not an undo step. */
    Scales::Key getKey() const;
    void setKey(Scales::Key);
    juce::File getAudioFolder() const { return folder.getChildFile("Audio"); }

    void newProject();
    bool save(juce::String& error);                    // to the current folder (must not be untitled)
    bool saveAs(const juce::File& newFolder, juce::String& error);
    /** Renames a saved song: its folder, where it is. Unsaved changes stay unsaved, and undo still works. */
    bool rename(const juce::String& newName, juce::String& error);
    bool load(const juce::File& folderOrFile, juce::String& error);

    // Autosave: a recovery copy of unsaved changes, kept beside the song (for an untitled song,
    // in its untitled folder, which holds its recordings) until it's saved or its changes are
    // thrown away. Only a crash or a power cut leaves one behind, for recover() to open.
    /** Writes the recovery copy if there are unsaved changes it doesn't have yet. */
    bool autosave(juce::String& error);
    /** Deletes the recovery copy, if there is one. */
    void discardAutosave();
    /** Where the recovery copy is, or a nonexistent file if there isn't one. */
    juce::File getAutosaveFile() const { return autosaveFile; }
    /** Opens a recovery copy left behind: the song as it was, with its changes still unsaved. */
    bool recover(const juce::File& autosave, juce::String& error);
    /** Whether this song folder is one an untitled song was kept in. */
    static bool isUntitledFolder(const juce::File& songFolder);

    struct ExportSettings
    {
        enum class Format { wav, mp3 };
        Format format = Format::wav;
        int wavBitDepth = 24;
        int mp3BitrateKbps = 192;

        static constexpr int wavBitDepths[] { 16, 24, 32 };
        static constexpr int mp3Bitrates[] { 64, 96, 128, 160, 192, 224, 256, 320 };
        const char* extension() const { return format == Format::mp3 ? "mp3" : "wav"; }
    };

    struct ExportMonitor
    {
        ExportRenderPreview preview;
        // Runs the export work to completion while the caller displays the preview.
        std::function<void(const juce::String&, ExportRenderPreview&, const std::function<void()>&)> run;
    };

    /** Renders the whole arrangement, with a reverb tail. */
    bool exportMix(const juce::File& file, juce::String& error);
    bool exportMix(const juce::File& file, const ExportSettings&, juce::String& error, ExportMonitor* = nullptr);

    /** Renders each track that has clips and isn't muted on its own: as it sounds in the mix
        (instrument, inserts, EQ, fader, pan, automation and the buses it feeds) but without the
        master. Every stem runs from the start of the song to the end of the mix's tail, so they
        line up. Writes "<nn> <track name>.<ext>" into the folder, creating it if need be.
        Tracks that can't be rendered (MIDI hardware only, no instrument) go in `skipped`. */
    bool exportStems(const juce::File& folder, const ExportSettings&, juce::String& error,
                     juce::StringArray* skipped = nullptr, juce::Array<juce::File>* written = nullptr, ExportMonitor* = nullptr);

    /** Mixes tracks down to one stereo clip, like bouncing on a tape machine. */
    struct BounceSettings
    {
        enum class After { mute, clear };   // what happens to the source tracks (other than the destination)
        std::set<int> sources;
        int destination = 0;                // may be one of the sources
        After after = After::mute;
    };
    /** Why these tracks can't be bounced, or an empty string. */
    juce::String whyCannotBounce(const BounceSettings&) const;
    /** Renders the sources as they sound in the mix (instruments, EQ, inserts, faders, pans,
        automation and the buses they feed, but not the master), with their tail, into a new
        file in the project. It replaces the destination's clips, and the destination becomes
        a plain audio track (its settings are in the bounce already). One undo step. */
    bool bounce(const BounceSettings&, juce::String& error);

    /** Call when the device sample rate changes: clip positions are re-read at the new rate. */
    void handleSampleRateChange() { rebuild(); }
    void refreshExternalParts() { rebuild(); }

    /** Runs slow file work (rendering, copying, scanning audio) that doesn't touch the Edit.
        The UI sets this to run it on a background thread behind a busy indicator; by
        default it just runs the work. */
    std::function<void(const juce::String& message, const std::function<void()>& work)> runInBackground;

    /** Called after anything changes that the UI should redraw. */
    std::function<void()> onChanged;

    /** Marks the project as changed. */
    void markDirty();

    static constexpr const char* kProjectFileName = "project.hachi";
    static constexpr const char* kAutosaveFileName = "project.hachi.autosave";
    static inline const juce::Identifier artistID { "hachiArtist" };   // on the Edit itself
    static inline const juce::Identifier keyRootID { "hachiKeyRoot" }, keyScaleID { "hachiKeyScale" };   // likewise

private:
    void readClips(te::AudioTrack&, std::vector<Clip>& lane, juce::int64& maxId);
    /** Writes the lanes back to the Edit: lane i to laneTrack(i), its MIDI clips on laneChannel(i) (0: unchanged). */
    void writeLanes(const Arrangement&, const std::function<te::AudioTrack*(int)>& laneTrack,
                    const std::function<int(int)>& laneChannel);
    te::MidiClip* insertDrumPattern(int track, int slot, const DrumPattern&, te::TimeRange);
    void writeDrumPattern(int slot, DrumPattern);   // inside an undo transaction
    /** Why this export can't go ahead, or an empty string. */
    juce::String whyCannotExport(const ExportSettings&) const;
    /** Renders the mix (or with `stem`, just that track) to the file and encodes it. */
    bool renderExport(const juce::File& file, const ExportSettings&, std::optional<int> stem, juce::String& error, ExportMonitor*);
    bool canPlaceMidiRegion(int track, te::TimeRange, bool allowEmptyAudioTrack) const;
    void setEdit(std::unique_ptr<te::Edit> newEdit, bool fresh);
    /** Opens this Edit file as the song in projectFolder. */
    bool openEdit(const juce::File& file, const juce::File& projectFolder, bool asUntitled, juce::String& error);
    juce::File autosaveFile;
    juce::String autosaved;   // what the recovery copy holds, so an unchanged song isn't written again
    void rebuild();
    /** Takes `next`'s clips lane by lane, keeping the lanes themselves where they are, so a
        reference to getArrangement().tracks[t] stays valid across edits. */
    void replaceLanes(Arrangement next);
    void writeToEdit(const Arrangement& target);
    bool importLegacy(const juce::XmlElement& xml, const juce::File& projectFolder, juce::String& error);
    juce::File makeUntitledFolder() const;
    juce::File editFile() const { return folder.getChildFile(kProjectFileName); }
    juce::int64 fileLength(const juce::File&) const;
    static bool renderClips(const std::vector<Clip>& clips, const juce::File& dest, double sampleRate,
                            te::AudioFileFormatManager&, juce::String& error);
    static float peakOf(const Clip&, juce::AudioFormatManager&, double sampleRate);
    void background(const juce::String& message, const std::function<void()>& work);

    void valueTreePropertyChanged(juce::ValueTree&, const juce::Identifier&) override;
    void valueTreeChildAdded(juce::ValueTree&, juce::ValueTree&) override;
    void valueTreeChildRemoved(juce::ValueTree&, juce::ValueTree&, int) override;
    void valueTreeChildOrderChanged(juce::ValueTree&, int, int) override;
    void editTreeChanged(const juce::ValueTree&);
    void handleAsyncUpdate() override;
    void changeListenerCallback(juce::ChangeBroadcaster*) override;

    AudioEngine& engine;
    std::unique_ptr<te::Edit> edit;
    juce::ValueTree editState;
    void rememberTakes(int track, const std::vector<Clip>&);
    Arrangement arrangement;
    std::array<Arrangement, kNumTracks> externalLanes;   // set by rebuild(): 16 lanes for an external track, none otherwise
    juce::File folder;
    bool untitled = true;
    bool changingFreeze = false;
    std::array<bool, kNumTracks> thawPending {};
    bool dirty = false;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);   // for callbacks that may outlive the Project
    bool settingUp = false;   // ignore Edit changes made while attaching a new Edit
    mutable std::map<juce::String, juce::int64> lengthCache;   // file path @ rate -> length in samples
};
