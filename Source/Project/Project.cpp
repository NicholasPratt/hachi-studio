#include "Project.h"
#include "../Audio/NoteDetect.h"
#include "DrumClip.h"
#include "LegacyNames.h"
#include "../Audio/DrumSampler.h"
#include "../Audio/Effects.h"
#include "../Audio/Mp3Encoder.h"
#include "../Audio/ChordDetect.h"
#include <cstdint>
#include <filesystem>
#include <map>
#include <set>
#include <span>

namespace
{
    juce::File projectsRoot()
    {
       #if JUCE_UNIT_TESTS
        static const auto root = juce::File::createTempFile("hachi-test-projects");
        return root;
       #else
        return juce::File::getSpecialLocation(juce::File::userDocumentsDirectory).getChildFile("Hachi Studio Projects");
       #endif
    }

    const juce::Identifier songwritingID { "hachiSongwriting" };
    const juce::Identifier songBeatID { "songBeat" };
    const juce::Identifier songTextID { "songText" };
    const juce::Identifier lyricDraftID { "lyricDraft" };
    const juce::Identifier songTitleID { "hachiSongTitle" };
    const juce::Identifier drumPatternsID { "hachiDrumPatterns" };
    const juce::Identifier drumArrangementID { "hachiDrumArrangement" };
    const juce::Identifier drumPatternID { "drumPattern" };
    const juce::Identifier drumSlotID { "slot" };
    const juce::Identifier drumStepsID { "steps" };
    const juce::Identifier drumStepsPerBarID { "stepsPerBar" };   // missing: 16, as before there was a choice
    const juce::Identifier drumSwingID { "swing" };               // missing: none

    juce::Identifier drumRowID(int pad) { return "pad" + juce::String(pad + 1); }
    juce::Identifier drumDetailID(int pad) { return "pad" + juce::String(pad + 1) + "Hits"; }

    // Hit types and rolls, for the steps that have any: "4:1 12:9" (step:code). Patterns
    // from before hit types have none, and load as plain hits.
    juce::String writeDrumDetail(const DrumPattern::Detail& detail, const DrumPattern::Row& row)
    {
        juce::StringArray parts;
        for (int step = 0; step < DrumPattern::kMaxSteps; ++step)
            if (row[static_cast<size_t>(step)] && detail[static_cast<size_t>(step)] != 0)
                parts.add(juce::String(step) + ":" + juce::String(static_cast<int>(detail[static_cast<size_t>(step)])));
        return parts.joinIntoString(" ");
    }

    DrumPattern::Detail readDrumDetail(const juce::var& value, const DrumPattern::Row& row)
    {
        DrumPattern::Detail detail {};
        for (const auto& part : juce::StringArray::fromTokens(value.toString(), " ", ""))
        {
            const int step = part.upToFirstOccurrenceOf(":", false, false).getIntValue();
            const int code = part.fromFirstOccurrenceOf(":", false, false).getIntValue();
            if (juce::isPositiveAndBelow(step, DrumPattern::kMaxSteps) && row[static_cast<size_t>(step)])
                detail[static_cast<size_t>(step)] = DrumPattern::pack(DrumPattern::unpack(static_cast<std::uint8_t>(code & 0xff), true));
        }
        return detail;
    }

    DrumPattern::Row readDrumRow(const juce::var& value)
    {
        const auto text = value.toString();
        if (!text.startsWithChar('b'))
            return DrumPattern::Row(static_cast<std::uint32_t>(static_cast<int>(value))); // old integer mask
        DrumPattern::Row row;
        const int count = juce::jmin(DrumPattern::kMaxSteps, text.length() - 1);
        for (int step = 0; step < count; ++step)
            row.set(static_cast<size_t>(step), text[text.length() - 1 - step] == '1');
        return row;
    }

    juce::Identifier songEntryID(Project::SongEntry kind)
    {
        return kind == Project::SongEntry::Chord ? "chordSymbol" : "lyricLine";
    }

    te::BeatPosition songBeat(const juce::ValueTree& entry)
    {
        return te::BeatPosition::fromBeats(static_cast<double>(entry[songBeatID]));
    }

    bool sameClips(const Arrangement& a, const Arrangement& b)
    {
        if (a.tracks.size() != b.tracks.size())
            return false;
        for (size_t t = 0; t < a.tracks.size(); ++t)
        {
            if (a.tracks[t].size() != b.tracks[t].size())
                return false;
            for (size_t i = 0; i < a.tracks[t].size(); ++i)
            {
                const auto& x = a.tracks[t][i];
                const auto& y = b.tracks[t][i];
                if (x.id != y.id || x.takes != y.takes || x.takeOffsets != y.takeOffsets || x.activeTake != y.activeTake || x.midi != y.midi || x.file != y.file || x.start != y.start || x.length != y.length
                    || x.sourceOffset != y.sourceOffset || x.sourceLength != y.sourceLength
                    || x.fadeIn != y.fadeIn || x.fadeOut != y.fadeOut || std::abs(x.gain - y.gain) > 1.0e-5f)
                    return false;
            }
        }
        return true;
    }

    float gainToDb(float gain) { return gain <= 0.00001f ? -100.0f : juce::Decibels::gainToDecibels(gain); }
}

Project::Project(AudioEngine& e) : engine(e)
{
    engine.addChangeListener(this);
    newProject();
}

Project::~Project()
{
    discardAutosave();   // closing normally: the changes were saved, or thrown away on purpose
    engine.removeChangeListener(this);
    cancelPendingUpdate();
    if (edit != nullptr)
    {
        engine.stop();
        editState.removeListener(this);
        engine.attachEdit(nullptr);
    }
}

juce::File Project::makeUntitledFolder() const
{
    // Created on disk only when something is recorded, imported or saved into it.
    return projectsRoot().getChildFile(".untitled")
               .getChildFile(juce::Time::getCurrentTime().formatted("%Y%m%d-%H%M%S"));
}

juce::int64 Project::fileLength(const juce::File& f) const
{
    // Read synchronously (and cached): Tracktion's clip source length is 0 until its
    // background scan of the file finishes, and the Arrangement needs it straight away.
    const auto key = f.getFullPathName() + "@" + juce::String(engine.getSampleRate());
    if (auto it = lengthCache.find(key); it != lengthCache.end() && f.existsAsFile())
        return it->second;

    te::AudioFile audio(engine.getTracktion(), f);
    const auto length = audio.isValid() ? (juce::int64) std::llround(audio.getLength() * engine.getSampleRate()) : 0;
    if (length > 0)
        lengthCache[key] = length;
    return length;
}

//==============================================================================
void Project::setEdit(std::unique_ptr<te::Edit> newEdit, bool fresh)
{
    discardAutosave();   // the song being closed: its changes were saved, or thrown away on purpose
    engine.stop();
    settingUp = true;

    if (edit != nullptr)
    {
        editState.removeListener(this);
        engine.attachEdit(nullptr);
    }
    thawPending.fill(false);
    edit = std::move(newEdit);   // the old Edit is deleted here, after the engine has let go of it
    editState = edit->state;

    engine.attachEdit(edit.get(), fresh);
    editState.addListener(this);

    replaceLanes({});
    rebuild();
    cancelPendingUpdate();
    settingUp = false;
    dirty = false;
    if (onChanged)
        onChanged();
}

void Project::readClips(te::AudioTrack& track, std::vector<Clip>& lane, juce::int64& maxId)
{
    for (auto* teClip : track.getClips())
    {
        if (auto* midiClip = dynamic_cast<te::MidiClip*>(teClip))
        {
            const auto pos = midiClip->getPosition();
            Clip c;
            c.id = (juce::int64) midiClip->itemID.getRawID();
            c.midi = true;
            c.midiState = midiClip->state;
            c.sourceLength = Clip::kMidiSourceLength;
            c.start = engine.toSamples(pos.getStart());
            c.length = engine.toSamples(pos.getLength());
            c.sourceOffset = engine.toSamples(pos.getOffset());
            lane.push_back(c);
            maxId = juce::jmax(maxId, c.id);
            continue;
        }

        auto* wave = dynamic_cast<te::WaveAudioClip*>(teClip);
        if (wave == nullptr)
            continue;

        const auto pos = wave->getPosition();
        Clip c;
        c.id = (juce::int64) wave->itemID.getRawID();
        engine.readTakes(*wave, c);
        c.sourceLength = fileLength(c.file);
        c.start = engine.toSamples(pos.getStart());
        c.length = engine.toSamples(pos.getLength());
        c.sourceOffset = engine.toSamples(pos.getOffset());
        c.fadeIn = engine.toSamples(wave->getFadeIn());
        c.fadeOut = engine.toSamples(wave->getFadeOut());
        c.gain = juce::Decibels::decibelsToGain(wave->getGainDB(), -100.0f);
        lane.push_back(c);
        maxId = juce::jmax(maxId, c.id);
    }
    std::sort(lane.begin(), lane.end(), [](const Clip& a, const Clip& b) { return a.start < b.start; });
}

void Project::replaceLanes(Arrangement next)
{
    jassert(next.laneCount() == arrangement.laneCount());
    for (size_t t = 0; t < arrangement.tracks.size(); ++t)
        arrangement.tracks[t] = t < next.tracks.size() ? std::move(next.tracks[t]) : std::vector<Clip>();
    arrangement.nextClipId = next.nextClipId;
}

void Project::rebuild()
{
    if (edit == nullptr)
        return;

    Arrangement next;
    juce::int64 maxId = 0;
    bool externalChanged = false;

    for (int t = 0; t < kNumTracks; ++t)
    {
        if (auto* track = engine.getSequenceTrack(t))
            readClips(*track, next.tracks[(size_t) t], maxId);

        // An external track's channels, each its own lane, for the external arranger and the
        // overview in the track's lane.
        Arrangement lanes(engine.isExternalTrack(t) ? AudioEngine::kExternalParts : 0);
        juce::int64 laneMax = 0;
        for (int ch = 1; ch <= lanes.laneCount(); ++ch)
            if (auto* part = engine.getExternalPartTrack(t, ch))
                readClips(*part, lanes.tracks[(size_t) ch - 1], laneMax);
        lanes.nextClipId = laneMax + 1;
        auto& cached = externalLanes[(size_t) t];
        if (!sameClips(lanes, cached))
            externalChanged = true;
        cached = std::move(lanes);
    }
    // New clips made by Arrangement edits get ids above every clip in the Edit.
    next.nextClipId = maxId + 1;

    if (!sameClips(next, arrangement) || externalChanged)
    {
        for (int t = 0; t < kNumTracks; ++t)
            if (!next.tracks[(size_t) t].empty() && !engine.isTrackMidi(t))
                rememberTakes(t, next.tracks[(size_t) t]);
        replaceLanes(std::move(next));
        if (onChanged && !settingUp)
            onChanged();
    }
    arrangement.nextClipId = maxId + 1;
}

void Project::writeToEdit(const Arrangement& target)
{
    writeLanes(target, [this](int t) { return engine.getSequenceTrack(t); },
               [this](int t) { return engine.isExternalTrack(t) ? engine.getExternalChannel(t) : 0; });
}

void Project::writeLanes(const Arrangement& target, const std::function<te::AudioTrack*(int)>& laneTrack,
                         const std::function<int(int)>& laneChannel)
{
    // Clips currently in the Edit, by id, with the lane they are on.
    std::map<juce::int64, std::pair<te::Clip*, int>> existing;
    for (int t = 0; t < target.laneCount(); ++t)
        if (auto* track = laneTrack(t))
            for (auto* c : track->getClips())
                if (dynamic_cast<te::AudioClipBase*>(c) != nullptr || dynamic_cast<te::MidiClip*>(c) != nullptr)
                    existing[(juce::int64) c->itemID.getRawID()] = { c, t };

    std::set<juce::int64> kept;
    for (int t = 0; t < target.laneCount(); ++t)
    {
        auto* track = laneTrack(t);
        if (track == nullptr)
            continue;
        const int channel = laneChannel(t);
        for (auto& c : target.tracks[(size_t) t])
        {
            const te::ClipPosition position { { engine.toTime(c.start), engine.toTime(c.end()) },
                                              engine.toDuration(c.sourceOffset) };
            te::Clip* clip = nullptr;

            if (auto it = existing.find(c.id); it != existing.end())
            {
                clip = it->second.first;
                kept.insert(c.id);
                if (it->second.second != t)
                    clip->moveTo(*track);
                clip->setPosition(position);
            }
            else if (c.midi)
            {
                // A new MIDI clip: a copy of the clip it was cut from (split, trimmed by a
                // move), or an empty one.
                if (c.midiState.isValid())
                    clip = track->insertClipWithState(c.midiState.createCopy(), c.midiState[te::IDs::name].toString(),
                                                      te::TrackItem::Type::midi, position, false, false);
                else
                    clip = track->insertMIDIClip(position.time, nullptr).get();
                if (clip != nullptr)
                    clip->setPosition(position);
            }
            else
            {
                auto made = track->insertWaveClip(c.file.getFileNameWithoutExtension(), c.file, position, false);
                if (made == nullptr)
                    continue;
                made->getSourceFileReference().setToFile(c.file, te::SourceFileReference::PathStyle::chooseBest, false);
                engine.storeTakes(*made, c.takes, c.takeOffsets, c.activeTake);
                clip = made.get();
            }

            if (channel > 0)
                if (auto* midi = dynamic_cast<te::MidiClip*>(clip))
                {
                    if (midi->getMidiChannel().getChannelNumber() != channel)
                        midi->setMidiChannel(te::MidiChannel::fromChannelOrZero(channel));
                    midi->setMPEMode(false);
                }

            if (auto* audio = dynamic_cast<te::AudioClipBase*>(clip))
            {
                audio->setFadeIn(engine.toDuration(c.fadeIn));
                audio->setFadeOut(engine.toDuration(c.fadeOut));
                audio->setGainDB(gainToDb(c.gain));
            }
        }
    }

    for (auto& [id, entry] : existing)
        if (kept.count(id) == 0)
            entry.first->removeFromParent();
}

//==============================================================================
bool Project::perform(const std::function<bool(Arrangement&)>& fn)
{
    Arrangement next = arrangement;
    if (!fn(next))
        return false;

    edit->getUndoManager().beginNewTransaction("Edit");
    writeToEdit(next);
    edit->getUndoManager().beginNewTransaction();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

bool Project::canUndo() const { return edit != nullptr && edit->getUndoManager().canUndo(); }
bool Project::canRedo() const { return edit != nullptr && edit->getUndoManager().canRedo(); }

bool Project::undo()
{
    if (!canUndo() || !edit->getUndoManager().undo())
        return false;
    engine.refreshExternalRouting();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

bool Project::redo()
{
    if (!canRedo() || !edit->getUndoManager().redo())
        return false;
    engine.refreshExternalRouting();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

void Project::markDirty()
{
    dirty = true;
}

bool Project::prepareFolder(juce::String& error)
{
    if (!getAudioFolder().createDirectory())
    {
        error = "Couldn't create " + getAudioFolder().getFullPathName();
        return false;
    }
    if (!editFile().existsAsFile() && !te::EditFileOperations(*edit).writeToFile(editFile(), false))
    {
        error = "Couldn't write " + editFile().getFullPathName();
        return false;
    }
    return true;
}

te::MidiClip* Project::createMidiClip(int track, juce::int64 start, juce::int64 length)
{
    juce::int64 newId = 0;
    perform([&](Arrangement& a)
    {
        Clip c;
        c.midi = true;
        c.sourceLength = Clip::kMidiSourceLength;
        c.start = std::max<juce::int64>(0, start);
        c.length = length;
        newId = a.insertClip(track, c);
        return newId != 0;
    });
    if (newId == 0)
        return nullptr;

    // The Edit gave the new clip its own id; it's the MIDI clip now at that position.
    for (auto& c : arrangement.tracks[(size_t) track])
        if (c.midi && std::abs(c.start - std::max<juce::int64>(0, start)) <= 1)
            return getMidiClip(c.id);
    return nullptr;
}

te::MidiClip* Project::addMidiBar(int track, juce::int64 position)
{
    if (!engine.isTrackMidi(track) || engine.getState() == AudioEngine::State::Recording)
        return nullptr;

    position = std::max<juce::int64>(0, position);
    const double bar = engine.getSamplesPerBeat() * juce::jmax(1, engine.beatsPerBar.load());
    const double index = std::floor((double) position / bar);
    auto start = (juce::int64) std::llround(index * bar);
    auto end = (juce::int64) std::llround((index + 1.0) * bar);

    for (auto& c : arrangement.tracks[(size_t) track])
    {
        if (c.end() <= position)
            start = juce::jmax(start, c.end());
        else if (c.start > position)
            end = juce::jmin(end, c.start);
        else
            return nullptr;
    }
    if (end - start < Arrangement::kMinClipLength)
        return nullptr;
    return createMidiClip(track, start, end - start);
}

DrumPattern Project::getDrumPattern(int slot) const
{
    DrumPattern pattern;
    if (!juce::isPositiveAndBelow(slot, DrumPattern::kSlots))
        return pattern;

    const auto entry = edit->state.getChildWithName(drumPatternsID).getChildWithProperty(drumSlotID, slot);
    if (entry.isValid())
    {
        pattern.steps = juce::jlimit(DrumPattern::kMinSteps, DrumPattern::kMaxSteps,
                                    static_cast<int>(entry.getProperty(drumStepsID, DrumPattern::kMinSteps)));
        if (const int perBar = entry.getProperty(drumStepsPerBarID, DrumPattern::kDefaultStepsPerBar); DrumPattern::isStepsPerBar(perBar))
            pattern.stepsPerBar = perBar;
        pattern.swing = juce::jlimit(0, DrumPattern::kMaxSwing, static_cast<int>(entry.getProperty(drumSwingID, 0)));
        for (int pad = 0; pad < DrumPattern::kPads; ++pad)
        {
            const auto row = static_cast<size_t>(pad);
            pattern.rows[row] = readDrumRow(entry[drumRowID(pad)]);
            pattern.detail[row] = readDrumDetail(entry[drumDetailID(pad)], pattern.rows[row]);
        }
    }
    return pattern;
}

void Project::setDrumPattern(int slot, DrumPattern pattern)
{
    setDrumPatterns({ { slot, std::move(pattern) } }, "Edit " + drumPatternName(slot));
}

void Project::setBeatsPerBar(int beats)
{
    beats = juce::jlimit(2, 7, beats);
    if (engine.getState() != AudioEngine::State::Stopped || beats == engine.beatsPerBar.load())
        return;
    engine.beatsPerBar = beats;
    markDirty();
    if (onChanged)
        onChanged();
}

void Project::setDrumPatterns(const std::vector<std::pair<int, DrumPattern>>& patterns, const juce::String& undoName)
{
    if (engine.getState() == AudioEngine::State::Recording)
        return;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(undoName);
    for (const auto& [slot, pattern] : patterns)
        writeDrumPattern(slot, pattern);
    undo.beginNewTransaction();
}

void Project::writeDrumPattern(int slot, DrumPattern pattern)
{
    if (!juce::isPositiveAndBelow(slot, DrumPattern::kSlots))
        return;

    pattern.steps = juce::jlimit(DrumPattern::kMinSteps, DrumPattern::kMaxSteps, pattern.steps);
    if (!DrumPattern::isStepsPerBar(pattern.stepsPerBar))
        pattern.stepsPerBar = DrumPattern::kDefaultStepsPerBar;
    pattern.swing = juce::jlimit(0, DrumPattern::kMaxSwing, pattern.swing);
    const auto previous = getDrumPattern(slot);
    if (pattern == previous)
        return;

    auto& undo = edit->getUndoManager();
    auto root = edit->state.getOrCreateChildWithName(drumPatternsID, &undo);
    auto entry = root.getChildWithProperty(drumSlotID, slot);
    if (!entry.isValid())
    {
        entry = juce::ValueTree(drumPatternID);
        entry.setProperty(drumSlotID, slot, nullptr);
        root.appendChild(entry, &undo);
    }
    if (pattern.steps != previous.steps)
        entry.setProperty(drumStepsID, pattern.steps, &undo);
    if (pattern.stepsPerBar != previous.stepsPerBar)
        entry.setProperty(drumStepsPerBarID, pattern.stepsPerBar, &undo);
    if (pattern.swing != previous.swing)
        entry.setProperty(drumSwingID, pattern.swing, &undo);
    for (int pad = 0; pad < DrumPattern::kPads; ++pad)
    {
        const auto row = static_cast<size_t>(pad);
        if (pattern.rows[row] == previous.rows[row] && pattern.detail[row] == previous.detail[row])
            continue;
        if (pattern.rows[row].none())
            entry.removeProperty(drumRowID(pad), &undo);
        else
        {
            const auto bits = pattern.rows[row].to_string();
            entry.setProperty(drumRowID(pad), "b" + juce::String(bits.substr(bits.find('1'))), &undo);
        }
        const auto detail = writeDrumDetail(pattern.detail[row], pattern.rows[row]);
        if (detail.isEmpty())
            entry.removeProperty(drumDetailID(pad), &undo);
        else
            entry.setProperty(drumDetailID(pad), detail, &undo);
    }
}

std::optional<te::TimeRange> Project::drumPatternDropRange(int track, int slot, te::BeatPosition start) const
{
    if (start < te::BeatPosition())
        return {};

    const auto pattern = getDrumPattern(slot);
    if (!pattern.hasHits())
        return {};

    const auto end = start + te::BeatDuration::fromBeats(pattern.lengthBeats());
    const auto& tempo = edit->tempoSequence;
    const te::TimeRange range(tempo.toTime(start), tempo.toTime(end));
    if (!canPlaceMidiRegion(track, range, false))
        return {};
    return range;
}

te::MidiClip* Project::placeDrumPattern(int track, int slot, te::BeatPosition start)
{
    const auto range = drumPatternDropRange(track, slot, start);
    if (!range)
        return nullptr;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Place " + drumPatternName(slot));
    auto* clip = insertDrumPattern(track, slot, getDrumPattern(slot), *range);
    if (clip != nullptr)
        rebuild();
    undo.beginNewTransaction();
    return clip;
}

te::MidiClip* Project::insertDrumPattern(int track, int slot, const DrumPattern& pattern, te::TimeRange range)
{
    static_assert(DrumPattern::kPads == DrumSampler::kPads);
    auto& undo = edit->getUndoManager();
    auto clip = engine.getSequenceTrack(track)->insertMIDIClip(drumPatternName(slot), range, nullptr);
    if (clip != nullptr && engine.isExternalTrack(track))
        clip->setMidiChannel(te::MidiChannel::fromChannelOrZero(engine.getExternalChannel(track)));

    if (clip != nullptr)
    {
        DrumClip::setStepsPerBar(*clip, pattern.stepsPerBar, &undo);   // the grid it opens on
        DrumClip::storeSwing(*clip, pattern.swing, &undo);
        for (int step = 0; step < pattern.steps; ++step)
            for (int pad = 0; pad < DrumPattern::kPads; ++pad)
                pattern.forEachNote(pad, step, [&](double offset, double length, int velocity)
                {
                    clip->getSequence().addNote(DrumSampler::kFirstNote + pad,
                                                te::BeatPosition::fromBeats((step + offset) * pattern.stepBeats()),
                                                te::BeatDuration::fromBeats(length * pattern.stepBeats()),
                                                velocity, 0, &undo);
                });
    }
    return clip.get();
}

std::vector<int> Project::getDrumArrangement() const
{
    std::vector<int> slots;
    const auto encoded = edit->state[drumArrangementID].toString();
    for (auto digit : encoded)
        if (digit >= '1' && digit < '1' + DrumPattern::kSlots)
            slots.push_back(static_cast<int>(digit - '1'));
    return slots;
}

void Project::setDrumArrangement(const std::vector<int>& slots)
{
    juce::String encoded;
    for (int slot : slots)
        if (juce::isPositiveAndBelow(slot, DrumPattern::kSlots))
            encoded += juce::String(slot + 1);

    if (encoded == edit->state[drumArrangementID].toString())
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Edit drum arrangement");
    edit->state.setProperty(drumArrangementID, encoded, &undo);
    undo.beginNewTransaction();
}

juce::String Project::exportDrumArrangement(int track, te::BeatPosition start)
{
    const auto slots = getDrumArrangement();
    if (slots.empty())
        return "Add a pattern to the timeline first.";
    if (engine.getState() == AudioEngine::State::Recording)
        return "Stop recording before exporting.";

    std::array<DrumPattern, DrumPattern::kSlots> patterns;
    for (int slot = 0; slot < DrumPattern::kSlots; ++slot)
        patterns[static_cast<size_t>(slot)] = getDrumPattern(slot);

    const auto& tempo = edit->tempoSequence;
    std::vector<te::TimeRange> ranges;
    for (int slot : slots)
    {
        const auto& pattern = patterns[static_cast<size_t>(slot)];
        if (!pattern.hasHits())
            return drumPatternName(slot) + " is empty. Fill the slot or remove its blocks.";
        const auto end = start + te::BeatDuration::fromBeats(pattern.lengthBeats());
        ranges.emplace_back(tempo.toTime(start), tempo.toTime(end));
        start = end;
    }
    if (!canPlaceMidiRegion(track, { ranges.front().getStart(), ranges.back().getEnd() }, false))
        return "The destination needs an empty span on a MIDI track. Move the Arrange playhead and try again.";

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Export drum arrangement");
    for (size_t i = 0; i < slots.size(); ++i)
    {
        const int slot = slots[i];
        if (insertDrumPattern(track, slot, patterns[static_cast<size_t>(slot)], ranges[i]) == nullptr)
        {
            undo.undoCurrentTransactionOnly();
            undo.beginNewTransaction();
            return "Could not create the drum clips.";
        }
    }
    undo.beginNewTransaction();
    rebuild();
    return {};
}

const Arrangement& Project::getExternalLanes(int track) const
{
    static const Arrangement none(0);
    return juce::isPositiveAndBelow(track, kNumTracks) ? externalLanes[(size_t) track] : none;
}

bool Project::performExternal(int track, const std::function<bool(Arrangement&)>& fn)
{
    if (edit == nullptr || !engine.isExternalTrack(track) || engine.getState() == AudioEngine::State::Recording)
        return false;
    Arrangement next = getExternalLanes(track);
    if (next.laneCount() != AudioEngine::kExternalParts || !fn(next))
        return false;

    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Edit MIDI channels");
    writeLanes(next, [this, track](int lane) { return engine.getExternalPartTrack(track, lane + 1); },
               [](int lane) { return lane + 1; });
    um.beginNewTransaction();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

juce::int64 Project::createExternalClip(int track, int channel, juce::int64 start, juce::int64 length)
{
    start = std::max<juce::int64>(0, start);
    if (!performExternal(track, [&](Arrangement& a)
        {
            Clip c;
            c.midi = true;
            c.sourceLength = Clip::kMidiSourceLength;
            c.start = start;
            c.length = length;
            return a.insertClip(channel - 1, c) != 0;
        }))
        return 0;

    // The Edit gave the new clip its own id; it's the MIDI clip now at that position.
    for (auto& c : getExternalLanes(track).tracks[(size_t) channel - 1])
        if (std::abs(c.start - start) <= 1)
            return c.id;
    return 0;
}

std::set<juce::int64> Project::joinExternalClips(int track, const std::set<juce::int64>& ids)
{
    if (edit == nullptr || !engine.isExternalTrack(track) || engine.getState() == AudioEngine::State::Recording)
        return {};
    const auto& lanes = getExternalLanes(track);
    std::map<int, juce::Array<te::MidiClip*>> groups;
    std::map<int, juce::int64> starts;
    for (int lane = 0; lane < lanes.laneCount(); ++lane)
    {
        juce::Array<te::MidiClip*> clips;
        for (auto& c : lanes.tracks[(size_t) lane])   // sorted by start
            if (ids.count(c.id) != 0)
                if (auto* midi = getMidiClip(c.id))
                {
                    if (clips.isEmpty())
                        starts[lane] = c.start;
                    clips.add(midi);
                }
        if (clips.size() >= 2)
            groups[lane] = clips;
    }
    if (groups.empty())
        return {};

    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Join");
    for (auto& [lane, clips] : groups)
        te::mergeMidiClips(clips, nullptr);
    dirty = true;
    rebuild();

    // The joined clip plays on its lane's channel, whatever the first clip's state said.
    std::set<juce::int64> joined;
    for (auto& [lane, start] : starts)
        if (groups.count(lane) != 0)
            for (auto& c : getExternalLanes(track).tracks[(size_t) lane])
                if (c.start == start)
                {
                    joined.insert(c.id);
                    if (auto* midi = getMidiClip(c.id); midi != nullptr && midi->getMidiChannel().getChannelNumber() != lane + 1)
                        midi->setMidiChannel(te::MidiChannel::fromChannelOrZero(lane + 1));
                }
    um.beginNewTransaction();
    if (onChanged)
        onChanged();
    return joined;
}

te::MidiClip* Project::getMidiClip(juce::int64 clipId) const
{
    if (edit == nullptr)
        return nullptr;
    return dynamic_cast<te::MidiClip*>(te::findClipForID(*edit, te::EditItemID::fromRawID((juce::uint64) clipId)));
}

//==============================================================================
namespace
{
    /** The given clips, grouped by track, in time order. */
    std::map<int, std::vector<Clip>> clipsByTrack(const Arrangement& a, const std::set<juce::int64>& ids)
    {
        std::map<int, std::vector<Clip>> out;
        for (int t = 0; t < kNumTracks; ++t)
            for (auto& c : a.tracks[(size_t) t])   // each lane is sorted by start
                if (ids.count(c.id) != 0)
                    out[t].push_back(c);
        return out;
    }
}

namespace
{
    /** The end of the last thing louder than -100 dB in an audio file, in samples. */
    juce::int64 lastAudibleSample(const juce::File& file, te::AudioFileFormatManager& formats)
    {
        const std::unique_ptr<juce::AudioFormatReader> reader(formats.readFormatManager.createReaderFor(file));
        if (reader == nullptr)
            return std::numeric_limits<juce::int64>::max() / 2;
        juce::AudioBuffer<float> block(2, 32768);
        for (auto blockEnd = reader->lengthInSamples; blockEnd > 0;)
        {
            const int count = (int) std::min<juce::int64>(block.getNumSamples(), blockEnd);
            block.clear();
            reader->read(&block, 0, count, blockEnd - count, true, true);
            for (int i = count; --i >= 0;)
                if (std::abs(block.getSample(0, i)) > 1.0e-5f || std::abs(block.getSample(1, i)) > 1.0e-5f)
                    return blockEnd - count + i + 1;
            blockEnd -= count;
        }
        return 0;
    }
}

void Project::background(const juce::String& message, const std::function<void()>& work)
{
    if (runInBackground)
        runInBackground(message, work);
    else
        work();
}

bool Project::canJoin(const std::set<juce::int64>& ids) const
{
    for (auto& [track, clips] : clipsByTrack(arrangement, ids))
        if (clips.size() >= 2)
            return true;
    return false;
}

std::set<juce::int64> Project::joinClips(const std::set<juce::int64>& ids, juce::String& error)
{
    if (edit == nullptr)
        return {};

    std::map<int, std::vector<Clip>> groups;
    for (auto& [track, clips] : clipsByTrack(arrangement, ids))
        if (clips.size() >= 2)
            groups[track] = clips;
    if (groups.empty())
    {
        error = "Select two or more clips on the same track to join them.";
        return {};
    }

    // Render each track's audio clips into one new file first; nothing changes if one fails.
    struct Render { int track; std::vector<Clip> clips; juce::File dest; };
    std::vector<Render> renders;
    std::map<int, juce::int64> joinedStart;
    for (auto& [track, clips] : groups)
    {
        joinedStart[track] = clips.front().start;
        if (clips.front().midi)
            continue;
        if (!prepareFolder(error))
            return {};
        auto dest = getAudioFolder().getNonexistentChildFile(clips.front().file.getFileNameWithoutExtension() + " joined",
                                                             ".wav", false);
        dest.create();   // reserves the name for the next track's file
        renders.push_back({ track, clips, dest });
    }

    bool rendered = true;
    if (!renders.empty())
    {
        const double rate = engine.getSampleRate();
        auto& formats = engine.getTracktion().getAudioFileFormatManager();
        background(renders.size() > 1 ? "Joining clips on " + juce::String((int) renders.size()) + " tracks..." : "Joining clips...",
                   [&]
                   {
                       for (auto& r : renders)
                           if (rendered)
                               rendered = renderClips(r.clips, r.dest, rate, formats, error);
                   });
    }
    if (!rendered)
    {
        for (auto& r : renders)
            r.dest.deleteFile();
        return {};
    }

    Arrangement next = arrangement;
    for (auto& r : renders)
    {
        juce::int64 end = 0;
        for (auto& c : r.clips)
        {
            end = juce::jmax(end, c.end());
            next.removeClip(c.id);
        }
        Clip joined;
        joined.file = r.dest;
        joined.start = r.clips.front().start;
        joined.sourceLength = joined.length = end - joined.start;
        next.insertClip(r.track, joined);   // the fades and gains are in the audio now
    }

    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Join");
    writeToEdit(next);
    for (auto& [track, clips] : groups)
    {
        if (!clips.front().midi)
            continue;
        juce::Array<te::MidiClip*> midiClips;
        for (auto& c : clips)
            if (auto* m = getMidiClip(c.id))
                midiClips.add(m);
        if (midiClips.size() >= 2)
            te::mergeMidiClips(midiClips, nullptr);
    }
    um.beginNewTransaction();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();

    std::set<juce::int64> joined;
    for (auto& [track, start] : joinedStart)
        for (auto& c : arrangement.tracks[(size_t) track])
            if (c.start == start)
                joined.insert(c.id);
    return joined;
}

bool Project::renderClips(const std::vector<Clip>& clips, const juce::File& dest, double rate,
                          te::AudioFileFormatManager& formats, juce::String& error)
{
    std::vector<std::unique_ptr<juce::AudioFormatReader>> readers;
    int channels = 1;
    for (auto& c : clips)
    {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.readFormatManager.createReaderFor(c.file));
        if (reader == nullptr)
        {
            error = "Couldn't read " + c.file.getFileName();
            return false;
        }
        channels = juce::jmax(channels, juce::jmin(2, (int) reader->numChannels));
        readers.push_back(std::move(reader));
    }

    dest.deleteFile();   // a FileOutputStream appends to an existing file
    std::unique_ptr<juce::OutputStream> stream = dest.createOutputStream();
    if (stream == nullptr)
    {
        error = "Couldn't write " + dest.getFullPathName();
        return false;
    }
    // 32-bit float, so clips with gain above 0 dB don't clip.
    auto writer = formats.getWavFormat()->createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                                      .withSampleRate(rate)
                                                                      .withNumChannels(channels)
                                                                      .withBitsPerSample(32)
                                                                      .withSampleFormat(juce::AudioFormatWriterOptions::SampleFormat::floatingPoint));
    if (writer == nullptr)
    {
        error = "Couldn't write " + dest.getFullPathName();
        return false;
    }

    constexpr int kBlock = 8192;
    juce::AudioBuffer<float> buffer(channels, kBlock);
    auto writeSilence = [&](juce::int64 samples)
    {
        buffer.clear();
        for (juce::int64 done = 0; done < samples;)
        {
            const int n = (int) std::min<juce::int64>(kBlock, samples - done);
            if (!writer->writeFromAudioSampleBuffer(buffer, 0, n))
                return false;
            done += n;
        }
        return true;
    };

    juce::int64 written = clips.front().start;   // timeline position of the next sample to write
    for (size_t i = 0; i < clips.size(); ++i)
    {
        const auto& c = clips[i];
        auto& reader = *readers[i];
        if (!writeSilence(c.start - written))
            return false;

        // The file may be at another rate than the device: read it through a resampler.
        const double ratio = reader.sampleRate > 0 ? reader.sampleRate / rate : 1.0;
        const bool resample = std::abs(ratio - 1.0) > 1.0e-9;
        const auto fileStart = (juce::int64) std::llround((double) c.sourceOffset * ratio);
        juce::AudioFormatReaderSource source(&reader, false);
        juce::ResamplingAudioSource resampler(&source, false, channels);
        if (resample)
        {
            source.setNextReadPosition(fileStart);
            resampler.setResamplingRatio(ratio);
            resampler.prepareToPlay(kBlock, rate);
        }

        for (juce::int64 done = 0; done < c.length;)
        {
            const int n = (int) std::min<juce::int64>(kBlock, c.length - done);
            buffer.clear();
            if (resample)
                resampler.getNextAudioBlock(juce::AudioSourceChannelInfo(&buffer, 0, n));
            else
                reader.read(&buffer, 0, n, fileStart + done, true, channels > 1);
            if (reader.numChannels == 1 && channels > 1)
                buffer.copyFrom(1, 0, buffer, 0, 0, n);

            for (int s = 0; s < n; ++s)
            {
                const float g = c.gain * c.fadeGainAt(done + s);
                for (int ch = 0; ch < channels; ++ch)
                    buffer.getWritePointer(ch)[s] *= g;
            }
            if (!writer->writeFromAudioSampleBuffer(buffer, 0, n))
                return false;
            done += n;
        }
        written = c.end();
    }
    writer.reset();   // finishes the file
    return true;
}

float Project::peakOf(const Clip& c, juce::AudioFormatManager& formats, double sampleRate)
{
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(c.file));
    if (reader == nullptr || reader->numChannels == 0)
        return 0.0f;
    const double ratio = reader->sampleRate / sampleRate;
    const auto start = (juce::int64) std::llround((double) c.sourceOffset * ratio);
    const auto length = (juce::int64) std::llround((double) c.length * ratio);
    std::vector<juce::Range<float>> levels(reader->numChannels);
    reader->readMaxLevels(start, length, levels.data(), (int) reader->numChannels);
    float peak = 0.0f;
    for (auto& r : levels)
        peak = juce::jmax(peak, r.getEnd(), -r.getStart());
    return peak;
}

bool Project::normaliseClips(const std::set<juce::int64>& ids)
{
    std::vector<Clip> audio;
    for (auto& [track, clips] : clipsByTrack(arrangement, ids))
        for (auto& c : clips)
            if (!c.midi)
                audio.push_back(c);
    if (audio.empty())
        return false;

    std::map<juce::int64, float> gains;
    const double rate = engine.getSampleRate();
    auto& formats = engine.getTracktion().getAudioFileFormatManager().readFormatManager;
    background(audio.size() > 1 ? "Normalising " + juce::String((int) audio.size()) + " clips..." : "Normalising...", [&]
    {
        for (auto& c : audio)
            if (const float peak = peakOf(c, formats, rate); peak > 1.0e-6f)
                gains[c.id] = juce::jmin(1.0f / peak, juce::Decibels::decibelsToGain(40.0f));
    });

    return perform([gains](Arrangement& a)
    {
        bool any = false;
        for (auto& [id, gain] : gains)
            any = a.setGain(id, gain) || any;
        return any;
    });
}

int Project::detectChords(const std::set<juce::int64>& ids, juce::String& error)
{
    if (edit == nullptr)
        return 0;
    std::vector<Clip> audio, midi;
    for (auto& [track, clips] : clipsByTrack(arrangement, ids))
        for (auto& c : clips)
        {
            if (!c.midi)
                audio.push_back(c);
            else if (dynamic_cast<DrumSampler*>(engine.getInstrument(track)) == nullptr)
                midi.push_back(c);
        }
    if (audio.empty() && midi.empty())
    {
        error = "Choose audio or MIDI clips with harmony in them: drum clips have no chords.";
        return 0;
    }

    // Whole beats, from the one the first clip starts in to the one the last ends in.
    auto& tempo = edit->tempoSequence;
    juce::int64 from = std::numeric_limits<juce::int64>::max(), to = 0;
    for (auto* list : { &audio, &midi })
        for (auto& c : *list)
        {
            from = std::min(from, c.start);
            to = std::max(to, c.end());
        }
    const double firstBeat = std::floor(tempo.toBeats(engine.toTime(from)).inBeats());
    const double endBeat = std::ceil(tempo.toBeats(engine.toTime(to)).inBeats() - 1.0e-6);
    const int count = (int) (endBeat - firstBeat);
    if (count <= 0)
        return 0;
    std::vector<juce::int64> edges((size_t) count + 1);
    for (int b = 0; b <= count; ++b)
        edges[(size_t) b] = engine.toSamples(tempo.toTime(te::BeatPosition::fromBeats(firstBeat + b)));

    std::vector<ChordDetect::Beat> beats((size_t) count);

    // MIDI: how long each note sounds in each beat, and the lowest note of each beat.
    for (auto& c : midi)
    {
        auto* clip = getMidiClip(c.id);
        if (clip == nullptr)
            continue;
        std::vector<ChordDetect::Beat> own((size_t) count);
        std::vector<int> lowest((size_t) count, 128);
        const auto clipRange = clip->getEditTimeRange();
        for (auto* note : clip->getSequence().getNotes())
        {
            const auto range = note->getEditTimeRange(*clip).getIntersectionWith(clipRange);
            if (range.isEmpty())
                continue;
            const double start = tempo.toBeats(range.getStart()).inBeats() - firstBeat;
            const double end = tempo.toBeats(range.getEnd()).inBeats() - firstBeat;
            const float loudness = std::sqrt((float) note->getVelocity() / 127.0f);
            for (int b = juce::jmax(0, (int) std::floor(start)); b < juce::jmin(count, (int) std::ceil(end)); ++b)
            {
                const double share = juce::jmin(end, (double) b + 1.0) - juce::jmax(start, (double) b);
                if (share <= 0.0)
                    continue;
                ChordDetect::addNote(own[(size_t) b], note->getNoteNumber(), (float) share * loudness);
                if (share >= 0.25)
                    lowest[(size_t) b] = juce::jmin(lowest[(size_t) b], note->getNoteNumber());
            }
        }
        for (int b = 0; b < count; ++b)
        {
            if (lowest[(size_t) b] < 128)
                ChordDetect::setBass(own[(size_t) b], lowest[(size_t) b], 1.0f);
            beats[(size_t) b].add(own[(size_t) b]);
        }
    }

    // Audio: the spectrum of each beat, read from the clip's file.
    if (!audio.empty())
    {
        const double rate = engine.getSampleRate();
        auto& formats = engine.getTracktion().getAudioFileFormatManager().readFormatManager;
        background(audio.size() > 1 ? "Listening for chords in " + juce::String((int) audio.size()) + " clips..." : "Listening for chords...", [&]
        {
            for (auto& c : audio)
            {
                std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(c.file));
                if (reader == nullptr || reader->numChannels == 0)
                    continue;
                const double ratio = reader->sampleRate / rate;
                juce::AudioBuffer<float> buffer;
                for (int b = 0; b < count; ++b)
                {
                    const auto start = std::max(edges[(size_t) b], c.start), end = std::min(edges[(size_t) b + 1], c.end());
                    if (end <= start)
                        continue;
                    const auto fileStart = (juce::int64) std::llround((double) (c.sourceOffset + start - c.start) * ratio);
                    const int length = (int) std::llround((double) (end - start) * ratio);
                    buffer.setSize((int) reader->numChannels, length, false, false, true);
                    reader->read(&buffer, 0, length, fileStart, true, true);
                    for (int ch = 1; ch < buffer.getNumChannels(); ++ch)
                        buffer.addFrom(0, 0, buffer, ch, 0, length);
                    buffer.applyGain(0, 0, length, 1.0f / (float) buffer.getNumChannels());
                    beats[(size_t) b].add(ChordDetect::analyseAudio(buffer.getReadPointer(0), length, reader->sampleRate));
                }
            }
        });
    }

    const int beatsPerBar = juce::jmax(1, tempo.getTimeSigAt(te::BeatPosition::fromBeats(firstBeat)).numerator.get());
    const auto segments = ChordDetect::segment(beats, (beatsPerBar + 1) / 2);   // at least half a bar
    std::vector<std::pair<double, juce::String>> found;
    for (auto& s : segments)
        if (!s.chord.isNone() || !found.empty())   // no "N.C." before the first chord
            found.push_back({ firstBeat + s.firstBeat, ChordDetect::symbolFor(s.chord) });
    while (!found.empty() && found.back().second == "N.C.")
        found.pop_back();
    if (found.empty())
    {
        error = "No clear chords were found in the selected clips.";
        return 0;
    }

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Detect chords");
    auto root = edit->state.getOrCreateChildWithName(songwritingID, &undo);
    const auto chordType = songEntryID(SongEntry::Chord);
    for (int i = root.getNumChildren(); --i >= 0;)
    {
        auto entry = root.getChild(i);
        const double beat = songBeat(entry).inBeats();
        if (entry.hasType(chordType) && beat >= firstBeat - 1.0e-6 && beat < endBeat - 1.0e-6)
            root.removeChild(i, &undo);
    }
    for (auto& [beat, symbol] : found)
    {
        juce::ValueTree entry(chordType);
        entry.setProperty(songBeatID, beat, nullptr);
        entry.setProperty(songTextID, symbol, nullptr);
        root.appendChild(entry, &undo);
    }
    undo.beginNewTransaction();
    dirty = true;
    if (onChanged)
        onChanged();
    return (int) found.size();
}

bool Project::transposeClips(const std::set<juce::int64>& ids, int semitones)
{
    if (edit == nullptr || semitones == 0)
        return false;
    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Transpose");
    bool any = false;
    for (auto id : ids)
        if (auto* clip = getMidiClip(id))
            for (auto* note : clip->getSequence().getNotes())
            {
                const int pitch = juce::jlimit(0, 127, note->getNoteNumber() + semitones);
                if (pitch != note->getNoteNumber())
                {
                    note->setNoteNumber(pitch, &um);
                    any = true;
                }
            }
    um.beginNewTransaction();
    if (any)
    {
        dirty = true;
        if (onChanged)
            onChanged();
    }
    return any;
}

bool Project::importAudio(const juce::File& file, int track, juce::int64 position, juce::String& error)
{
    if (engine.getTrack(track).midi.load())
    {
        error = engine.getTrack(track).name + " is a MIDI track; audio goes on audio tracks";
        return false;
    }
    if (!te::AudioFile(engine.getTracktion(), file).isValid())
    {
        error = "Couldn't read " + file.getFileName() + " as audio";
        return false;
    }

    if (!prepareFolder(error))
        return false;

    auto dest = getAudioFolder().getNonexistentChildFile(file.getFileNameWithoutExtension(), file.getFileExtension(), false);
    bool copiedOk = false;
    background("Importing " + file.getFileName() + "...", [&] { copiedOk = file.copyFileTo(dest); });
    if (!copiedOk)
    {
        error = "Couldn't copy " + file.getFileName() + " into the project";
        return false;
    }

    const auto length = fileLength(dest);
    return perform([&](Arrangement& a)
    {
        Clip c;
        c.file = dest;
        c.sourceLength = length;
        c.start = std::max<juce::int64>(0, position);
        c.length = length;
        c.fadeIn = c.fadeOut = Arrangement::kEdgeFade;
        return a.insertClip(track, c) != 0;
    });
}

//==============================================================================
void Project::newProject()
{
    folder = makeUntitledFolder();
    untitled = true;
    setEdit(te::createEmptyEdit(engine.getTracktion(), editFile()), true);

    // Tracktion hooks up the drum track's MIDI input a moment later, and records that as an
    // undo step. A new song has nothing to undo until someone edits it.
    juce::Timer::callAfterDelay(400, [this, alive = std::weak_ptr<bool>(alive), fresh = edit.get()]
    {
        if (!alive.expired() && edit.get() == fresh && !dirty)
            edit->getUndoManager().clearUndoHistory();
    });
}

bool Project::save(juce::String& error)
{
    jassert(!untitled);
    if (!folder.createDirectory())
    {
        error = "Couldn't create " + folder.getFullPathName();
        return false;
    }

    engine.syncNow();
    auto file = editFile();
    auto temp = file.getSiblingFile(juce::String(kProjectFileName) + ".tmp");
    if (!te::EditFileOperations(*edit).writeToFile(temp, false) || !temp.moveFileTo(file))
    {
        error = "Couldn't write " + file.getFullPathName();
        return false;
    }
    dirty = false;
    discardAutosave();
    if (onChanged)
        onChanged();
    return true;
}

//==============================================================================
bool Project::isUntitledFolder(const juce::File& songFolder)
{
    return songFolder.getParentDirectory() == projectsRoot().getChildFile(".untitled");
}

bool Project::autosave(juce::String& error)
{
    if (!dirty)
        return true;
    edit->flushState();   // plugins' settings into the Edit, as saving does
    const auto text = edit->state.toXmlString();
    if (text == autosaved && autosaveFile.existsAsFile())
        return true;

    // Written beside the song file, so its clips' relative paths work from it too.
    if (!folder.createDirectory())
    {
        error = "Couldn't create " + folder.getFullPathName();
        return false;
    }
    if (!editFile().existsAsFile() && !prepareFolder(error))   // relative clip paths need the song file
        return false;
    const auto file = folder.getChildFile(kAutosaveFileName);
    const auto temp = file.getSiblingFile(juce::String(kAutosaveFileName) + ".tmp");
    if (!temp.replaceWithText(text) || !temp.moveFileTo(file))
    {
        temp.deleteFile();
        error = "Couldn't write " + file.getFullPathName();
        return false;
    }
    if (autosaveFile != file)
        discardAutosave();   // the song moved (Save As): the old copy is out of date
    autosaveFile = file;
    autosaved = text;
    return true;
}

void Project::discardAutosave()
{
    if (autosaveFile != juce::File())
        autosaveFile.deleteFile();
    autosaveFile = juce::File();
    autosaved.clear();
}

bool Project::recover(const juce::File& file, juce::String& error)
{
    const auto songFolder = file.getParentDirectory();
    if (!openEdit(file, songFolder, isUntitledFolder(songFolder), error))   // may warn of missing audio
        return false;
    autosaveFile = file;   // kept until the recovered song is saved, or its changes thrown away
    autosaved = edit->state.toXmlString();
    dirty = true;
    if (onChanged)
        onChanged();
    return true;
}

namespace
{
    const juce::Identifier historyID { "hachiTakeHistory" };
}

// History belongs to the track, independently of clip lifetime and undo. Store
// seconds so reopening a song at a different device rate preserves alignment.
void Project::rememberTakes(int track, const std::vector<Clip>& clips)
{
    auto lane = engine.getAudioTrack(track)->state;
    auto history = lane.getOrCreateChildWithName(historyID, nullptr);
    const auto rate = engine.getSampleRate();
    std::set<std::tuple<juce::String, juce::int64, juce::int64, juce::int64>> known;
    for (auto entry : history)
        known.emplace(entry[AudioEngine::takePathID].toString(), std::llround((double) entry["at"] * rate),
                      std::llround((double) entry["until"] * rate), std::llround((double) entry["from"] * rate));

    for (const auto& c : clips)
    {
        if (c.midi || c.length <= 0)
            continue;
        for (int i = 0; i < juce::jmax(1, c.takes.size()); ++i)
        {
            const auto file = c.takes.isEmpty() ? c.file : c.takes[i];
            if (file == juce::File())
                continue;
            const double delta = c.takes.isEmpty() ? 0.0 : c.takeOffsets[i] - c.takeOffsets[c.activeTake];
            const auto offset = c.sourceOffset + std::llround(delta * rate);
            auto path = file.getRelativePathFrom(folder);
            if (!known.emplace(path, c.start, c.end(), offset).second)
                continue;
            juce::ValueTree entry("placement");
            entry.setProperty(AudioEngine::takePathID, path, nullptr);
            entry.setProperty("at", (double) c.start / rate, nullptr);
            entry.setProperty("until", (double) c.end() / rate, nullptr);
            entry.setProperty("from", (double) offset / rate, nullptr);
            history.appendChild(entry, nullptr);
        }
    }
}

std::vector<Clip> Project::takesAt(int track, juce::int64 sample) const
{
    std::vector<Clip> matches;
    if (!juce::isPositiveAndBelow(track, kNumTracks) || engine.isTrackMidi(track) || sample < 0)
        return matches;

    // Stay inside the clicked clip or gap. Attached alternatives already have
    // their own picker, so don't list the same file and alignment twice.
    using Key = std::pair<juce::File, juce::int64>;
    std::set<Key> attached;
    juce::int64 left = 0, right = std::numeric_limits<juce::int64>::max();
    const auto rate = engine.getSampleRate();
    for (const auto& c : arrangement.tracks[(size_t) track])
    {
        if (c.end() <= sample)
            left = std::max(left, c.end());
        else if (c.start > sample)
            right = std::min(right, c.start);
        else
        {
            left = c.start;
            right = c.end();
            attached.emplace(c.file, c.sourceOffset - c.start);
            for (int i = 0; i < c.takes.size(); ++i)
                attached.emplace(c.takes[i], c.sourceOffset - c.start
                    + std::llround((c.takeOffsets[i] - c.takeOffsets[c.activeTake]) * rate));
            break;
        }
    }

    std::map<Key, size_t> seen;
    auto history = engine.getAudioTrack(track)->state.getChildWithName(historyID);
    for (auto entry : history)
    {
        const juce::int64 start = std::llround((double) entry["at"] * rate);
        const juce::int64 end = std::llround((double) entry["until"] * rate);
        if (sample < start || sample >= end)
            continue;
        const juce::int64 origin = start - std::llround((double) entry["from"] * rate);
        const auto file = folder.getChildFile(entry[AudioEngine::takePathID].toString());
        Key key { file, -origin };
        if (attached.count(key) || !file.existsAsFile())
            continue;
        const auto length = fileLength(file);
        if (sample < origin || sample >= origin + length)
            continue;
        auto [it, added] = seen.emplace(key, matches.size());
        if (added)
            matches.emplace_back();
        auto& c = matches[it->second];
        c.file = file;
        c.sourceLength = length;
        const auto last = std::min({right, origin + length, added ? end : std::max(end, c.end())});
        c.start = std::max({left, origin, added ? start : std::min(start, c.start)});
        c.length = last - c.start;
        c.sourceOffset = c.start - origin;
    }
    return matches;
}

bool Project::restoreTake(int track, juce::int64 sample, const Clip& take)
{
    if (engine.getState() == AudioEngine::State::Recording)
        return false;
    for (auto c : takesAt(track, sample))
    {
        if (c.file != take.file || c.start != take.start || c.length != take.length || c.sourceOffset != take.sourceOffset)
            continue;
        for (const auto& old : arrangement.tracks[(size_t) track])
            if (old.start <= sample && sample < old.end())
            {
                c.takes.add(c.file);
                c.takeOffsets.add(0);
                const double delta = engine.toDuration(old.sourceOffset + c.start - old.start - c.sourceOffset).inSeconds();
                for (int i = 0; i < juce::jmax(1, old.takes.size()); ++i)
                {
                    c.takes.add(old.takes.isEmpty() ? old.file : old.takes[i]);
                    c.takeOffsets.add(old.takes.isEmpty() ? delta : delta + old.takeOffsets[i] - old.takeOffsets[old.activeTake]);
                }
                break;
            }
        return perform([&](Arrangement& a) { return a.insertClip(track, c) != 0; });
    }
    return false;
}

void Project::chooseTake(juce::int64 id, int index)
{
    auto* clip = dynamic_cast<te::WaveAudioClip*>(te::findClipForID(*edit, te::EditItemID::fromRawID((juce::uint64) id)));
    if (clip == nullptr)
        return;
    auto take = clip->state.getChildWithName(AudioEngine::takeListID).getChild(index);
    if (!take.isValid())
        return;
    auto& um = edit->getUndoManager();
    Clip current;
    engine.readTakes(*clip, current);
    const auto offset = clip->getPosition().getOffset().inSeconds()
                      + current.takeOffsets[index] - current.takeOffsets[current.activeTake];
    if (offset < -0.5 / engine.getSampleRate() || !current.takes[index].existsAsFile())
        return;
    um.beginNewTransaction("Choose take");
    take.getParent().setProperty("activeIndex", index, &um);
    clip->setOffset(te::TimeDuration::fromSeconds(juce::jmax(0.0, offset)));
    clip->state.setProperty(te::IDs::source, take[AudioEngine::takePathID], &um);
    um.beginNewTransaction();
    rebuild();
}

bool Project::canRecall(int track) const
{
    if (engine.getState() == AudioEngine::State::Recording)
        return false;
    const bool armed = engine.isExternalTrack(track)
        ? engine.getExternalPart(track, engine.getExternalChannel(track)).armed : engine.getTrack(track).armed.load();
    if (!armed)
        return false;
    const auto id = engine.getSequenceTrack(track)->itemID;
    for (auto* input : edit->getAllInputDevices())
        if (input->isRecordingActive(id) && input->hasRetrospectiveData())
            return true;
    return false;
}

bool Project::recall(int track, juce::String& error)
{
    if (!canRecall(track))
    {
        error = "No buffered performance on the selected armed track.";
        return false;
    }
    if (!prepareFolder(error))
        return false;
    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Keep what I just played");
    const auto id = engine.getSequenceTrack(track)->itemID;
    juce::Array<te::InputDeviceInstance*> inputs;
    for (auto* input : edit->getAllInputDevices())
        if (input->isRecordingActive(id))
            inputs.add(input);
    int count = 0;
    {
        te::InputDevice::setRetrospectiveLock(engine.getTracktion(), inputs, true);
        const juce::ScopeGuard unlock { [&] { te::InputDevice::setRetrospectiveLock(engine.getTracktion(), inputs, false); } };
        for (auto* input : inputs)
        {
            if (auto* wave = dynamic_cast<te::WaveInputDevice*>(&input->getInputDevice()))
                wave->setFilenameMask(getAudioFolder().getChildFile("%track%_%date%_%time%").getFullPathName());
            count += input->applyRetrospectiveRecord(true, id).size();
        }
    }
    um.beginNewTransaction();
    if (count == 0)
        error = "No performance could be recovered from this input.";
    rebuild();
    return count > 0;
}

juce::Result Project::addSection(const juce::String& name, te::TimeRange range)
{
    if (name.trim().isEmpty() || range.isEmpty())
        return juce::Result::fail("Choose a range and enter a section name.");
    if (auto* sections = edit->getArrangerTrack())
        for (auto* existing : sections->getClips())
            if (existing->getPosition().time.overlaps(range))
                return juce::Result::fail("This range overlaps " + existing->getName() + ". Choose an unused range.");
    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Name song section");
    edit->ensureArrangerTrack();
    edit->getArrangerTrack()->insertNewClip(te::TrackItem::Type::arranger, name.trim(), range, nullptr);
    um.beginNewTransaction();
    return juce::Result::ok();
}

std::vector<Project::SongNote> Project::songNotes(SongEntry kind) const
{
    std::vector<SongNote> notes;
    for (auto entry : edit->state.getChildWithName(songwritingID))
        if (entry.hasType(songEntryID(kind)))
            notes.push_back({ songBeat(entry), entry[songTextID].toString(), entry });
    std::stable_sort(notes.begin(), notes.end(), [](const SongNote& a, const SongNote& b) { return a.beat < b.beat; });
    return notes;
}

juce::String Project::getLyricDraft() const
{
    return edit->state.getChildWithName(songwritingID).getProperty(lyricDraftID).toString();
}

void Project::setLyricDraft(const juce::String& draft)
{
    const auto text = draft.replace("\r\n", "\n").replaceCharacter('\r', '\n');
    if (text != getLyricDraft())
        edit->state.getOrCreateChildWithName(songwritingID, nullptr).setProperty(lyricDraftID, text, nullptr);
}

void Project::setArtist(const juce::String& name)
{
    const auto text = name.replaceCharacters("\r\n", "  ").trim();
    if (text == getArtist())
        return;
    if (text.isEmpty())
        edit->state.removeProperty(artistID, nullptr);
    else
        edit->state.setProperty(artistID, text, nullptr);
}

juce::String Project::getSongTitle() const
{
    return edit->state[songTitleID].toString();
}

void Project::setSongTitle(const juce::String& name)
{
    const auto title = name.replaceCharacters("\r\n", "  ").trim();
    if (title == getSongTitle())
        return;
    if (title.isEmpty())
        edit->state.removeProperty(songTitleID, nullptr);
    else
        edit->state.setProperty(songTitleID, title, nullptr);
}

Scales::Key Project::getKey() const
{
    Scales::Key key;
    const auto name = edit->state[keyScaleID].toString();
    for (size_t i = 0; i < Scales::all.size(); ++i)
        if (name == Scales::all[i].name)
            key.scale = static_cast<int>(i);
    key.root = juce::jlimit(0, 11, static_cast<int>(edit->state[keyRootID]));
    return key;
}

void Project::setKey(Scales::Key key)
{
    if (!key.isSet())
        key = {};
    if (key == getKey())
        return;
    if (key.isSet())
    {
        edit->state.setProperty(keyRootID, key.root, nullptr);
        edit->state.setProperty(keyScaleID, juce::String(Scales::all[static_cast<size_t>(key.scale)].name), nullptr);
    }
    else
    {
        edit->state.removeProperty(keyRootID, nullptr);
        edit->state.removeProperty(keyScaleID, nullptr);
    }
}

juce::String Project::timelineLyricText() const
{
    juce::StringArray lines;
    for (const auto& note : songNotes(SongEntry::Lyric))
        lines.add(note.text.replace("\r\n", " ").replaceCharacters("\r\n", "  "));
    return lines.joinIntoString("\n");
}

std::vector<Project::LyricSheetRow> Project::lyricSheetRows() const
{
    std::map<te::BeatPosition, LyricSheetRow> rows;
    for (const auto& chord : songNotes(SongEntry::Chord))
        rows[chord.beat].chord = chord.text;
    for (const auto& lyric : songNotes(SongEntry::Lyric))
        rows[lyric.beat].lyrics.add(lyric.text);

    std::vector<LyricSheetRow> result;
    result.reserve(rows.size());
    for (auto& [beat, row] : rows)
    {
        row.beat = beat;
        result.push_back(std::move(row));
    }
    return result;
}

te::tempo::BarsAndBeats Project::lyricPosition(te::BeatPosition beat) const
{
    const auto& tempo = edit->tempoSequence;
    const auto time = tempo.toTime(beat);
    // Keep floating-point error at a bar line from labelling it as the end of the previous bar.
    auto position = tempo.toBarsAndBeats(time + te::TimeDuration::fromSeconds(1.0e-9));
    position.beats = te::BeatDuration::fromBeats(std::round(position.beats.inBeats() * 1000000.0) / 1000000.0);
    return position;
}

void Project::setLyricsAtBeat(te::BeatPosition beat, const juce::String& text)
{
    if (beat < te::BeatPosition())
        return;
    auto lines = juce::StringArray::fromLines(text);
    lines.trim();
    lines.removeEmptyStrings();
    juce::StringArray previous;
    std::vector<juce::ValueTree> entries;
    auto root = edit->state.getChildWithName(songwritingID);
    for (auto entry : root)
        if (entry.hasType(songEntryID(SongEntry::Lyric)) && songBeat(entry) == beat)
        {
            entries.push_back(entry);
            previous.add(entry[songTextID].toString());
        }
    if (lines == previous)
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Edit lyrics");
    root = edit->state.getOrCreateChildWithName(songwritingID, &undo);
    for (int i = 0; i < lines.size(); ++i)
    {
        if (i < static_cast<int>(entries.size()))
            entries[static_cast<size_t>(i)].setProperty(songTextID, lines[i], &undo);
        else
        {
            juce::ValueTree entry(songEntryID(SongEntry::Lyric));
            entry.setProperty(songBeatID, beat.inBeats(), nullptr);
            entry.setProperty(songTextID, lines[i], nullptr);
            root.appendChild(entry, &undo);
        }
    }
    for (size_t i = static_cast<size_t>(lines.size()); i < entries.size(); ++i)
        root.removeChild(entries[i], &undo);
    undo.beginNewTransaction();
}

juce::String Project::lyricSheetText() const
{
    const auto title = (getSongTitle().isEmpty() ? getName() : getSongTitle()).replaceCharacters("\r\n", "  ").trim();
    juce::String sheet = title + "\n" + juce::String::repeatedString("=", title.length()) + "\n";
    if (getArtist().isNotEmpty())
        sheet << getArtist() << "\n";

    const auto rows = lyricSheetRows();
    int bar = -1;
    for (const auto& row : rows)
    {
        const auto position = lyricPosition(row.beat);
        if (bar != position.bars)
        {
            bar = position.bars;
            sheet << "\nBar " << (bar + 1) << "\n";
        }
        const auto label = juce::String(position.beats.inBeats() + 1.0, 6).trimCharactersAtEnd("0").trimCharactersAtEnd(".");
        const auto prefix = "  " + label + "  ";
        if (row.chord.isNotEmpty())
            sheet << prefix << "[" << row.chord << "]\n";
        for (int i = 0; i < row.lyrics.size(); ++i)
            sheet << (i == 0 && row.chord.isEmpty() ? prefix : juce::String::repeatedString(" ", prefix.length()))
                  << row.lyrics[i] << "\n";
    }

    const auto draft = getLyricDraft().trimCharactersAtEnd("\n");
    if (draft.trim().isNotEmpty())
    {
        sheet << "\n";
        if (!rows.empty())
            sheet << "Lyric draft\n-----------\n";
        sheet << draft << "\n";
    }
    return sheet;
}

void Project::setSongNote(SongEntry kind, te::BeatPosition beat, const juce::String& text, juce::ValueTree entry)
{
    if (beat < te::BeatPosition())
        return;

    auto root = edit->state.getChildWithName(songwritingID);
    if (entry.isValid())
    {
        if (!root.isValid() || entry.getParent() != root || !entry.hasType(songEntryID(kind)))
            return;
    }
    else if (kind == SongEntry::Chord)
    {
        for (auto note : root)
            if (note.hasType(songEntryID(kind)) && songBeat(note) == beat)
            {
                entry = note;
                break;
            }
    }

    const auto value = text.trim();
    if ((value.isEmpty() && !entry.isValid()) || (entry.isValid() && entry[songTextID].toString() == value))
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(kind == SongEntry::Chord ? "Edit chord" : "Edit lyric");
    if (value.isEmpty())
        root.removeChild(entry, &undo);
    else if (entry.isValid())
        entry.setProperty(songTextID, value, &undo);
    else
    {
        root = edit->state.getOrCreateChildWithName(songwritingID, &undo);
        entry = juce::ValueTree(songEntryID(kind));
        entry.setProperty(songBeatID, beat.inBeats(), nullptr);
        entry.setProperty(songTextID, value, nullptr);
        root.appendChild(entry, &undo);
    }
    undo.beginNewTransaction();
}

void Project::moveLyric(juce::ValueTree lyric, te::BeatPosition beat)
{
    auto root = edit->state.getChildWithName(songwritingID);
    if (!lyric.hasType(songEntryID(SongEntry::Lyric)) || !root.isValid() || lyric.getParent() != root
        || beat < te::BeatPosition() || songBeat(lyric) == beat)
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Move lyric to beat");
    lyric.setProperty(songBeatID, beat.inBeats(), &undo);
    // A line moved onto an occupied beat goes after the lines already there.
    root.moveChild(root.indexOf(lyric), root.getNumChildren() - 1, &undo);
    undo.beginNewTransaction();
}

void Project::moveChord(juce::ValueTree chord, te::BeatPosition beat)
{
    auto root = edit->state.getChildWithName(songwritingID);
    const auto chordType = songEntryID(SongEntry::Chord);
    if (!chord.hasType(chordType) || !root.isValid() || chord.getParent() != root
        || beat < te::BeatPosition() || songBeat(chord) == beat)
        return;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Move chord to beat");
    for (int i = root.getNumChildren(); --i >= 0;)
        if (auto other = root.getChild(i); other != chord && other.hasType(chordType) && songBeat(other) == beat)
            root.removeChild(i, &undo);
    chord.setProperty(songBeatID, beat.inBeats(), &undo);
    undo.beginNewTransaction();
}

juce::ValueTree Project::adjacentLyric(juce::ValueTree lyric, int direction) const
{
    auto root = edit->state.getChildWithName(songwritingID);
    if (!lyric.hasType(songEntryID(SongEntry::Lyric)) || !root.isValid() || lyric.getParent() != root
        || (direction != -1 && direction != 1))
        return {};

    const auto beat = songBeat(lyric);
    for (int i = root.indexOf(lyric) + direction; juce::isPositiveAndBelow(i, root.getNumChildren()); i += direction)
    {
        const auto candidate = root.getChild(i);
        if (candidate.hasType(lyric.getType()) && songBeat(candidate) == beat)
            return candidate;
    }
    return {};
}

void Project::reorderLyric(juce::ValueTree lyric, int direction)
{
    const auto adjacent = adjacentLyric(lyric, direction);
    if (!adjacent.isValid())
        return;

    auto root = lyric.getParent();
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction(direction < 0 ? "Move lyric up" : "Move lyric down");
    root.moveChild(root.indexOf(lyric), root.indexOf(adjacent), &undo);
    undo.beginNewTransaction();
}

void Project::mergeLyric(juce::ValueTree lyric, int direction)
{
    auto adjacent = adjacentLyric(lyric, direction);
    if (!adjacent.isValid())
        return;

    // Keep the upper line's position and read the two phrases in row order.
    auto upper = direction < 0 ? adjacent : lyric;
    auto lower = direction < 0 ? lyric : adjacent;
    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Merge lyrics");
    upper.setProperty(songTextID, upper[songTextID].toString().trimEnd() + " " + lower[songTextID].toString().trimStart(), &undo);
    upper.getParent().removeChild(lower, &undo);
    undo.beginNewTransaction();
}

juce::int64 Project::songNotesEnd() const
{
    double last = -1.0;
    for (auto entry : edit->state.getChildWithName(songwritingID))
        last = juce::jmax(last, (double) entry[songBeatID]);
    return last < 0 ? 0 : engine.toSamples(edit->tempoSequence.toTime(te::BeatPosition::fromBeats(last + 1.0)));
}

te::BeatDuration Project::chordDuration(te::BeatPosition source) const
{
    for (const auto& note : songNotes(SongEntry::Chord))
        if (note.beat > source)
            return note.beat - source;
    return te::BeatDuration::fromBeats(edit->tempoSequence.getTimeSigAt(source).numerator.get());
}

bool Project::canPlaceChord(int track, te::TimeRange range) const
{
    return canPlaceMidiRegion(track, range, true);
}

bool Project::canPlaceMidiRegion(int track, te::TimeRange range, bool allowEmptyAudioTrack) const
{
    if (!juce::isPositiveAndBelow(track, kNumTracks) || range.isEmpty()
        || range.getStart() < te::TimePosition() || engine.getState() == AudioEngine::State::Recording)
        return false;

    auto* lane = engine.getSequenceTrack(track);
    if (!engine.getTrack(track).midi.load())
        return allowEmptyAudioTrack && lane->getClips().isEmpty();

    for (auto* clip : lane->getClips())
        if (clip->getPosition().time.overlaps(range))
            return false;
    return true;
}

te::MidiClip* Project::transcribe(juce::int64 source, int track, bool poly, juce::String& error)
{
    error = "Choose a free MIDI region or an empty track.";
    const auto* found = getArrangement().findClip(source);
    if (!found || found->midi)
        return nullptr;
    const Clip audio = *found;
    const te::TimeRange range(engine.toTime(audio.start), engine.toTime(audio.end()));
    if (!canPlaceMidiRegion(track, range, true))
        return nullptr;

    const double rate = engine.getSampleRate();
    auto& formats = engine.getTracktion().getAudioFileFormatManager().readFormatManager;
    std::vector<NoteDetect::Note> notes;
    background("Detecting MIDI notes...", [&]
    {
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(audio.file));
        if (reader)
            notes = NoteDetect::analyse(*reader, std::llround((double) audio.sourceOffset * reader->sampleRate / rate),
                                        (double) audio.length / rate, poly);
    });
    if (notes.empty())
    {
        error = "No clear notes found. Check the source file and try an isolated instrument.";
        return nullptr;
    }
    if (!canPlaceMidiRegion(track, range, true))
        return nullptr;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Audio to MIDI");
    auto clip = engine.getSequenceTrack(track)->insertMIDIClip(audio.file.getFileNameWithoutExtension(), range, nullptr);
    if (!clip)
        return nullptr;
    if (engine.isExternalTrack(track))
        clip->setMidiChannel(te::MidiChannel::fromChannelOrZero(engine.getExternalChannel(track)));
    const auto& tempo = edit->tempoSequence;
    const auto origin = tempo.toBeats(range.getStart());
    for (auto& note : notes)
    {
        const auto start = tempo.toBeats(range.getStart() + te::TimeDuration::fromSeconds(note.start));
        const auto end = tempo.toBeats(range.getStart() + te::TimeDuration::fromSeconds(note.end));
        clip->getSequence().addNote(note.pitch, te::BeatPosition() + (start - origin), end - start, note.velocity, 0, &undo);
    }
    if (!engine.isTrackMidi(track))
        engine.setTrackMidi(track, true);
    undo.beginNewTransaction();
    rebuild();
    error.clear();
    return clip.get();
}

te::MidiClip* Project::placeChord(int track, te::TimeRange range, const juce::String& symbol, bool allowConversion)
{
    if (!canPlaceChord(track, range))
        return nullptr;
    const bool convert = !engine.getTrack(track).midi.load();
    if (convert && !allowConversion)
        return nullptr;
    const auto notes = ChordPreview::notesFor(symbol);
    if (notes.isEmpty())
        return nullptr;

    auto& undo = edit->getUndoManager();
    undo.beginNewTransaction("Place " + symbol + " chord");
    auto clip = engine.getSequenceTrack(track)->insertMIDIClip(symbol, range, nullptr);
    if (clip != nullptr && engine.isExternalTrack(track))
        clip->setMidiChannel(te::MidiChannel::fromChannelOrZero(engine.getExternalChannel(track)));

    if (clip == nullptr)
        return nullptr;

    const auto duration = edit->tempoSequence.toBeats(range).getLength();
    for (int pitch : notes)
        clip->getSequence().addNote(pitch, te::BeatPosition(), duration, 90, 0, &undo);
    if (convert)
        engine.setTrackMidi(track, true);
    undo.beginNewTransaction();
    rebuild();
    return clip.get();
}

void Project::duplicateSection(te::ArrangerClip& section)
{
    const auto range = section.getPosition().time;
    const auto length = range.getLength();
    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Duplicate " + section.getName());
    const te::TimeRange destination(range.getEnd(), length);
    // Snapshot the curves before inserting space, including master-bus automation.
    std::vector<std::pair<te::AutomatableParameter::Ptr, te::AutomationCurve>> automation;
    for (auto* item : te::getAllAutomatableEditItems(*edit))
        for (auto* param : item->getAutomatableParameters())
        {
            auto& curve = param->getCurve();
            if (curve.getNumPoints() > 0)
                automation.emplace_back(param, te::AutomationCurve(*edit, curve.timeBase, {}, curve.state.createCopy()));
        }

    const auto& tempo = edit->tempoSequence;
    auto beatAtBoundary = [&](te::TimePosition time)
    {
        const auto beat = tempo.toBeats(time);
        const auto wholeBeat = te::BeatPosition::fromBeats(std::round(beat.inBeats()));
        return engine.toSamples(time) == engine.toSamples(tempo.toTime(wholeBeat)) ? wholeBeat : beat;
    };
    const te::BeatRange sectionBeats(beatAtBoundary(range.getStart()), beatAtBoundary(range.getEnd()));
    const auto beatLength = sectionBeats.getLength();
    auto song = edit->state.getChildWithName(songwritingID);
    std::vector<juce::ValueTree> copies;
    for (auto entry : song)
    {
        const auto beat = songBeat(entry);
        if (beat >= sectionBeats.getEnd())
            entry.setProperty(songBeatID, (beat + beatLength).inBeats(), &um);
        else if (beat >= sectionBeats.getStart())
        {
            auto copy = entry.createCopy();
            copy.setProperty(songBeatID, (beat + beatLength).inBeats(), nullptr);
            copies.push_back(copy);
        }
    }
    for (auto& copy : copies)
        song.appendChild(copy, &um);

    te::insertSpaceIntoEdit(*edit, destination);
    const auto duplicateClips = [&](te::AudioTrack& track)
    {
        track.splitAt(range.getStart());
        const auto clips = track.getClips();
        for (auto* clip : clips)
            if (range.contains(clip->getPosition().time))
                if (auto copy = te::duplicateClip(*clip))
                    copy->setStart(clip->getPosition().getStart() + length, false, true);
    };
    for (int t = 0; t < kNumTracks; ++t)
    {
        duplicateClips(*engine.getAudioTrack(t));
        if (engine.isExternalTrack(t))
            for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
                if (auto* part = engine.getExternalPartTrack(t, ch))
                    duplicateClips(*part);
    }
    for (auto& [param, source] : automation)
        te::mergeCurve(param->getCurve(), destination, source, range.getStart(), param->getCurrentBaseValue(),
                       te::TimeDuration(), false, false);
    edit->getArrangerTrack()->insertNewClip(te::TrackItem::Type::arranger, section.getName(),
                                           te::TimeRange(range.getEnd(), length), nullptr);
    um.beginNewTransaction();
    rebuild();
}

namespace
{
    /** The beat at a time, as a whole beat when the time is a sample away from one. */
    te::BeatPosition sectionBeat(AudioEngine& engine, const te::TempoSequence& tempo, te::TimePosition time)
    {
        const auto beat = tempo.toBeats(time);
        const auto wholeBeat = te::BeatPosition::fromBeats(std::round(beat.inBeats()));
        return engine.toSamples(time) == engine.toSamples(tempo.toTime(wholeBeat)) ? wholeBeat : beat;
    }
}

std::shared_ptr<const Project::SectionCopy> Project::copySection(const te::ArrangerClip& section)
{
    auto copy = std::make_shared<SectionCopy>();
    copy->name = section.getName();
    copy->range = section.getPosition().time;
    const auto startBeat = sectionBeat(engine, edit->tempoSequence, copy->range.getStart());
    copy->beatLength = (sectionBeat(engine, edit->tempoSequence, copy->range.getEnd()) - startBeat).inBeats();

    const auto take = [&](te::ClipTrack& track, int t, int channel)
    {
        for (auto* clip : track.getClips())
            if (clip->getPosition().time.overlaps(copy->range))
                copy->clips.push_back({ t, channel, engine.isTrackMidi(t), engine.isExternalTrack(t),
                                        te::ClipCopy::fromClip(*clip), clip->getPosition().time });
    };
    for (int t = 0; t < kNumTracks; ++t)
    {
        take(*engine.getAudioTrack(t), t, 0);
        if (engine.isExternalTrack(t))
            for (int ch = 1; ch <= AudioEngine::kExternalParts; ++ch)
                if (auto* part = engine.getExternalPartTrack(t, ch))
                    take(*part, t, ch);
    }
    for (auto* item : te::getAllAutomatableEditItems(*edit))
        for (auto* param : item->getAutomatableParameters())
            if (auto& curve = param->getCurve(); curve.getNumPoints() > 0)
                copy->automation.emplace_back(param, te::AutomationCurve(*edit, curve.timeBase, {}, curve.state.createCopy()));
    for (auto entry : edit->state.getChildWithName(songwritingID))
        if (const auto beat = (songBeat(entry) - startBeat).inBeats(); beat >= 0 && beat < copy->beatLength)
            copy->songEntries.emplace_back(beat, entry.createCopy());
    return copy;
}

void Project::pasteSection(const SectionCopy& copy, te::TimePosition at, bool insert)
{
    if (copy.range.isEmpty())
        return;
    auto& um = edit->getUndoManager();
    um.beginNewTransaction((insert ? "Insert " : "Paste ") + copy.name);
    const te::TimeRange destination(at, copy.range.getLength());
    const auto destinationBeat = sectionBeat(engine, edit->tempoSequence, at).inBeats();

    // Chords and lyrics: make room, or clear the range, then add the section's.
    auto song = edit->state.getOrCreateChildWithName(songwritingID, &um);
    for (int i = song.getNumChildren(); --i >= 0;)
    {
        auto entry = song.getChild(i);
        const auto beat = songBeat(entry).inBeats();
        if (beat < destinationBeat)
            continue;
        if (insert)
            entry.setProperty(songBeatID, beat + copy.beatLength, &um);
        else if (beat < destinationBeat + copy.beatLength)
            song.removeChild(i, &um);
    }

    if (insert)
        te::insertSpaceIntoEdit(*edit, destination);
    else
        te::deleteRegionOfTracks(*edit, destination, false, te::CloseGap::no, nullptr);

    const auto shift = at - copy.range.getStart();
    for (const auto& state : copy.clips)
    {
        // A track that has changed kind since the copy can't take its clips.
        if (engine.isTrackMidi(state.track) != state.midi || engine.isExternalTrack(state.track) != state.external)
            continue;
        te::ClipTrack* track = state.channel == 0 ? engine.getAudioTrack(state.track)
                                                  : engine.getExternalPartTrack(state.track, state.channel);
        if (track == nullptr)
            continue;
        auto* clip = te::insertClipCopy(*track, state.clip.withNewItemID(*edit));
        if (clip == nullptr)
            continue;
        clip->setStart(state.position.getStart() + shift, false, true);
        if (clip->getPosition().getStart() < destination.getStart())
        {
            auto* inside = track->splitClip(*clip, destination.getStart());
            clip->removeFromParent();
            clip = inside;
        }
        if (clip != nullptr && clip->getPosition().getEnd() > destination.getEnd())
            if (auto* after = track->splitClip(*clip, destination.getEnd()))
                after->removeFromParent();
    }

    for (const auto& [param, source] : copy.automation)
        te::mergeCurve(param->getCurve(), destination, source, copy.range.getStart(), param->getCurrentBaseValue(),
                       te::TimeDuration(), false, false);
    for (const auto& [beat, entry] : copy.songEntries)
    {
        auto added = entry.createCopy();
        added.setProperty(songBeatID, destinationBeat + beat, nullptr);
        song.appendChild(added, &um);
    }
    edit->ensureArrangerTrack();
    edit->getArrangerTrack()->insertNewClip(te::TrackItem::Type::arranger, copy.name, destination, nullptr);
    um.beginNewTransaction();
    rebuild();
}

bool Project::saveAs(const juce::File& newFolder, juce::String& error)
{
    auto audioDir = newFolder.getChildFile("Audio");
    if (!audioDir.createDirectory())
    {
        error = "Couldn't create " + audioDir.getFullPathName();
        return false;
    }

    // Where each clip's audio is now. Read before the Edit file moves: relative paths
    // resolve against it.
    struct Source { juce::ValueTree state; juce::Identifier property; juce::File file; juce::var original; };
    std::vector<Source> sources;
    auto collect = [&](juce::ValueTree state, const juce::Identifier& property)
    {
        sources.push_back({ state, property, te::SourceFileReference(*edit, state, property).getFile(), state[property] });
    };
    for (int t = 0; t < kNumTracks; ++t)
        for (auto* clip : engine.getAudioTrack(t)->getClips())
            if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip))
            {
                collect(wave->state, te::IDs::source);
                for (auto take : wave->state.getChildWithName(AudioEngine::takeListID))
                    collect(take, AudioEngine::takePathID);
            }
    for (int t = 0; t < kNumTracks; ++t)
        for (auto entry : engine.getAudioTrack(t)->state.getChildWithName(historyID))
            if (folder.getChildFile(entry[AudioEngine::takePathID].toString()).existsAsFile())
                collect(entry, AudioEngine::takePathID);
    for (auto& ref : EffectPlugin::findFileReferences(*edit))   // samples and impulse responses
        if (ref.state[ref.property].toString().isNotEmpty())
            collect(ref.state, ref.property);

    error.clear();
    std::map<juce::File, juce::File> copied;
    std::vector<juce::File> newFiles;
    bool saved = false;
    const juce::ScopeGuard cleanup { [&]
    {
        if (!saved)
            for (const auto& file : newFiles)
                file.deleteFile();
    } };
    background("Copying audio into " + newFolder.getFileName(), [&]
    {
        for (auto& source : sources)
        {
            const auto src = source.file;
            if (copied.contains(src))
                continue;
            if (!src.existsAsFile())
            {
                error = "Missing audio file " + src.getFullPathName();
                return;
            }
            auto dest = src;
            if (!src.isAChildOf(newFolder))
            {
                const auto preferred = audioDir.getChildFile(src.getFileName());
                std::error_code failure;
                do
                {
                    dest = preferred.getNonexistentSibling();
                    // An existing destination must never be replaced, even if another save just created it.
                    std::filesystem::copy_file(src.getFullPathName().toStdString(), dest.getFullPathName().toStdString(),
                                               std::filesystem::copy_options::none, failure);
                } while (failure == std::errc::file_exists);
                if (failure)
                {
                    error = "Couldn't copy " + src.getFileName() + " to " + dest.getFullPathName();
                    return;
                }
                newFiles.push_back(dest);
            }
            copied.emplace(src, dest);
        }
    });
    if (error.isNotEmpty())
        return false;

    auto oldRetriever = edit->editFileRetriever;
    const auto oldFolder = folder;
    const bool wasUntitled = untitled, wasDirty = dirty;
    folder = newFolder;
    untitled = false;
    edit->editFileRetriever = [file = editFile()] { return file; };
    for (auto& source : sources)
        source.state.setProperty(source.property, copied.at(source.file).getRelativePathFrom(newFolder), nullptr);
    saved = save(error);
    if (saved)
        return true;

    folder = oldFolder;
    untitled = wasUntitled;
    edit->editFileRetriever = oldRetriever;
    for (auto& source : sources)
        source.state.setProperty(source.property, source.original, nullptr);
    dirty = wasDirty;
    return false;
}

bool Project::rename(const juce::String& newName, juce::String& error)
{
    jassert(!untitled);
    const auto oldFolder = folder, newFolder = folder.getSiblingFile(newName.trim());
    if (newFolder.getFullPathName() == oldFolder.getFullPathName())
        return true;
    if (newName.trim().isEmpty() || newFolder.getParentDirectory() != oldFolder.getParentDirectory())
    {
        error = "A song can't be called \"" + newName + "\".";
        return false;
    }
    // Where the file system ignores case, a change of case finds the song's own folder.
    if (newFolder != oldFolder && newFolder.exists())
    {
        error = "There's already a song or folder called " + newFolder.getFileName() + " there.";
        return false;
    }

    engine.stop();
    // Files are kept relative to the song's folder, except any stored with a full path.
    struct FullPath { juce::ValueTree state; juce::Identifier property; juce::String relative; };
    std::vector<FullPath> fullPaths;
    const auto collect = [&](juce::ValueTree state, const juce::Identifier& property)
    {
        const auto path = state[property].toString();
        if (juce::File::isAbsolutePath(path) && juce::File(path).isAChildOf(oldFolder))
            fullPaths.push_back({ state, property, juce::File(path).getRelativePathFrom(oldFolder) });
    };
    for (int t = 0; t < kNumTracks; ++t)
        for (auto* clip : engine.getAudioTrack(t)->getClips())
            if (auto* wave = dynamic_cast<te::WaveAudioClip*>(clip))
            {
                collect(wave->state, te::IDs::source);
                for (auto take : wave->state.getChildWithName(AudioEngine::takeListID))
                    collect(take, AudioEngine::takePathID);
            }
    for (auto& ref : EffectPlugin::findFileReferences(*edit))
        collect(ref.state, ref.property);

    // Not File::moveFileTo, which deletes what's in the way.
    std::error_code failure;
    std::filesystem::rename(oldFolder.getFullPathName().toStdString(), newFolder.getFullPathName().toStdString(), failure);
    if (failure)
    {
        error = "Couldn't rename " + oldFolder.getFullPathName() + ": " + juce::String::fromUTF8(failure.message().c_str());
        return false;
    }

    folder = newFolder;
    edit->editFileRetriever = [file = editFile()] { return file; };
    for (auto& path : fullPaths)
        path.state.setProperty(path.property, path.relative, nullptr);
    edit->sendSourceFileUpdate();   // the clips remember where their files were
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

bool Project::load(const juce::File& folderOrFile, juce::String& error)
{
    auto projectFolder = folderOrFile.isDirectory() ? folderOrFile : folderOrFile.getParentDirectory();
    auto file = projectFolder.getChildFile(kProjectFileName);
    const bool fromOldName = !file.existsAsFile();
    if (fromOldName)
        file = LegacyNames::songFileIn(projectFolder);

    auto xml = juce::XmlDocument::parse(file);
    if (xml != nullptr && (xml->hasTagName("EIGHTTRACK") || xml->hasTagName("FOURTRACK")))
        return importLegacy(*xml, projectFolder, error);

    if (xml == nullptr || !xml->hasTagName(te::IDs::EDIT.toString()))
    {
        error = "No Hachi Studio project found in " + projectFolder.getFullPathName();
        return false;
    }

    if (fromOldName)
    {
        // Converted beside the old file, which stays as it was.
        LegacyNames::upgrade(*xml);
        const auto converted = projectFolder.getChildFile(kProjectFileName);
        if (!xml->writeTo(converted))
        {
            error = "This song needs converting, but " + converted.getFullPathName() + " couldn't be written.";
            return false;
        }
        file = converted;
    }

    return openEdit(file, projectFolder, false, error);
}

bool Project::openEdit(const juce::File& file, const juce::File& projectFolder, bool asUntitled, juce::String& error)
{
    if (auto xml = juce::XmlDocument::parse(file); xml == nullptr || !xml->hasTagName(te::IDs::EDIT.toString()))
    {
        error = "No Hachi Studio song found in " + file.getFullPathName();
        return false;
    }
    auto loaded = te::loadEditFromFile(engine.getTracktion(), file);
    if (loaded == nullptr)
    {
        error = "Couldn't open " + file.getFullPathName();
        return false;
    }
    const auto editFileForProject = projectFolder.getChildFile(kProjectFileName);
    loaded->editFileRetriever = [editFileForProject] { return editFileForProject; };

    folder = projectFolder;
    untitled = asUntitled;
    setEdit(std::move(loaded), false);

    juce::StringArray missing;
    for (auto& lane : arrangement.tracks)
        for (auto& c : lane)
            if (!c.file.existsAsFile())
                missing.addIfNotAlreadyThere(c.file.getFileName());
    if (!missing.isEmpty())
        error = "Some audio files are missing:\n" + missing.joinIntoString("\n");
    return true;
}

bool Project::importLegacy(const juce::XmlElement& xml, const juce::File& projectFolder, juce::String& error)
{
    folder = projectFolder;
    untitled = false;
    setEdit(te::createEmptyEdit(engine.getTracktion(), editFile()), true);

    const double engineRate = engine.getSampleRate();
    const double fileRate = xml.getDoubleAttribute("sampleRate", engineRate);
    const double ratio = engineRate / fileRate;
    auto scale = [ratio](const juce::String& v) { return (juce::int64) std::llround((double) v.getLargeIntValue() * ratio); };

    Arrangement loaded;
    std::map<juce::String, juce::int64> lengths;
    juce::StringArray missing;

    for (auto* tr : xml.getChildWithTagNameIterator("TRACK"))
    {
        const int t = tr->getIntAttribute("index", -1);
        if (t < 0 || t >= kNumTracks)
            continue;

        auto& p = engine.getTrack(t);
        p.name = tr->getStringAttribute("name", "Track " + juce::String(t + 1));
        p.volumeDb = (float) tr->getDoubleAttribute("volumeDb", 0.0);
        p.pan = (float) tr->getDoubleAttribute("pan", 0.0);
        const auto send = (float) tr->getDoubleAttribute("send", 0.0);
        if (send > 0.0f)
        {
            p.sendLevels[0] = send;
            engine.setTrackRoute(t, AudioEngine::Route::Bus1, true);
        }
        p.lowCut = (float) tr->getDoubleAttribute("lowCut", 20.0);
        p.highCut = (float) tr->getDoubleAttribute("highCut", 20000.0);
        p.midFreq = (float) tr->getDoubleAttribute("midFreq", 1000.0);
        p.midGainDb = (float) tr->getDoubleAttribute("midGainDb", 0.0);
        p.mute = tr->getBoolAttribute("mute");
        p.solo = tr->getBoolAttribute("solo");
        p.armed = false;
        p.monitor = tr->getIntAttribute("monitor", (int) MonitorMode::Off);
        p.inputType = (int) InputType::Mono;
        p.inputChannel = tr->getIntAttribute("inputChannel", 0);

        for (auto* cx : tr->getChildWithTagNameIterator("CLIP"))
        {
            const auto rel = cx->getStringAttribute("file");
            const auto file = projectFolder.getChildFile(rel);
            if (lengths.count(rel) == 0)
                lengths[rel] = fileLength(file);
            if (lengths[rel] <= 0)
            {
                missing.addIfNotAlreadyThere(rel);
                continue;
            }

            Clip c;
            c.file = file;
            c.sourceLength = lengths[rel];
            c.start = scale(cx->getStringAttribute("start"));
            c.sourceOffset = scale(cx->getStringAttribute("offset"));
            c.length = juce::jmin(scale(cx->getStringAttribute("length")), c.sourceLength - c.sourceOffset);
            c.fadeIn = scale(cx->getStringAttribute("fadeIn"));
            c.fadeOut = scale(cx->getStringAttribute("fadeOut"));
            c.gain = (float) cx->getDoubleAttribute("gain", 1.0);
            if (c.length > 0)
                loaded.insertClip(t, c);
        }
    }

    if (auto* m = xml.getChildByName("MASTER"))
    {
        auto& master = engine.getMaster();
        master.volumeDb = (float) m->getDoubleAttribute("volumeDb", 0.0);
        auto& reverb = engine.getBusReverb();
        reverb.room = (float) m->getDoubleAttribute("reverbRoom", 0.5);
        reverb.damping = (float) m->getDoubleAttribute("reverbDamping", 0.5);
        reverb.wet = (float) m->getDoubleAttribute("reverbWet", 0.33);
    }

    engine.bpm = xml.getDoubleAttribute("bpm", 120.0);
    engine.beatsPerBar = xml.getIntAttribute("beatsPerBar", 4);
    engine.metronomeOn = xml.getBoolAttribute("metronome");
    engine.countInOn = xml.getBoolAttribute("countIn", true);
    engine.punchOn = xml.getBoolAttribute("punchOn");
    engine.punchIn = scale(xml.getStringAttribute("punchIn", "0"));
    engine.punchOut = scale(xml.getStringAttribute("punchOut", "0"));
    engine.syncNow();

    // Place the clips, then make the import the starting point rather than an undo step.
    if (!editFile().existsAsFile())
        te::EditFileOperations(*edit).writeToFile(editFile(), false);   // relative clip paths need it
    settingUp = true;
    writeToEdit(loaded);
    edit->getUndoManager().clearUndoHistory();
    rebuild();
    settingUp = false;
    engine.setPosition(0);

    dirty = true;   // saving converts the project to the new format
    if (onChanged)
        onChanged();

    if (!missing.isEmpty())
        error = "Some audio files are missing and were skipped:\n" + missing.joinIntoString("\n");
    return true;
}

bool Project::exportMix(const juce::File& file, juce::String& error)
{
    return exportMix(file, ExportSettings{}, error);
}

juce::String Project::whyCannotExport(const ExportSettings& settings) const
{
    if (engine.getState() == AudioEngine::State::Recording)
        return "Stop recording before exporting audio.";
    if (arrangement.getEnd() <= 0)
        return "There's nothing to export yet.";

    const bool mp3 = settings.format == ExportSettings::Format::mp3;
    if (mp3 && !Mp3Encoder::isAvailable())
        return "MP3 export requires a build with LAME.";

    const auto supported = mp3 ? std::span<const int>(ExportSettings::mp3Bitrates)
                               : std::span<const int>(ExportSettings::wavBitDepths);
    if (std::ranges::find(supported, mp3 ? settings.mp3BitrateKbps : settings.wavBitDepth) == supported.end())
        return "Choose a supported bit depth or bitrate.";
    return {};
}

bool Project::exportMix(const juce::File& file, const ExportSettings& settings, juce::String& error, ExportMonitor* monitor)
{
    error = whyCannotExport(settings);
    if (error.isNotEmpty())
        return false;

    if (!file.hasFileExtension(settings.extension()) || file.isDirectory() || !file.hasWriteAccess())
    {
        error = "Choose a writable ." + juce::String(settings.extension()) + " file.";
        return false;
    }

    engine.stop();
    engine.syncNow();
    return renderExport(file, settings, std::nullopt, error, monitor);
}

bool Project::exportStems(const juce::File& folder, const ExportSettings& settings, juce::String& error,
                          juce::StringArray* skipped, juce::Array<juce::File>* written, ExportMonitor* monitor)
{
    error = whyCannotExport(settings);
    if (error.isNotEmpty())
        return false;

    // The tracks to render, and the ones that can't be.
    std::vector<int> stems;
    for (int t = 0; t < kNumTracks; ++t)
    {
        const auto& params = engine.getTrack(t);
        if (arrangement.tracks[(size_t) t].empty() || params.mute.load())
            continue;
        BounceSettings single;
        single.sources = { t };
        single.destination = t;
        if (const auto why = whyCannotBounce(single); why.isNotEmpty())
        {
            if (skipped != nullptr)
                skipped->add(params.name);
            continue;
        }
        stems.push_back(t);
    }
    if (stems.empty())
    {
        error = "There are no unmuted tracks with anything on them to export.";
        return false;
    }

    if (!folder.createDirectory() || !folder.hasWriteAccess())
    {
        error = "Couldn't write to " + folder.getFullPathName();
        return false;
    }

    engine.stop();
    engine.syncNow();
    for (const int t : stems)
    {
        const auto name = juce::String(t + 1).paddedLeft('0', 2) + " " + engine.getTrack(t).name;
        const auto file = folder.getChildFile(juce::File::createLegalFileName(name) + "." + settings.extension());
        if (!renderExport(file, settings, t, error, monitor))
            return false;
        if (written != nullptr)
            written->add(file);
    }
    return true;
}

namespace
{
    te::TimeDuration renderTail(te::Edit& edit, const AudioEngine& engine, const Arrangement& arrangement,
                                bool includeMaster, double minimum, const std::set<int>* sources = nullptr)
    {
        const auto inspect = [](te::PluginList& plugins)
        {
            double seconds = 0.0;
            for (auto* plugin : plugins)
                if (plugin->isEnabled())
                {
                    const double tail = plugin->getTailLength();
                    seconds += std::isfinite(tail) ? juce::jlimit(0.0, 90.0, tail) : 30.0;
                }
            return seconds;
        };

        std::array<double, AudioEngine::kStereoBusCount> busTails {};
        for (auto* track : te::getAllTracks(edit))
            for (auto* plugin : track->pluginList)
                if (auto* input = dynamic_cast<te::AuxReturnPlugin*>(plugin))
                    if (const int bus = input->busNumber.get(); juce::isPositiveAndBelow(bus, (int) busTails.size()))
                        busTails[(size_t) bus] = inspect(track->pluginList);

        double longestTrack = 0.0;
        for (int index = 0; index < kNumTracks; ++index)
        {
            auto* track = engine.getAudioTrack(index);
            if (track == nullptr || arrangement.tracks[(size_t) index].empty()
                || (sources != nullptr && !sources->contains(index)))
                continue;

            double clipTail = 0.0;
            for (auto* clip : track->getClips())
                if (auto* plugins = clip->getPluginList())
                    clipTail = juce::jmax(clipTail, inspect(*plugins));

            double routedTail = 0.0;
            const bool drumOutputs = dynamic_cast<DrumSampler*>(engine.getInstrument(index)) != nullptr;
            if (engine.hasTrackRoute(index, AudioEngine::Route::Bus1) || drumOutputs)
                routedTail = busTails[0] + (engine.bus1FeedsBus2() ? busTails[1] : 0.0);
            if (engine.hasTrackRoute(index, AudioEngine::Route::Bus2) || drumOutputs)
                routedTail = juce::jmax(routedTail, busTails[1]);
            longestTrack = juce::jmax(longestTrack, clipTail + inspect(track->pluginList) + routedTail);
        }
        const double master = includeMaster ? inspect(edit.getMasterPluginList()) : 0.0;
        return te::TimeDuration::fromSeconds(juce::jlimit(minimum, 90.0, longestTrack + master));
    }
}

bool Project::renderExport(const juce::File& file, const ExportSettings& settings, std::optional<int> stem,
                           juce::String& error, ExportMonitor* monitor)
{
    const auto cancelled = [monitor] { return monitor != nullptr && monitor->preview.isCancelled(); };
    if (cancelled())
        return false;
    ExportRenderPreview validation;
    auto& preview = monitor != nullptr ? monitor->preview : validation;
    preview.beginFile();

    const bool mp3 = settings.format == ExportSettings::Format::mp3;
    const auto end = arrangement.getEnd();

    const juce::TemporaryFile output(file, juce::TemporaryFile::useHiddenFile);
    const juce::TemporaryFile intermediate(file.withFileExtension("wav"), juce::TemporaryFile::useHiddenFile);
    juce::WavAudioFormat wavFormat;
    te::Renderer::Parameters render(*edit);
    render.destFile = mp3 ? intermediate.getFile() : output.getFile();
    render.audioFormat = &wavFormat;
    render.bitDepth = mp3 ? 24 : settings.wavBitDepth;
    render.sampleRateForAudio = mp3 ? 44100.0 : engine.getSampleRate();
    render.blockSizeForAudio = edit->engine.getDeviceManager().getBlockSize();
    render.time = { te::TimePosition(), engine.toTime(end) + renderTail(*edit, engine, arrangement, !stem.has_value(), 3.0) };
    render.useMasterPlugins = !stem.has_value();
    render.canRenderInMono = !mp3 && !stem.has_value();   // stems all stereo, so they line up in any DAW

    const auto what = stem ? engine.getTrack(*stem).name : juce::String("the mix");
    {
        const juce::ScopedValueSetter<bool> notAnEdit(settingUp, stem.has_value());
        std::optional<AudioEngine::BounceScope> scope;
        if (stem)
            scope.emplace(engine, std::set<int> { *stem });
        const auto allTracks = te::getAllTracks(*edit);
        render.tracksToDo = te::toBitSet(allTracks);
        te::Track::Array tracks;
        for (auto* track : allTracks)
            tracks.add(track);
        const te::Renderer::ScopedClipSlotDisabler slotDisabler(*edit, tracks);
        const te::Edit::ScopedRenderStatus renderStatus(*edit, true);
        te::TransportControl::stopAllTransports(edit->engine, false, true);
        auto task = te::render_utils::createRenderTask(render, "Rendering " + what + "...", nullptr,
                                                       &preview);
        if (task == nullptr)
        {
            error = "Couldn't render " + what + " to " + file.getFullPathName();
            return false;
        }
        task->setCancellationCheck(cancelled);
        const auto work = [&]
        {
            while (!cancelled() && task->runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain)
            {}
            if (cancelled())
                return;
            if (task->errorMessage.isNotEmpty())
                error = task->errorMessage;
            else if (preview.hasInvalidAudio())
                error = "The render produced invalid audio samples.";
            else if (!render.destFile.existsAsFile())
                error = "Couldn't render " + what + " to " + file.getFullPathName();
            else if (mp3)
            {
                if (monitor != nullptr)
                    monitor->preview.startEncoding();
                if (!Mp3Encoder::encode(intermediate.getFile(), output.getFile(), settings.mp3BitrateKbps, cancelled)
                    && !cancelled())
                    error = "Couldn't encode " + what + " as MP3.";
            }
        };
        if (monitor != nullptr && monitor->run)
            monitor->run(file.getFileName(), monitor->preview, work);
        else
            background(task->getJobName(), work);
    }

    if (cancelled())
    {
        error.clear();
        return false;
    }
    if (error.isNotEmpty())
        return false;
    if (output.getFile().getSize() <= 0 || !output.overwriteTargetFileWithTemporary())
    {
        error = "Couldn't save " + file.getFullPathName();
        return false;
    }
    return true;
}

juce::String Project::whyCannotBounce(const BounceSettings& settings) const
{
    if (engine.getState() == AudioEngine::State::Recording)
        return "Stop recording before bouncing.";
    if (!juce::isPositiveAndBelow(settings.destination, kNumTracks))
        return "Choose a track to bounce to.";
    if (engine.isExternalTrack(settings.destination))
        return "Choose an audio or MIDI destination for the bounce.";
    bool anyClips = false;
    for (const int t : settings.sources)
    {
        if (!juce::isPositiveAndBelow(t, kNumTracks))
            return "Choose the tracks to bounce.";
        if (engine.isExternalTrack(t))
            return engine.getTrack(t).name + " plays through MIDI hardware. Record it onto an audio track to bounce it.";
        if (arrangement.tracks[(size_t) t].empty())
            continue;
        anyClips = true;
        const auto& params = engine.getTrack(t);
        if (!params.midi.load())
            continue;
        const auto routing = engine.getMidiRouting(t);
        if (routing.output.isNotEmpty() && routing.replaceInstrument)
            return params.name + " plays through MIDI hardware. Record it onto an audio track to bounce it.";
        if (engine.getInstrument(t) == nullptr)
            return params.name + " has no instrument, so there's nothing to bounce.";
    }
    return anyClips ? juce::String() : juce::String("Choose at least one track with something on it.");
}

bool Project::bounce(const BounceSettings& settings, juce::String& error)
{
    error = whyCannotBounce(settings);
    if (error.isNotEmpty() || edit == nullptr || !prepareFolder(error))
        return false;

    engine.stop();
    engine.syncNow();

    juce::int64 start = std::numeric_limits<juce::int64>::max(), end = 0;
    for (const int t : settings.sources)
        for (auto& c : arrangement.tracks[(size_t) t])
        {
            start = juce::jmin(start, c.start);
            end = juce::jmax(end, c.end());
        }

    // Preserve floating-point headroom and trim trailing silence after rendering the tail.
    constexpr double kTailSeconds = 10.0;
    const auto file = getAudioFolder().getNonexistentChildFile("Bounce", ".wav", false);
    juce::WavAudioFormat wavFormat;
    te::Renderer::Parameters render(*edit);
    render.destFile = file;
    render.audioFormat = &wavFormat;
    render.bitDepth = 32;
    render.sampleRateForAudio = engine.getSampleRate();
    render.blockSizeForAudio = edit->engine.getDeviceManager().getBlockSize();
    render.time = { engine.toTime(start), engine.toTime(end) + renderTail(*edit, engine, arrangement, false, kTailSeconds, &settings.sources) };
    render.useMasterPlugins = false;
    render.canRenderInMono = false;
    {
        const juce::ScopedValueSetter<bool> notAnEdit(settingUp, true);
        const AudioEngine::BounceScope scope(engine, settings.sources);
        const auto allTracks = te::getAllTracks(*edit);
        render.tracksToDo = te::toBitSet(allTracks);
        te::Track::Array tracks;
        for (auto* track : allTracks)
            tracks.add(track);
        const te::Renderer::ScopedClipSlotDisabler slotDisabler(*edit, tracks);
        if (te::Renderer::renderToFile("Bouncing...", render) == juce::File())
        {
            file.deleteFile();
            error = "Couldn't render the bounce.";
            return false;
        }
    }

    Clip bounced;
    bounced.file = file;
    bounced.start = start;
    bounced.sourceLength = fileLength(file);
    if (bounced.sourceLength <= 0)
    {
        file.deleteFile();
        error = "Couldn't render the bounce.";
        return false;
    }
    juce::int64 lastAudible = 0;
    background("Bouncing...", [&] { lastAudible = lastAudibleSample(file, engine.getTracktion().getAudioFileFormatManager()); });
    bounced.length = juce::jlimit(juce::jmin(end - start, bounced.sourceLength), bounced.sourceLength,
                                  lastAudible + Arrangement::kEdgeFade);
    if (bounced.length > end - start)
        bounced.fadeOut = Arrangement::kEdgeFade;

    Arrangement next = arrangement;
    next.tracks[(size_t) settings.destination].clear();
    if (settings.after == BounceSettings::After::clear)
        for (const int t : settings.sources)
            next.tracks[(size_t) t].clear();
    next.insertClip(settings.destination, bounced);

    auto& um = edit->getUndoManager();
    um.beginNewTransaction("Bounce");
    engine.flattenTrack(settings.destination);
    if (settings.after == BounceSettings::After::mute)
        for (const int t : settings.sources)
            if (t != settings.destination && !arrangement.tracks[(size_t) t].empty())
                engine.setMuteUndoably(t, true);
    // Other tracks still soloed would hide the result.
    for (int t = 0; t < kNumTracks; ++t)
        if (engine.getTrack(t).solo.load())
            engine.setMuteUndoably(t, t == settings.destination ? false : engine.getAudioTrack(t)->isMuted(false));
    writeToEdit(next);
    um.beginNewTransaction();
    engine.syncNow();
    dirty = true;
    rebuild();
    if (onChanged)
        onChanged();
    return true;
}

//==============================================================================
bool Project::isInstrumentFrozen(int t) const
{
    if (!juce::isPositiveAndBelow(t, kNumTracks))
        return false;
    auto* track = engine.getAudioTrack(t);
    return track != nullptr && track->isFrozen(te::Track::individualFreeze);
}

bool Project::canFreezeInstrument(int t) const
{
    if (!juce::isPositiveAndBelow(t, kNumTracks) || engine.isExternalTrack(t) || isInstrumentFrozen(t))
        return false;
    auto& params = engine.getTrack(t);
    if (!params.midi.load() || params.armed.load() || params.monitor.load() == (int) MonitorMode::On)
        return false;
    auto* track = engine.getAudioTrack(t);
    auto* instrument = engine.getInstrument(t);
    // Live MIDI routing, side inputs and MIDI processors must keep running.
    if (track == nullptr || instrument == nullptr || !instrument->isEnabled()
        || track->pluginList.indexOf(instrument) != 0 || track->hasAnyTracksFeedingIn())
        return false;
    for (auto* clip : track->getClips())
        if (auto* midi = dynamic_cast<te::MidiClip*>(clip); midi != nullptr && midi->getSequence().getNumNotes() > 0)
            return true;
    return false;
}

juce::Result Project::freezeInstrument(int t, bool freeze)
{
    if (!juce::isPositiveAndBelow(t, kNumTracks) || changingFreeze)
        return juce::Result::fail("No instrument track available.");
    if (freeze && (engine.getState() != AudioEngine::State::Stopped || !canFreezeInstrument(t)))
        return juce::Result::fail("Stop playback and choose an unarmed MIDI track with clips and a direct instrument.");

    const juce::ScopedValueSetter<bool> guard(changingFreeze, true);
    auto* track = engine.getAudioTrack(t);
    thawPending[(size_t) t] = false;
    if (!freeze)
    {
        if (!isInstrumentFrozen(t))
            return juce::Result::ok();
        track->unfreeze(te::Track::individualFreeze);
        track->removeFreezePoint();
        return juce::Result::ok();
    }

    // Leave the strip EQ, audio inserts, fader and sends live.
    track->insertFreezePointAfterPlugin(engine.getInstrument(t));
    auto result = track->setFrozen(true, te::Track::individualFreeze);
    if (result.failed())
        track->removeFreezePoint();
    return result;
}

void Project::valueTreePropertyChanged(juce::ValueTree& tree, const juce::Identifier& property)
{
    if (tree.hasType(songwritingID) && property == lyricDraftID)
    {
        if (!settingUp)
            markDirty();
        return;
    }
    if (tree == editState && (property == te::IDs::modifiedBy || property == te::IDs::lastSignificantChange))
        return;
    editTreeChanged(tree);
}

void Project::valueTreeChildAdded(juce::ValueTree&, juce::ValueTree& child) { editTreeChanged(child); }

void Project::valueTreeChildRemoved(juce::ValueTree& parent, juce::ValueTree& child, int)
{
    if (!child.hasType(te::IDs::INPUTDEVICES) && !child.hasType(te::IDs::TRANSPORT))
        editTreeChanged(parent);
}

void Project::valueTreeChildOrderChanged(juce::ValueTree& parent, int, int to)
{
    // Tracktion reorders these top-level settings while rebuilding device state.
    const auto child = parent.getChild(to);
    if (parent == editState && (child.hasType(te::IDs::SCENES) || child.hasType("AUXBUSNAMES")))
        return;
    editTreeChanged(parent);
}

void Project::editTreeChanged(const juce::ValueTree& tree)
{
    if (settingUp)
        return;

    // The playhead and input routing live in the Edit too, but aren't changes to the song.
    for (auto t = tree; t.isValid(); t = t.getParent())
        if (t.hasType(te::IDs::TRANSPORT) || t.hasType(te::IDs::INPUTDEVICES))
            return;

    // Thaw after the edit notification has unwound. Changing the plugin
    // list from inside a ValueTree listener can invalidate another listener.
    if (!changingFreeze)
    {
        for (auto node = tree; node.isValid(); node = node.getParent())
        {
            if (node.hasType(te::IDs::TEMPOSEQUENCE))
            {
                for (int t = 0; t < kNumTracks; ++t)
                    if (isInstrumentFrozen(t))
                        thawPending[(size_t) t] = true;
                break;
            }
            if (!node.hasType(te::IDs::TRACK))
                continue;
            for (int t = 0; t < kNumTracks; ++t)
            {
                auto* track = engine.getAudioTrack(t);
                if (track == nullptr || track->state != node || !track->isFrozen(te::Track::individualFreeze))
                    continue;
                auto* instrument = engine.getInstrument(t);
                if (tree == node || instrument == nullptr || tree == instrument->state || tree.isAChildOf(instrument->state))
                    thawPending[(size_t) t] = true;
                for (auto clip : track->getClips())
                    if (tree == clip->state || tree.isAChildOf(clip->state))
                        thawPending[(size_t) t] = true;
                break;
            }
            break;
        }
    }
    dirty = true;
    triggerAsyncUpdate();   // e.g. a recording finished, or the mixer changed
}

void Project::handleAsyncUpdate()
{
    for (int t = 0; t < kNumTracks; ++t)
        if (thawPending[(size_t) t])
            freezeInstrument(t, false);
    rebuild();
    if (onChanged)
        onChanged();
}

void Project::changeListenerCallback(juce::ChangeBroadcaster*)
{
    rebuild();   // the device (and maybe its sample rate) changed
}
