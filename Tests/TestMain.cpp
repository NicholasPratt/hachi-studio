#include "../Source/Audio/NoteDetect.h"
#include <FactoryKeySamples.h>
#include "../Source/Audio/Pedalboard.h"
#include "../Source/Audio/MonitorBuffer.h"
#include "../Source/UI/PianoRoll.h"
#include "../Source/Audio/Presets.h"
#include "../Source/Audio/AutomationLanes.h"
#include "../Source/Audio/TunerCapture.h"
#include "../Source/Audio/Mp3Encoder.h"
#include "../Source/Audio/ExportAnalysis.h"
#include "../Source/UI/LyricRows.h"
#include "../Source/UI/LyricEditorWindow.h"
#include "../Source/UI/Ruler.h"
#include "../Source/UI/DrumSequencer.h"
#include "../Source/Model/DrumPresets.h"
#include "../Source/UI/DrumClipEditor.h"
#include "../Source/Project/LegacyNames.h"
#include "../Source/UI/SamplerEditors.h"
#include "../Source/UI/TrackLanes.h"
#include "../Source/UI/ShortcutHelp.h"
#include "../Source/UI/StripEq.h"
#include "../Source/UI/EffectEditor.h"
#include <juce_core/juce_core.h>
#include "../Source/Audio/RecordingThumbnail.h"
#include "../Source/Model/Arrangement.h"
#include "../Source/Audio/AudioEngine.h"
#include "../Source/Audio/Effects.h"
#include "../Source/Audio/Dynamics.h"
#include "../Source/Audio/Drive.h"
#include "../Source/Audio/ChorusEffect.h"
#include "../Source/Audio/DoublerEffect.h"
#include "../Source/Audio/EqDeEsser.h"
#include "../Source/Audio/ReverbEffect.h"
#include "../Source/Audio/Arpeggiator.h"
#include "../Source/Audio/MidiControl.h"
#include "../Source/Audio/PluginModulation.h"
#include "../Source/Audio/AnalogSynth.h"
#include "../Source/Audio/NoiseGenerator.h"
#include "../Source/Audio/DrumSampler.h"
#include "../Source/Audio/KeySampler.h"
#include "../Source/Audio/PitchCorrect.h"
#include "../Source/Audio/NoiseReduction.h"
#include "../Source/Audio/SpringReverb.h"
#include "../Source/Audio/ChordDetect.h"
#include "../Source/Audio/ChordPreview.h"
#include "../Source/Project/Project.h"
#include "../Source/Project/SongLibrary.h"
#include "../Source/UI/ZoomScrollBar.h"

namespace
{
    /** Stand-in for an audio file: the Arrangement only needs its identity and length. */
    struct Source
    {
        juce::File file;
        juce::int64 length = 0;
    };

    Source makeSource(int length, float /*value*/ = 0.0f)
    {
        static int counter = 0;
        return { juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("src" + juce::String(++counter) + ".wav"), length };
    }

    Source makeRamp(int length) { return makeSource(length); }

    Clip clip(const Source& src, juce::int64 start, juce::int64 length, juce::int64 offset = 0)
    {
        Clip c;
        c.file = src.file;
        c.sourceLength = src.length;
        c.start = start;
        c.length = length;
        c.sourceOffset = offset;
        return c;
    }

    /** Writes a stereo WAV of a constant value, for tests that need a real file. */
    juce::File writeWav(const juce::File& file, double sampleRate, int length, float value)
    {
        file.deleteFile();
        juce::AudioBuffer<float> audio(2, length);
        for (int ch = 0; ch < 2; ++ch)
            juce::FloatVectorOperations::fill(audio.getWritePointer(ch), value, length);

        std::unique_ptr<juce::OutputStream> stream = file.createOutputStream();
        juce::WavAudioFormat wav;
        auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions()
                                                      .withSampleRate(sampleRate)
                                                      .withNumChannels(2)
                                                      .withBitsPerSample(24));
        writer->writeFromAudioSampleBuffer(audio, 0, length);
        return file;
    }
}

class ArrangementTests : public juce::UnitTest
{
public:
    ArrangementTests() : juce::UnitTest("Arrangement", "hachi") {}

    void runTest() override
    {
        beginTest("Recording over the middle of a clip splits it around the new take");
        {
            Arrangement a;
            auto ramp = makeRamp(10000);
            const auto original = a.insertClip(0, clip(ramp, 0, 10000));
            a.insertClip(0, clip(makeSource(2000, 0.5f), 4000, 2000));

            auto& lane = a.tracks[0];
            expectEquals((int) lane.size(), 3);
            expectEquals(lane[0].id, original);
            expectEquals(lane[0].end(), (juce::int64) 4000);
            expectEquals(lane[1].start, (juce::int64) 4000);
            expectEquals(lane[2].start, (juce::int64) 6000);
            expectEquals(lane[2].sourceOffset, (juce::int64) 6000, "right part keeps its place in the source");
            expectEquals(lane[2].end(), (juce::int64) 10000);
        }

        beginTest("Recording over the whole of a shorter clip removes it");
        {
            Arrangement a;
            a.insertClip(0, clip(makeSource(1000, 0.1f), 500, 1000));
            a.insertClip(0, clip(makeSource(5000, 0.2f), 0, 5000));
            expectEquals((int) a.tracks[0].size(), 1);
        }

        beginTest("Recording over the start of a longer clip keeps its tail (the old 4track lost it)");
        {
            Arrangement a;
            a.insertClip(0, clip(makeRamp(60000), 0, 60000));
            a.insertClip(0, clip(makeSource(20000, 0.5f), 0, 20000));
            expectEquals((int) a.tracks[0].size(), 2);
            expectEquals(a.tracks[0][1].start, (juce::int64) 20000);
            expectEquals(a.tracks[0][1].end(), (juce::int64) 60000);
        }

        beginTest("Split keeps the audio continuous");
        {
            Arrangement a;
            const auto id = a.insertClip(1, clip(makeRamp(8000), 1000, 8000));
            expect(a.splitClip(id, 3000));
            auto& lane = a.tracks[1];
            expectEquals((int) lane.size(), 2);
            expectEquals(lane[0].end(), (juce::int64) 3000);
            expectEquals(lane[1].start, (juce::int64) 3000);
            expectEquals(lane[1].sourceOffset, (juce::int64) 2000);
            expectEquals(lane[0].fadeOut, (juce::int64) 0);
            expectEquals(lane[1].fadeIn, (juce::int64) 0);
        }

        beginTest("Trims are limited by the source and by neighbouring clips");
        {
            Arrangement a;
            const auto left = a.insertClip(0, clip(makeRamp(4000), 0, 2000));
            const auto right = a.insertClip(0, clip(makeRamp(4000), 3000, 2000, 1000));

            a.trimEnd(left, 10000);
            expectEquals(a.findClip(left)->end(), (juce::int64) 3000, "stops at the next clip");

            a.trimStart(right, -5000);
            expectEquals(a.findClip(right)->start, (juce::int64) 3000, "next to the left clip");

            a.removeClip(left);
            a.trimStart(right, -5000);
            expectEquals(a.findClip(right)->start, (juce::int64) 2000, "can't reveal audio before the source starts");
            expectEquals(a.findClip(right)->sourceOffset, (juce::int64) 0);
        }

        beginTest("Moving a clip onto another track trims what's underneath");
        {
            Arrangement a;
            const auto moving = a.insertClip(0, clip(makeSource(1000, 0.1f), 0, 1000));
            a.insertClip(1, clip(makeSource(5000, 0.2f), 0, 5000));
            expect(a.moveClip(moving, 1, 2000));
            expect(a.tracks[0].empty());
            expectEquals((int) a.tracks[1].size(), 3);
        }

        beginTest("Undo and redo restore exact snapshots");
        {
            Arrangement a;
            EditHistory h;
            const auto id = a.insertClip(0, clip(makeRamp(5000), 0, 5000));

            h.push(a);
            a.splitClip(id, 2500);
            expectEquals((int) a.tracks[0].size(), 2);

            expect(h.undo(a));
            expectEquals((int) a.tracks[0].size(), 1);
            expectEquals(a.tracks[0][0].length, (juce::int64) 5000);

            expect(h.redo(a));
            expectEquals((int) a.tracks[0].size(), 2);
        }

        beginTest("Copy and paste keep the clips' spacing across tracks");
        {
            Arrangement a;
            auto src = makeSource(100000);
            const auto first = a.insertClip(1, clip(src, 1000, 2000));
            const auto second = a.insertClip(3, clip(src, 4000, 1000, 500));
            a.insertClip(1, clip(src, 9000, 1000));   // not copied

            auto copied = a.copyClips({ first, second });
            expectEquals((int) copied.size(), 2);
            expectEquals(Arrangement::lengthOf(copied), (juce::int64) 4000, "from the first start to the last end");

            std::array<bool, kNumTracks> allAudio {};
            const auto ids = a.pasteClips(copied, 4, 20000, allAudio);
            expectEquals((int) ids.size(), 2);
            expectEquals((int) a.tracks[4].size(), 1);
            expectEquals((int) a.tracks[6].size(), 1);
            expectEquals(a.tracks[4][0].start, (juce::int64) 20000);
            expectEquals(a.tracks[6][0].start, (juce::int64) 23000, "same distance after the first clip");
            expectEquals(a.tracks[6][0].sourceOffset, (juce::int64) 500, "plays the same part of the file");
            expect(a.tracks[4][0].id != first && a.tracks[6][0].id != second, "new clips");
            expectEquals((int) a.tracks[1].size(), 2, "originals stay");

            beginTest("Pasting goes over what's there, and skips tracks it doesn't fit");
            Arrangement b = a;
            b.pasteClips(copied, 6, 23500, allAudio);   // the second clip would be on track 9
            expectEquals((int) b.tracks[6].size(), 2, "the old clip is trimmed, not deleted");
            expectEquals(b.tracks[6][0].end(), (juce::int64) 23500);
            expectEquals(b.tracks[6][1].start, (juce::int64) 23500);

            std::array<bool, kNumTracks> midiOn4 {};
            midiOn4[4] = true;
            Arrangement c = a;
            const auto some = c.pasteClips(copied, 4, 40000, midiOn4);
            expectEquals((int) some.size(), 1, "audio isn't pasted onto a MIDI track");
            expectEquals((int) c.tracks[4].size(), 1);
            expectEquals((int) c.tracks[6].size(), 2);
        }

        beginTest("Fades never exceed the clip");
        {
            Arrangement a;
            const auto id = a.insertClip(0, clip(makeSource(1000, 1.0f), 0, 1000));
            a.setFades(id, 800, 800);
            auto* c = a.findClip(id);
            expect(c->fadeIn + c->fadeOut <= c->length);
        }
    }
};

/**
    Project and AudioEngine against a real Tracktion Edit: every edit made through the
    Arrangement must land in the Edit, survive undo/redo and a save/reopen, and old
    Hachi Studio projects must import.
*/
class TracktionProjectTests : public juce::UnitTest
{
public:
    TracktionProjectTests() : juce::UnitTest("TracktionProject", "hachi") {}

    void runTest() override
    {
        auto dir = juce::File::createTempFile("hachi-te");
        dir.createDirectory();

        AudioEngine engine;
        const double sr = engine.getSampleRate();
        const int len = (int) sr;   // one second
        auto wav = writeWav(dir.getChildFile("source.wav"), sr, len, 0.5f);

        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;

            beginTest("Importing audio puts a clip in the Edit, undoably");
            expect(project.importAudio(wav, 2, (juce::int64) sr, error), error);
            expectEquals((int) project.getArrangement().tracks[2].size(), 1);
            auto c = project.getArrangement().tracks[2].front();
            expectEquals(c.start, (juce::int64) sr);
            expectEquals(c.length, (juce::int64) len);
            expectEquals(c.sourceLength, (juce::int64) len);
            expectEquals(engine.getAudioTrack(2)->getClips().size(), 1, "the clip is in the Tracktion track");

            expect(project.undo());
            expectEquals((int) project.getArrangement().tracks[2].size(), 0, "undo removes it");
            expect(project.redo());
            expectEquals((int) project.getArrangement().tracks[2].size(), 1, "redo brings it back");

            beginTest("Move, split, fade and gain are written to the Edit");
            const auto id = project.getArrangement().tracks[2].front().id;
            expect(project.perform([&](Arrangement& a) { return a.moveClip(id, 5, 0); }));
            expectEquals((int) project.getArrangement().tracks[5].size(), 1, "moved to track 6");
            expectEquals(engine.getAudioTrack(5)->getClips().size(), 1);
            expectEquals(engine.getAudioTrack(2)->getClips().size(), 0);

            const auto movedId = project.getArrangement().tracks[5].front().id;
            expect(project.perform([&](Arrangement& a) { return a.splitClip(movedId, len / 4); }));
            const auto lane = project.getArrangement().tracks[5];
            expectEquals((int) lane.size(), 2, "split in two");
            expectEquals(engine.getAudioTrack(5)->getClips().size(), 2);
            expectEquals(lane[0].length + lane[1].length, (juce::int64) len, "nothing lost");
            expectEquals(lane[1].sourceOffset, (juce::int64) (len / 4), "right half plays from the split point");

            const auto rightId = lane[1].id;
            expect(project.perform([&](Arrangement& a) { return a.setFades(rightId, 1000, 2000) && a.setGain(rightId, 0.5f); }));
            auto* right = project.getArrangement().findClip(rightId);
            expect(right != nullptr);
            if (right != nullptr)
            {
                expect(std::abs(right->fadeIn - 1000) <= 1, "fade-in stored");
                expect(std::abs(right->fadeOut - 2000) <= 1, "fade-out stored");
                expectWithinAbsoluteError(right->gain, 0.5f, 0.001f, "gain stored");
            }

            beginTest("Pasted audio clips are new clips in the Edit, with the same settings");
            {
                const auto copied = project.getArrangement().copyClips({ rightId });
                std::array<bool, kNumTracks> allAudio {};
                expect(project.perform([&](Arrangement& a) { return !a.pasteClips(copied, 0, 0, allAudio).empty(); }));
                expectEquals(engine.getAudioTrack(0)->getClips().size(), 1);
                const auto& pasted = project.getArrangement().tracks[0];
                expectEquals((int) pasted.size(), 1);
                if (pasted.size() == 1)
                {
                    expectEquals(pasted[0].sourceOffset, (juce::int64) (len / 4));
                    expectWithinAbsoluteError(pasted[0].gain, 0.5f, 0.001f);
                    expect(std::abs(pasted[0].fadeIn - 1000) <= 1);
                    expect(pasted[0].id != rightId);
                }
                expectEquals((int) project.getArrangement().tracks[5].size(), 2, "the original is still there");
                expect(project.undo());
                expectEquals(engine.getAudioTrack(0)->getClips().size(), 0, "undo removes the paste");
            }

            beginTest("Command-drag copies the selected clips to the grid and undoes in one step");
            {
                TimelineView view;
                view.samplesPerPixel = engine.getSamplesPerBeat() / 80.0;
                TrackLanes lanes(engine, project, view);
                lanes.setSize(1200, lanes.getContentHeight());
                const auto originals = project.getArrangement().tracks[5];
                const auto& anchor = originals.back();
                const auto grid = Grid::make(engine, view);
                const auto snappedStart = grid.snap(anchor.start + 3 * len);
                const auto mouseDownSample = anchor.start + anchor.length / 2;
                juce::Point<float> down { view.xFor(mouseDownSample), (float) lanes.trackTop(5) + 35.0f };
                const juce::Point<float> drop { down.x + view.xFor(snappedStart - anchor.start) + 5.0f,
                                                (float) lanes.trackTop(6) + 35.0f };
                constexpr auto cmd = juce::ModifierKeys::commandModifier;
                constexpr auto left = juce::ModifierKeys::leftButtonModifier;
                const auto now = juce::Time::getCurrentTime();
                const auto event = [&](juce::Point<float> p, int modifiers, bool dragged)
                {
                    return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p,
                                            juce::ModifierKeys(modifiers), 0, 0, 0, 0, 0,
                                            &lanes, &lanes, now, down, now, 1, dragged);
                };

                lanes.setSelection({ originals.front().id, anchor.id });
                lanes.mouseDown(event(down, left | cmd, false));
                lanes.mouseDrag(event(drop, left | cmd, true));
                expect(project.getArrangement().tracks[6].empty(), "the preview doesn't write to the project");
                lanes.mouseUp(event(drop, 0, true)); // Releasing Command before dropping still copies.
                const auto& copies = project.getArrangement().tracks[6];
                expectEquals((int) copies.size(), (int) originals.size());
                expectEquals((int) lanes.getSelection().size(), (int) originals.size());
                for (size_t i = 0; i < copies.size() && i < originals.size(); ++i)
                {
                    expect(lanes.getSelection().count(copies[i].id) != 0 && copies[i].id != originals[i].id);
                    expectEquals(copies[i].start, originals[i].start + snappedStart - anchor.start);
                    expectEquals(copies[i].sourceOffset, originals[i].sourceOffset);
                    expectWithinAbsoluteError(copies[i].gain, originals[i].gain, 0.001f);
                    expect(project.getArrangement().findClip(originals[i].id) != nullptr);
                }
                expect(project.undo());
                expect(project.getArrangement().tracks[6].empty());

                view.snapOn = false;
                lanes.setSelection({ anchor.id });
                const auto overlap = down.translated(10.0f, 0.0f);
                lanes.mouseDown(event(down, left | cmd, false));
                lanes.mouseDrag(event(overlap, left | cmd, true));
                lanes.mouseUp(event(overlap, cmd, true));
                expectEquals((int) project.getArrangement().tracks[5].size(), (int) originals.size());
                if (const auto* source = project.getArrangement().findClip(anchor.id))
                    expectEquals(source->length, anchor.length, "a copy cannot trim its source");
                else
                    expect(false, "the source still exists");

                beginTest("Pressing Command during an ordinary drag bypasses the grid without copying");
                view.snapOn = true;
                lanes.mouseDown(event(down, left, false));
                lanes.mouseDrag(event(drop, left, true));
                lanes.mouseDrag(event(drop, left | cmd, true));
                lanes.mouseUp(event(drop, cmd, true));
                const auto expectedStart = anchor.start + view.sampleAt(drop.x) - view.sampleAt(down.x);
                expect(expectedStart != grid.snap(expectedStart));
                int track = -1;
                if (const auto* moved = project.getArrangement().findClip(anchor.id, &track))
                {
                    expectEquals(track, 6);
                    expectEquals(moved->start, expectedStart);
                }
                else
                    expect(false, "moving keeps the clip ID");
                expect(project.undo());

                beginTest("Command-drag copies MIDI notes as independent events");
                constexpr int midiTrack = 7;
                engine.setTrackMidi(midiTrack, true);
                engine.syncNow();
                if (auto* midi = project.createMidiClip(midiTrack, 0, len))
                {
                    midi->getSequence().addNote(60, te::BeatPosition(), te::BeatDuration::fromBeats(0.25), 82, 0, nullptr);
                    const auto sourceId = (juce::int64) midi->itemID.getRawID();
                    down = { view.xFor(len / 2), (float) lanes.trackTop(midiTrack) + 35.0f };
                    const auto midiDrop = down.translated(view.xFor(3 * len), 0.0f);
                    const auto audioDrop = midiDrop.withY((float) lanes.trackTop(6) + 35.0f);
                    lanes.mouseDown(event(down, left | cmd, false));
                    lanes.mouseDrag(event(audioDrop, left | cmd, true));
                    lanes.mouseUp(event(audioDrop, cmd, true));
                    expect(project.getArrangement().tracks[6].empty(), "a MIDI copy can't land on audio");

                    lanes.mouseDown(event(down, left | cmd, false));
                    lanes.mouseDrag(event(midiDrop, left | cmd, true));
                    lanes.mouseUp(event(midiDrop, cmd, true));
                    const auto& midiClips = project.getArrangement().tracks[(size_t) midiTrack];
                    expectEquals((int) midiClips.size(), 2);
                    auto* original = project.getMidiClip(sourceId);
                    auto* copy = midiClips.size() == 2 ? project.getMidiClip(midiClips.back().id) : nullptr;
                    expect(original != nullptr && copy != nullptr && original != copy);
                    if (original != nullptr && copy != nullptr && original != copy)
                    {
                        const auto& originalNotes = original->getSequence().getNotes();
                        const auto& copiedNotes = copy->getSequence().getNotes();
                        expectEquals(copiedNotes.size(), 1);
                        if (!copiedNotes.isEmpty() && !originalNotes.isEmpty())
                        {
                            expect(copiedNotes[0] != originalNotes[0]);
                            expectEquals(copiedNotes[0]->getNoteNumber(), 60);
                            expectEquals(copiedNotes[0]->getVelocity(), 82);
                        }
                    }
                    if (midiClips.size() == 2)
                        expect(project.undo());
                    expect(project.undo());
                }
                else
                    expect(false, "the source MIDI clip exists");
                engine.setTrackMidi(midiTrack, false);
                engine.syncNow();
            }

            beginTest("Mixer settings reach Tracktion's plugins and come back after undo");
            engine.getTrack(5).volumeDb = -6.0f;
            engine.getTrack(5).lowCut = 120.0f;
            engine.syncNow();
            auto* volume = engine.getAudioTrack(5)->getVolumePlugin();
            expectWithinAbsoluteError(volume->getVolumeDb(), -6.0f, 0.05f);
            volume->setVolumeDb(-12.0f);   // as undo or an automation change would
            engine.syncNow();
            expectWithinAbsoluteError(engine.getTrack(5).volumeDb.load(), -12.0f, 0.05f, "the UI follows the Edit");

            beginTest("Save As, then reopen, gives back the same clips and mixer");
            auto saved = dir.getChildFile("Song");
            expect(project.saveAs(saved, error), error);
            expect(saved.getChildFile(Project::kProjectFileName).existsAsFile());
            expect(saved.getChildFile("Audio").getChildFile("source.wav").existsAsFile(), "audio copied into the project");
            expect(!project.isDirty());

            const auto before = project.getArrangement();
            project.newProject();
            expect(project.getArrangement().isEmpty(), "new project is empty");

            error = {};
            expect(project.load(saved, error), error);
            expect(error.isEmpty(), error);
            expectEquals((int) project.getArrangement().tracks[5].size(), 2);
            for (size_t i = 0; i < before.tracks[5].size() && i < project.getArrangement().tracks[5].size(); ++i)
            {
                auto& x = before.tracks[5][i];
                auto& y = project.getArrangement().tracks[5][i];
                expect(std::abs(x.start - y.start) <= 1 && std::abs(x.length - y.length) <= 1
                       && std::abs(x.sourceOffset - y.sourceOffset) <= 1, "clip " + juce::String((int) i) + " unchanged");
                expect(y.file.isAChildOf(saved), "clip points into the saved project");
            }
            expectWithinAbsoluteError(engine.getTrack(5).volumeDb.load(), -12.0f, 0.05f, "volume reopened");
            expectWithinAbsoluteError(engine.getTrack(5).lowCut.load(), 120.0f, 0.5f, "low cut reopened");

            beginTest("Autosave keeps unsaved changes beside the song until it's saved, for recovery after a crash");
            const auto copy = saved.getChildFile(Project::kAutosaveFileName);
            expect(project.autosave(error) && !copy.existsAsFile(), "nothing unsaved, nothing written");
            project.setArtist("Autosaved Artist");
            expect(project.isDirty());
            expect(project.autosave(error), error);
            expect(copy.existsAsFile() && project.getAutosaveFile() == copy);
            expect(project.save(error), error);
            expect(!copy.existsAsFile(), "saving removes it");

            project.setArtist("Crashed Artist");
            expect(project.autosave(error), error);
            const auto kept = dir.getChildFile("kept.autosave");   // as a crash would leave it
            expect(copy.copyFileTo(kept));
            project.newProject();
            expect(!copy.existsAsFile(), "closing the song without saving throws the copy away");
            expect(kept.moveFileTo(copy));
            expect(project.recover(copy, error), error);
            expectEquals(project.getArtist(), juce::String("Crashed Artist"), "the unsaved change is back");
            expect(project.isDirty() && !project.isUntitled() && project.getFolder() == saved, "still unsaved, in its folder");
            expectEquals((int) project.getArrangement().tracks[5].size(), 2, "with its clips");
            expect(project.getAutosaveFile() == copy, "and the copy stays until it's saved");
            expect(project.save(error), error);
            expect(!copy.existsAsFile());
            error = {};

            beginTest("Projects saved before Tracktion import with their clips and mixer");
            auto legacy = dir.getChildFile("Old");
            legacy.getChildFile("Audio").createDirectory();
            wav.copyFileTo(legacy.getChildFile("Audio/take.wav"));
            juce::XmlElement xml("EIGHTTRACK");
            xml.setAttribute("sampleRate", sr);
            xml.setAttribute("bpm", 97.0);
            auto* tr = xml.createNewChildElement("TRACK");
            tr->setAttribute("index", 3);
            tr->setAttribute("name", "Bass");
            tr->setAttribute("volumeDb", -3.0);
            auto* cx = tr->createNewChildElement("CLIP");
            cx->setAttribute("file", "Audio/take.wav");
            cx->setAttribute("start", juce::String((juce::int64) (2 * sr)));
            cx->setAttribute("offset", "0");
            cx->setAttribute("length", juce::String(len / 2));
            xml.writeTo(legacy.getChildFile(Project::kProjectFileName));

            error = {};
            expect(project.load(legacy, error), error);
            expectEquals((int) project.getArrangement().tracks[3].size(), 1);
            if (!project.getArrangement().tracks[3].empty())
            {
                auto& lc = project.getArrangement().tracks[3].front();
                expect(std::abs(lc.start - (juce::int64) (2 * sr)) <= 1);
                expect(std::abs(lc.length - len / 2) <= 1);
            }
            expectEquals(engine.getTrack(3).name, juce::String("Bass"));
            expectWithinAbsoluteError(engine.getAudioTrack(3)->getVolumePlugin()->getVolumeDb(), -3.0f, 0.05f);
            expectWithinAbsoluteError(engine.bpm.load(), 97.0, 1e-6);
            expect(project.isDirty(), "imported projects need saving in the new format");
            expect(!project.canUndo(), "the import isn't an undo step");

            beginTest("Export renders a WAV with the mix and a tail");
            auto out = dir.getChildFile("mix.wav");
            error = {};
            expect(project.exportMix(out, error), error);
            if (auto reader = std::unique_ptr<juce::AudioFormatReader>(juce::WavAudioFormat().createReaderFor(out.createInputStream().release(), true)))
            {
                expectEquals((int) reader->bitsPerSample, 24);
                expectWithinAbsoluteError((double) reader->lengthInSamples / reader->sampleRate,
                                          2.0 + len / (2.0 * sr) + 3.0, 0.03);
                juce::AudioBuffer<float> buf(2, (int) reader->lengthInSamples);
                reader->read(&buf, 0, buf.getNumSamples(), 0, true, true);
                expect(buf.getMagnitude(0, (int) (2.2 * sr), (int) (0.1 * sr)) > 0.05f, "the clip is audible");
                expect(buf.getMagnitude(0, 0, (int) (0.5 * sr)) < 0.001f, "silence before it");
            }
            else
            {
                expect(false, "export produced a readable WAV");
            }

            beginTest("Export review measures the saved WAV and keeps isolated stereo peaks");
            {
                const auto mix = ExportAnalysis::read(out);
                expect(mix.has_value(), "the exported WAV can be reviewed");
                if (mix)
                {
                    expectWithinAbsoluteError((double) mix->length / mix->sampleRate,
                                              2.0 + len / (2.0 * sr) + 3.0, 0.03);
                    expect(std::abs(mix->channels.front().peak) > 0.05f);
                    const auto leading = mix->channels.front().waveform.front();
                    expect(std::abs(leading.getStart()) < 0.001f && std::abs(leading.getEnd()) < 0.001f,
                           "leading silence is represented in the waveform");
                }

                const auto fixture = dir.getChildFile("export-peaks.wav");
                juce::AudioBuffer<float> signal(2, 32801);
                signal.clear();
                signal.setSample(0, 16383, -1.25f); // Just before a block boundary.
                signal.setSample(0, 16384, 0.95f);  // The same waveform column in the next block.
                signal.setSample(1, signal.getNumSamples() - 1, 0.75f);
                std::unique_ptr<juce::OutputStream> stream = fixture.createOutputStream();
                auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions()
                    .withSampleRate(sr).withNumChannels(2).withBitsPerSample(32));
                expect(writer != nullptr && writer->writeFromAudioSampleBuffer(signal, 0, signal.getNumSamples()));
                writer.reset();

                const auto result = ExportAnalysis::read(fixture);
                expect(result.has_value());
                if (result && result->channels.size() == 2)
                {
                    const auto& left = result->channels[0];
                    const auto& right = result->channels[1];
                    expectEquals(left.peakSample, juce::int64(16383));
                    expectEquals(left.peak, -1.25f);
                    expectEquals(right.peakSample, juce::int64(signal.getNumSamples() - 1));
                    expectEquals(right.peak, 0.75f);
                    const auto leftBin = left.waveform[(size_t) (left.peakSample / result->samplesPerColumn)];
                    expectEquals(leftBin.getStart(), -1.25f);
                    expectEquals(leftBin.getEnd(), 0.95f);
                    expectEquals(right.waveform.back().getEnd(), 0.75f);
                    expectEquals(result->fullScale, 1.0f);
                }
                else
                {
                    expect(false, "both source channels are reviewed");
                }
            }

            beginTest("A routed effect extends the export tail");
            {
                const auto routed = dir.getChildFile("routed.wav");
                const auto route = AudioEngine::Route::Bus1;
                engine.setTrackRoute(3, route, true);
                engine.getTrack(3).sendLevels[0] = 0.75f;
                engine.syncNow();
                juce::String renderError;
                expect(project.exportMix(routed, renderError), renderError);
                const auto audio = ExportAnalysis::read(routed);
                expect(audio.has_value());
                if (audio)
                    expect(audio->length / audio->sampleRate > 2.0 + len / (2.0 * sr) + 3.0);
                engine.setTrackRoute(3, route, false);
                engine.syncNow();
            }

            beginTest("WAV export applies the selected bit depth");
            Project::ExportSettings settings;
            for (int depth : { 16, 32 })
            {
                settings.wavBitDepth = depth;
                expect(project.exportMix(out, settings, error), error);
                auto reader = std::unique_ptr<juce::AudioFormatReader>(
                    juce::WavAudioFormat().createReaderFor(out.createInputStream().release(), true));
                expect(reader != nullptr, "export produced a readable WAV");
                if (reader != nullptr)
                {
                    expectEquals((int) reader->bitsPerSample, depth);
                    expectEquals((int) reader->usesFloatingPointData, depth == 32 ? 1 : 0);
                }
                expect(ExportAnalysis::read(out).has_value(), "the selected bit depth supports review");
            }

            beginTest("An invalid export leaves the existing destination intact");
            const auto savedSize = out.getSize();
            settings.wavBitDepth = 12;
            expect(!project.exportMix(out, settings, error));
            expectEquals(out.getSize(), savedSize);

            beginTest("A monitored export previews rendered samples and cancellation preserves the destination");
            {
                juce::MemoryBlock before, after;
                expect(out.loadFileAsData(before));
                Project::ExportMonitor monitor;
                monitor.run = [&](const juce::String& filename, ExportRenderPreview& preview, const std::function<void()>& render)
                {
                    expectEquals(filename, out.getFileName());
                    expectEquals(preview.snapshot().samplesRead, juce::int64(0));
                    render();
                    const auto audio = preview.snapshot();
                    expect(audio.length > 0 && audio.samplesRead == audio.length);
                    expect(!audio.channels.empty() && std::abs(audio.channels.front().peak) > 0.05f,
                           "the renderer supplies decoded audio before publication");
                    preview.cancel();
                };
                settings.wavBitDepth = 16;
                expect(!project.exportMix(out, settings, error, &monitor));
                expect(monitor.preview.isCancelled() && error.isEmpty());
                expect(out.loadFileAsData(after) && after == before, "the previous file survives cancellation");
            }

            beginTest("A render can be stopped while its waveform is still being drawn");
            {
                // Leave plenty of render time after the audible first clip so the test
                // can stop on the first visible peaks without depending on export speed.
                const auto lateStart = (juce::int64) (300 * sr);
                expect(project.importAudio(wav, 0, lateStart, error), error);
                const auto stoppedFile = dir.getChildFile("stopped.wav");
                Project::ExportMonitor monitor;
                monitor.run = [&](const juce::String&, ExportRenderPreview& preview, const std::function<void()>& render)
                {
                    std::atomic<bool> done { false };
                    std::thread worker([&] { render(); done = true; });
                    while (!done.load())
                    {
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(5);
                        const auto audio = preview.snapshot();
                        if (!audio.channels.empty() && std::abs(audio.channels.front().peak) > 0.05f)
                            preview.cancel();
                    }
                    worker.join();
                };
                expect(!project.exportMix(stoppedFile, settings, error, &monitor));
                const auto audio = monitor.preview.snapshot();
                expect(audio.samplesRead > 0 && audio.samplesRead < audio.length, "only part of the mix was rendered");
                expect(error.isEmpty() && !stoppedFile.existsAsFile(), "no cancelled file is published");
                expect(project.perform([&](Arrangement& a)
                {
                    a.clearRange(0, lateStart, a.getEnd());
                    return true;
                }));
            }

            if (Mp3Encoder::isAvailable())
            {
                beginTest("MP3 exports are audible and use the selected constant bitrate");
                settings.format = Project::ExportSettings::Format::mp3;
                auto mp3 = dir.getChildFile("mix.mp3");
                for (int bitrate : { 64, 192, 320 })
                {
                    settings.mp3BitrateKbps = bitrate;
                    expect(project.exportMix(mp3, settings, error), error);
                    const auto seconds = 2.0 + len / (2.0 * sr) + 3.0;
                    const auto actualKbps = (double) mp3.getSize() * 8.0 / seconds / 1000.0;
                    expectWithinAbsoluteError(actualKbps, (double) bitrate, bitrate * 0.03);
                    const auto analysis = ExportAnalysis::read(mp3);
                    expect(analysis && analysis->channels.size() == 2 && std::abs(analysis->channels.front().peak) > 0.05f,
                           "the encoded file can be reviewed");
                   #if JUCE_USE_MP3AUDIOFORMAT
                    auto reader = std::unique_ptr<juce::AudioFormatReader>(
                        juce::MP3AudioFormat().createReaderFor(mp3.createInputStream().release(), true));
                    expect(reader != nullptr, "export produced a readable MP3");
                    if (reader != nullptr)
                    {
                        const auto count = (int) (0.1 * reader->sampleRate);
                        juce::AudioBuffer<float> buffer(2, count);
                        expect(reader->read(&buffer, 0, count, (juce::int64) (2.2 * reader->sampleRate), true, true));
                        expect(buffer.getMagnitude(0, count) > 0.05f, "the clip is audible");
                    }
                   #endif
                }
            }
            beginTest("Stems: one file per unmuted track with clips, the same length, each with only its track");
            {
                expect(project.importAudio(wav, 0, 0, error), error);   // Track 1 at the start; Bass (track 4) at 2 s
                auto stems = dir.getChildFile("Stems");
                Project::ExportSettings wavSettings;
                juce::StringArray skipped;
                juce::Array<juce::File> written;
                expect(project.exportStems(stems, wavSettings, error, &skipped, &written), error);
                expectEquals(written.size(), 2);
                expect(skipped.isEmpty());
                expect(stems.getChildFile("01 Track 1.wav").existsAsFile() && stems.getChildFile("04 Bass.wav").existsAsFile());
                const auto read = [&](const juce::File& f)
                {
                    juce::AudioBuffer<float> buf;
                    if (auto reader = std::unique_ptr<juce::AudioFormatReader>(juce::WavAudioFormat().createReaderFor(f.createInputStream().release(), true)))
                    {
                        expectEquals((int) reader->numChannels, 2, "stems are stereo");
                        buf.setSize(2, (int) reader->lengthInSamples);
                        reader->read(&buf, 0, buf.getNumSamples(), 0, true, true);
                    }
                    return buf;
                };
                const auto first = read(stems.getChildFile("01 Track 1.wav")), bass = read(stems.getChildFile("04 Bass.wav"));
                expectEquals(first.getNumSamples(), bass.getNumSamples(), "the stems line up");
                if (first.getNumSamples() > (int) (2.3 * sr) && bass.getNumSamples() > (int) (2.3 * sr))
                {
                    expect(first.getMagnitude(0, (int) (0.1 * sr)) > 0.05f, "Track 1 plays from the start");
                    expect(bass.getMagnitude(0, (int) (0.5 * sr)) < 0.001f, "the Bass stem has only the Bass");
                    expect(bass.getMagnitude((int) (2.2 * sr), (int) (0.1 * sr)) > 0.05f, "the Bass is in its stem");
                }

                beginTest("Muted tracks are left out of the stems, and the mixer is as it was");
                engine.getTrack(0).mute = true;
                engine.syncNow();
                written.clear();
                expect(project.exportStems(dir.getChildFile("Stems2"), wavSettings, error, &skipped, &written), error);
                expectEquals(written.size(), 1);
                expect(engine.getTrack(0).mute.load() && engine.getAudioTrack(0)->isMuted(false), "still muted");
                expect(!engine.getAudioTrack(3)->isMuted(false), "Bass isn't muted");
            }
            untitledFolder.deleteRecursively();   // where the import went before Save As
        }

        dir.deleteRecursively();
    }
};

/** Plugin inserts, using Apple's AUDelay (on every Mac) as the plugin. */
class PluginInsertTests : public juce::UnitTest
{
public:
    PluginInsertTests() : juce::UnitTest("PluginInserts", "hachi") {}

    void runTest() override
    {
        AudioEngine engine;
        auto& formats = engine.getTracktion().getPluginManager().pluginFormatManager;

        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* format : formats.getFormats())
            if (format->getName() == "AudioUnit")
                format->findAllTypesForFile(found, "AudioUnit:Effects/aufx,dely,appl");
        if (found.isEmpty())
        {
            logMessage("AUDelay not available; skipping plugin tests");
            return;
        }
        const auto delay = *found[0];
        auto& known = engine.getKnownPlugins();
        const bool wasKnown = known.getTypeForIdentifierString(delay.createIdentifierString()) != nullptr;
        known.addType(delay);   // projects find their plugins in the scanned list

        auto dir = juce::File::createTempFile("hachi-plugins");
        dir.createDirectory();
        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;

            beginTest("A plugin goes after the EQ and before the fader");
            auto* plugin = engine.addInsert(1, delay, error);
            expect(plugin != nullptr, error);
            expectEquals((int) engine.getInserts(1).size(), 1);
            auto& list = engine.getAudioTrack(1)->pluginList;
            if (plugin != nullptr)
            {
                expect(list.indexOf(plugin) < list.indexOf(engine.getAudioTrack(1)->getVolumePlugin()), "pre-fader");
                // The strip's filters, then the analyser that listens to them
                expect(dynamic_cast<te::LowPassPlugin*>(list[list.indexOf(plugin) - 2]) != nullptr
                       && list[list.indexOf(plugin) - 1]->getPluginType() == "hachiStripAnalyser", "after the filters");
            }
            expectEquals((int) engine.getInserts(0).size(), 0, "other tracks untouched");

            beginTest("Adding a plugin is undoable");
            expect(project.undo());
            expectEquals((int) engine.getInserts(1).size(), 0);
            expect(project.redo());
            expectEquals((int) engine.getInserts(1).size(), 1);

            beginTest("Tracks are limited to four plugins");
            for (int i = 1; i < AudioEngine::kMaxInserts; ++i)
                expect(engine.addInsert(1, delay, error) != nullptr, error);
            error = {};
            expect(engine.addInsert(1, delay, error) == nullptr);
            expect(error.isNotEmpty());
            while (engine.getInserts(1).size() > 1)
                engine.removeInsert(*engine.getInserts(1).back());
            expectEquals((int) engine.getInserts(1).size(), 1);

            beginTest("Plugins and their bypass survive save and reopen, with the mixer intact");
            engine.getInserts(1).front()->setEnabled(false);
            engine.getTrack(1).volumeDb = -4.0f;
            auto saved = dir.getChildFile("WithPlugin");
            error = {};
            expect(project.saveAs(saved, error), error);
            project.newProject();
            expectEquals((int) engine.getInserts(1).size(), 0, "a new project has no plugins");
            expect(project.load(saved, error), error);
            auto reopened = engine.getInserts(1);
            expectEquals((int) reopened.size(), 1);
            if (!reopened.empty())
            {
                expect(dynamic_cast<te::ExternalPlugin*>(reopened.front()) != nullptr);
                expect(!reopened.front()->isEnabled(), "still bypassed");
            }
            expectWithinAbsoluteError(engine.getTrack(1).volumeDb.load(), -4.0f, 0.05f);
            expectEquals((int) engine.getInserts(0).size(), 0, "the mixer's own plugins aren't inserts");

            beginTest("The master bus takes plugins too, before the master fader");
            {
                expectEquals((int) engine.getInserts(AudioEngine::kMasterBus).size(), 0, "none to start with");
                auto* onMaster = engine.addInsert(AudioEngine::kMasterBus, delay, error);
                expect(onMaster != nullptr, error);
                expectEquals((int) engine.getInserts(AudioEngine::kMasterBus).size(), 1);
                expect(project.getEdit().getMasterPluginList().indexOf(onMaster) >= 0, "in Tracktion's master list");
                expectEquals((int) engine.getInserts(1).size(), 1, "track plugins untouched");

                expect(project.undo());
                expectEquals((int) engine.getInserts(AudioEngine::kMasterBus).size(), 0, "undoable");
                expect(project.redo());

                for (int i = 1; i < AudioEngine::kMaxInserts; ++i)
                    engine.addInsert(AudioEngine::kMasterBus, delay, error);
                error = {};
                expect(engine.addInsert(AudioEngine::kMasterBus, delay, error) == nullptr && error.startsWith("The master"),
                       "limited to four");
                while (engine.getInserts(AudioEngine::kMasterBus).size() > 1)
                    engine.removeInsert(*engine.getInserts(AudioEngine::kMasterBus).back());

                expect(project.save(error), error);
                expect(project.load(saved, error), error);
                expectEquals((int) engine.getInserts(AudioEngine::kMasterBus).size(), 1, "kept when saved");
                expectWithinAbsoluteError(engine.getMaster().volumeDb.load(), 0.0f, 0.05f, "master fader intact");
                reopened = engine.getInserts(1);
            }

            beginTest("Both stereo buses have independent pre-fader inserts");
            for (int index = AudioEngine::kFirstStereoBus; index < AudioEngine::kFirstStereoBus + AudioEngine::kStereoBusCount; ++index)
            {
                expectEquals(static_cast<int>(engine.getInserts(index).size()), 0);
                auto* insert = engine.addInsert(index, delay, error);
                expect(insert != nullptr, error);
                if (insert != nullptr)
                {
                    auto* bus = engine.getAudioTrack(index);
                    expect(bus->pluginList.indexOf(insert) >= 0);
                    expect(bus->pluginList.indexOf(insert) < bus->pluginList.indexOf(bus->getVolumePlugin()));
                    insert->setEnabled(false);
                }
            }
            expect(project.save(error), error);
            expect(project.load(saved, error), error);
            for (int index = AudioEngine::kFirstStereoBus; index < AudioEngine::kFirstStereoBus + AudioEngine::kStereoBusCount; ++index)
            {
                const auto effects = engine.getInserts(index);
                expectEquals(static_cast<int>(effects.size()), 1);
                if (!effects.empty())
                    expect(!effects.front()->isEnabled());
            }
            reopened = engine.getInserts(1);

            beginTest("Removing a plugin");
            if (!reopened.empty())
                engine.removeInsert(*reopened.front());
            expectEquals((int) engine.getInserts(1).size(), 0);
            untitledFolder.deleteRecursively();
        }
        dir.deleteRecursively();
        if (!wasKnown)
            known.removeType(delay);
    }
};

class StereoBusTests : public juce::UnitTest
{
public:
    StereoBusTests() : juce::UnitTest("Stereo buses", "hachi") {}

    void runTest() override
    {
        beginTest("Main is the default path and Bus 1 owns the reverb");
        AudioEngine engine;
        Project project(engine);
        const auto untitledFolder = project.getFolder();
        using Route = AudioEngine::Route;
        expect(engine.hasTrackRoute(0, Route::Main));
        expect(!engine.hasTrackRoute(0, Route::Bus1));
        expect(!engine.hasTrackRoute(0, Route::Bus2));
        expect(engine.isBusReverbEnabled());
        expect(!engine.bus1FeedsBus2());
        auto* firstBus = engine.getAudioTrack(AudioEngine::kFirstStereoBus);
        auto* secondBus = engine.getAudioTrack(AudioEngine::kFirstStereoBus + 1);
        expectEquals(firstBus->pluginList.getPluginsOfType<SpringReverb>().size(), 1);
        expect(firstBus->pluginList.getPluginsOfType<te::ReverbPlugin>().isEmpty());
        expect(secondBus->pluginList.getPluginsOfType<SpringReverb>().isEmpty());
        expect(project.getEdit().getMasterPluginList().getPluginsOfType<SpringReverb>().isEmpty());

        auto directory = juce::File::createTempFile("hachi-buses");
        expect(directory.createDirectory().wasOk());
        const auto sampleRate = engine.getSampleRate();
        const auto samples = juce::roundToInt(sampleRate * 0.5);
        const auto source = directory.getChildFile("stereo.wav");
        {
            juce::AudioBuffer<float> signal(2, samples);
            for (int i = 0; i < samples; ++i)
            {
                const auto time = i / sampleRate;
                signal.setSample(0, i, 0.2f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 200 * time)));
                signal.setSample(1, i, 0.1f * static_cast<float>(std::sin(juce::MathConstants<double>::twoPi * 300 * time)));
            }
            std::unique_ptr<juce::OutputStream> stream = source.createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions()
                .withSampleRate(sampleRate).withNumChannels(2).withBitsPerSample(24));
            expect(writer != nullptr && writer->writeFromAudioSampleBuffer(signal, 0, samples));
        }

        juce::String error;
        expect(project.importAudio(source, 0, 0, error), error);
        const auto render = [&](double start = 0.2)
        {
            const auto output = directory.getChildFile("mix.wav");
            expect(project.exportMix(output, error), error);
            auto reader = std::unique_ptr<juce::AudioFormatReader>(
                juce::WavAudioFormat().createReaderFor(output.createInputStream().release(), true));
            if (reader == nullptr)
            {
                expect(false, "The mix should be readable");
                return std::array<float, 2> {};
            }
            const int length = juce::roundToInt(reader->sampleRate * 0.08);
            juce::AudioBuffer<float> audio(2, length);
            expect(reader->read(&audio, 0, length, juce::roundToInt(reader->sampleRate * start), true, true));
            return std::array { audio.getRMSLevel(0, 0, length), audio.getRMSLevel(1, 0, length) };
        };
        const auto direct = render();
        expect(direct[0] > 0.07f && direct[1] > 0.035f);
        expectWithinAbsoluteError(direct[0] / juce::jmax(0.001f, direct[1]), 2.0f, 0.02f);

        beginTest("Each send works independently in stereo and parallel sends sum");
        engine.setBusReverbEnabled(false);
        engine.setTrackRoute(0, Route::Main, false);
        const auto silent = render();
        expect(silent[0] < 0.0001f && silent[1] < 0.0001f);
        engine.setTrackRoute(0, Route::Bus1, true);
        const auto bus1 = render();
        engine.setTrackRoute(0, Route::Bus1, false);
        engine.setTrackRoute(0, Route::Bus2, true);
        const auto bus2 = render();
        engine.setTrackRoute(0, Route::Main, true);
        const auto parallel = render();
        for (size_t channel = 0; channel < 2; ++channel)
        {
            expectWithinAbsoluteError(bus1[channel], direct[channel], 0.005f);
            expectWithinAbsoluteError(bus2[channel], direct[channel], 0.005f);
            expectWithinAbsoluteError(parallel[channel], direct[channel] * 2.0f, 0.005f);
        }

        beginTest("Bus Crossover splits the strip sends and preserves Main");
        if (auto* crossover = engine.addEffect(0, BusCrossover::xmlTypeName, error))
        {
            auto* cutoff = crossover->getAuxSendCrossover();
            expect(cutoff != nullptr);
            engine.setTrackRoute(0, Route::Bus2, false);
            const auto main = render();
            for (size_t ch = 0; ch < main.size(); ++ch)
                expectWithinAbsoluteError(main[ch], direct[ch], 0.005f);

            engine.setTrackRoute(0, Route::Main, false);
            engine.setTrackRoute(0, Route::Bus1, true);
            const auto filteredHigh = render();
            expect(filteredHigh[0] < 0.002f && filteredHigh[1] < 0.002f);
            engine.setTrackRoute(0, Route::Bus1, false);
            engine.setTrackRoute(0, Route::Bus2, true);
            const auto filteredLow = render();
            expectWithinAbsoluteError(filteredLow[0], direct[0], 0.005f);
            engine.setTrackRoute(0, Route::Bus1, true);
            const auto both = render();
            expectWithinAbsoluteError(both[0], direct[0], 0.005f);
            expectWithinAbsoluteError(both[1], direct[1], 0.005f);
            engine.setTrackRoute(0, Route::Bus1, false);
            engine.getTrack(0).sendLevels[1] = 0.5f;
            engine.syncNow();
            const auto half = render();
            expectWithinAbsoluteError(half[0], filteredLow[0] * 0.5f, 0.005f);
            engine.getTrack(0).sendLevels[1] = 1.0f;
            engine.syncNow();

            if (cutoff != nullptr)
                cutoff->setParameter(50.0f, juce::sendNotification);
            const auto rejectedLow = render();
            expect(rejectedLow[0] < 0.002f && rejectedLow[1] < 0.002f);
            engine.setTrackRoute(0, Route::Bus2, false);
            engine.setTrackRoute(0, Route::Bus1, true);
            const auto acceptedHigh = render();
            expectWithinAbsoluteError(acceptedHigh[0], direct[0], 0.005f);

            if (cutoff != nullptr)
                cutoff->setParameter(1000.0f, juce::sendNotification);
            crossover->setEnabled(false);
            const auto bypassed = render();
            expectWithinAbsoluteError(bypassed[0], direct[0], 0.005f);
            engine.removeInsert(*crossover);
            engine.setTrackRoute(0, Route::Bus2, true);
            engine.setTrackRoute(0, Route::Main, true);
        }
        else
        {
            expect(false, error);
        }

        beginTest("Bus mute and solo");
        const auto expectLevel = [&](float times, const juce::String& what)
        {
            const auto now = render();
            for (size_t ch = 0; ch < 2; ++ch)
                expectWithinAbsoluteError(now[ch], direct[ch] * times, 0.005f, what);
        };
        auto& one = engine.getBus(0);
        auto& two = engine.getBus(1);
        engine.setTrackRoute(0, Route::Bus1, true);   // Main, Bus 1 and Bus 2
        one.volumeDb = -6.0f;
        two.volumeDb = -12.0f;
        const float gain1 = juce::Decibels::decibelsToGain(-6.0f), gain2 = juce::Decibels::decibelsToGain(-12.0f);
        expectLevel(1.0f + gain1 + gain2, "all three");
        one.mute = true;
        expectLevel(1.0f + gain2, "Bus 1 muted");
        two.mute = true;
        expectLevel(1.0f, "both muted: only the direct sound");
        one.mute = two.mute = false;
        one.solo = true;
        expectLevel(gain1, "only Bus 1");
        two.solo = true;
        expectLevel(gain1 + gain2, "both buses, no direct sound");
        one.solo = false;
        expectLevel(gain2, "only Bus 2");
        engine.getTrack(0).solo = true;
        expectLevel(1.0f + gain2, "a track that's soloed too keeps its direct sound");
        engine.getTrack(0).solo = false;
        two.mute = true;
        expectLevel(0.0f, "mute wins over solo");
        two.mute = false;
        engine.setBus1FeedsBus2(true);
        expectLevel(gain2 + gain1 * gain2, "a soloed Bus 2 keeps Bus 1 when that feeds it");
        two.solo = false;
        one.solo = true;
        expectLevel(gain1 * gain2, "a soloed Bus 1 is heard through Bus 2, alone");
        {
            const auto soloed = directory.getChildFile("Soloed");
            expect(project.saveAs(soloed, error), error);
            expect(project.load(soloed, error), error);
            expect(one.solo.load() && !one.mute.load() && !two.solo.load() && !two.mute.load(), "saved with the song");
            expectLevel(gain1 * gain2, "and heard the same");
        }
        one.solo = false;
        expectLevel(1.0f + gain2 + gain1 * gain2, "back to everything");
        engine.setBus1FeedsBus2(false);
        one.volumeDb = 0.0f;
        two.volumeDb = 0.0f;
        expectLevel(3.0f, "everything at unity");
        firstBus = engine.getAudioTrack(AudioEngine::kFirstStereoBus);   // reloaded
        secondBus = engine.getAudioTrack(AudioEngine::kFirstStereoBus + 1);

        beginTest("Routing Bus 1 to Bus 2 applies both stereo bus faders and no direct copy");
        engine.setTrackRoute(0, Route::Main, false);
        engine.setTrackRoute(0, Route::Bus2, false);
        engine.setTrackRoute(0, Route::Bus1, true);
        engine.getBus(0).volumeDb = -6.0f;
        engine.getBus(1).volumeDb = -12.0f;
        engine.setBus1FeedsBus2(true);
        const auto chained = render();
        for (size_t channel = 0; channel < 2; ++channel)
            expectWithinAbsoluteError(chained[channel], direct[channel] * juce::Decibels::decibelsToGain(-18.0f), 0.003f);

        beginTest("An insert on Bus 2 processes the output of Bus 1");
        auto filter = project.getEdit().getPluginCache().createNewPlugin(te::LowPassPlugin::xmlTypeName, {});
        auto* lowPass = dynamic_cast<te::LowPassPlugin*>(filter.get());
        expect(lowPass != nullptr);
        if (lowPass != nullptr)
        {
            lowPass->frequency->setParameter(40.0f, juce::sendNotification);
            auto& list = secondBus->pluginList;
            list.insertPlugin(filter, list.indexOf(secondBus->getVolumePlugin()), nullptr);
            expectEquals(static_cast<int>(engine.getInserts(AudioEngine::kFirstStereoBus + 1).size()), 1);
            expect(engine.getInserts(AudioEngine::kFirstStereoBus).empty());
            const auto filtered = render();
            expect(filtered[0] < chained[0] * 0.3f && filtered[1] < chained[1] * 0.3f);
            engine.removeInsert(*filter);
        }
        filter = nullptr;

        beginTest("The routed reverb is audible in the export tail");
        engine.setBusReverbEnabled(true);
        engine.getBus(0).volumeDb = 0.0f;
        engine.getBus(1).volumeDb = 0.0f;
        const auto tail = render(0.53);
        expect(tail[0] > 0.0001f || tail[1] > 0.0001f);

        beginTest("Routing is undoable and survives saving and reopening");
        engine.setTrackRoute(0, Route::Main, true);
        expect(project.undo());
        expect(!engine.hasTrackRoute(0, Route::Main));
        engine.setBus1FeedsBus2(false);
        expect(project.undo());
        expect(engine.bus1FeedsBus2());
        const auto saved = directory.getChildFile("Session");
        expect(project.saveAs(saved, error), error);
        expect(project.load(saved, error), error);
        expect(!engine.hasTrackRoute(0, Route::Main));
        expect(engine.hasTrackRoute(0, Route::Bus1));
        expect(!engine.hasTrackRoute(0, Route::Bus2));
        expect(engine.bus1FeedsBus2());
        expect(engine.isBusReverbEnabled());

        beginTest("Drum pads send independently to the mixer buses before the track fader");
        project.newProject();
        engine.setTrackMidi(0, true);
        engine.setBusReverbEnabled(false);
        auto* drums = dynamic_cast<DrumSampler*>(engine.setInstrument(0, DrumSampler::xmlTypeName, error));
        expect(drums != nullptr, error);
        if (drums != nullptr)
        {
            for (auto* send : drums->pads[0].sends)
            {
                const auto& range = send->valueRange;
                expectWithinAbsoluteError(range.convertFrom0to1(0.5f), -12.0f, 0.001f, "useful send levels are within the first half of travel");
                expectWithinAbsoluteError(send->getCurrentValue(), -80.0f, 0.001f, "the default stays Off");
            }
            expect(drums->loadPad(0, source, error), error);
            expect(drums->loadPad(1, source, error), error);
            DrumPattern pattern;
            pattern.rows[0].set(0);
            pattern.rows[1].set(8);
            project.setDrumPattern(0, pattern);
            expect(project.placeDrumPattern(0, 0, te::BeatPosition()) != nullptr);
            const double secondHit = project.getEdit().tempoSequence.toTime(te::BeatPosition::fromBeats(2.0)).inSeconds();
            const auto dry = render();
            expect(dry[0] > 0.05f && dry[1] > 0.025f);

            engine.setTrackRoute(0, Route::Main, false);
            const auto noSend = render();
            expect(noSend[0] < 0.0001f && noSend[1] < 0.0001f, "pad sends default to Off");
            drums->pads[0].sends[0]->setParameter(-6.0f, juce::sendNotification);
            drums->pads[1].sends[1]->setParameter(-12.0f, juce::sendNotification);
            engine.getTrack(0).volumeDb = -18.0f;

            engine.getBus(1).volumeDb = -100.0f;
            const auto routed1 = render();
            const auto otherPad1 = render(secondHit + 0.2);
            engine.getBus(1).volumeDb = 0.0f;
            engine.getBus(0).volumeDb = -100.0f;
            const auto routed2 = render(secondHit + 0.2);
            const auto otherPad2 = render();
            for (size_t ch = 0; ch < 2; ++ch)
            {
                expectWithinAbsoluteError(routed1[ch], dry[ch] * juce::Decibels::decibelsToGain(-6.0f), 0.004f, "Bus 1 sends pad 1");
                expectWithinAbsoluteError(routed2[ch], dry[ch] * juce::Decibels::decibelsToGain(-12.0f), 0.004f, "Bus 2 sends pad 2");
                expect(otherPad1[ch] < 0.0001f && otherPad2[ch] < 0.0001f, "each bus only gets its assigned pad");
            }

            if (auto* gate = dynamic_cast<GateEffect*>(engine.addEffect(0, GateEffect::xmlTypeName, error)))
            {
                gate->setKeySource(engine.getAudioTrack(AudioEngine::kFirstStereoBus));
                expect(gate->getKeySource() == engine.getAudioTrack(AudioEngine::kFirstStereoBus));
                engine.getBus(0).volumeDb = 0.0f;
                engine.getBus(1).volumeDb = -100.0f;
                expectWithinAbsoluteError(render()[0], routed1[0], 0.004f, "a downstream gate can use the bus as its key");
                engine.removeInsert(*gate);
            }
            else
                expect(false, error);

            const auto drumProject = directory.getChildFile("Drums");
            expect(project.saveAs(drumProject, error), error);
            expect(project.load(drumProject, error), error);
            auto* reopened = dynamic_cast<DrumSampler*>(engine.getInstrument(0));
            expect(reopened != nullptr);
            if (reopened != nullptr)
            {
                expectWithinAbsoluteError(reopened->pads[0].sends[0]->getCurrentValue(), -6.0f, 0.001f);
                expectWithinAbsoluteError(reopened->pads[0].sends[1]->getCurrentValue(), -80.0f, 0.001f);
                expectWithinAbsoluteError(reopened->pads[1].sends[1]->getCurrentValue(), -12.0f, 0.001f);
            }
        }
        beginTest("Crossover editor mirrors strip routing and meters the three live outputs");
        {
            auto& devices = engine.getTracktion().getDeviceManager();
            auto& io = devices.getHostedAudioDeviceInterface();
            te::HostedAudioDeviceInterface::Parameters settings;
            settings.sampleRate = 48000;
            settings.blockSize = 128;
            io.initialise(settings);
            io.prepareToPlay(settings.sampleRate, settings.blockSize);
            devices.dispatchPendingUpdates();
            project.newProject();
            engine.setBusReverbEnabled(false);
            expect(project.importAudio(source, 0, 0, error), error);
            auto* crossover = dynamic_cast<BusCrossover*>(engine.addEffect(0, BusCrossover::xmlTypeName, error));
            expect(crossover != nullptr, error);
            if (crossover != nullptr)
            {
                const auto previousFactory = EffectPlugin::editorFactory;
                EffectEditor::install(&engine, &project);
                auto editor = crossover->createEditor();
                expect(editor != nullptr);
                if (editor != nullptr)
                {
                    juce::TextButton* main = nullptr;
                    juce::Array<juce::Slider*> sends;
                    for (auto* child : editor->getChildren())
                    {
                        if (auto* button = dynamic_cast<juce::TextButton*>(child)) main = button;
                        if (auto* slider = dynamic_cast<juce::Slider*>(child)) sends.add(slider);
                    }
                    expect(main != nullptr && sends.size() == 2);
                    if (main != nullptr && sends.size() == 2)
                    {
                        main->onClick();
                        expect(!engine.hasTrackRoute(0, Route::Main));
                        main->onClick();
                        expect(engine.hasTrackRoute(0, Route::Main));
                        sends[0]->setValue(1.0, juce::sendNotificationSync);
                        sends[1]->setValue(0.5, juce::sendNotificationSync);
                        engine.syncNow();
                        expect(engine.hasTrackRoute(0, Route::Bus1) && engine.hasTrackRoute(0, Route::Bus2));
                        expectWithinAbsoluteError(engine.getTrack(0).sendLevels[1].load(), 0.5f, 0.001f);
                        juce::MessageManager::getInstance()->runDispatchLoopUntil(150);
                        project.getEdit().dispatchPendingUpdatesSynchronously();
                        engine.setPosition(0);
                        engine.play();
                        juce::AudioBuffer<float> block(2, settings.blockSize);
                        juce::MidiBuffer midi;
                        for (int i = 0; i < 100; ++i)
                        {
                            block.clear();
                            io.processBlock(block, midi);
                        }
                        const auto mainPeak = crossover->takePeaks(0);
                        const auto highPeak = crossover->takePeaks(1);
                        const auto lowPeak = crossover->takePeaks(2);
                        expect(mainPeak[0] > 0.12f && mainPeak[1] > 0.06f, "Main receives the full stereo channel");
                        expect(highPeak[0] > 0.f && highPeak[0] < lowPeak[0] * 0.3f, "the high send rejects the low test tone");
                        expectWithinAbsoluteError(lowPeak[0], mainPeak[0] * 0.5f, 0.025f, "Bus 2 meter follows its send gain");
                        expect(editor->createComponentSnapshot(editor->getLocalBounds()).isValid());
                        engine.stop();
                    }
                }
                editor.reset();
                expect(!crossover->meterActive.load());
                EffectEditor::install(nullptr, nullptr);
                EffectPlugin::editorFactory = previousFactory;
            }
        }

        untitledFolder.deleteRecursively();
        directory.deleteRecursively();
    }
};

/** Stereo input pairs, on whatever audio interface is connected (needs two input channels). */
class StereoInputTests : public juce::UnitTest
{
public:
    StereoInputTests() : juce::UnitTest("StereoInputs", "hachi") {}

    static void pump() { juce::MessageManager::getInstance()->runDispatchLoopUntil(300); }

    void runTest() override
    {
        beginTest("Refreshing routes during a pending audio device rebuild uses the new instances");
        {
            AudioEngine engine;
            auto& devices = engine.getTracktion().getDeviceManager();
            auto& hosted = devices.getHostedAudioDeviceInterface();
            te::HostedAudioDeviceInterface::Parameters settings;
            settings.inputChannels = 2;
            hosted.initialise(settings);
            hosted.prepareToPlay(settings.sampleRate, settings.blockSize);
            devices.dispatchPendingUpdates();

            Project project(engine);
            auto inputs = devices.getWaveInputDevices();
            expect(inputs.size() >= 2);
            if (inputs.size() < 2)
                return;

            auto* first = project.getEdit().getCurrentInstanceForInputDevice(inputs[0]);
            expect(first != nullptr);
            if (first == nullptr)
                return;
            const auto previous = te::makeWeakRef(first);

            devices.setDeviceEnabled(*inputs[1], false);
            expect(previous != nullptr, "the rebuild is still pending");
            engine.getTrack(0).inputChannel = 0;
            engine.getTrack(0).armed = true;
            engine.syncNow();

            expect(previous == nullptr, "routing processed the pending rebuild");
            const auto current = devices.getWaveInputDevices();
            auto* replacement = current.empty() ? nullptr : project.getEdit().getCurrentInstanceForInputDevice(current.front());
            expect(replacement != nullptr);
            if (replacement != nullptr)
                expect(replacement->isRecordingEnabled(engine.getAudioTrack(0)->itemID),
                       "the new instance is routed and armed");
        }

        bool wasPaired = false;
        {
            AudioEngine engine;
            const auto inputs = engine.getInputs();
            logMessage("inputs: " + juce::String((int) inputs.size()));
            if (!engine.canPairInputs(0))
            {
                logMessage("Fewer than two input channels active; skipping stereo tests");
                return;
            }
            wasPaired = engine.isInputPaired(0);
            if (wasPaired)
            {
                engine.setInputPaired(0, false);
                pump();
            }

            beginTest("Pairing In 1 and In 2 makes one stereo input");
            engine.getTrack(3).inputChannel = 1;   // a track on In 2
            engine.setInputPaired(0, true);
            pump();
            expect(engine.isInputPaired(0));
            auto now = engine.getInputs();
            expect(!now.empty() && now.front().channel == 0 && now.front().numChannels == 2 && now.front().name == "In 1/2",
                   now.empty() ? "none" : now.front().name);
            expectEquals(engine.getTrack(3).inputChannel.load(), 0, "the track on In 2 now records In 1/2");
            expectEquals(engine.getTrack(3).inputType.load(), (int) InputType::Stereo);
        }

        beginTest("Pairs are kept when Hachi Studio starts again");
        {
            AudioEngine engine;
            expect(engine.isInputPaired(0), "still paired");

            beginTest("Unpairing gives two mono inputs again");
            engine.setInputPaired(0, false);
            pump();
            expect(!engine.isInputPaired(0));
            auto now = engine.getInputs();
            expect(now.size() >= 2 && now[0].name == "In 1" && now[1].name == "In 2");

            if (wasPaired)
            {
                engine.setInputPaired(0, true);
                pump();
            }
        }
    }
};

/** MIDI tracks, using Apple's DLS synth (on every Mac) as the instrument. */
class MidiTrackTests : public juce::UnitTest
{
public:
    MidiTrackTests() : juce::UnitTest("MidiTracks", "hachi") {}

    void runTest() override
    {
        AudioEngine engine;
        juce::OwnedArray<juce::PluginDescription> found;
        for (auto* format : engine.getTracktion().getPluginManager().pluginFormatManager.getFormats())
            if (format->getName() == "AudioUnit")
                format->findAllTypesForFile(found, "AudioUnit:Synths/aumu,dls ,appl");
        if (found.isEmpty())
        {
            logMessage("DLSMusicDevice not available; skipping MIDI tests");
            return;
        }
        const auto synth = *found[0];
        auto& known = engine.getKnownPlugins();
        const bool wasKnown = known.getTypeForIdentifierString(synth.createIdentifierString()) != nullptr;

        auto dir = juce::File::createTempFile("hachi-midi");
        dir.createDirectory();
        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;
            const auto bar = engine.getSamplesPerBar();   // 2 s at 120 bpm
            const int t = 4;

            beginTest("A track becomes a MIDI track with an instrument");
            engine.getTrack(t).midi = true;
            engine.syncNow();
            auto* instrument = engine.setInstrument(t, synth, error);
            expect(instrument != nullptr, error);
            expect(engine.getInstrument(t) == instrument);
            expect(engine.getInserts(t).empty(), "the instrument isn't an insert");
            expectEquals(engine.getAudioTrack(t)->pluginList.indexOf(instrument), 0, "first in the chain");

            beginTest("Adding a MIDI clip fills the clicked bar, can be extended, and never covers another clip");
            {
                auto& lane = project.getArrangement().tracks[(size_t) t];
                expect(project.addMidiBar(t, bar + bar * 3 / 4) != nullptr);
                expectEquals((int) lane.size(), 1);
                expectWithinAbsoluteError<juce::int64>(lane.front().start, bar, 1);
                expectWithinAbsoluteError<juce::int64>(lane.front().length, bar, 1);
                expect(project.addMidiBar(t, bar + bar / 2) == nullptr, "that bar is taken");

                const auto added = lane.front().id;
                expect(project.perform([&](Arrangement& a) { return a.trimEnd(added, bar * 7 / 2); }));
                expectWithinAbsoluteError<juce::int64>(lane.front().end(), bar * 7 / 2, 1);
                expect(project.addMidiBar(t, bar * 15 / 4) != nullptr, "the free half of the bar");
                expectEquals((int) lane.size(), 2);
                expectWithinAbsoluteError<juce::int64>(lane.front().end(), bar * 7 / 2, 1);
                expectWithinAbsoluteError<juce::int64>(lane.back().start, bar * 7 / 2, 1);
                expectWithinAbsoluteError<juce::int64>(lane.back().end(), 4 * bar, 1);

                expect(project.undo() && project.undo() && project.undo());
                expect(lane.empty());
                expect(project.addMidiBar(t == 0 ? 1 : 0, 0) == nullptr, "not on an audio track");
                expect(lane.empty());
            }

            beginTest("An empty MIDI clip takes notes");
            auto* clip = project.createMidiClip(t, 0, 2 * bar);
            expect(clip != nullptr);
            if (clip == nullptr)
                return;
            auto* um = &project.getEdit().getUndoManager();
            clip->getSequence().addNote(60, te::BeatPosition::fromBeats(0.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
            clip->getSequence().addNote(64, te::BeatPosition::fromBeats(4.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
            expectEquals((int) project.getArrangement().tracks[(size_t) t].size(), 1);
            expect(project.getArrangement().tracks[(size_t) t].front().midi);

            beginTest("Splitting a MIDI clip keeps every note where it was");
            const auto id = project.getArrangement().tracks[(size_t) t].front().id;
            expect(project.perform([&](Arrangement& a) { return a.splitClip(id, bar); }));
            auto lane = project.getArrangement().tracks[(size_t) t];
            expectEquals((int) lane.size(), 2);
            if (lane.size() == 2)
            {
                expect(lane[0].midi && lane[1].midi);
                auto* left = project.getMidiClip(lane[0].id);
                auto* right = project.getMidiClip(lane[1].id);
                expect(left != nullptr && right != nullptr);
                if (left != nullptr && right != nullptr)
                {
                    auto heardIn = [&](te::MidiClip& c, int pitch) -> double
                    {
                        for (auto* n : c.getSequence().getNotes())
                            if (n->getNoteNumber() == pitch)
                            {
                                const auto time = n->getEditStartTime(c);
                                if (c.getPosition().time.contains(time))
                                    return time.inSeconds();
                            }
                        return -1.0;
                    };
                    expectWithinAbsoluteError(heardIn(*left, 60), 0.0, 0.001, "C4 at 0 s in the left half");
                    expectWithinAbsoluteError(heardIn(*right, 64), 2.0, 0.001, "E4 at 2 s in the right half");
                    expectEquals(heardIn(*left, 64), -1.0, "E4 not in the left half");
                }
            }
            expect(project.undo());
            expectEquals((int) project.getArrangement().tracks[(size_t) t].size(), 1, "undo joins it again");

            beginTest("Trimming a MIDI clip's start cuts it, and leaves the notes where they were");
            {
                const auto whole = project.getArrangement().tracks[(size_t) t].front();
                expect(project.perform([&](Arrangement& a) { return a.trimStart(whole.id, bar / 2); }));
                const auto trimmed = project.getArrangement().tracks[(size_t) t].front();
                expect(trimmed.start == bar / 2 && trimmed.end() == whole.end(), "only the start moves");
                if (auto* c = project.getMidiClip(trimmed.id))
                {
                    double e4 = -1.0;
                    for (auto* n : c->getSequence().getNotes())
                        if (n->getNoteNumber() == 64)
                            e4 = n->getEditStartTime(*c).inSeconds();
                    expectWithinAbsoluteError(e4, 2.0, 0.001, "E4 still at 2 s");
                    expectWithinAbsoluteError(c->getPosition().getStart().inSeconds(), engine.toTime(bar / 2).inSeconds(), 0.001);
                }
                else
                    expect(false, "the trimmed clip is there");
                expect(project.undo());
            }
            {
                const auto again = project.getArrangement().tracks[(size_t) t].front().id;   // the trim replaced the split's redo
                expect(project.perform([&](Arrangement& a) { return a.splitClip(again, bar); }));
            }

            beginTest("A pasted MIDI clip has its own copy of the notes");
            {
                const auto leftId = project.getArrangement().tracks[(size_t) t].front().id;
                const auto copied = project.getArrangement().copyClips({ leftId });
                std::array<bool, kNumTracks> midiTracks {};
                midiTracks[(size_t) t] = true;
                expect(project.perform([&](Arrangement& a) { return !a.pasteClips(copied, t, 4 * bar, midiTracks).empty(); }));
                const auto& lane3 = project.getArrangement().tracks[(size_t) t];
                expectEquals((int) lane3.size(), 3);
                auto* pasted = lane3.size() == 3 ? project.getMidiClip(lane3[2].id) : nullptr;
                auto* original = project.getMidiClip(leftId);
                expect(pasted != nullptr && original != nullptr && pasted != original);
                if (pasted != nullptr && original != nullptr)
                {
                    bool c4AtEight = false;
                    for (auto* n : pasted->getSequence().getNotes())
                        if (n->getNoteNumber() == 60 && std::abs(n->getEditStartTime(*pasted).inSeconds() - 8.0) < 0.001)
                            c4AtEight = true;
                    expect(c4AtEight, "C4 plays at the start of the copy, 8 s");

                    const int before = pasted->getSequence().getNumNotes();
                    original->getSequence().addNote(72, te::BeatPosition::fromBeats(1.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
                    expectEquals(pasted->getSequence().getNumNotes(), before, "editing the original leaves the copy alone");
                    project.undo();
                }
                project.undo();
                expectEquals((int) project.getArrangement().tracks[(size_t) t].size(), 2, "undo removes the paste");
            }

            beginTest("MIDI clips have no fades or gain");
            const auto rightId = project.getArrangement().tracks[(size_t) t].back().id;
            expect(!project.perform([&](Arrangement& a) { return a.setFades(rightId, 100, 100); }));

            beginTest("MIDI track, instrument and notes survive save and reopen");
            auto saved = dir.getChildFile("WithMidi");
            expect(project.saveAs(saved, error), error);
            project.newProject();
            expect(!engine.getTrack(t).midi.load(), "a new project's tracks are audio");
            expect(project.load(saved, error), error);
            expect(engine.getTrack(t).midi.load(), "still a MIDI track");
            expect(engine.getInstrument(t) != nullptr, "instrument reloaded");
            int notes = 0;
            for (auto& c : project.getArrangement().tracks[(size_t) t])
                if (auto* mc = project.getMidiClip(c.id))
                    notes += mc->getSequence().getNumNotes();
            expectEquals(notes, 4, "both halves keep their copy of the two notes");

            beginTest("A MIDI track's input, channel and output are saved with the project");
            expect(engine.getMidiRouting(t) == AudioEngine::MidiRouting {}, "every input, any channel, no output to start with");
            AudioEngine::MidiRouting routing;
            routing.input = "Some Keyboard";
            routing.channel = 3;
            routing.output = "Some Synth";
            routing.replaceInstrument = false;
            engine.setMidiRouting(t, routing);
            expect(engine.getMidiRouting(t) == routing);
            auto& chain = engine.getAudioTrack(t)->pluginList;
            expect(dynamic_cast<MidiOutPlugin*>(chain.getPlugins()[0].get()) != nullptr, "MIDI Out is first, so it sees the notes");
            expectEquals(chain.indexOf(engine.getInstrument(t)), 1, "the instrument comes after it");
            expect(engine.getInserts(t).empty(), "it isn't one of the track's inserts");

            auto routed = dir.getChildFile("Routed");
            expect(project.saveAs(routed, error), error);
            project.newProject();
            expect(engine.getMidiRouting(t) == AudioEngine::MidiRouting {}, "a new project has no routing");
            expect(project.load(routed, error), error);
            expect(engine.getMidiRouting(t) == routing, "the routing comes back");
            expect(engine.getInstrument(t) != nullptr && dynamic_cast<MidiOutPlugin*>(engine.getAudioTrack(t)->pluginList.getPlugins()[0].get()) != nullptr);

            engine.setMidiRouting(t, {});
            expect(engine.getMidiRouting(t) == AudioEngine::MidiRouting {}, "back to every input, no output");
            expectEquals(engine.getAudioTrack(t)->pluginList.indexOf(engine.getInstrument(t)), 0, "MIDI Out is gone");

            beginTest("Export plays the instrument");
            auto out = dir.getChildFile("midi.wav");
            expect(project.exportMix(out, error), error);
            if (auto reader = std::unique_ptr<juce::AudioFormatReader>(juce::WavAudioFormat().createReaderFor(out.createInputStream().release(), true)))
            {
                juce::AudioBuffer<float> buf(2, (int) reader->lengthInSamples);
                reader->read(&buf, 0, buf.getNumSamples(), 0, true, true);
                const auto sr = engine.getSampleRate();
                expect(buf.getMagnitude(0, (int) (0.05 * sr), (int) (0.3 * sr)) > 0.01f, "the first note sounds");
                expect(buf.getMagnitude(0, (int) (2.05 * sr), (int) (0.3 * sr)) > 0.01f, "the second note sounds");
            }
            else
            {
                expect(false, "export produced a readable WAV");
            }
            untitledFolder.deleteRecursively();
        }
        dir.deleteRecursively();
        if (!wasKnown)
            known.removeType(synth);
    }
};

/** Parameter automation on mixer controls, through Tracktion's curves. */
class AutomationTests : public juce::UnitTest
{
public:
    AutomationTests() : juce::UnitTest("Automation", "hachi") {}

    void runTest() override
    {
        auto dir = juce::File::createTempFile("hachi-auto");
        dir.createDirectory();
        AudioEngine engine;
        const double sr = engine.getSampleRate();
        auto wav = writeWav(dir.getChildFile("tone.wav"), sr, (int) (2 * sr), 0.5f);
        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;
            beginTest("A track lists its mixer controls for automation");
            expect(project.importAudio(wav, 0, 0, error), error);
            auto targets = engine.getAutomationTargets(0);
            expect(targets.size() >= 7);
            const AudioEngine::AutomationTarget* volume = nullptr;
            for (auto& t : targets)
                if (t.name == "Volume")
                    volume = &t;
            expect(volume != nullptr && volume->group == "Mixer");
            if (volume == nullptr)
                return;
            const auto key = volume->key;
            expect(engine.findAutomationTarget(0, key) == volume->param);
            expect(engine.findAutomationTarget(1, key) == nullptr, "keys belong to one track");

            beginTest("Volume automation is heard in the export");
            auto* param = volume->param;
            auto* um = &project.getEdit().getUndoManager();
            const float unity = param->getCurrentValue();
            const float silent = param->getValueRange().getStart();
            um->beginNewTransaction("Automation");
            auto& curve = param->getCurve();
            curve.addPoint(te::TimePosition::fromSeconds(0.0), unity, 0.0f, um);
            curve.addPoint(te::TimePosition::fromSeconds(1.0), unity, 0.0f, um);
            curve.addPoint(te::TimePosition::fromSeconds(1.01), silent, 0.0f, um);
            um->beginNewTransaction();
            expectEquals(curve.getNumPoints(), 3);

            auto out = dir.getChildFile("auto.wav");
            expect(project.exportMix(out, error), error);
            if (auto reader = std::unique_ptr<juce::AudioFormatReader>(juce::WavAudioFormat().createReaderFor(out.createInputStream().release(), true)))
            {
                juce::AudioBuffer<float> buf(2, (int) reader->lengthInSamples);
                reader->read(&buf, 0, buf.getNumSamples(), 0, true, true);
                expect(buf.getMagnitude(0, (int) (0.4 * sr), (int) (0.2 * sr)) > 0.1f, "full level before 1 s");
                expect(buf.getMagnitude(0, (int) (1.4 * sr), (int) (0.4 * sr)) < 0.01f, "silent after the curve drops");
            }
            else
            {
                expect(false, "export produced a readable WAV");
            }

            beginTest("Copy and paste replace only the selected destination range and undo together");
            const auto time = [](double seconds) { return te::TimePosition::fromSeconds(seconds); };
            const auto copied = Automation::copyRange(*param, 0.25, 0.75);
            um->beginNewTransaction("Paste automation range");
            Automation::replaceRange(*param, 1.25, 1.75, copied, unity, *um);
            um->beginNewTransaction();
            expectWithinAbsoluteError(curve.getValueAt(time(1.20), unity), silent, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(1.25), silent), unity, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(1.50), silent), unity, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(1.75), unity), silent, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(1.80), unity), silent, 0.001f);
            expect(project.undo());
            expectEquals(curve.getNumPoints(), 3);

            beginTest("Pasting into a curved segment preserves the automation outside the destination");
            um->beginNewTransaction("Curve fixture");
            curve.setPointValue(1, silent, um);
            curve.setCurveValue(0, 0.65f, um);
            um->beginNewTransaction();
            const auto before = curve.getValueAt(time(0.15), unity);
            const auto after = curve.getValueAt(time(0.8), unity);
            Automation::replaceRange(*param, 0.25, 0.75, copied, unity, *um);
            um->beginNewTransaction();
            expectWithinAbsoluteError(curve.getValueAt(time(0.15), unity), before, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(0.8), unity), after, 0.001f);
            expect(project.undo());
            expect(project.undo());

            beginTest("Automation survives save and reopen, under the same key");
            auto saved = dir.getChildFile("Automated");
            expect(project.saveAs(saved, error), error);
            project.newProject();
            expect(project.load(saved, error), error);
            auto* reloaded = engine.findAutomationTarget(0, key);
            expect(reloaded != nullptr);
            if (reloaded != nullptr)
                expectEquals(reloaded->getCurve().getNumPoints(), 3);

            beginTest("Adding a point is undoable");
            if (reloaded != nullptr)
            {
                auto* um2 = &project.getEdit().getUndoManager();
                um2->beginNewTransaction("Point");
                reloaded->getCurve().addPoint(te::TimePosition::fromSeconds(1.5), unity, 0.0f, um2);
                um2->beginNewTransaction();
                expectEquals(reloaded->getCurve().getNumPoints(), 4);
                expect(project.undo());
                expectEquals(reloaded->getCurve().getNumPoints(), 3);
            }

            beginTest("Automating a filter switches it on");
            for (auto& t : engine.getAutomationTargets(0))
                if (t.name == "Low Cut")
                {
                    auto* um3 = &project.getEdit().getUndoManager();
                    t.param->getCurve().addPoint(te::TimePosition::fromSeconds(0.0), 200.0f, 0.0f, um3);
                    engine.syncNow();
                    bool on = false;
                    for (auto* plugin : engine.getAudioTrack(0)->pluginList.getPlugins())
                        if (auto* lp = dynamic_cast<te::LowPassPlugin*>(plugin); lp != nullptr && !lp->isLowPass())
                            on = lp->isEnabled();
                    expect(on, "the low-cut filter is running");
                }
            untitledFolder.deleteRecursively();
        }
        dir.deleteRecursively();
    }
};

/** Punch / loop modes and the looper's choice of take. */
class LoopTests : public juce::UnitTest
{
public:
    LoopTests() : juce::UnitTest("Loop", "hachi") {}

    void runTest() override
    {
        AudioEngine engine;
        const double sr = engine.getSampleRate();
        auto dir = juce::File::createTempFile("hachi-loop");
        dir.createDirectory();
        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;

            beginTest("The range steps through off, punch and loop, never both");
            using Mode = AudioEngine::RangeMode;
            expect(AudioEngine::nextRangeMode(Mode::Off) == Mode::Loop);
            expect(AudioEngine::nextRangeMode(Mode::Loop) == Mode::Punch);
            expect(AudioEngine::nextRangeMode(Mode::Punch) == Mode::Off);
            engine.punchIn = 0;
            engine.punchOut = (juce::int64) (sr * 3);
            engine.setRangeMode(Mode::Loop);
            engine.syncNow();
            expect(project.getEdit().getTransport().looping.get(), "Tracktion loops");
            expect(!project.getEdit().recordingPunchInOut.get(), "and doesn't punch");
            engine.setRangeMode(Mode::Punch);
            engine.syncNow();
            expect(!project.getEdit().getTransport().looping.get());
            expect(project.getEdit().recordingPunchInOut.get());

            beginTest("Loop mode is saved with the project");
            engine.setRangeMode(Mode::Loop);
            auto saved = dir.getChildFile("Looped");
            expect(project.saveAs(saved, error), error);
            project.newProject();
            expect(engine.getRangeMode() == Mode::Off, "a new project has no range");
            expect(project.load(saved, error), error);
            expect(engine.getRangeMode() == Mode::Loop, "loop is back");
            expectEquals(engine.punchOut.load(), (juce::int64) (sr * 3));

            beginTest("A loop recording keeps its last complete pass");
            {
                const int loopLen = (int) (sr * 3);
                auto audio = project.getAudioFolder();
                audio.createDirectory();
                auto pass1 = writeWav(audio.getChildFile("take.wav"), sr, loopLen, 0.1f);
                auto pass2 = writeWav(audio.getChildFile("take_take_2.wav"), sr, loopLen, 0.2f);
                auto pass3 = writeWav(audio.getChildFile("take_take_3.wav"), sr, loopLen - (int) (sr * 0.010), 0.3f);   // stopped 10 ms early

                auto clip = engine.getAudioTrack(0)->insertWaveClip("take", pass1, { { te::TimePosition(), te::TimePosition::fromSeconds(3.0) }, {} }, false);
                expect(clip != nullptr);
                if (clip != nullptr)
                {
                    for (auto& f : { pass1, pass2, pass3, pass1 })   // the order Tracktion lists them in
                        clip->addTake(f);
                    engine.keepLastFullPass(*clip);
                    expect(clip->getSourceFileReference().getFile() == pass2, "the second pass, not the unfinished third");
                    expect(!clip->state.getChildWithName(te::IDs::TAKES).isValid(), "no takes left");
                }
            }
            untitledFolder.deleteRecursively();
        }
        dir.deleteRecursively();
    }
};

class ClipOperationTests : public juce::UnitTest
{
public:
    ClipOperationTests() : juce::UnitTest("ClipOperations", "hachi") {}

    /** One sample of a file, at a time in seconds. */
    static float sampleAt(const juce::File& file, double seconds)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        if (reader == nullptr)
            return -100.0f;
        juce::AudioBuffer<float> buffer((int) reader->numChannels, 1);
        reader->read(&buffer, 0, 1, (juce::int64) (seconds * reader->sampleRate), true, true);
        return buffer.getSample(0, 0);
    }

    void runTest() override
    {
        auto dir = juce::File::createTempFile("hachi-ops");
        dir.createDirectory();

        AudioEngine engine;
        const double sr = engine.getSampleRate();
        const auto second = (juce::int64) sr;
        auto wav = writeWav(dir.getChildFile("half.wav"), sr, (int) second, 0.5f);
        {
            Project project(engine);
            juce::String error;
            const int t = 1;

            beginTest("Normalise sets the clip's gain so it peaks at 0 dB");
            expect(project.importAudio(wav, t, 0, error), error);
            const auto first = project.getArrangement().tracks[t].front().id;
            expect(project.normaliseClips({ first }));
            expectWithinAbsoluteError(project.getArrangement().tracks[t].front().gain, 2.0f, 0.01f);
            expect(project.undo());
            expectWithinAbsoluteError(project.getArrangement().tracks[t].front().gain, 1.0f, 0.001f, "undo puts the gain back");

            beginTest("Joining audio clips renders them, gaps and gain included, into one clip");
            expect(project.importAudio(wav, t, second * 3 / 2, error), error);   // half a second after the first ends
            const auto second2 = project.getArrangement().tracks[t].back().id;
            project.perform([second2](Arrangement& a) { return a.setGain(second2, 2.0f); });
            expect(!project.canJoin({ first }), "one clip can't be joined");
            expect(project.canJoin({ first, second2 }));

            auto joined = project.joinClips({ first, second2 }, error);
            expectEquals((int) joined.size(), 1, error);
            expectEquals((int) project.getArrangement().tracks[t].size(), 1);
            const auto c = project.getArrangement().tracks[t].front();
            expectEquals(c.start, (juce::int64) 0);
            expectEquals(c.length, second * 5 / 2);
            expectEquals(c.sourceLength, second * 5 / 2);
            expect(c.file.existsAsFile() && c.file.isAChildOf(project.getAudioFolder()), "a new file in the project");
            expectWithinAbsoluteError(sampleAt(c.file, 0.5), 0.5f, 0.001f, "the first clip");
            expectWithinAbsoluteError(sampleAt(c.file, 1.25), 0.0f, 0.0001f, "silence in the gap");
            expectWithinAbsoluteError(sampleAt(c.file, 2.0), 1.0f, 0.001f, "the second clip, with its gain");
            expectEquals(engine.getAudioTrack(t)->getClips().size(), 1, "one clip in the Edit");

            expect(project.undo());
            expectEquals((int) project.getArrangement().tracks[t].size(), 2, "undo gives back both clips");

            beginTest("Transposing moves every note, undoably");
            const int m = 4;
            engine.getTrack(m).midi = true;
            engine.syncNow();
            const auto bar = engine.getSamplesPerBar();
            auto* a = project.createMidiClip(m, 0, bar);
            auto* b = project.createMidiClip(m, 2 * bar, bar);
            expect(a != nullptr && b != nullptr);
            if (a == nullptr || b == nullptr)
                return;
            auto* um = &project.getEdit().getUndoManager();
            a->getSequence().addNote(60, te::BeatPosition::fromBeats(0.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
            a->getSequence().addNote(64, te::BeatPosition::fromBeats(1.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
            b->getSequence().addNote(67, te::BeatPosition::fromBeats(0.0), te::BeatDuration::fromBeats(1.0), 100, 0, um);
            um->beginNewTransaction();
            const auto aId = (juce::int64) a->itemID.getRawID(), bId = (juce::int64) b->itemID.getRawID();

            expect(project.transposeClips({ aId }, 12));
            expectEquals(a->getSequence().getNotes()[0]->getNoteNumber(), 72);
            expectEquals(a->getSequence().getNotes()[1]->getNoteNumber(), 76);
            expectEquals(b->getSequence().getNotes()[0]->getNoteNumber(), 67, "other clips are left alone");
            expect(project.undo());
            expectEquals(a->getSequence().getNotes()[0]->getNoteNumber(), 60, "undo");
            expect(project.transposeClips({ aId }, -1));
            expectEquals(a->getSequence().getNotes()[0]->getNoteNumber(), 59);

            beginTest("Joining MIDI clips merges their notes into one clip");
            joined = project.joinClips({ aId, bId }, error);
            expectEquals((int) joined.size(), 1, error);
            expectEquals((int) project.getArrangement().tracks[m].size(), 1);
            const auto mc = project.getArrangement().tracks[m].front();
            expectEquals(mc.start, (juce::int64) 0);
            expectEquals(mc.length, 3 * bar);
            if (auto* merged = project.getMidiClip(mc.id))
            {
                const auto& notes = merged->getSequence().getNotes();
                expectEquals(notes.size(), 3);
                if (notes.size() == 3)
                {
                    expectEquals(notes[2]->getNoteNumber(), 67);
                    expectWithinAbsoluteError(notes[2]->getStartBeat().inBeats(), 2.0 * engine.beatsPerBar.load(), 0.001,
                                              "the second clip's note keeps its place");
                }
            }
            else
                expect(false, "no merged clip");
        }
        dir.deleteRecursively();
    }
};

class MidiInputRoutingTests : public juce::UnitTest
{
public:
    MidiInputRoutingTests() : juce::UnitTest("MidiInputRouting", "hachi") {}

    static te::VirtualMidiInputDevice* trackInput(AudioEngine& engine, int track)
    {
        for (auto& d : engine.getTracktion().getDeviceManager().getMidiInDevices())
            if (d->getName() == "Hachi Studio Track " + juce::String(track + 1))
                return dynamic_cast<te::VirtualMidiInputDevice*>(d.get());
        return nullptr;
    }

    void runTest() override
    {
        AudioEngine engine;
        auto& devices = engine.getTracktion().getDeviceManager();
        auto& io = devices.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters audioSettings;
        audioSettings.sampleRate = 48000;
        audioSettings.blockSize = 128;
        audioSettings.useMidiDevices = true;
        io.initialise(audioSettings);
        io.prepareToPlay(audioSettings.sampleRate, audioSettings.blockSize);
        devices.dispatchPendingUpdates();
        Project project(engine);
        const int t = 2;

        beginTest("Each MIDI track records from its own input, filtered to its channel");
        auto* input = trackInput(engine, t);
        expect(input != nullptr, "a virtual input for the track");
        if (input == nullptr)
            return;

        engine.getTrack(t).midi = true;
        engine.syncNow();
        AudioEngine::MidiRouting routing;
        routing.channel = 3;
        engine.setMidiRouting(t, routing);
        expect(input->isChannelAllowed(3) && !input->isChannelAllowed(4), "only channel 3 gets through");

        bool targeted = false, physicalTargeted = false;
        for (auto* instance : project.getEdit().getAllInputDevices())
        {
            const bool toTrack = instance->getTargets().contains(engine.getAudioTrack(t)->itemID);
            if (&instance->getInputDevice() == input)
                targeted = toTrack;
            else if (instance->getInputDevice().getDeviceType() == te::InputDevice::physicalMidiDevice && toTrack)
                physicalTargeted = true;
        }
        expect(targeted, "the track's input feeds it");
        expect(!physicalTargeted, "hardware inputs reach it only through that input");

        engine.setMidiRouting(t, {});
        expect(input->isChannelAllowed(4), "any channel again");
       #if JUCE_MAC
        beginTest("Notes played during a take survive out-of-range CoreMIDI timestamps");
        engine.getTrack(t).armed = true;
        engine.countInOn = false;
        engine.syncNow();
        const auto dir = juce::File::createTempFile("hachi-midi-timing");
        juce::String error;
        if (engine.record(dir, error))
        {
            juce::AudioBuffer<float> audio(2, audioSettings.blockSize);
            juce::MidiBuffer midi;
            const auto advance = [&]
            {
                for (int i = 0; i < 48; ++i)
                {
                    audio.clear();
                    io.processBlock(audio, midi);
                }
            };
            advance();
            const auto badTime = juce::Time::getMillisecondCounterHiRes() * 0.001 + 60.0;
            for (int pitch : { 60, 64, 67 })
            {
                input->handleIncomingMidiMessage(juce::MidiMessage::noteOn(1, pitch, (juce::uint8) 100).withTimeStamp(badTime), input->getMPESourceID());
                advance();
                input->handleIncomingMidiMessage(juce::MidiMessage::noteOff(1, pitch).withTimeStamp(badTime + 0.1), input->getMPESourceID());
                advance();
            }
            engine.stop();
            juce::MessageManager::getInstance()->runDispatchLoopUntil(120);
            juce::Array<int> pitches;
            for (auto* clip : engine.getAudioTrack(t)->getClips())
                if (auto* take = dynamic_cast<te::MidiClip*>(clip))
                    for (auto* note : take->getSequence().getNotes())
                        pitches.add(note->getNoteNumber());
            expect(pitches == juce::Array<int> { 60, 64, 67 }, "all three notes in order");
        }
        else
            expect(false, error);
        dir.deleteRecursively();
       #endif
    }
};

class ExternalMidiTests : public juce::UnitTest
{
public:
    ExternalMidiTests() : juce::UnitTest("External MIDI parts", "hachi") {}

    void runTest() override
    {
        AudioEngine engine;
        auto& devices = engine.getTracktion().getDeviceManager();
        auto& io = devices.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters audioSettings;
        audioSettings.sampleRate = 48000;
        audioSettings.blockSize = 128;
        audioSettings.useMidiDevices = true;
        io.initialise(audioSettings);
        io.prepareToPlay(audioSettings.sampleRate, audioSettings.blockSize);
        devices.dispatchPendingUpdates();
        Project project(engine);
        constexpr int track = 2;
        auto* host = engine.getAudioTrack(track);

        beginTest("One arrangement lane can edit independent clips at the same time");
        engine.setExternalTrack(track, true);
        expect(engine.isExternalTrack(track));
        expect(engine.isTrackMidi(track));
        expect(engine.getAudioTrack(track) == host);
        expect(engine.getExternalPartTrack(track, 16) != nullptr);

        auto* first = project.addMidiBar(track, 0);
        expect(first != nullptr);
        if (first == nullptr)
            return;
        const auto firstId = (juce::int64) first->itemID.getRawID();
        first->getSequence().addNote(60, {}, te::BeatDuration::fromBeats(1), 90, 0, nullptr);
        expectEquals(first->getMidiChannel().getChannelNumber(), 1);

        engine.setExternalChannel(track, 6);
        project.refreshExternalParts();
        expect(project.getArrangement().tracks[(size_t) track].empty());
        auto* second = project.addMidiBar(track, 0);
        expect(second != nullptr);
        if (second == nullptr)
            return;
        second->getSequence().addNote(65, {}, te::BeatDuration::fromBeats(1), 95, 0, nullptr);
        const auto secondId = (juce::int64) second->itemID.getRawID();
        expectEquals(second->getMidiChannel().getChannelNumber(), 6);
        auto* partOne = engine.getExternalPartTrack(track, 1);
        auto* partSix = engine.getExternalPartTrack(track, 6);
        expect(partOne != nullptr && partOne->getClips().contains(first)
               && partOne->getOutput().getDestinationTrack() == host);
        expect(partSix != nullptr && partSix->getClips().contains(second)
               && partSix->getOutput().getDestinationTrack() == host);
        expect(project.getArrangement().findClip(firstId) == nullptr);
        expect(project.getArrangement().findClip(secondId) != nullptr);

        engine.setExternalChannel(track, 1);
        project.refreshExternalParts();
        expect(project.getArrangement().findClip(firstId) != nullptr);
        expect(project.getArrangement().findClip(secondId) == nullptr);
        expectEquals(first->getSequence().getNumNotes(), 1);
        expectEquals(second->getSequence().getNumNotes(), 1);

        beginTest("The external piano roll switches clips and opens its part pages");
        {
            PianoRoll roll(engine, project);
            roll.setSize(940, 312);
            roll.setExternalTrack(track);
            expectEquals(roll.getClipId(), firstId);

            juce::ComboBox* selector = nullptr;
            juce::TextButton* mixer = nullptr;
            juce::TextButton* patches = nullptr;
            juce::TextButton* arranger = nullptr;
            for (auto* child : roll.getChildren())
            {
                if (auto* box = dynamic_cast<juce::ComboBox*>(child); box != nullptr && box->getText() == "MIDI 1")
                    selector = box;
                if (auto* button = dynamic_cast<juce::TextButton*>(child))
                {
                    if (button->getButtonText() == "MIDI Mixer") mixer = button;
                    if (button->getButtonText() == "Patches") patches = button;
                    if (button->getButtonText() == "Arranger") arranger = button;
                }
            }
            expect(selector != nullptr && mixer != nullptr && patches != nullptr);
            if (selector != nullptr)
            {
                selector->setSelectedId(6, juce::sendNotificationSync);
                expectEquals(roll.getClipId(), secondId);
                selector->setSelectedId(1, juce::sendNotificationSync);
                expectEquals(roll.getClipId(), firstId);
            }
            if (mixer != nullptr && patches != nullptr)
            {
                mixer->onClick();
                expect(roll.createComponentSnapshot(roll.getLocalBounds()).isValid());
                // The global CC switch keeps all channel meters live in both layouts.
                juce::TextButton* cc = nullptr;
                int meters = 0, controllers = 0, faders = 0;
                const auto inspect = [&](auto&& visit, juce::Component& parent) -> void
                {
                    for (auto* child : parent.getChildren())
                    {
                        if (!child->isVisible())
                            continue;
                        if (auto* button = dynamic_cast<juce::TextButton*>(child); button && button->getButtonText() == "CC")
                            cc = button;
                        if (child->getName() == "MIDI velocity" && !child->getBounds().isEmpty())
                            ++meters;
                        if (auto* slider = dynamic_cast<juce::Slider*>(child))
                        {
                            if (slider->getMinimum() == -1 && slider->getMaximum() == 127)
                                ++controllers;
                            if (slider->getSliderStyle() == juce::Slider::LinearVertical)
                                ++faders;
                        }
                        visit(visit, *child);
                    }
                };
                const auto checkView = [&](bool showingCC)
                {
                    meters = controllers = faders = 0;
                    inspect(inspect, roll);
                    expectEquals(meters, 16);
                    expectEquals(controllers, showingCC ? 112 : 0);
                    expectEquals(faders, showingCC ? 0 : 16);
                };
                checkView(false);
                expect(cc != nullptr);
                if (cc != nullptr)
                {
                    cc->setToggleState(true, juce::sendNotificationSync);
                    checkView(true);
                    expect(roll.createComponentSnapshot(roll.getLocalBounds()).isValid());
                    cc->setToggleState(false, juce::sendNotificationSync);
                    checkView(false);
                }
                patches->onClick();
                expect(roll.createComponentSnapshot(roll.getLocalBounds()).isValid());
            }
            expect(arranger != nullptr);
            if (arranger != nullptr)
            {
                arranger->onClick();
                expect(roll.createComponentSnapshot(roll.getLocalBounds()).isValid());
                auto* channels = roll.getExternalArranger();
                expect(channels != nullptr, "the arranger page shows the channel lanes");
                if (channels != nullptr)
                {
                    const auto click = [&](juce::Component& target, juce::Point<int> at, bool twice = false)
                    {
                        const auto point = at.toFloat();
                        const auto now = juce::Time::getCurrentTime();
                        const juce::MouseEvent event(juce::Desktop::getInstance().getMainMouseSource(), point,
                            juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier), 0, 0, 0, 0, 0,
                            &target, &target, now, point, now, twice ? 2 : 1, false);
                        if (twice)
                            target.mouseDoubleClick(event);
                        else
                        {
                            target.mouseDown(event);
                            target.mouseUp(event.withNewPosition(point));
                        }
                    };
                    const int rowHeight = channels->getRowHeight();
                    auto& lanes = channels->getLanes();

                    // A row header selects its channel; R arms it without changing the selection.
                    expect(16 * rowHeight > lanes.getHeight(), "taller rows than fit scroll");
                    click(*channels, { 20, lanes.getY() + 7 * rowHeight + rowHeight / 2 });
                    expectEquals(engine.getExternalChannel(track), 8);
                    click(*channels, channels->armButton(3).getCentre());
                    expect(engine.getExternalPart(track, 3).armed, "R arms channel 3");
                    expect(engine.audioTracksArmedWithMidi().isEmpty(), "MIDI alone needs no warning");
                    engine.getTrack(0).armed = true;
                    expectEquals(engine.audioTracksArmedWithMidi().size(), 1, "unselected armed channel and audio");
                    expectEquals(engine.getExternalChannel(track), 8);
                    click(*channels, channels->armButton(5).getCentre());
                    expect(engine.getExternalPart(track, 3).armed && engine.getExternalPart(track, 5).armed,
                           "several channels can be armed at once");
                    click(*channels, channels->armButton(3).getCentre());
                    click(*channels, channels->armButton(5).getCentre());
                    expect(!engine.getExternalPart(track, 3).armed && !engine.getExternalPart(track, 5).armed);

                    expect(engine.audioTracksArmedWithMidi().isEmpty(), "audio alone needs no warning");
                    engine.getTrack(0).armed = false;

                    // Both channels' clips are there, each on its own lane.
                    int lane = -1;
                    expect(project.getExternalLanes(track).findClip(firstId, &lane) != nullptr);
                    expectEquals(lane, 0);
                    expect(project.getExternalLanes(track).findClip(secondId, &lane) != nullptr);
                    expectEquals(lane, 5);

                    // Double-clicking a clip on another channel opens its notes on that channel.
                    const auto& view = channels->getView();
                    const auto* second = project.getExternalLanes(track).findClip(secondId);
                    const int x = juce::roundToInt(view.xFor(second->start + second->length / 2));
                    click(lanes, { x, 5 * rowHeight + rowHeight / 2 }, true);
                    expectEquals(engine.getExternalChannel(track), 6);
                    expectEquals(roll.getClipId(), secondId);
                    expect(roll.getExternalArranger() == nullptr, "back on the notes page");
                    arranger->onClick();

                    // Double-clicking an empty lane adds a one-bar clip on that channel.
                    const int emptyX = juce::roundToInt(view.xFor(engine.getSamplesPerBar() * 3 + 10));
                    click(lanes, { emptyX, 9 * rowHeight + rowHeight / 2 }, true);
                    expectEquals(engine.getExternalPartTrack(track, 10)->getClips().size(), 1);
                    if (auto* added = dynamic_cast<te::MidiClip*>(engine.getExternalPartTrack(track, 10)->getClips().getFirst()))
                        expectEquals(added->getMidiChannel().getChannelNumber(), 10);
                    expect(project.undo());
                    expect(engine.getExternalPartTrack(track, 10)->getClips().isEmpty());
                    engine.setExternalChannel(track, 1);
                    project.refreshExternalParts();
                }
            }
        }

        beginTest("Channel lanes edit the arrangement's clips in place, one undo step each");
        const auto bar = engine.getSamplesPerBar();
        auto* partSixteen = engine.getExternalPartTrack(track, 16);
        expect(partSixteen != nullptr && partSixteen->getClips().isEmpty());
        expect(project.performExternal(track, [&](Arrangement& a) { return a.moveClip(firstId, 15, 2 * bar); }));
        expect(partOne->getClips().isEmpty());
        expectEquals(partSixteen->getClips().size(), 1);
        if (auto* moved = project.getMidiClip(firstId))
        {
            expect(moved->getTrack() == partSixteen);
            expectEquals(moved->getMidiChannel().getChannelNumber(), 16, "a clip moved to another lane plays on its channel");
            expectEquals(moved->getSequence().getNumNotes(), 1);
            expectEquals(engine.toSamples(moved->getPosition().getStart()), 2 * bar);
        }
        else
            expect(false, "the moved clip keeps its id");
        expect(project.getArrangement().findClip(firstId) == nullptr, "the main lane shows the selected channel");
        expect(project.undo());
        expectEquals(partOne->getClips().size(), 1);
        expect(partSixteen->getClips().isEmpty());
        expect(project.getArrangement().findClip(firstId) != nullptr);
        expectEquals(project.getMidiClip(firstId)->getMidiChannel().getChannelNumber(), 1);

        beginTest("Channel lanes split, trim, join, paste and add clips on any channel");
        expect(project.performExternal(track, [&](Arrangement& a) { return a.splitClip(secondId, bar / 2); }));
        expectEquals(partSix->getClips().size(), 2);
        std::set<juce::int64> halves;
        for (const auto& c : project.getExternalLanes(track).tracks[5])
            halves.insert(c.id);
        expectEquals((int) halves.size(), 2);
        const auto joined = project.joinExternalClips(track, halves);
        expectEquals((int) joined.size(), 1);
        expectEquals(partSix->getClips().size(), 1);
        if (auto* whole = joined.empty() ? nullptr : project.getMidiClip(*joined.begin()))
        {
            expectEquals(whole->getMidiChannel().getChannelNumber(), 6);
            expectEquals(whole->getSequence().getNumNotes(), 1);
            expectEquals(engine.toSamples(whole->getPosition().getLength()), bar);
        }
        expect(project.undo());
        expectEquals(partSix->getClips().size(), 2, "undoing the join brings back both halves");
        expect(project.undo());
        expectEquals(partSix->getClips().size(), 1, "undoing the split brings back the clip");
        expect(project.getMidiClip(secondId) != nullptr);

        expect(project.performExternal(track, [&](Arrangement& a) { return a.trimEnd(secondId, bar / 4); }));
        expectEquals(engine.toSamples(project.getMidiClip(secondId)->getPosition().getLength()), bar / 4);
        expect(project.undo());

        const auto copied = project.getExternalLanes(track).copyClips({ firstId });
        expect(project.performExternal(track, [&](Arrangement& a) { return !a.pasteToLanes(copied, 15, 4 * bar).empty(); }));
        expectEquals(partOne->getClips().size(), 1, "the original stays");
        expectEquals(partSixteen->getClips().size(), 1);
        if (auto* pasted = dynamic_cast<te::MidiClip*>(partSixteen->getClips().getFirst()))
        {
            expectEquals(pasted->getMidiChannel().getChannelNumber(), 16);
            expectEquals(pasted->getSequence().getNumNotes(), 1);
            expect((juce::int64) pasted->itemID.getRawID() != firstId);
        }
        const auto made = project.createExternalClip(track, 3, 8 * bar, bar);
        expect(made != 0);
        if (auto* empty = project.getMidiClip(made))
        {
            expectEquals(empty->getMidiChannel().getChannelNumber(), 3);
            expect(empty->getTrack() == engine.getExternalPartTrack(track, 3));
        }
        expect(project.undo());
        expect(project.undo());
        expect(partSixteen->getClips().isEmpty());
        expect(engine.getExternalPartTrack(track, 3)->getClips().isEmpty());

        beginTest("An armed channel listens for input when it isn't the selected one");
        {
            auto part = engine.getExternalPart(track, 9);
            part.armed = true;
            engine.setExternalPart(track, 9, part);
            juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
            engine.syncNow();
            bool found = false;
            for (const auto& device : devices.getMidiInDevices())
                found = found || device->getName() == "Hachi Studio External 3 Channel 9";
            expect(found, "channel 9 has its own input while armed");
            part.armed = false;
            engine.setExternalPart(track, 9, part);
        }

        beginTest("Selected-channel recording remaps, incoming-channel mode arms separate input targets");
        auto settings = engine.getExternalPart(track, 6);
        settings.armed = true;
        settings.replace = true;
        settings.controls.sendPatch = true;
        settings.controls.msb = 3;
        settings.controls.lsb = 11;
        settings.controls.program = 42;
        settings.controls.volume = 82;
        settings.controls.extras[3] = 37;   // cutoff
        engine.setExternalPart(track, 6, settings);
        engine.setExternalChannel(track, 6);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        engine.syncNow();
        const auto getInput = [&](int channel) -> te::MidiInputDevice*
        {
            for (const auto& device : devices.getMidiInDevices())
                if (device->getName() == "Hachi Studio External 3 Channel " + juce::String(channel))
                    return device.get();
            return nullptr;
        };
        const auto verifyTarget = [&]
        {
            auto* lane = engine.getExternalPartTrack(track, 6);
            for (auto* input : project.getEdit().getAllInputDevices())
                if (&input->getInputDevice() == getInput(6) && input->getTargets().contains(lane->itemID))
                    return input->isRecordingEnabled(lane->itemID);
            return false;
        };
        if (auto* input = getInput(6))
        {
            expectEquals(input->getChannelToUse().getChannelNumber(), 6);
            expect(input->isChannelAllowed(1) && input->isChannelAllowed(6));
            expect(input->replaceExistingClips && !input->mergeRecordings);
            expect(verifyTarget());
        }
        else
            expect(false, "Part 6 has its own input");

        engine.setRecordsByIncomingChannel(track, true);
        engine.setExternalChannel(track, 1);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(300);
        engine.syncNow();
        if (auto* input = getInput(6))
        {
            expect(!input->isChannelAllowed(1) && input->isChannelAllowed(6));
            expect(verifyTarget(), "The armed part remains active when the visible part changes");
        }
        else
            expect(false, "Part 6 remains available");

        beginTest("Two armed parts record simultaneous MIDI on their own channels");
        const auto dir = juce::File::createTempFile("hachi-external-midi");
        juce::String error;
        auto oneSettings = engine.getExternalPart(track, 1);
        oneSettings.armed = true;
        engine.setExternalPart(track, 1, oneSettings);
        engine.countInOn = false;
        const auto start = 2 * engine.getSamplesPerBar();
        engine.setPosition(start);
        auto* partOneInput = getInput(1);
        auto* partSixInput = getInput(6);
        expect(partOneInput != nullptr && partSixInput != nullptr);
        if (partOneInput != nullptr && partSixInput != nullptr && engine.record(dir.getChildFile("Audio"), error))
        {
            juce::AudioBuffer<float> audio(2, audioSettings.blockSize);
            juce::MidiBuffer midi;
            const auto process = [&](int blocks)
            {
                for (int i = 0; i < blocks; ++i)
                {
                    audio.clear();
                    io.processBlock(audio, midi);
                }
            };
            const auto note = [](te::MidiInputDevice& input, int channel, int number, bool on)
            {
                input.handleIncomingMidiMessage(on ? juce::MidiMessage::noteOn(channel, number, (juce::uint8) 100)
                                                   : juce::MidiMessage::noteOff(channel, number), input.getMPESourceID());
            };
            process(32);
            note(*partOneInput, 1, 72, true);
            note(*partSixInput, 6, 78, true);
            note(*partSixInput, 1, 80, true);
            process(96);
            note(*partOneInput, 1, 72, false);
            note(*partSixInput, 6, 78, false);
            note(*partSixInput, 1, 80, false);
            process(32);
            engine.stop();
            juce::MessageManager::getInstance()->runDispatchLoopUntil(120);
            for (const auto& [channel, pitch] : std::array { std::pair { 1, 72 }, std::pair { 6, 78 } })
            {
                auto* lane = engine.getExternalPartTrack(track, channel);
                te::MidiClip* recorded = nullptr;
                for (auto* clip : lane->getClips())
                    if (clip->getPosition().getStart() >= engine.toTime(start - audioSettings.blockSize))
                        recorded = dynamic_cast<te::MidiClip*>(clip);
                expect(recorded != nullptr, "Part " + juce::String(channel) + " recorded a clip");
                if (recorded != nullptr)
                {
                    expectEquals(recorded->getMidiChannel().getChannelNumber(), channel);
                    const auto& notes = recorded->getSequence().getNotes();
                    expectEquals(notes.size(), 1);
                    if (!notes.isEmpty())
                        expectEquals(notes[0]->getNoteNumber(), pitch);
                }
            }
        }
        else
            expect(false, error);

        beginTest("Part notes and mixer settings survive a project save and reopen");
        expect(project.saveAs(dir, error), error);
        expect(project.load(dir, error), error);
        expect(engine.isExternalTrack(track));
        expect(engine.recordsByIncomingChannel(track));
        expectEquals(engine.getExternalPart(track, 6).controls.program, 42);
        expectEquals(engine.getExternalPart(track, 6).controls.volume, 82);
        expectEquals(engine.getExternalPart(track, 6).controls.extras[3], 37);
        expectEquals(engine.getExternalPart(track, 6).controls.extras[0], -1, "an untouched controller stays unsent");
        expect(project.getMidiClip(firstId) != nullptr && project.getMidiClip(secondId) != nullptr);
        engine.setExternalChannel(track, 1);
        project.refreshExternalParts();
        expectEquals(project.getExternalLanes(track).laneCount(), AudioEngine::kExternalParts);
        expect(project.getExternalLanes(track).findClip(secondId) != nullptr, "every channel's clips reopen");
        beginTest("Populated external tracks convert to MIDI or audio with undoable clip removal");
        engine.setExternalChannel(track, 1);
        const auto midiPlan = engine.planExternalConversion(track, true);
        expectEquals(midiPlan.keepChannel, 1);
        expect(midiPlan.keptClips > 0 && midiPlan.discardedClips > 0);
        expect(!engine.convertExternalTrack(track, true, false), "Clip removal requires confirmation");
        expect(engine.convertExternalTrack(track, true, true));
        project.refreshExternalParts();
        expect(engine.isTrackMidi(track) && !engine.isExternalTrack(track));
        expect(project.getArrangement().findClip(firstId) != nullptr);
        expect(project.getMidiClip(secondId) == nullptr);
        expect(project.undo());
        expect(engine.isExternalTrack(track));
        expect(project.getMidiClip(firstId) != nullptr && project.getMidiClip(secondId) != nullptr);

        const auto audioPlan = engine.planExternalConversion(track, false);
        expectEquals(audioPlan.discardedClips, midiPlan.keptClips + midiPlan.discardedClips);
        expect(!engine.convertExternalTrack(track, false, false), "Clip removal requires confirmation");
        expect(engine.convertExternalTrack(track, false, true));
        project.refreshExternalParts();
        expect(!engine.isTrackMidi(track) && !engine.isExternalTrack(track));
        expect(project.getMidiClip(firstId) == nullptr && project.getMidiClip(secondId) == nullptr);
        expect(project.undo());
        expect(engine.isExternalTrack(track));
        expect(project.getMidiClip(firstId) != nullptr && project.getMidiClip(secondId) != nullptr);
        dir.deleteRecursively();
    }
};

static ExternalMidiTests externalMidiTests;

class MidiAssignTests : public juce::UnitTest
{
public:
    MidiAssignTests() : juce::UnitTest("MidiAssign", "hachi") {}

    void runTest() override
    {
        auto dir = juce::File::createTempFile("hachi-assign");
        dir.createDirectory();
        AudioEngine engine;
        {
            Project project(engine);
            juce::String error;

            beginTest("An assigned controller moves its parameter");
            auto targets = engine.getAutomationTargets(3);
            te::AutomatableParameter* lowCut = nullptr;
            te::AutomatableParameter* pan = nullptr;
            for (auto& target : targets)
            {
                if (target.name == "Low Cut") lowCut = target.param;
                if (target.name == "Pan") pan = target.param;
            }
            expect(lowCut != nullptr && pan != nullptr);
            if (lowCut == nullptr || pan == nullptr)
                return;
            const auto lowCutKey = AudioEngine::parameterKey(*lowCut), panKey = AudioEngine::parameterKey(*pan);

            expect(engine.findParameter(lowCutKey) == lowCut, "found by key on any track");
            engine.assignMidi(lowCutKey, 1, 74);
            engine.handleController(1, 74, 127);
            expectWithinAbsoluteError(lowCut->getCurrentNormalisedValue(), 1.0f, 0.001f);
            engine.handleController(1, 74, 0);
            expectWithinAbsoluteError(lowCut->getCurrentNormalisedValue(), 0.0f, 0.001f);
            engine.handleController(2, 74, 127);
            expectWithinAbsoluteError(lowCut->getCurrentNormalisedValue(), 0.0f, 0.001f, "another channel does nothing");

            beginTest("A controller moves one parameter, and a parameter follows one controller");
            engine.assignMidi(panKey, 1, 74);   // takes CC 74 from the low cut
            expect(!engine.getMidiAssignment(lowCutKey).has_value());
            expectEquals(engine.getMidiAssignment(panKey)->controller, 74);
            engine.assignMidi(panKey, 1, 10);   // moves pan to CC 10
            expectEquals((int) engine.getMidiAssignments().size(), 1);
            expectEquals(engine.getMidiAssignment(panKey)->controller, 10);

            beginTest("Assigning is undoable");
            expect(project.undo());
            expectEquals(engine.getMidiAssignment(panKey)->controller, 74, "back on CC 74");

            beginTest("Write begins on the first CC during playback and returns to Read on Stop");
            engine.setLane(3, 0, panKey);
            engine.setMidiLaneArmed(3, 0, true);
            expect(engine.isMidiLaneArmed(panKey));
            engine.handleController(1, 74, 64);
            expect(!pan->hasAutomationPoints(), "a CC while stopped creates no automation");
            engine.setPosition(engine.toSamples(te::TimePosition::fromSeconds(0.25)));
            engine.play();
            expect(engine.getState() == AudioEngine::State::Playing);
            expect(!engine.getMidiWritePreview(panKey));
            engine.handleController(1, 74, 127);
            expect(engine.getMidiWritePreview(panKey).has_value());
            project.getEdit().getTransport().setPosition(te::TimePosition::fromSeconds(0.75));
            engine.syncNow();
            engine.stop();
            expect(!engine.isMidiLaneArmed(panKey));
            expect(pan->hasAutomationPoints());
            expectWithinAbsoluteError(pan->getCurve().getValueAt(te::TimePosition::fromSeconds(0.5), 0.f),
                                      pan->getValueRange().getEnd(), 0.001f);
            expect(project.undo());
            expect(!pan->hasAutomationPoints());

            beginTest("Touch finishes after idle and stays armed for the next gesture");
            engine.assignMidi(panKey, 1, 74, AudioEngine::MidiWriteMode::Touch);
            engine.setMidiLaneArmed(3, 0, true);
            engine.setPosition(engine.toSamples(te::TimePosition::fromSeconds(0.25)));
            engine.play();
            engine.handleController(1, 74, 0);
            expect(engine.getMidiWritePreview(panKey).has_value());
            project.getEdit().getTransport().setPosition(te::TimePosition::fromSeconds(0.5));
            juce::Thread::sleep(360);
            engine.syncNow();
            expect(!engine.getMidiWritePreview(panKey), "the current gesture is committed");
            expect(engine.isMidiLaneArmed(panKey), "the lane stays in Write");
            engine.handleController(1, 74, 127);
            expect(engine.getMidiWritePreview(panKey).has_value(), "the next CC starts a pass");
            engine.setMidiLaneArmed(3, 0, false);
            expect(!engine.getMidiWritePreview(panKey));
            expect(!engine.isMidiLaneArmed(panKey));
            engine.stop();
            engine.assignMidi(panKey, 1, 74);

            beginTest("Assignments are saved with the project");
            engine.assignMidi(lowCutKey, 5, 20, AudioEngine::MidiWriteMode::Touch);
            auto folder = dir.getChildFile("Assigned");
            expect(project.saveAs(folder, error), error);
            project.newProject();
            expect(engine.getMidiAssignments().empty(), "a new project has none");
            expect(project.load(folder, error), error);
            expectEquals((int) engine.getMidiAssignments().size(), 2);
            expect(engine.getMidiAssignment(lowCutKey)->writeMode == AudioEngine::MidiWriteMode::Touch);
            expect(engine.getMidiAssignment(panKey)->writeMode == AudioEngine::MidiWriteMode::Latch);
            auto* reloaded = engine.findParameter(lowCutKey);
            expect(reloaded != nullptr, "the key still finds the parameter");
            engine.handleController(5, 20, 127);
            if (reloaded != nullptr)
                expectWithinAbsoluteError(reloaded->getCurrentNormalisedValue(), 1.0f, 0.001f);

            beginTest("Removing an assignment");
            engine.removeMidiAssignment(lowCutKey);
            expect(!engine.getMidiAssignment(lowCutKey).has_value());
            expectEquals((int) engine.getMidiAssignments().size(), 1);
        }
        dir.deleteRecursively();
    }
};

class RecordingPreviewTests : public juce::UnitTest
{
public:
    RecordingPreviewTests() : UnitTest("Recording waveform", "hachi") {}

    void runTest() override
    {
        beginTest("A metronome transient stays at its beat as later blocks arrive");
        constexpr int beat = 24000, length = 49152, samplesPerPixel = 64;
        juce::AudioBuffer<float> audio(1, length);
        audio.clear();
        for (int i = 0; i < 96; ++i)
            audio.setSample(0, beat + i, i % 2 ? 1.0f : -1.0f);

        juce::AudioFormatManager formats;
        juce::AudioThumbnailCache cache(4);
        AudioUIBehaviour behaviour;
        for (int block : { 64, 127, 128, 512 })
        {
            auto thumb = behaviour.createAudioThumbnail(1024, formats, cache);
            thumb->reset(1, 48000, 0);
            for (int p = 0; p < length; p += block)
            {
                const int count = juce::jmin(block, length - p);
                thumb->addBlock(p, audio, p, count);
                expect(thumb->getNumSamplesFinished() <= p + count);
            }
            expectEquals(thumb->getNumSamplesFinished(), (juce::int64) length);
            juce::Image image(juce::Image::ARGB, length / samplesPerPixel, 100, true);
            juce::Graphics graphics(image);
            graphics.setColour(juce::Colours::white);
            thumb->drawChannels(graphics, image.getBounds(), 0, length / 48000.0, 1.0f);
            int first = -1, last = -1;
            for (int x = 0; x < image.getWidth(); ++x)
                if (image.getPixelAt(x, 10).getAlpha() > 32)
                {
                    if (first < 0)
                        first = x;
                    last = x;
                }
            expectEquals(first, beat / samplesPerPixel);
            expectEquals(last, (beat + 95) / samplesPerPixel);
        }
    }
};

class RecordingWriterTests : public juce::UnitTest
{
public:
    RecordingWriterTests() : UnitTest("Recording writer", "hachi") {}

    void runTest() override
    {
        beginTest("Sampler capture preserves frames while the message thread is busy");
        {
            AudioEngine engine;
            auto& devices = engine.getTracktion().getDeviceManager();
            auto& hosted = devices.getHostedAudioDeviceInterface();
            te::HostedAudioDeviceInterface::Parameters settings;
            settings.sampleRate = 48000;
            settings.blockSize = 256;
            hosted.initialise(settings);
            hosted.prepareToPlay(settings.sampleRate, settings.blockSize);
            devices.dispatchPendingUpdates();
            juce::AudioBuffer<float> block(2, settings.blockSize);
            juce::MidiBuffer midi;
            block.clear();
            hosted.processBlock(block, midi);

            InputRecorder capture(devices);
            capture.start(0, 2, 4.0);
            const int frames = 560 * settings.blockSize;
            for (int position = 0; position < frames; position += settings.blockSize)
            {
                for (int i = 0; i < settings.blockSize; ++i)
                {
                    const float value = 0.25f + (float) ((position + i) % 97) / 512.0f;
                    block.setSample(0, i, value);
                    block.setSample(1, i, -value);
                }
                hosted.processBlock(block, midi);
            }
            auto sample = capture.stop("Test take");
            expect(sample != nullptr);
            if (sample != nullptr)
            {
                expectEquals(sample->audio.getNumSamples(), frames);
                expectEquals(sample->rate, settings.sampleRate);
                bool continuous = true;
                for (int i = 0; i < sample->audio.getNumSamples(); ++i)
                {
                    const float expected = 0.25f + (float) (i % 97) / 512.0f;
                    continuous &= sample->audio.getSample(0, i) == expected
                               && sample->audio.getSample(1, i) == -expected;
                }
                expect(continuous, "both channels retain every frame");
            }
        }

        beginTest("Eight interleaved stereo takes preserve every sample and their live peaks");
        AudioEngine engine;
        auto& teEngine = engine.getTracktion();
        auto& thread = teEngine.getWaveInputRecordingThread();
        te::WaveInputRecordingThread::ScopedInitialiser recording(thread);
        juce::WavAudioFormat wav;
        std::array<std::unique_ptr<te::AudioFileWriter>, 8> writers;
        std::array<te::RecordingThumbnailManager::Thumbnail::Ptr, 8> thumbs;
        const int frames = 131072;
        juce::AudioBuffer<float> audio(2, frames);
        for (int sample = 0; sample < frames; ++sample)
        {
            const float value = (float) ((sample % 251) - 125) / 256.0f;
            audio.setSample(0, sample, value);
            audio.setSample(1, sample, -value);
        }

        for (size_t t = 0; t < writers.size(); ++t)
        {
            auto file = juce::File::createTempFile("take.wav");
            writers[t] = std::make_unique<te::AudioFileWriter>(te::AudioFile(teEngine, file),
                                                               &wav, 2, 48000, 24, juce::StringPairArray(), 0);
            expect(writers[t]->isOpen());
            thumbs[t] = teEngine.getRecordingThumbnailManager().getThumbnailFor(file);
            thumbs[t]->reset(2, 48000);
        }

        // More than two wraps even at the maximum ring capacity. Bound the
        // burst because this producer runs much faster than a device clock.
        constexpr int chunk = 31;
        for (int pos = 0; pos < frames; pos += chunk)
        {
            if (pos > 0 && pos % (8 * chunk) == 0)
                thread.waitForWriterToFinish(*writers.back());
            for (size_t t = 0; t < writers.size(); ++t)
                thread.addBlockToRecord(*writers[t], audio, pos, juce::jmin(chunk, frames - pos), thumbs[t]);
        }

        for (size_t t = 0; t < writers.size(); ++t)
        {
            thread.waitForWriterToFinish(*writers[t]);
            writers[t]->closeForWriting();
            expectEquals(thumbs[t]->thumb->getNumSamplesFinished(), (juce::int64) frames);
            auto file = thumbs[t]->file;
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
            expect(reader != nullptr);
            if (reader != nullptr)
            {
                expectEquals(reader->lengthInSamples, (juce::int64) frames);
                juce::AudioBuffer<float> result(2, frames);
                expect(reader->read(&result, 0, frames, 0, true, true));
                for (int ch = 0; ch < 2; ++ch)
                    expect(std::equal(audio.getReadPointer(ch), audio.getReadPointer(ch) + frames,
                                      result.getReadPointer(ch)), "WAV samples differ from input");
            }
            reader.reset();
            file.deleteFile();
        }
    }
};

static RecordingWriterTests recordingWriterTests;
static RecordingPreviewTests recordingPreviewTests;
class OverwriteTakeTests : public juce::UnitTest
{
public:
    OverwriteTakeTests() : UnitTest("Overwrite takes", "hachi") {}
    void runTest() override
    {
        beginTest("Overwriting a trimmed recording keeps the correct source times and both files");
        auto dir = juce::File::createTempFile("overwrites");
        dir.createDirectory();
        {
            AudioEngine engine;
            Project project(engine);
            const int sr = (int) engine.getSampleRate();
            juce::String setupError;
            expect(project.saveAs(dir.getChildFile("Original"), setupError), setupError);
            auto old = writeWav(dir.getChildFile("old.wav"), sr, sr * 6, 0.25f);
            auto fresh = writeWav(dir.getChildFile("new.wav"), sr, sr * 5, 0.75f);
            auto* track = engine.getAudioTrack(0);
            auto time = [](double s) { return te::TimePosition::fromSeconds(s); };
            auto first = track->insertWaveClip("old", old, {{time(1), time(4)}, engine.toDuration(sr)}, false);
            engine.capturePreviousTakes(*track);
            auto wave = track->insertWaveClip("new", fresh, {{time(2), time(7)}, {}}, true);
            engine.preservePreviousTakes(*wave);
            const auto id = (juce::int64) wave->itemID.getRawID();
            project.chooseTake(id, 1);
            auto find = [&] { return project.getArrangement().findClip(id); };
            expect(find() != nullptr);
            if (find() == nullptr) return;
            expect(find()->file == old);
            expectEquals(find()->sourceOffset, (juce::int64) sr * 2);
            expectEquals(find()->length, (juce::int64) sr * 2);
            expect(project.undo());
            expect(find()->file == fresh && find()->sourceOffset == 0);
            project.chooseTake(id, 1);
            juce::String error;
            auto song = dir.getChildFile("Song");
            expect(project.saveAs(song, error), error);
            first = nullptr;
            wave = nullptr;
            expect(project.load(song, error), error);
            if (find() == nullptr) { expect(false); return; }
            expectEquals(find()->activeTake, 1);
            project.chooseTake(id, 0);
            expectEquals(find()->sourceOffset, (juce::int64) 0);
            project.chooseTake(id, 1);
            expectEquals(find()->sourceOffset, (juce::int64) sr * 2);

            beginTest("History matches the precise track and time after deletion and Save As");
            expect(project.takesAt(0, 3 * sr).empty(), "attached takes are already in the clip picker");
            expect(project.perform([&](Arrangement& a) { return a.removeClip(id); }));
            auto copy = dir.getChildFile("Copy");
            expect(project.saveAs(copy, error), error);
            expect(project.load(copy, error), error);
            auto matches = project.takesAt(0, 3 * sr);
            expectEquals((int) matches.size(), 2);
            expect(project.takesAt(1, 3 * sr).empty());
            expect(project.takesAt(0, 2 * sr - 1).empty());
            expect(project.takesAt(0, 4 * sr).empty());
            bool restored = false;
            for (const auto& take : matches)
            {
                expect(take.file.isAChildOf(copy));
                expectEquals(take.start, (juce::int64) sr * 2);
                expectEquals(take.length, (juce::int64) sr * 2);
                if (take.sourceOffset != 2 * sr)
                    continue;
                restored = true;
                expect(!project.restoreTake(1, 3 * sr, take));
                expect(project.restoreTake(0, 3 * sr, take));
                expectEquals((int) project.takesAt(0, 3 * sr).size(), 1);
                expect(project.undo());
                expectEquals((int) project.takesAt(0, 3 * sr).size(), 2);
            }
            expect(restored, "the old recording retained its source offset");

            beginTest("Restore inside an occupied clip keeps adjacent audio and the displaced take");
            auto other = writeWav(dir.getChildFile("other.wav"), sr, sr, 0.5f);
            expect(project.importAudio(other, 0, 3 * sr, error), error);
            const auto choices = project.takesAt(0, 3 * sr);
            expectEquals((int) choices.size(), 2);
            if (!choices.empty())
            {
                expectEquals(choices.front().start, (juce::int64) 3 * sr);
                expectEquals(choices.front().length, (juce::int64) sr);
                expect(project.restoreTake(0, 3 * sr, choices.front()));
                const auto& lane = project.getArrangement().tracks[0];
                expectEquals((int) lane.size(), 3);
                if (lane.size() == 3)
                {
                    expectEquals(lane[1].takes.size(), 2);
                    expectEquals(lane[2].start, (juce::int64) 4 * sr);
                    expectEquals(lane[2].sourceOffset, (juce::int64) 2 * sr);
                }
                expect(project.undo());
                expectEquals((int) project.takesAt(0, 3 * sr).size(), 2);
            }
        }
        dir.deleteRecursively();
    }
};
static OverwriteTakeTests overwriteTakeTests;

class SongwritingTests : public juce::UnitTest
{
public:
    SongwritingTests() : UnitTest("Songwriting", "hachi") {}

    void runTest() override
    {
        auto dir = juce::File::createTempFile("songwriting");
        dir.createDirectory();
        {
            AudioEngine engine;
            Project project(engine);
            const auto sr = (int) engine.getSampleRate();
            juce::String error;
            auto song = dir.getChildFile("Song");
            beginTest("A fresh session is clean and tempo edits count before recording any clips");
            juce::MessageManager::getInstance()->runDispatchLoopUntil(600);
            expect(!project.isDirty());
            {
                const int last = kNumTracks - 1;
                expect(dynamic_cast<DrumSampler*>(engine.getInstrument(last)) != nullptr, "the last track starts with a Drum Sampler");
                expect(engine.getTrack(last).midi.load() && engine.getTrack(last).name == "Drums");
                expect(engine.getAudioTrack(last)->state.getProperty("hachiMidi", false), "the track itself is a MIDI track");
                expect(engine.getInstrument(0) == nullptr && !engine.getTrack(0).midi.load(), "the others are audio tracks");
                expect(!project.canUndo(), "the Drum Sampler isn't an undo step");
            }
            engine.bpm = 96;
            engine.syncNow();
            expect(project.isDirty() && project.getArrangement().isEmpty());
            beginTest("Save As preserves different recordings with the same name, including alternate takes");
            expect(project.prepareFolder(error), error);
            auto source = dir.getChildFile("sources");
            source.createDirectory();
            auto file1 = writeWav(source.getChildFile("vocal.wav"), sr, sr * 5, 0.25f);
            auto file2 = writeWav(dir.getChildFile("vocal.wav"), sr, sr * 5, 0.75f);
            song.getChildFile("Audio").createDirectory();
            auto existing = writeWav(song.getChildFile("Audio/vocal.wav"), sr, sr, 0.5f);
            auto time = [](double s) { return te::TimePosition::fromSeconds(s); };
            auto* track = engine.getAudioTrack(0);
            auto wave = track->insertWaveClip("vocal", file1, { { time(0), time(5) }, {} }, false);
            wave->addTake(file1);
            wave->addTake(file2);
            engine.keepLastFullPass(*wave);
            auto id = (juce::int64) wave->itemID.getRawID();
            project.chooseTake(id, 0);
            expect(project.saveAs(song, error), error);
            wave = nullptr;
            source.deleteRecursively();
            file2.deleteFile();
            expect(project.load(song, error), error);
            auto find = [&]() { return project.getArrangement().findClip(id); };
            expect(find() != nullptr);
            if (!find()) return;
            expectEquals(find()->takes.size(), 2);
            expectWithinAbsoluteError(ClipOperationTests::sampleAt(existing, 0), 0.5f, 0.001f);
            expectWithinAbsoluteError(ClipOperationTests::sampleAt(find()->file, 0), 0.25f, 0.001f);
            project.chooseTake(id, 1);
            expectWithinAbsoluteError(ClipOperationTests::sampleAt(find()->file, 0), 0.75f, 0.001f);
            expect(project.undo());
            expectWithinAbsoluteError(ClipOperationTests::sampleAt(find()->file, 0), 0.25f, 0.001f);

            beginTest("Duplicate a named range with crossing clips, a rest, and track automation in one undo step");
            project.addSection("Verse", {time(1), time(3)});
            project.addSection("Chorus", {time(3), time(5)});
            project.createMidiClip(1, sr, sr);
            auto* param = engine.getAudioTrack(0)->getVolumePlugin()->volParam.get();
            auto& curve = param->getCurve();
            auto* um = &project.getEdit().getUndoManager();
            curve.addPoint(time(1.5), 0.25f, 0, um);
            curve.addPoint(time(2.5), 0.75f, 0, um);
            auto& masterCurve = project.getEdit().getMasterVolumePlugin()->volParam->getCurve();
            masterCurve.addPoint(time(1.5), 0.5f, 0, um);
            masterCurve.addPoint(time(2.5), 0.125f, 0, um);
            auto* sections = project.getEdit().getArrangerTrack();
            project.duplicateSection(*dynamic_cast<te::ArrangerClip*>(sections->getClips().getFirst()));
            expectEquals(sections->getClips().size(), 3);
            int labelsAtExpectedPosition = 0;
            for (auto* label : sections->getClips())
            {
                const auto start = engine.toSamples(label->getPosition().getStart());
                if ((label->getName() == "Chorus" && start == sr * 5)
                     || (label->getName() == "Verse" && (start == sr || start == sr * 3)))
                    ++labelsAtExpectedPosition;
            }
            expectEquals(labelsAtExpectedPosition, 3);
            const auto& lane = project.getArrangement().tracks[0];
            expectEquals((int) lane.size(), 4);
            if (lane.size() == 4)
            {
                expectEquals(lane[2].start, (juce::int64) sr * 3);
                expectEquals(lane[2].sourceOffset, (juce::int64) sr);
                expectEquals(lane[3].start, (juce::int64) sr * 5);
            }
            const auto& midi = project.getArrangement().tracks[1];
            expectEquals((int) midi.size(), 2);
            if (midi.size() == 2)
                expectEquals(midi[1].end(), (juce::int64) sr * 4);
            expectWithinAbsoluteError(masterCurve.getValueAt(time(4.5), 0), 0.125f, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(3.5), 0), 0.25f, 0.001f);
            expectWithinAbsoluteError(curve.getValueAt(time(4.5), 0), 0.75f, 0.001f);
            expect(project.undo());
            expectEquals(sections->getClips().size(), 2);
            expectEquals((int) project.getArrangement().tracks[0].size(), 1);
            expectEquals(curve.getNumPoints(), 2);
            expect(project.save(error), error);
            expect(project.load(song, error), error);
            expectEquals(project.getEdit().getArrangerTrack()->getClips().getFirst()->getName(), juce::String("Verse"));

            beginTest("A copied section inserts or pastes anywhere, cutting the clips at its edges");
            sections = project.getEdit().getArrangerTrack();
            te::ArrangerClip* verse = nullptr;
            for (auto* label : sections->getClips())
                if (label->getName() == "Verse")
                    verse = dynamic_cast<te::ArrangerClip*>(label);
            expect(verse != nullptr);
            if (verse == nullptr) return;
            const auto copy = project.copySection(*verse);   // 1 s to 3 s: part of the 0-5 s wave, the 1-2 s MIDI clip
            expectEquals((int) copy->clips.size(), 2);
            expectEquals(project.getArrangement().tracks[1].front().start, (juce::int64) sr);

            project.pasteSection(*copy, time(6), true);
            const auto& audio = project.getArrangement().tracks[0];
            expectEquals((int) audio.size(), 2);
            if (audio.size() == 2)
            {
                expectEquals(audio[1].start, (juce::int64) sr * 6);
                expectEquals(audio[1].end(), (juce::int64) sr * 8);
                expectEquals(audio[1].sourceOffset, (juce::int64) sr, "the copy starts where the section did in the audio");
            }
            const auto& notes = project.getArrangement().tracks[1];
            expectEquals((int) notes.size(), 2);
            if (notes.size() == 2)
                expectEquals(notes[1].start, (juce::int64) sr * 6);
            expectEquals(sections->getClips().size(), 3);
            expect(project.undo(), "one undo step");
            expectEquals((int) project.getArrangement().tracks[0].size(), 1);
            expectEquals(sections->getClips().size(), 2);

            // Inserting inside the wave splits it and moves the rest later.
            project.pasteSection(*copy, time(4), true);
            expectEquals((int) audio.size(), 3);
            if (audio.size() == 3)
            {
                expectEquals(audio[0].end(), (juce::int64) sr * 4);
                expectEquals(audio[1].start, (juce::int64) sr * 4);
                expectEquals(audio[1].sourceOffset, (juce::int64) sr);
                expectEquals(audio[2].start, (juce::int64) sr * 6);
                expectEquals(audio[2].sourceOffset, (juce::int64) sr * 4);
            }
            expect(project.undo());

            // Pasting over the chorus replaces its clips and its label.
            project.pasteSection(*copy, time(3), false);
            expectEquals((int) audio.size(), 2);
            if (audio.size() == 2)
            {
                expectEquals(audio[0].end(), (juce::int64) sr * 3);
                expectEquals(audio[1].start, (juce::int64) sr * 3);
                expectEquals(audio[1].end(), (juce::int64) sr * 5);
                expectEquals(audio[1].sourceOffset, (juce::int64) sr);
            }
            int verses = 0;
            for (auto* label : sections->getClips())
                verses += label->getName() == "Verse" ? 1 : 0;
            expectEquals(sections->getClips().size(), 2);
            expectEquals(verses, 2);
            expect(project.undo());
        }
        dir.deleteRecursively();
        beginTest("Chord and lyric entries follow beats, copy with sections, and survive reopening");
        {
            AudioEngine engine;
            Project project(engine);
            using Entry = Project::SongEntry;
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            auto& tempo = project.getEdit().tempoSequence;
            project.setSongNote(Entry::Chord, beat(0), "Am7");
            project.setSongNote(Entry::Lyric, beat(1), "First line\nSecond line");
            project.setSongNote(Entry::Chord, beat(4), "G/B");
            expect(project.addSection("Verse", { tempo.toTime(beat(0)), tempo.toTime(beat(4)) }).wasOk());
            auto* section = dynamic_cast<te::ArrangerClip*>(project.getEdit().getArrangerTrack()->getClips().getFirst());
            expect(section != nullptr);
            if (section != nullptr)
                project.duplicateSection(*section);
            auto chords = project.songNotes(Entry::Chord);
            expectEquals((int) chords.size(), 3);
            if (chords.size() == 3)
            {
                expectEquals(chords[1].text, juce::String("Am7"));
                expectWithinAbsoluteError(chords[1].beat.inBeats(), 4.0, 1e-9);
                expectWithinAbsoluteError(chords[2].beat.inBeats(), 8.0, 1e-9);
            }
            auto lyrics = project.songNotes(Entry::Lyric);
            expectEquals((int) lyrics.size(), 2);
            if (lyrics.size() == 2)
                expectWithinAbsoluteError(lyrics[1].beat.inBeats(), 5.0, 1e-9);
            expect(project.undo());
            expectEquals((int) project.songNotes(Entry::Lyric).size(), 1);
            expect(project.redo());
            engine.bpm = 60;
            engine.syncNow();
            expectWithinAbsoluteError(tempo.toTime(project.songNotes(Entry::Lyric).front().beat).inSeconds(), 1.0, 1e-9);

            auto destination = juce::File::createTempFile("hachi-writing");
            juce::String error;
            expect(project.saveAs(destination, error), error);
            expect(project.load(destination, error), error);
            lyrics = project.songNotes(Entry::Lyric);
            expectEquals((int) lyrics.size(), 2);
            if (!lyrics.empty())
                expectEquals(lyrics.front().text, juce::String("First line\nSecond line"));
            project.setSongNote(Entry::Lyric, beat(1), {}, lyrics.front().entry);
            expectEquals((int) project.songNotes(Entry::Lyric).size(), 1);
            expect(project.undo());
            expectEquals((int) project.songNotes(Entry::Lyric).size(), 2);
            destination.deleteRecursively();
        }

        beginTest("A draft line drops at the lyric beat and stays in the draft");
        {
            AudioEngine engine;
            Project project(engine);
            using Entry = Project::SongEntry;
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            project.setLyricDraft(juce::String::fromUTF8("A draft line\r\n\r\nUnplaced déjà vu\rLast line\r\n"));
            const auto draft = juce::String::fromUTF8("A draft line\n\nUnplaced déjà vu\nLast line\n");
            expectEquals(project.getLyricDraft(), draft);
            expect(project.isDirty());
            expect(project.songNotes(Entry::Lyric).empty());

            TimelineView view;
            Ruler ruler(engine, project, view);
            ruler.setSize(800, 160);
            ruler.setSongwritingExpanded(true);
            ruler.layoutLyrics(800, 2);
            const auto& tempo = project.getEdit().tempoSequence;
            const int x = juce::roundToInt(view.xFor(engine.toSamples(tempo.toTime(beat(4.18)))));
            const int lyricY = Ruler::baseHeight + Ruler::chordHeight + 5;
            const int chordY = Ruler::baseHeight + 5;
            const juce::var line(new LyricLineDrag(project.getEdit().state, "A draft line"));
            const juce::var stale(new LyricLineDrag(juce::ValueTree("EDIT"), "Wrong project"));
            ruler.itemDropped({ line, nullptr, { x, chordY } });
            ruler.itemDropped({ stale, nullptr, { x, lyricY } });
            expect(project.songNotes(Entry::Lyric).empty());
            ruler.itemDropped({ line, nullptr, { x, lyricY } });
            const auto lyrics = project.songNotes(Entry::Lyric);
            expectEquals(static_cast<int>(lyrics.size()), 1);
            if (!lyrics.empty())
            {
                expect(lyrics.front().beat == beat(4));
                expectEquals(lyrics.front().text, juce::String("A draft line"));
            }
            expectEquals(project.getLyricDraft(), draft);
            expect(project.undo());
            expect(project.songNotes(Entry::Lyric).empty());
            expectEquals(project.getLyricDraft(), draft);
            expect(project.redo());

            beginTest("Timeline import follows beat and row order, and the draft exports and reopens");
            project.setSongNote(Entry::Lyric, beat(1), "First on the timeline");
            project.setSongNote(Entry::Chord, beat(2), "Am");
            project.setSongNote(Entry::Lyric, beat(4), "Second at four");
            expectEquals(project.timelineLyricText(), juce::String("First on the timeline\nA draft line\nSecond at four"));
            project.setSongTitle("Midnight Signals");
            project.setArtist("The Night Shift");
            const auto parent = juce::File::createTempFile("hachi-lyric-draft");
            const auto folder = parent.getChildFile("Song title");
            juce::String error;
            expect(project.saveAs(folder, error), error);
            const auto sheet = parent.getChildFile("Lyrics.txt");
            expect(sheet.replaceWithText(project.lyricSheetText(), false, false, "\n"));
            expectEquals(sheet.loadFileAsString(), juce::String(
                "Midnight Signals\n================\nThe Night Shift\n"
                "\nBar 1\n  2  First on the timeline\n  3  [Am]\n"
                "\nBar 2\n  1  A draft line\n     Second at four\n"
                "\nLyric draft\n-----------\n") + draft);
            project.newProject();
            expect(project.getLyricDraft().isEmpty());
            expect(project.getSongTitle().isEmpty());
            expect(project.load(folder, error), error);
            expectEquals(project.getLyricDraft(), draft);
            expectEquals(project.getSongTitle(), juce::String("Midnight Signals"));
            expectEquals(project.getArtist(), juce::String("The Night Shift"));
            expectEquals(project.timelineLyricText(), juce::String("First on the timeline\nA draft line\nSecond at four"));
            parent.deleteRecursively();
        }

        beginTest("Bar grid lyrics share timeline positions and undo together across a meter change");
        {
            AudioEngine engine;
            Project project(engine);
            using Entry = Project::SongEntry;
            auto& tempo = project.getEdit().tempoSequence;
            tempo.insertTimeSig(te::BeatPosition::fromBeats(4))->setStringTimeSig("3/4");
            const auto thirdBar = tempo.toBeats(te::tempo::BarsAndBeats { 2, {} });
            expectWithinAbsoluteError(thirdBar.inBeats(), 7.0, 0.00001);
            expectEquals(project.lyricPosition(thirdBar).bars, 2);
            expectEquals(project.lyricPosition(thirdBar).numerator, 3);
            project.setSongNote(Entry::Chord, thirdBar, "D/F#");
            project.setLyricsAtBeat(thirdBar, "Light in the window\nWhen we get home");
            expectEquals(project.timelineLyricText(), juce::String("Light in the window\nWhen we get home"));
            expect(project.lyricSheetText().contains("\nBar 3\n  1  [D/F#]\n     Light in the window\n"));
            expect(project.undo());
            expect(project.timelineLyricText().isEmpty());
            expectEquals(static_cast<int>(project.songNotes(Entry::Chord).size()), 1);
            expect(project.redo());
            const auto original = project.songNotes(Entry::Lyric);
            project.setLyricsAtBeat(thirdBar, "Light through the window");
            const auto revised = project.songNotes(Entry::Lyric);
            expectEquals(static_cast<int>(revised.size()), 1);
            if (!original.empty() && !revised.empty())
                expect(original.front().entry == revised.front().entry);
            expect(project.undo());
            expectEquals(project.timelineLyricText(), juce::String("Light in the window\nWhen we get home"));
        }

        beginTest("Lyrics keep beat precedence and preserve the order of lines sharing a beat");
        {
            AudioEngine engine;
            Project project(engine);
            using Entry = Project::SongEntry;
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            project.setSongNote(Entry::Lyric, beat(4), "Oldest at four");
            project.setSongNote(Entry::Chord, beat(4), "G");
            project.setSongNote(Entry::Lyric, beat(1), "Earlier");
            project.setSongNote(Entry::Lyric, beat(4), "Second at four");
            project.setSongNote(Entry::Lyric, beat(7), "Moved");
            auto notes = [&] { return project.songNotes(Entry::Lyric); };
            auto texts = [&]
            {
                juce::StringArray lines;
                for (const auto& note : notes())
                    lines.add(note.text);
                return lines;
            };
            auto initial = notes();
            expectEquals(static_cast<int>(initial.size()), 4);
            if (initial.size() == 4)
            {
                const auto oldest = initial[1].entry, moved = initial[3].entry;
                expect(!project.adjacentLyric(initial[0].entry, 1).isValid());
                project.moveLyric(moved, beat(4));
                expect(notes().back().beat == beat(4));
                expect(texts() == juce::StringArray({ "Earlier", "Oldest at four", "Second at four", "Moved" }));
                expect(project.undo());
                expect(notes().back().beat == beat(7));
                expect(project.redo());

                project.reorderLyric(moved, -1);
                project.reorderLyric(oldest, 1);
                expect(texts() == juce::StringArray({ "Earlier", "Moved", "Oldest at four", "Second at four" }));
                project.mergeLyric(oldest, -1);
                expect(texts() == juce::StringArray({ "Earlier", "Moved Oldest at four", "Second at four" }));
                expect(project.undo());
                expect(texts() == juce::StringArray({ "Earlier", "Moved", "Oldest at four", "Second at four" }));
                project.mergeLyric(moved, 1);
                expect(texts() == juce::StringArray({ "Earlier", "Moved Oldest at four", "Second at four" }));

                auto destination = juce::File::createTempFile("hachi-lyric-order");
                juce::String error;
                expect(project.saveAs(destination, error), error);
                expect(project.load(destination, error), error);
                expect(texts() == juce::StringArray({ "Earlier", "Moved Oldest at four", "Second at four" }));
                auto restored = notes();
                if (restored.size() == 3)
                {
                    project.setSongNote(Entry::Lyric, restored[2].beat, "Updated", restored[2].entry);
                    expect(texts() == juce::StringArray({ "Earlier", "Moved Oldest at four", "Updated" }));
                }
                destination.deleteRecursively();
            }
        }

        beginTest("Place chord notes into MIDI clips and undo an approved audio-track conversion");
        {
            AudioEngine engine;
            Project project(engine);
            auto& tempo = project.getEdit().tempoSequence;
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            using Entry = Project::SongEntry;
            project.setSongNote(Entry::Chord, beat(0), "G/B");
            project.setSongNote(Entry::Chord, beat(2), "Fmaj7");
            expectWithinAbsoluteError(project.chordDuration(beat(0)).inBeats(), 2.0, 0.00001);
            expectWithinAbsoluteError(project.chordDuration(beat(2)).inBeats(), 4.0, 0.00001);

            const te::TimeRange range(tempo.toTime(beat(4)), tempo.toTime(beat(6)));
            expect(project.placeChord(0, range, "G/B", false) == nullptr);
            expect(!engine.getTrack(0).midi.load());
            expect(project.getArrangement().tracks[0].empty());

            auto* chord = project.placeChord(0, range, "G/B", true);
            expect(chord != nullptr);
            expect(engine.getTrack(0).midi.load());
            if (chord != nullptr)
            {
                expectEquals(chord->getName(), juce::String("G/B"));
                expect(chord->getPosition().time == range);
                expectEquals(chord->getSequence().getNumNotes(), 4);
                juce::Array<int> pitches;
                for (auto* note : chord->getSequence().getNotes())
                {
                    pitches.add(note->getNoteNumber());
                    expectWithinAbsoluteError(note->getStartBeat().inBeats(), 0.0, 0.00001);
                    expectWithinAbsoluteError(note->getLengthBeats().inBeats(), 2.0, 0.00001);
                }
                expect(pitches == juce::Array<int>({ 59, 67, 71, 74 }));
            }
            expect(!project.canPlaceChord(0, range));
            expect(project.placeChord(0, range, "Fmaj7", false) == nullptr);
            expect(project.undo());
            expect(!engine.getTrack(0).midi.load());
            expect(project.getArrangement().tracks[0].empty());
            expect(project.redo());
            expect(engine.getTrack(0).midi.load());
            expectEquals((int) project.getArrangement().tracks[0].size(), 1);
            const te::TimeRange following(tempo.toTime(beat(6)), tempo.toTime(beat(10)));
            expect(project.placeChord(0, following, "Fmaj7", false) != nullptr);
            expectEquals((int) project.getArrangement().tracks[0].size(), 2);
            expect(project.placeChord(1, following, "unsupported", true) == nullptr);
            expect(!engine.getTrack(1).midi.load());
        }

        beginTest("Drum styles: every part is valid, whole bars, and a style loads into slots 1-5 as one undo step");
        {
            const auto problems = DrumPresets::problems();
            for (const auto& problem : problems)
                logMessage(problem);
            expect(problems.empty(), "the written styles parse cleanly");
            const auto& styles = DrumPresets::all();
            expect(styles.size() > 100, "a keyboard-sized library");
            const auto categories = DrumPresets::categories();
            expect(std::find(categories.begin(), categories.end(), "Trap & Drill") != categories.end());
            for (const auto& style : styles)
                for (const auto& part : style.parts)
                {
                    const int barSteps = part.stepsPerBar * style.beatsPerBar / 4;
                    expect(part.steps % barSteps == 0, style.name + " is whole " + style.meter + " bars");
                }

            const auto find = [&styles](const std::string& name) -> const DrumPresets::Style&
            {
                return *std::find_if(styles.begin(), styles.end(), [&name](const auto& s) { return s.name == name; });
            };
            const auto& waltz = find("Country Waltz");
            expectEquals(waltz.beatsPerBar, 3);
            expectEquals(waltz.parts[DrumPresets::Ending].steps, 36, "two 3/4 bars of groove and fill, then the last hit");
            expect(waltz.parts[DrumPresets::Ending].hasHit(9, 24), "the crash lands on the last bar's downbeat");
            expectEquals(find("12/8 Slow Blues").beatsPerBar, 6);
            expectEquals(find("Jersey Club").beatsPerBar, 4);

            const auto& rock = find("Rock 8 Beat");
            const auto& variation = rock.parts[DrumPresets::MainB];
            expectEquals(variation.steps, 32, "Main B is two bars");
            expect(variation.hasHit(10, 2) && !variation.hasHit(2, 2), "the rock variation moves to the ride");
            const auto& intro = rock.parts[DrumPresets::Intro];
            expect(!intro.hasHit(1, 4), "the intro holds back the backbeat");
            expect(intro.hasHit(6, 30), "and ends in a tom fill");
            const auto& trapFill = find("Trap").parts[DrumPresets::Fill];
            expect(trapFill.getStep(1, 31).hits() == 8, "a trap fill ends in a swelling snare roll");

            AudioEngine engine;
            Project project(engine);
            project.setDrumPattern(6, rock.parts[DrumPresets::MainA]);
            std::vector<std::pair<int, DrumPattern>> parts;
            for (int i = 0; i < DrumPresets::kParts; ++i)
                parts.emplace_back(i, rock.parts[(size_t) i]);
            project.setDrumPatterns(parts, "Load style");
            for (int i = 0; i < DrumPresets::kParts; ++i)
                expect(project.getDrumPattern(i) == rock.parts[(size_t) i]);
            project.getEdit().getUndoManager().undo();
            for (int i = 0; i < DrumPresets::kParts; ++i)
                expect(!project.getDrumPattern(i).hasHits(), "one undo takes the whole style back out");
            expect(project.getDrumPattern(6).hasHits(), "leaving other slots alone");

            project.setBeatsPerBar(3);
            expectEquals(engine.beatsPerBar.load(), 3);
            expect(project.isDirty());
            project.setBeatsPerBar(12);
            expectEquals(engine.beatsPerBar.load(), 7, "time signatures stop at 7/4");
        }

        beginTest("Drum arranger blocks persist and export together at their pattern lengths");
        {
            AudioEngine engine;
            Project project(engine);
            engine.setTrackMidi(0, true);
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            DrumPattern a, b;
            a.setStep(0, 0, { true });
            b.steps = 24;
            b.stepsPerBar = 32;
            b.setStep(1, 0, { true, DrumPattern::Hit::Accent });
            project.setDrumPattern(0, a);
            project.setDrumPattern(7, b);

            const std::vector<int> sequence { 7, 0, 7 };
            project.setDrumArrangement(sequence);
            expect(project.undo());
            expect(project.getDrumArrangement().empty());
            expect(project.redo());
            expect(project.getDrumArrangement() == sequence);

            auto* lane = engine.getSequenceTrack(0);
            expect(project.placeDrumPattern(0, 0, beat(12)) != nullptr);
            expect(project.exportDrumArrangement(0, beat(8)).isNotEmpty());
            expectEquals(lane->getClips().size(), 1, "a collision on a later block rejects the entire export");
            expect(project.undo());

            project.setDrumArrangement({ 0, 1 });
            expect(project.exportDrumArrangement(0, beat(8)).isNotEmpty());
            expect(lane->getClips().isEmpty(), "a cleared slot rejects the entire export");
            project.setDrumArrangement(sequence);

            const auto error = project.exportDrumArrangement(0, beat(8));
            expect(error.isEmpty(), error);
            const auto& tempo = project.getEdit().tempoSequence;
            const auto clips = lane->getClips();
            expectEquals(clips.size(), 3);
            if (clips.size() == 3)
            {
                double start = 8.0;
                for (int i = 0; i < clips.size(); ++i)
                {
                    const int slot = sequence[static_cast<size_t>(i)];
                    expectEquals(clips[i]->getName(), Project::drumPatternName(slot));
                    expectWithinAbsoluteError(tempo.toBeats(clips[i]->getPosition().getStart()).inBeats(), start, 1.0e-6);
                    start += slot == 0 ? a.lengthBeats() : b.lengthBeats();
                    expectWithinAbsoluteError(tempo.toBeats(clips[i]->getPosition().getEnd()).inBeats(), start, 1.0e-6);
                }
            }
            expect(project.undo());
            expect(lane->getClips().isEmpty(), "one undo removes all exported clips");
            expect(project.getDrumArrangement() == sequence);

            const auto destination = juce::File::createTempFile("hachi-drum-arrangement");
            juce::String saveError;
            expect(project.saveAs(destination, saveError), saveError);
            expect(project.load(destination, saveError), saveError);
            expect(project.getDrumArrangement() == sequence);
            destination.deleteRecursively();
        }

        beginTest("Drum patterns of 16 to 64 steps edit in pages, save, and place independent MIDI clips");
        {
            AudioEngine engine;
            Project project(engine);
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            expectEquals(project.getDrumPattern(0).steps, 16);
            expect(!project.getDrumPattern(0).hasHits());
            expect(project.placeDrumPattern(0, 0, beat(0)) == nullptr);

            auto bank = project.getEdit().state.getOrCreateChildWithName("hachiDrumPatterns", nullptr);
            juce::ValueTree legacy("drumPattern");
            legacy.setProperty("slot", 1, nullptr);
            legacy.setProperty("steps", 24, nullptr);
            legacy.setProperty("pad16", 1 << 23, nullptr);
            bank.appendChild(legacy, nullptr);
            expectEquals(project.getDrumPattern(1).steps, 24);
            expect(project.getDrumPattern(1).hasHit(15, 23), "old integer masks still load");
            juce::ValueTree longer("drumPattern");   // saved when patterns went up to 256 steps
            longer.setProperty("slot", 6, nullptr);
            longer.setProperty("steps", 128, nullptr);
            longer.setProperty("pad1", "b1" + juce::String::repeatedString("0", 98) + "1", nullptr);   // steps 1 and 100
            bank.appendChild(longer, nullptr);
            expectEquals(project.getDrumPattern(6).steps, 64, "a longer pattern loads as 64 steps");
            expect(project.getDrumPattern(6).hasHit(0, 0), "keeping the hits in them");
            bank.removeChild(longer, nullptr);

            DrumPattern pattern;
            pattern.steps = 64;
            pattern.rows[0].set(0).set(4);
            pattern.rows[15].set(63);
            project.setDrumPattern(7, pattern);
            expect(project.getDrumPattern(7) == pattern);
            expect(!project.getDrumPattern(0).hasHits());
            expect(project.undo());
            expect(!project.getDrumPattern(7).hasHits());
            expect(project.redo());
            expect(project.getDrumPattern(7) == pattern);
            expect(project.placeDrumPattern(0, 7, beat(2)) == nullptr, "audio tracks reject patterns");

            engine.setTrackMidi(0, true);
            TimelineView view;
            view.samplesPerPixel = engine.getSamplesPerBeat() / 40.0;
            TrackLanes lanes(engine, project, view);
            lanes.setSize(960, 2 * TrackLanes::kTrackHeight);
            juce::String error;
            if (auto* drums = dynamic_cast<DrumSampler*>(engine.setInstrument(0, DrumSampler::xmlTypeName, error)))
            {
                DrumSamplerEditor editor(*drums, &engine, &project);
                editor.showPatterns(true);
                auto* panel = dynamic_cast<DrumSequencer*>(editor.findChildWithID("drum-patterns"));
                expect(panel != nullptr && panel->isVisible());
                if (panel != nullptr)
                {
                    juce::TextButton* slot = nullptr;
                    for (auto* child : panel->getChildren())
                        if (child->getTitle() == Project::drumPatternName(7))
                            slot = dynamic_cast<juce::TextButton*>(child);
                    expect(slot != nullptr);
                    if (slot != nullptr)
                    {
                        slot->onClick();
                        auto* length = dynamic_cast<juce::Slider*>(panel->findChildWithID("pattern-length"));
                        auto* pages = dynamic_cast<juce::ComboBox*>(panel->findChildWithID("pattern-page"));
                        expect(length != nullptr && pages != nullptr);
                        if (length != nullptr && pages != nullptr)
                        {
                            expectWithinAbsoluteError(length->getValue(), 64.0, 1.0e-6);
                            length->setValue(63.0, juce::sendNotificationSync);
                            expectEquals(project.getDrumPattern(7).steps, 63);
                            expectEquals(pages->getItemText(3), juce::String("Steps 49-63"));
                            length->setValue(24.4, juce::sendNotificationSync);
                            expectEquals(project.getDrumPattern(7).steps, 24, "whole steps only");
                            length->setValue(200.0, juce::sendNotificationSync);
                            expectEquals(project.getDrumPattern(7).steps, 64, "64 steps at most");
                            length->setValue(1.0, juce::sendNotificationSync);
                            expectEquals(project.getDrumPattern(7).steps, 16, "16 at least");
                            if (auto* division = dynamic_cast<juce::ComboBox*>(panel->findChildWithID("pattern-division")))
                            {
                                expectEquals(division->getSelectedId(), 16);
                                division->setSelectedId(32, juce::sendNotificationSync);
                                expectEquals(project.getDrumPattern(7).stepsPerBar, 32, "the menu sets steps per bar");
                                division->setSelectedId(16, juce::sendNotificationSync);
                            }
                            else
                                expect(false, "there's a steps-per-bar menu");
                            if (auto* swing = dynamic_cast<juce::Slider*>(panel->findChildWithID("pattern-swing")))
                            {
                                swing->setValue(40.0, juce::sendNotificationSync);
                                expectEquals(project.getDrumPattern(7).swing, 40, "the slider sets the swing");
                                expect(project.undo());
                                expectEquals(project.getDrumPattern(7).swing, 0);
                                expect(project.redo());
                                panel->refresh();
                                swing->setValue(0.0, juce::sendNotificationSync);
                            }
                            else
                                expect(false, "there's a swing slider");
                            length->setValue(64.0, juce::sendNotificationSync);
                            pages->setSelectedId(4, juce::sendNotificationSync);
                            expectEquals(pages->getText(), juce::String("Steps 49-64"));
                            const auto lastCell = juce::Point<float>(static_cast<float>(panel->getWidth() - 20),
                                                                      static_cast<float>(panel->getHeight() - 20));
                            const auto now = juce::Time::getCurrentTime();
                            const auto click = juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(),
                                lastCell, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                0, 0, 0, 0, 0, panel, panel, now, lastCell, now, 1, false);
                            panel->mouseDown(click);
                            expect(project.getDrumPattern(7).getStep(15, 63).hit == DrumPattern::Hit::Accent,
                                   "the last cell edits step 64: a hit becomes an accent");
                            panel->mouseDown(click);
                            expect(project.getDrumPattern(7).getStep(15, 63).hit == DrumPattern::Hit::Flam, "then a flam");
                            panel->mouseDown(click);
                            expect(project.getDrumPattern(7).getStep(15, 63).hit == DrumPattern::Hit::Ghost, "then a ghost");
                            panel->mouseDown(click);
                            expect(!project.getDrumPattern(7).hasHit(15, 63), "then nothing");
                            panel->mouseDown(click);
                            expect(project.getDrumPattern(7) == pattern, "and a plain hit again");
                        }
                        const auto x = juce::roundToInt(view.xFor(engine.toSamples(project.getEdit().tempoSequence.toTime(beat(2)))));
                        const juce::DragAndDropTarget::SourceDetails drag(7, slot, { x, TrackLanes::kTrackHeight / 2 });
                        expect(lanes.isInterestedInDragSource(drag));
                        lanes.itemDragEnter(drag);
                        lanes.itemDropped(drag);
                    }
                }
            }
            else
                expect(false, error);
            const auto& selection = lanes.getSelection();
            expectEquals(static_cast<int>(selection.size()), 1, "dropping a slot selects the new clip");
            const auto clipId = selection.empty() ? juce::int64(0) : *selection.begin();
            auto* clip = project.getMidiClip(clipId);
            expect(clip != nullptr);
            if (clip != nullptr)
            {
                expectEquals(clip->getName(), juce::String("Drum Pattern 8"));
                const auto range = project.getEdit().tempoSequence.toBeats(clip->getPosition().time);
                expectWithinAbsoluteError(range.getStart().inBeats(), 2.0, 1.0e-6);
                expectWithinAbsoluteError(range.getLength().inBeats(), 16.0, 1.0e-6, "64 steps: 4 bars of 16ths");
                const auto& notes = clip->getSequence().getNotes();
                expectEquals(notes.size(), 3);
                if (notes.size() == 3)
                {
                    expectEquals(notes[0]->getNoteNumber(), 48);
                    expectEquals(notes[2]->getNoteNumber(), 63);
                    expectWithinAbsoluteError(notes[1]->getStartBeat().inBeats(), 1.0, 1.0e-6);
                    expectWithinAbsoluteError(notes[2]->getStartBeat().inBeats(), 15.75, 1.0e-6);
                }
            }
            expect(project.placeDrumPattern(0, 7, beat(4)) == nullptr, "overlapping clips are rejected");
            expect(project.placeDrumPattern(0, 7, beat(18)) != nullptr, "clips can touch");
            expectEquals(static_cast<int>(project.getArrangement().tracks[0].size()), 2);
            expect(project.undo());
            expectEquals(static_cast<int>(project.getArrangement().tracks[0].size()), 1);

            pattern.steps = 16;
            project.setDrumPattern(7, pattern);
            if (auto* original = project.getMidiClip(clipId))
                expectEquals(original->getSequence().getNumNotes(), 3, "slot edits leave placed clips alone");
            if (auto* shorter = project.placeDrumPattern(0, 7, beat(18)))
                expectEquals(shorter->getSequence().getNumNotes(), 2, "only steps within the length are placed");
            else
                expect(false, "the shortened pattern can be placed");

            auto destination = juce::File::createTempFile("hachi-drum-patterns");
            expect(project.saveAs(destination, error), error);
            expect(project.load(destination, error), error);
            expect(project.getDrumPattern(7) == pattern);
            expect(project.getDrumPattern(1).hasHit(15, 23));
            expectEquals(static_cast<int>(project.getArrangement().tracks[0].size()), 2);
            destination.deleteRecursively();
        }

        beginTest("Drum hits: accent, flam, ghost and rolls play as notes, save, undo, and old patterns stay plain hits");
        {
            using Step = DrumPattern::Step;
            using Hit = DrumPattern::Hit;
            using Ramp = DrumPattern::Ramp;

            // Clicking cycles none, hit, accent, flam, ghost, none, keeping the roll
            Step s;
            std::vector<Hit> seen;
            for (int i = 0; i < 4; ++i)
            {
                s = DrumPattern::nextHit(s);
                seen.push_back(s.hit);
            }
            expect(seen == std::vector<Hit> { Hit::Hit, Hit::Accent, Hit::Flam, Hit::Ghost } && s.on);
            expect(!DrumPattern::nextHit(s).on, "after a ghost, none");
            expect(DrumPattern::nextHit({ false, Hit::Hit, 3, Ramp::Fade }).roll == 3, "the roll stays");

            DrumPattern pattern;
            pattern.setStep(0, 0, { true, Hit::Accent, 0, Ramp::Even });
            pattern.setStep(1, 4, { true, Hit::Flam, 0, Ramp::Even });
            pattern.setStep(2, 8, { true, Hit::Ghost, 0, Ramp::Even });
            pattern.setStep(3, 12, { true, Hit::Hit, 3, Ramp::Fade });   // 4 hits, fading
            pattern.setStep(4, 12, { true, Hit::Hit, 5, Ramp::Swell });  // 8 hits, swelling
            pattern.setStep(5, 2, { true, Hit::Hit, 0, Ramp::Even });

            struct Note { double at, length; int velocity; };
            auto notes = [&](int pad, int step)
            {
                std::vector<Note> out;
                pattern.forEachNote(pad, step, [&](double at, double length, int v) { out.push_back({ at, length, v }); });
                return out;
            };
            expect(notes(0, 0).size() == 1 && notes(0, 0)[0].velocity == 127, "an accent is full velocity");
            expect(notes(5, 2).size() == 1 && notes(5, 2)[0].velocity == 100, "a hit is 100");
            expect(notes(2, 8).size() == 1 && notes(2, 8)[0].velocity == DrumPattern::kGhostVelocity, "a ghost is quiet");
            const auto flam = notes(1, 4);
            expect(flam.size() == 2 && flam[0].at == 0.0 && flam[0].velocity < flam[1].velocity
                       && std::abs(flam[1].at - DrumPattern::kFlamBeats / pattern.stepBeats()) < 1.0e-9, "a flam: a softer grace note, then the hit");
            const auto fade = notes(3, 12);
            expect(fade.size() == 4, "a roll of 4");
            expect(fade.size() == 4 && fade[0].velocity == 100 && fade[3].velocity == 30 && fade[1].velocity > fade[2].velocity,
                   "fading from the hit's velocity");
            expect(fade.size() == 4 && std::abs(fade[2].at - 0.5) < 1.0e-9 && fade[3].at < 1.0, "spread evenly inside the step");
            const auto swell = notes(4, 12);
            expect(swell.size() == 8 && swell.front().velocity < swell.back().velocity && swell.back().velocity == 100, "a swell of 8");
            expect(notes(6, 0).empty(), "an empty step plays nothing");

            // Clearing a step forgets its type, so equal-sounding patterns compare equal
            auto cleared = pattern;
            cleared.setStep(0, 0, {});
            cleared.setStep(0, 0, { true, Hit::Hit, 0, Ramp::Even });
            auto plain = pattern;
            plain.setStep(0, 0, {});
            plain.rows[0].set(0);
            expect(cleared == plain, "a re-entered hit is plain");

            AudioEngine engine;
            Project project(engine);
            const auto beat = [](double value) { return te::BeatPosition::fromBeats(value); };
            project.setDrumPattern(2, pattern);
            expect(project.getDrumPattern(2) == pattern, "hit types and rolls are kept");
            auto changed = pattern;
            changed.setStep(3, 12, { true, Hit::Accent, 1, Ramp::Even });
            project.setDrumPattern(2, changed);
            expect(project.getDrumPattern(2) == changed, "changing only a roll is saved");
            expect(project.undo());
            expect(project.getDrumPattern(2) == pattern, "and undoes");

            auto bank = project.getEdit().state.getOrCreateChildWithName("hachiDrumPatterns", nullptr);
            juce::ValueTree old("drumPattern");
            old.setProperty("slot", 3, nullptr);
            old.setProperty("pad1", "b10001", nullptr);
            bank.appendChild(old, nullptr);
            expect(project.getDrumPattern(3).getStep(0, 4) == Step { true, Hit::Hit, 0, Ramp::Even }, "an older pattern's hits are plain");

            engine.setTrackMidi(0, true);
            if (auto* clip = project.placeDrumPattern(0, 2, beat(0)))
            {
                auto& seq = clip->getSequence();
                expectEquals(seq.getNumNotes(), 1 + 2 + 1 + 4 + 8 + 1, "every hit, grace note and roll hit is a note");
                auto velocitiesAt = [&](int noteNumber)
                {
                    std::vector<std::pair<double, int>> out;
                    for (auto* n : seq.getNotes())
                        if (n->getNoteNumber() == noteNumber)
                            out.push_back({ n->getStartBeat().inBeats(), n->getVelocity() });
                    std::sort(out.begin(), out.end());
                    return out;
                };
                const auto kick = velocitiesAt(DrumSampler::kFirstNote);
                expect(kick.size() == 1 && kick[0].second == 127);
                const auto flamNotes = velocitiesAt(DrumSampler::kFirstNote + 1);
                expect(flamNotes.size() == 2 && std::abs(flamNotes[0].first - 1.0) < 1.0e-9
                           && std::abs(flamNotes[1].first - (1.0 + DrumPattern::kFlamBeats)) < 1.0e-9,
                       "the flam lands on beat 2, the hit just after");
                const auto roll = velocitiesAt(DrumSampler::kFirstNote + 3);
                expect(roll.size() == 4 && std::abs(roll[1].first - (3.0 + 0.0625)) < 1.0e-9, "the roll is in sixteenths of the step");
            }
            else
                expect(false, "the pattern places");

            // Steps per bar: 8, 16 or 32. The length stays in steps, so the clip's length follows
            auto eighths = pattern;
            eighths.stepsPerBar = 8;
            project.setDrumPattern(4, eighths);
            expectEquals(project.getDrumPattern(4).stepsPerBar, 8, "8 steps a bar is kept");
            if (auto* clip = project.placeDrumPattern(0, 4, beat(32)))
            {
                const auto range = project.getEdit().tempoSequence.toBeats(clip->getPosition().time);
                expectWithinAbsoluteError(range.getLength().inBeats(), 8.0, 1.0e-6, "16 eighths: 2 bars");
                double snare = -1.0;
                for (auto* n : clip->getSequence().getNotes())
                    if (n->getNoteNumber() == DrumSampler::kFirstNote + 2)
                        snare = n->getStartBeat().inBeats();
                expectWithinAbsoluteError(snare, 4.0, 1.0e-9, "step 9 of eighths is beat 5");
                double grace = -1.0, hit = -1.0;
                for (auto* n : clip->getSequence().getNotes())
                    if (n->getNoteNumber() == DrumSampler::kFirstNote + 1)
                        (grace < 0.0 ? grace : hit) = n->getStartBeat().inBeats();
                expectWithinAbsoluteError(std::abs(hit - grace), DrumPattern::kFlamBeats, 1.0e-9, "a flam's gap doesn't grow with the step");
            }
            else
                expect(false, "the eighths pattern places");
            auto thirtySeconds = pattern;
            thirtySeconds.stepsPerBar = 32;
            thirtySeconds.steps = 64;

            beginTest("Swing makes every second step late, in patterns and the clips they place");
            DrumPattern swung;
            swung.steps = 17;
            swung.swing = 50;   // a quarter of a step
            swung.setStep(0, 2, { true });
            swung.setStep(0, 3, { true, Hit::Accent });
            swung.setStep(1, 4, { true, Hit::Hit, 5, Ramp::Fade });   // fills the longer step
            swung.setStep(1, 5, { true, Hit::Flam });
            swung.setStep(2, 16, { true, Hit::Hit, 5 });              // ends with the pattern
            project.setDrumPattern(6, swung);
            expect(project.getDrumPattern(6) == swung, "swing is kept");
            auto tooMuch = swung;
            tooMuch.swing = 400;
            project.setDrumPattern(6, tooMuch);
            expectEquals(project.getDrumPattern(6).swing, DrumPattern::kMaxSwing);
            expect(project.undo());
            if (auto* clip = project.placeDrumPattern(0, 6, beat(48)))
            {
                const auto starts = [&](int pad)
                {
                    std::vector<double> out;
                    for (auto* n : clip->getSequence().getNotes())
                        if (n->getNoteNumber() == DrumSampler::kFirstNote + pad)
                            out.push_back(n->getStartBeat().inBeats());
                    std::sort(out.begin(), out.end());
                    return out;
                };
                const auto near = [](double a, double b) { return std::abs(a - b) < 1.0e-9; };
                const auto kick = starts(0), snare = starts(1), hat = starts(2);
                expect(kick.size() == 2 && near(kick[0], 0.5) && near(kick[1], 0.8125));
                expect(snare.size() == 10 && near(snare[7], 1.0 + 0.3125 * 7 / 8) && near(snare[8], 1.3125)
                       && near(snare[9], 1.3125 + DrumPattern::kFlamBeats));
                expect(hat.size() == 8 && hat.back() < 4.25);
                expectEquals(DrumClip::getSwing(*clip), 50);
                const auto same = [&]
                {
                    for (auto [pad, step] : { std::pair { 0, 2 }, { 0, 3 }, { 1, 4 }, { 1, 5 } })
                        if (const auto cell = DrumClip::readCell(*clip, 16, pad, step); !cell.exact || cell.step != swung.getStep(pad, step))
                            return false;
                    return true;
                };
                expect(same(), "swung notes read back as the steps they came from");

                // A played-in hit moves with its step, and comes back
                clip->getSequence().addNote(DrumSampler::kFirstNote + 4, te::BeatPosition::fromBeats(0.8325), te::BeatDuration::fromBeats(0.1), 81, 0, nullptr);
                for (int swing : { 0, 75, 10 })
                {
                    DrumClip::setSwing(project, *clip, 16, swing);
                    expectEquals(DrumClip::getSwing(*clip), swing);
                    expect(same(), "changing the swing keeps the steps");
                    expectWithinAbsoluteError(starts(0)[1], 0.75 + swing / 200.0 * 0.25, 1.0e-9);
                }
                DrumClip::setSwing(project, *clip, 16, 50);
                expectWithinAbsoluteError(starts(4)[0], 0.8325, 1.0e-9);
                expect(project.undo() && DrumClip::getSwing(*clip) == 10 && same(), "each change is one undo step");
                expect(project.redo() && DrumClip::getSwing(*clip) == 50 && same());
                expect(DrumClip::writeCell(project, *clip, 16, 5, 7, { true }));
                expectWithinAbsoluteError(starts(5)[0], 1.8125, 1.0e-9, "new hits are swung too");
            }
            else
                expect(false, "the swung pattern places");
            expectWithinAbsoluteError(thirtySeconds.lengthBeats(), 8.0, 1.0e-9, "64 thirty-seconds: 2 bars");
            auto odd = pattern;
            odd.stepsPerBar = 12;
            project.setDrumPattern(5, odd);
            expectEquals(project.getDrumPattern(5).stepsPerBar, 16, "only 8, 16 or 32");
            expectEquals(project.getDrumPattern(3).stepsPerBar, 16, "older patterns are 16 a bar");

            auto destination = juce::File::createTempFile("hachi-drum-hits");
            juce::String error;
            expect(project.saveAs(destination, error), error);
            expect(project.load(destination, error), error);
            expect(project.getDrumPattern(2) == pattern, "hit types and rolls survive saving");
            expectEquals(project.getDrumPattern(4).stepsPerBar, 8, "and so does the division");
            expect(project.getDrumPattern(6) == swung, "and the swing");
            destination.deleteRecursively();
        }

        beginTest("Every hit type, roll and ramp reads back from a clip's notes on every grid");
        for (int perBar : DrumPattern::kStepsPerBarChoices)
            for (int hit = 0; hit < 4; ++hit)
                for (int roll = 0; roll < (int) DrumPattern::kRollHits.size(); ++roll)
                    for (int ramp = 0; ramp < (roll == 0 ? 1 : 3); ++ramp)
                    {
                        const DrumPattern::Step step { true, (DrumPattern::Hit) hit, roll, (DrumPattern::Ramp) ramp };
                        std::vector<DrumClip::Note> notes;
                        DrumPattern::forEachNote(step, 4.0 / perBar, [&](double offset, double, int velocity) { notes.push_back({ offset, velocity }); });
                        const auto cell = DrumClip::decode(notes, 4.0 / perBar);
                        expect(cell.exact && cell.step == step);
                    }

        beginTest("The drum editor edits a clip's own notes, hit types and all");
        {
            AudioEngine engine;
            Project project(engine);
            engine.setTrackMidi(0, true);
            juce::String error;
            auto* placedOn = engine.setInstrument(0, DrumSampler::xmlTypeName, error);
            expect(placedOn != nullptr, error);
            auto* clip = project.addMidiBar(0, 0);
            expect(clip != nullptr);
            if (placedOn == nullptr || clip == nullptr)
                return;
            const auto idOf = [](const te::MidiClip& c) { return (juce::int64) c.itemID.getRawID(); };
            const auto id = idOf(*clip);
            expect(DrumClipEditor::samplerFor(engine, project, id) == placedOn);
            auto& sequence = clip->getSequence();
            using Hit = DrumPattern::Hit;

            DrumClipEditor editor(engine, project);
            editor.setSize(1000, 400);
            editor.setClip(id);
            auto click = [&](int pad, int step)
            {
                const auto p = editor.cellBounds(pad, step).getCentre().toFloat();
                const auto now = juce::Time::getCurrentTime();
                editor.mouseDown({ juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(juce::ModifierKeys::leftButtonModifier),
                                   0, 0, 0, 0, 0, &editor, &editor, now, p, now, 1, false });
            };
            auto at = [&](int pad, int step) { return DrumClip::readCell(*clip, 16, pad, step); };

            click(1, 4);
            expectEquals(sequence.getNumNotes(), 1);
            expectEquals(sequence.getNote(0)->getNoteNumber(), DrumSampler::kFirstNote + 1);
            expectWithinAbsoluteError(sequence.getNote(0)->getStartBeat().inBeats(), 1.0, 1.0e-6);
            click(1, 4);
            expect(at(1, 4).step.hit == Hit::Accent);
            click(1, 4);
            expect(at(1, 4).step.hit == Hit::Flam && at(1, 4).exact);
            expectEquals(sequence.getNumNotes(), 2, "a flam is two notes");
            click(1, 4);
            expect(at(1, 4).step.hit == Hit::Ghost);
            expectEquals(sequence.getNumNotes(), 1);
            expect(project.undo());
            expect(at(1, 4).step.hit == Hit::Flam, "each click is one undo step");
            expect(project.redo());
            click(1, 4);
            expectEquals(sequence.getNumNotes(), 0);

            expect(DrumClip::writeCell(project, *clip, 16, 2, 15, { true, Hit::Accent, 5, DrumPattern::Ramp::Swell }));
            expectEquals(sequence.getNumNotes(), 8);
            expect(!DrumClip::writeCell(project, *clip, 16, 2, 16, { true }), "past the clip's end");

            // A played-in hit keeps its timing and velocity until its own step is edited.
            sequence.addNote(DrumSampler::kFirstNote + 3, te::BeatPosition::fromBeats(0.58), te::BeatDuration::fromBeats(0.1), 81, 0, nullptr);
            sequence.addNote(90, te::BeatPosition::fromBeats(0.5), te::BeatDuration::fromBeats(0.1), 81, 0, nullptr);
            expect(!at(3, 2).exact && at(3, 2).step.on);
            click(3, 3);
            expect(!at(3, 2).exact, "editing the next step leaves it alone");
            DrumClip::clear(project, *clip);
            expectEquals(sequence.getNumNotes(), 1, "clearing leaves notes that aren't on pads");
            expect(project.undo());
            expectEquals(sequence.getNumNotes(), 11);

            auto* division = dynamic_cast<juce::ComboBox*>(editor.findChildWithID("drum-clip-division"));
            expect(division != nullptr);
            if (division != nullptr)
                division->setSelectedId(32, juce::sendNotificationSync);
            expectEquals(DrumClip::getStepsPerBar(*clip), 32);
            expectEquals(sequence.getNumNotes(), 11, "the grid doesn't change the notes");
            editor.setSize(2000, 400);
            click(0, 31);
            if (auto* swing = dynamic_cast<juce::Slider*>(editor.findChildWithID("drum-clip-swing")))
            {
                swing->setValue(30.0, juce::sendNotificationSync);
                expectEquals(DrumClip::getSwing(*clip), 30, "the slider sets the clip's swing");
                expect(project.undo());
                editor.refresh();
                expectWithinAbsoluteError(swing->getValue(), 0.0, 1.0e-9, "and follows undo");
            }
            else
                expect(false, "there's a swing slider");
            expect(DrumClip::readCell(*clip, 32, 0, 31).exact && DrumClip::readCell(*clip, 32, 0, 31).step == DrumPattern::Step { true });

            beginTest("Extending a clip adds drum steps, a pattern opens on its own grid, and other instruments get the piano roll");
            expect(!DrumClip::writeCell(project, *clip, 16, 0, 20, { true }));
            expect(project.perform([&](Arrangement& a) { return a.trimEnd(id, 2 * engine.getSamplesPerBar()); }));
            expect(DrumClip::writeCell(project, *clip, 16, 0, 20, { true }));

            DrumPattern pattern;
            pattern.stepsPerBar = 32;
            pattern.setStep(0, 0, { true });
            pattern.setStep(0, 1, { true });
            project.setDrumPattern(0, pattern);
            auto* dropped = project.placeDrumPattern(0, 0, te::BeatPosition::fromBeats(12));
            expect(dropped != nullptr);
            if (dropped != nullptr)
            {
                expectEquals(DrumClip::getStepsPerBar(*dropped), 32);
                expectEquals((int) DrumClip::read(*dropped, 32).size(), 2);
            }

            int toRoll = 0, closed = 0;
            editor.onShowPianoRoll = [&](juce::int64 shown) { toRoll += shown == id ? 1 : 0; };
            editor.onClose = [&] { ++closed; };
            editor.refresh();
            expect(toRoll == 0 && closed == 0);
            expect(engine.setInstrument(0, AnalogSynth::xmlTypeName, error) != nullptr, error);
            expect(DrumClipEditor::samplerFor(engine, project, id) == nullptr);
            editor.refresh();
            expectEquals(toRoll, 1);
            expect(project.perform([&](Arrangement& a) { return a.removeClip(id); }));
            editor.refresh();
            expectEquals(closed, 1);
        }

        beginTest("Factory drum kits load all pads and preview through the stopped transport");
        {
            AudioEngine engine;
            auto& dm = engine.getTracktion().getDeviceManager();
            auto& io = dm.getHostedAudioDeviceInterface();
            te::HostedAudioDeviceInterface::Parameters settings;
            settings.sampleRate = 48000;
            settings.blockSize = 128;
            io.initialise(settings);
            io.prepareToPlay(settings.sampleRate, settings.blockSize);
            dm.dispatchPendingUpdates();
            Project project(engine);
            engine.setTrackMidi(0, true);
            juce::String error;
            using Kit = DrumSampler::FactoryKit;
            auto* drums = dynamic_cast<DrumSampler*>(engine.setInstrument(0, DrumSampler::xmlTypeName, error));
            expect(drums != nullptr, error);
            if (drums != nullptr)
            {
                auto checkKit = [&](Kit kit)
                {
                    expect(drums->getFactoryKit() == kit);
                    for (int pad = 0; pad < DrumSampler::kPads; ++pad)
                    {
                        const auto sample = drums->getPadSample(pad);
                        expect(sample != nullptr && sample->audio.getMagnitude(0, sample->audio.getNumSamples()) > 0.05f,
                               "audible factory sound on pad " + juce::String(pad + 1));
                        expect(drums->getPadFile(pad) == juce::File(), "factory sounds need no external files");
                    }
                };
                checkKit(Kit::acoustic);
                expect(drums->loadPad(0, {}, error), error);
                expect(drums->getPadSample(0) == nullptr);
                drums->loadFactoryKit(Kit::electronic);
                checkKit(Kit::electronic);
                expect(project.undo());
                expect(drums->getFactoryKit() == Kit::acoustic && drums->getPadSample(0) == nullptr);
                expect(project.undo());
                checkKit(Kit::acoustic);
                expect(project.redo() && project.redo());
                checkKit(Kit::electronic);

                engine.setTrackRoute(0, AudioEngine::Route::Main, false);
                drums->pads[4].sends[1]->setParameter(0.0f, juce::sendNotification);
                engine.syncNow();
                dm.dispatchPendingUpdates();
                project.getEdit().dispatchPendingUpdatesSynchronously();
                DrumPattern pattern;
                pattern.rows[4].set(0).set(4);
                project.setDrumPattern(0, pattern);
                {
                    DrumSamplerEditor editor(*drums, &engine, &project);
                    auto findButton = [](juce::Component& parent, const juce::String& text)
                    {
                        for (auto* child : parent.getChildren())
                            if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->getButtonText() == text)
                                return button;
                        return static_cast<juce::TextButton*>(nullptr);
                    };
                    if (auto* patternsTab = findButton(editor, "Patterns"))
                        patternsTab->onClick();
                    auto* panel = editor.findChildWithID("drum-patterns");
                    expect(panel != nullptr && panel->isVisible(), "the sampler opens the pattern editor");
                    auto* preview = panel != nullptr ? findButton(*panel, "Preview") : nullptr;
                    expect(preview != nullptr && preview->isEnabled(), "the embedded pattern can be previewed");
                    if (preview != nullptr)
                        preview->onClick();
                    const auto pos = engine.getPosition();
                    juce::AudioBuffer<float> block(2, settings.blockSize);
                    juce::MidiBuffer midi;
                    float peak = 0.0f;
                    bool wrapped = false;
                    int previousStep = -1;
                    for (int i = 0; i < 1000; ++i)
                    {
                        block.clear();
                        io.processBlock(block, midi);
                        peak = juce::jmax(peak, block.getMagnitude(0, settings.blockSize));
                        const int currentStep = drums->getPreviewStep();
                        wrapped |= currentStep >= 0 && currentStep < previousStep;
                        previousStep = currentStep;
                    }
                    expect(peak > 0.02f, "the pad send carries the live preview to Bus 2 while stopped");
                    expect(wrapped, "the preview loops at the pattern length");
                    expect(engine.getPosition() == pos && engine.getState() == AudioEngine::State::Stopped,
                           "the song stays stopped at the same position");
                    expect(project.getArrangement().tracks[0].empty(), "preview creates no clips");

                    const int stepBeforeSwitch = drums->getPreviewStep();
                    if (auto* padsTab = findButton(editor, "Pads"))
                        padsTab->onClick();
                    auto* stopPreview = findButton(editor, "Stop Preview");
                    expect(stopPreview != nullptr && stopPreview->isVisible(), "the Pads tab can stop the preview");
                    const int blocksPerStep = static_cast<int>(std::ceil(engine.getSamplesPerBeat() * DrumPattern().stepBeats() / settings.blockSize));
                    for (int i = 0; i < blocksPerStep; ++i)
                    {
                        block.clear();
                        io.processBlock(block, midi);
                    }
                    const int stepAfterSwitch = drums->getPreviewStep();
                    const int progress = (stepAfterSwitch - stepBeforeSwitch + pattern.steps) % pattern.steps;
                    expect(stepAfterSwitch >= 0 && progress >= 1 && progress <= 2, "preview advances across the tab switch");

                    if (stopPreview != nullptr)
                        stopPreview->onClick();
                    for (int i = 0; i < 32; ++i)
                    {
                        block.clear();
                        io.processBlock(block, midi);
                    }
                    expectEquals(drums->getPreviewStep(), -1);
                    expect(block.getMagnitude(0, settings.blockSize) < 1.0e-6f);
                }

                expect(drums->loadPad(0, {}, error), error);
                const auto destination = juce::File::createTempFile("hachi-factory-drums");
                expect(project.saveAs(destination, error), error);
                expect(project.load(destination, error), error);
                if (auto* reopened = dynamic_cast<DrumSampler*>(engine.getInstrument(0)))
                {
                    expect(reopened->getFactoryKit() == Kit::electronic);
                    expect(reopened->getPadSample(0) == nullptr, "an explicitly cleared pad stays empty");
                    expect(reopened->getPadSample(1) != nullptr);
                }
                else
                    expect(false, "the drum sampler reopened");
                destination.deleteRecursively();
            }
        }

        beginTest("Recover a played impulse on the selected armed track during playback");
        AudioEngine engine;
        auto& dm = engine.getTracktion().getDeviceManager();
        auto& io = dm.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters params;
        params.sampleRate = 48000;
        params.blockSize = 128;
        io.initialise(params);
        io.prepareToPlay(params.sampleRate, params.blockSize);
        dm.dispatchPendingUpdates();
        for (auto* input : dm.getWaveInputDevices())
            input->setEnabled(true);
        dm.dispatchPendingUpdates();
        Project project(engine);
        engine.getTrack(0).armed = true;
        engine.getTrack(1).armed = true;
        engine.syncNow();
        engine.setPosition(48000 * 4);
        engine.play();
        juce::AudioBuffer<float> block(2, params.blockSize);
        juce::MidiBuffer notes;
        juce::int64 impulsePosition = 0;
        for (int i = 0; i < 240; ++i)
        {
            block.clear();
            if (i == 120)
            {
                auto* ctx = project.getEdit().getCurrentPlaybackContext();
                impulsePosition = engine.toSamples(ctx->globalStreamTimeToEditTime(dm.getCurrentStreamTime()));
                block.setSample(0, 0, 0.75f);
            }
            io.processBlock(block, notes);
        }
        expect(project.canRecall(0));
        expect(!project.canRecall(2));
        juce::String error;
        expect(project.recall(0, error), error);
        expect(project.getArrangement().tracks[1].empty());
        const auto& clips = project.getArrangement().tracks[0];
        expectEquals((int) clips.size(), 1);
        if (clips.size() == 1)
        {
            auto clip = clips.front();
            juce::WavAudioFormat wav;
            std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(clip.file.createInputStream().release(), true));
            expect(reader != nullptr);
            if (reader)
            {
                juce::AudioBuffer<float> data(1, (int) reader->lengthInSamples);
                reader->read(&data, 0, data.getNumSamples(), 0, true, false);
                const float* samples = data.getReadPointer(0);
                auto peak = std::max_element(samples, samples + data.getNumSamples());
                expectWithinAbsoluteError(*peak, 0.75f, 0.001f);
                expectWithinAbsoluteError(clip.start - clip.sourceOffset + (peak - samples), impulsePosition, (juce::int64) 1);
            }
            expect(project.undo());
            expect(project.getArrangement().tracks[0].empty());
        }
        engine.stop();

        beginTest("Recover buffered MIDI notes into the armed MIDI track and undo");
        engine.getTrack(2).midi = true;
        engine.getTrack(2).armed = true;
        engine.syncNow();
        auto id = engine.getAudioTrack(2)->itemID;
        te::MidiInputDevice* midiInput = nullptr;
        for (auto* instance : project.getEdit().getAllInputDevices())
            if (instance->isRecordingActive(id))
                midiInput = dynamic_cast<te::MidiInputDevice*>(&instance->getInputDevice());
        expect(midiInput != nullptr);
        if (midiInput)
        {
            auto on = juce::MidiMessage::noteOn(1, 64, (juce::uint8) 100);
            auto off = juce::MidiMessage::noteOff(1, 64);
            midiInput->handleIncomingMessage(on);
            juce::Thread::sleep(5);
            midiInput->handleIncomingMessage(off);
            expect(project.canRecall(2));
            error.clear();
            expect(project.recall(2, error), error);
            auto& midiLane = project.getArrangement().tracks[2];
            expectEquals((int) midiLane.size(), 1);
            if (!midiLane.empty())
            {
                auto* recovered = project.getMidiClip(midiLane.front().id);
                expect(recovered != nullptr && recovered->getSequence().getNumNotes() == 1);
                expect(project.undo());
                expect(project.getArrangement().tracks[2].empty());
            }
        }
        beginTest("Chord preview plays on the device only when switched on");
        expect(ChordPreview::notesFor("Fmaj7") == juce::Array<int>({ 65, 69, 72, 76 }));
        expect(ChordPreview::notesFor("G/B") == juce::Array<int>({ 59, 67, 71, 74 }));
        expect(ChordPreview::notesFor("unsupported").isEmpty());
        engine.previewChord("Am7");
        block.clear();
        io.processBlock(block, notes);
        expectWithinAbsoluteError(block.getMagnitude(0, params.blockSize), 0.0f, 1e-6f);
        engine.setChordPreviewEnabled(true);
        engine.previewChord("Am7");
        block.clear();
        io.processBlock(block, notes);
        expect(block.getMagnitude(0, params.blockSize) > 0.001f);
        engine.setChordPreviewEnabled(false);
        block.clear();
        io.processBlock(block, notes);
        expectWithinAbsoluteError(block.getMagnitude(0, params.blockSize), 0.0f, 1e-6f);
        project.getFolder().deleteRecursively();
    }
};

class MetronomeModeTests : public juce::UnitTest
{
public:
    MetronomeModeTests() : UnitTest("Metronome modes", "hachi") {}

    void runTest() override
    {
        beginTest("A playback count-in is audible with record-only enabled, then the song starts without click");
        AudioEngine engine;
        auto& devices = engine.getTracktion().getDeviceManager();
        auto& io = devices.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters settings;
        settings.sampleRate = 48000;
        settings.blockSize = 128;
        io.initialise(settings);
        io.prepareToPlay(settings.sampleRate, settings.blockSize);
        devices.dispatchPendingUpdates();
        Project project(engine);
        auto dir = juce::File::createTempFile("hachi-metronome");
        dir.createDirectory();
        auto source = writeWav(dir.getChildFile("guide.wav"), settings.sampleRate, 5 * 48000, 0.125f);
        juce::String error;
        expect(project.importAudio(source, 0, 0, error), error);
        engine.bpm = 120;
        engine.metronomeOn = true;
        engine.metronomeRecordOnly = true;
        engine.countInOn = false;
        engine.playbackCountInOn = true;
        engine.syncNow();
        const auto start = (juce::int64) (3 * settings.sampleRate);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(250);
        engine.setPosition(start);
        engine.play();
        expectWithinAbsoluteError(project.getEdit().getTransport().getPlaybackCountInEndSeconds(), 3.0, 1e-8);

        juce::AudioBuffer<float> block(2, settings.blockSize);
        juce::MidiBuffer midi;
        int clicks = 0, silent = 0, song = 0;
        float peakAfter = 0;
        bool clickActive = false;
        for (int i = 0; i < 920; ++i)
        {
            if (i % 8 == 0)
                juce::Thread::sleep(2);
            block.clear();
            io.processBlock(block, midi);
            auto* context = project.getEdit().getCurrentPlaybackContext();
            const double time = context->getUnloopedPosition().inSeconds();
            const auto magnitude = block.getMagnitude(0, settings.blockSize);
            if (time < 2.99)
            {
                const bool active = magnitude > 0.0001f;
                if (active && !clickActive) ++clicks;
                clickActive = active;
                if (magnitude < 1e-6f) ++silent;
            }
            else if (time > 3.05)
            {
                peakAfter = juce::jmax(peakAfter, magnitude);
                if (block.getRMSLevel(0, 0, settings.blockSize) > 0.05f) ++song;
            }
        }
        expect(clicks >= 4 && silent > 100, "count-in clicks and silent gaps");
        expect(song > 10, "song audio after the count-in");
        expectWithinAbsoluteError(peakAfter, 0.125f, 0.001f, "no metronome mixed into the playing song");
        engine.stop();
        expectEquals(engine.getPosition(), start);

        beginTest("Playback count-in runs once before a loop starting at bar one");
        engine.getTrack(0).mute = true;
        engine.metronomeOn = false;
        engine.punchIn = 0;
        engine.punchOut = 48000;
        engine.setRangeMode(AudioEngine::RangeMode::Loop);
        engine.syncNow();
        engine.setPosition(0);
        engine.play();
        bool heardCountIn = false;
        double earliest = 2.0;
        float peakDuringLoop = 0;
        for (int i = 0; i < 1450; ++i)
        {
            block.clear();
            io.processBlock(block, midi);
            const auto magnitude = block.getMagnitude(0, settings.blockSize);
            auto* context = project.getEdit().getCurrentPlaybackContext();
            const auto elapsed = context->getUnloopedPosition().inSeconds();
            earliest = juce::jmin(earliest, elapsed);
            if (elapsed < 0)
                heardCountIn = heardCountIn || magnitude > 0.001f;
            if (elapsed > 0.05)
                peakDuringLoop = juce::jmax(peakDuringLoop, magnitude);
        }
        expect(heardCountIn, "first timeline position " + juce::String(earliest));
        expectWithinAbsoluteError(peakDuringLoop, 0.0f, 1e-6f);
        expect(project.getEdit().getCurrentPlaybackContext()->getUnloopedPosition().inSeconds() > 1.0);
        engine.stop();

        beginTest("Count-in and record-only preferences are recalled per project");
        auto saved = dir.getChildFile("Song");
        expect(project.saveAs(saved, error), error);
        project.newProject();
        expect(!engine.playbackCountInOn.load());
        expect(project.load(saved, error), error);
        expect(!engine.countInOn.load());
        expect(engine.playbackCountInOn.load());
        expect(engine.metronomeRecordOnly.load());
        dir.deleteRecursively();
    }
};

static MetronomeModeTests metronomeModeTests;
class LyricLayoutTests : public juce::UnitTest
{
public:
    LyricLayoutTests() : UnitTest("Lyric rows", "hachi") {}

    void runTest() override
    {
        beginTest("Later lyrics go below earlier overlapping lyrics and reuse rows when there is room");
        expect(lyricRowsFor({ { 0, 45 }, { 20, 60 }, { 40, 90 }, { 60, 76 }, { 100, 120 } })
               == std::vector<int>({ 0, 1, 2, 3, 0 }));
        expect(lyricRowsFor({ { 0, 20 }, { 20, 40 }, { 40, 60 } }) == std::vector<int>({ 0, 0, 0 }));

        beginTest("An inserted earlier lyric takes the top row while an edited short line can fit beside it");
        expect(lyricRowsFor({ { 40, 100 }, { 70, 130 } }) == std::vector<int>({ 0, 1 }));
        expect(lyricRowsFor({ { 20, 85 }, { 40, 100 }, { 70, 130 } }) == std::vector<int>({ 0, 1, 2 }));
        expect(lyricRowsFor({ { 20, 40 }, { 40, 100 }, { 70, 130 } }) == std::vector<int>({ 0, 0, 1 }));
    }
};

static LyricLayoutTests lyricLayoutTests;
class PluginWindowRequestTests : public juce::UnitTest
{
public:
    PluginWindowRequestTests() : UnitTest("Plugin windows", "hachi") {}

    void runTest() override
    {
        struct Windows final : te::UIBehaviour
        {
            std::unique_ptr<juce::Component> createPluginWindow(te::PluginWindowState&) override
            {
                ++created;
                return std::make_unique<juce::Component>();
            }

            int created = 0;
        };

        auto ui = std::make_unique<Windows>();
        auto* windows = ui.get();
        AudioEngine engine(std::move(ui));
        Project project(engine);
        auto* plugin = engine.getAudioTrack(0)->getVolumePlugin();
        auto& state = *plugin->windowState;
        auto pump = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(150); };

        beginTest("An explicit open waits out a modal and opens exactly one window");
        juce::Component modal;
        modal.enterModalState(false);
        plugin->showWindowExplicitly();
        plugin->showWindowExplicitly();
        pump();
        expectEquals(windows->created, 0);
        modal.exitModalState(0);
        pump();
        expect(state.isWindowShowing());
        expectEquals(windows->created, 1);
        plugin->showWindowExplicitly();
        expectEquals(windows->created, 1);
        state.closeWindowExplicitly();
        expect(!state.isWindowShowing());

        beginTest("Closing a deferred window cancels the pending open");
        modal.enterModalState(false);
        plugin->showWindowExplicitly();
        state.closeWindowExplicitly();
        modal.exitModalState(0);
        pump();
        expect(!state.isWindowShowing());
        expectEquals(windows->created, 1);
    }
};

static PluginWindowRequestTests pluginWindowRequestTests;
class TunerTests : public juce::UnitTest
{
public:
    TunerTests() : UnitTest("Tuner", "hachi") {}

    void runTest() override
    {
        beginTest("The pitch detector identifies guitar and bass fundamentals, including harmonic-rich notes");
        constexpr double rate = 12000;
        std::array<float, TunerCapture::analysisSize> wave {};
        for (double frequency : { 30.868, 41.203, 82.407, 440.0, 659.255, 1318.51 })
        {
            for (size_t i = 0; i < wave.size(); ++i)
            {
                const double phase = juce::MathConstants<double>::twoPi * frequency * static_cast<double>(i) / rate;
                wave[i] = static_cast<float>(0.15 * std::sin(phase) + 0.25 * std::sin(2 * phase));
            }
            const auto detected = TunerCapture::frequencyOf(wave, rate);
            expect(detected > 0);
            if (detected > 0)
                expectWithinAbsoluteError(1200.0 * std::log2(detected / frequency), 0.0, 3.0);
        }

        wave.fill(0.0f);
        expectWithinAbsoluteError(TunerCapture::frequencyOf(wave, rate), 0.0, 1e-9);
        juce::Random random(17);
        for (auto& sample : wave)
            sample = random.nextFloat() - 0.5f;
        expectWithinAbsoluteError(TunerCapture::frequencyOf(wave, rate), 0.0, 1e-9);

        beginTest("The tuner picks up armed hardware inputs and leaves device output silent");
        AudioEngine engine;
        auto& dm = engine.getTracktion().getDeviceManager();
        auto& io = dm.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters settings;
        settings.sampleRate = 48000;
        settings.blockSize = 128;
        io.initialise(settings);
        io.prepareToPlay(settings.sampleRate, settings.blockSize);
        dm.dispatchPendingUpdates();
        dm.setAllWaveInputsToNumChannels(1);
        for (auto* input : dm.getWaveInputDevices())
            input->setEnabled(true);
        dm.dispatchPendingUpdates();

        Project project(engine);
        engine.getTrack(0).inputChannel = 0;
        engine.getTrack(1).inputChannel = 1;
        engine.getTrack(1).armed = true;
        engine.syncNow();
        const auto inputs = engine.getArmedInputChannels();
        expectEquals(static_cast<int>(inputs.size()), 1);
        if (inputs.empty())
            return;
        expectEquals(inputs.front().channel, 1);
        TunerCapture tuner(dm);
        TunerCapture::Channels channels;
        channels.fill(-1);
        channels.front() = inputs.front().channel;
        tuner.setChannels(channels);

        juce::AudioBuffer<float> block(2, settings.blockSize);
        juce::MidiBuffer midi;
        auto feedInputs = [&]
        {
            float peak = 0;
            for (int i = 0; i < 80; ++i)
            {
                for (int s = 0; s < settings.blockSize; ++s)
                {
                    const double phase = juce::MathConstants<double>::twoPi * (i * settings.blockSize + s) / settings.sampleRate;
                    block.setSample(0, s, static_cast<float>(0.7 * std::sin(440 * phase)));
                    block.setSample(1, s, static_cast<float>(0.15 * std::sin(110 * phase)));
                }
                io.processBlock(block, midi);
                peak = juce::jmax(peak, block.getMagnitude(0, settings.blockSize));
            }
            return peak;
        };
        expectWithinAbsoluteError(feedInputs(), 0.0f, 1e-7f);
        const auto reading = tuner.readPitch();
        expect(reading.has_value());
        if (reading)
        {
            expectEquals(reading->channel, 1);
            expectWithinAbsoluteError(reading->frequency, 110.0, 0.1);
        }

        engine.getTrack(0).armed = true;
        expectEquals(static_cast<int>(engine.getArmedInputChannels().size()), 2);
        channels[0] = 0;
        channels[1] = 1;
        tuner.setChannels(channels);
        expectWithinAbsoluteError(feedInputs(), 0.0f, 1e-7f);
        const auto strongest = tuner.readPitch();
        expect(strongest.has_value());
        if (strongest)
        {
            expectEquals(strongest->channel, 0);
            expectWithinAbsoluteError(strongest->frequency, 440.0, 1.0);
        }

        engine.getTrack(0).armed = false;
        engine.getTrack(1).armed = false;
        expect(engine.getArmedInputChannels().empty());
        channels.fill(-1);
        tuner.setChannels(channels);
        expect(!tuner.readPitch());
    }
};

static TunerTests tunerTests;
class PianoRollTests : public juce::UnitTest
{
public:
    PianoRollTests() : UnitTest("Piano roll", "hachi") {}

    void runTest() override
    {
        beginTest("Right-drag selects a group, and paste preserves its note data across clips");
        AudioEngine engine;
        Project project(engine);
        using te::BeatPosition;
        const auto beat = [](double value) { return BeatPosition::fromBeats(value); };
        const auto length = te::BeatDuration::fromBeats(0.25);
        auto& tempo = project.getEdit().tempoSequence;
        auto sample = [&](double n) { return engine.toSamples(tempo.toTime(beat(n))); };
        engine.setTrackMidi(0, true);
        auto* source = project.createMidiClip(0, 0, sample(8));
        auto* destination = project.createMidiClip(0, sample(8), sample(8));
        expect(source != nullptr && destination != nullptr);
        if (source == nullptr || destination == nullptr)
            return;

        auto* first = source->getSequence().addNote(60, beat(0.31), length, 73, 2, nullptr);
        first->setNoteOffVelocity(31, nullptr);
        source->getSequence().addNote(64, beat(0.68), length, 108, 0, nullptr);
        source->getSequence().addNote(68, beat(5), length, 110, 0, nullptr);

        PianoRoll roll(engine, project);
        constexpr int width = 980, height = 406;
        roll.setSize(width, height);
        roll.setVisible(true);
        const auto clipID = [](const auto& clip) { return static_cast<juce::int64>(clip.itemID.getRawID()); };
        roll.setClip(clipID(*source));

        const auto pointAt = [&roll](double n, float y) { return juce::Point<float>(roll.xForBeat(n), y); };
        const auto y = [&roll](int pitch) { return roll.yForNote(pitch) + 4.0f; };
        const auto now = juce::Time::getCurrentTime();
        auto mouse = [&](auto position, auto origin, int buttons, bool dragged = false)
        {
            return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), position, juce::ModifierKeys(buttons),
                                   0, 0, 0, 0, 0, &roll, &roll, now, origin, now, 1, dragged);
        };
        const auto a = pointAt(0.1, y(65)), b = pointAt(1.6, y(59));
        roll.mouseDown(mouse(a, a, juce::ModifierKeys::rightButtonModifier));
        roll.mouseDrag(mouse(b, a, juce::ModifierKeys::rightButtonModifier, true));
        roll.mouseUp(mouse(b, a, 0, true));
        expect(roll.hasSelectedNotes());
        const juce::ModifierKeys command(juce::ModifierKeys::commandModifier);
        roll.keyPressed(juce::KeyPress('C', command, 'c'));
        roll.setClip(clipID(*destination));
        engine.setPosition(sample(10));
        roll.keyPressed(juce::KeyPress('V', command, 'v'));

        auto& notes = destination->getSequence();
        expectEquals(notes.getNumNotes(), 2);
        if (notes.getNumNotes() != 2)
            return;
        expectWithinAbsoluteError(notes.getNote(0)->getStartBeat().inBeats(), 2.0, 1e-6);
        expectWithinAbsoluteError(notes.getNote(1)->getStartBeat().inBeats(), 2.37, 1e-6);
        expectEquals(notes.getNote(0)->getNoteNumber(), 60);
        expectEquals(notes.getNote(1)->getNoteNumber(), 64);
        expectEquals(notes.getNote(0)->getNoteOffVelocity(), 31);
        expectEquals(notes.getNote(1)->getVelocity(), 108);

        beginTest("Quantize snaps selected starts to the chosen grid without changing duration");
        juce::ComboBox* grid = nullptr;
        juce::ComboBox* expression = nullptr;
        for (auto* child : roll.getChildren())
            if (auto* box = dynamic_cast<juce::ComboBox*>(child))
            {
                if (box->getItemText(0) == "1/2") grid = box;
                else if (box->getItemText(0) == "Velocity") expression = box;
            }
        expect(grid != nullptr && expression != nullptr);
        if (grid == nullptr || expression == nullptr)
            return;
        for (const int denominator : { 2, 4, 8, 16, 32 })
            expect(grid->indexOfItemId(denominator) >= 0);
        grid->setSelectedId(8, juce::dontSendNotification);
        roll.keyPressed(juce::KeyPress('Q', {}, 'q'));
        expectWithinAbsoluteError(notes.getNote(1)->getStartBeat().inBeats(), 2.5, 1e-6);
        expectWithinAbsoluteError(notes.getNote(1)->getLengthBeats().inBeats(), length.inBeats(), 1e-6);
        expect(project.undo());
        expectWithinAbsoluteError(notes.getNote(1)->getStartBeat().inBeats(), 2.37, 1e-6);

        beginTest("Dragging a velocity bar changes the selected notes by the same amount");
        auto valueY = [&roll](int value) { return roll.yForValue(value); };
        const auto velocity = pointAt(2, valueY(73)), louder = velocity.translated(0, -5);
        roll.mouseDown(mouse(velocity, velocity, juce::ModifierKeys::leftButtonModifier));
        roll.mouseDrag(mouse(louder, velocity, juce::ModifierKeys::leftButtonModifier, true));
        roll.mouseUp(mouse(louder, velocity, 0, true));
        expectEquals(notes.getNote(0)->getVelocity(), 83);
        expectEquals(notes.getNote(1)->getVelocity(), 118);
        expect(project.undo());
        expectEquals(notes.getNote(0)->getVelocity(), 73);

        beginTest("CC points can be added, moved, and removed with undo");
        expression->setSelectedId(66, juce::dontSendNotification); // CC 64, sustain
        const auto controller = pointAt(1.01, valueY(64)), shifted = pointAt(1.51, valueY(95));
        roll.mouseDown(mouse(controller, controller, juce::ModifierKeys::leftButtonModifier));
        roll.mouseDrag(mouse(shifted, controller, juce::ModifierKeys::leftButtonModifier, true));
        roll.mouseUp(mouse(shifted, controller, 0, true));
        auto* cc = notes.getControllerEventAt(beat(1.5), 64);
        expect(cc != nullptr);
        if (cc != nullptr)
        {
            expect(cc->getBeatPosition() == beat(1.5));
            expectEquals(cc->getControllerValue() >> 7, 95);
        }
        roll.mouseDown(mouse(shifted, shifted, juce::ModifierKeys::rightButtonModifier));
        roll.mouseUp(mouse(shifted, shifted, 0));
        expectEquals(notes.getNumControllerEvents(), 0);
        expect(project.undo());
        expectEquals(notes.getNumControllerEvents(), 1);

        beginTest("Piano roll arrows move selected notes without changing spacing");
        roll.keyPressed(juce::KeyPress('A', command, 0));
        expect(roll.keyPressed(juce::KeyPress(juce::KeyPress::rightKey, {}, 0)));
        expectWithinAbsoluteError(notes.getNote(0)->getStartBeat().inBeats(), 2.5, 1e-6);
        expectWithinAbsoluteError(notes.getNote(1)->getStartBeat().inBeats(), 2.87, 1e-6);
        expect(roll.keyPressed(juce::KeyPress(juce::KeyPress::upKey, juce::ModifierKeys::shiftModifier, 0)));
        expectEquals(notes.getNote(0)->getNoteNumber(), 72);
        expectEquals(notes.getNote(1)->getNoteNumber(), 76);
        expect(project.undo());
        expect(project.undo());

        beginTest("Piano roll duplicate places a copy after the selection and is undoable");
        expect(roll.keyPressed(juce::KeyPress('D', command, 0)));
        expectEquals(notes.getNumNotes(), 4);
        if (notes.getNumNotes() == 4)
        {
            expectWithinAbsoluteError(notes.getNote(2)->getStartBeat().inBeats(), 2.62, 1e-6);
            expectWithinAbsoluteError(notes.getNote(3)->getStartBeat().inBeats(), 2.99, 1e-6);
            expectEquals(notes.getNote(2)->getNoteNumber(), 60);
            expectEquals(notes.getNote(3)->getVelocity(), 108);
        }
        expect(project.undo());
        expectEquals(notes.getNumNotes(), 2);

        beginTest("Choosing a scale folds the rows and excludes hidden notes from edits");
        auto* accidental = notes.addNote(63, beat(6), length, 90, 0, nullptr);
        project.setKey({ 0, 0 });   // C major
        roll.refresh();
        roll.keyPressed(juce::KeyPress('A', command, 0));
        expect(roll.keyPressed(juce::KeyPress(juce::KeyPress::upKey, {}, 0)));
        expectEquals(notes.getNote(0)->getNoteNumber(), 62, "C up a step is D");
        expectEquals(notes.getNote(1)->getNoteNumber(), 65, "E up a step is F");
        expectEquals(accidental->getNoteNumber(), 63, "Select All and transpose leave hidden notes alone");
        expect(project.undo());
        expect(project.getKey() == Scales::Key { 0, 0 }, "the key is the song's");
        juce::TextButton* fold = nullptr;
        for (auto* child : roll.getChildren())
            if (auto* button = dynamic_cast<juce::TextButton*>(child); button != nullptr && button->getButtonText() == "Fold")
                fold = button;
        expect(fold != nullptr && fold->isEnabled());
        if (fold != nullptr)
        {
            expect(fold->getToggleState(), "Choosing a scale automatically folds the keyboard");
            expectWithinAbsoluteError(roll.yForNote(62) - roll.yForNote(64), (float) roll.getRowHeight(), 0.01f, "D is right below E");
            expectWithinAbsoluteError(roll.yForNote(64) - roll.yForNote(65), (float) roll.getRowHeight(), 0.01f, "with no row for D#");
            fold->setToggleState(false, juce::sendNotificationSync);
            expectWithinAbsoluteError(roll.yForNote(62) - roll.yForNote(64), 2.0f * (float) roll.getRowHeight(), 0.01f);
        }
        project.setKey({});
        roll.refresh();
        expect(!project.getKey().isSet());

        beginTest("The piano roll zooms in on part of the clip, and back out to all of it");
        const auto whole = roll.viewBeats();
        roll.setViewBeats(whole.getStart() + 2.0, 2.0);
        expectWithinAbsoluteError(roll.viewBeats().getStart(), whole.getStart() + 2.0, 1e-9);
        expectWithinAbsoluteError(roll.viewBeats().getLength(), 2.0, 1e-9);
        expectWithinAbsoluteError((double) roll.xForBeat(whole.getStart() + 2.0), (double) PianoRoll::kKeyboardWidth, 0.01);
        roll.setViewBeats(whole.getStart() + 7.0, 2.0);
        expectWithinAbsoluteError(roll.viewBeats().getEnd(), whole.getEnd(), 1e-9, "no further than the clip's end");
        roll.setViewBeats(0.0, 100.0);
        expect(roll.viewBeats() == whole);
        const int rowHeight = roll.getRowHeight();
        roll.setRowHeight(rowHeight * 2);
        expectEquals(roll.getRowHeight(), rowHeight * 2);
        roll.setRowHeight(1000);
        expectEquals(roll.getRowHeight(), (int) PianoRoll::kMaxRowHeight);

        testKeyboard();
    }

    void testKeyboard()
    {
        beginTest("Clicking the keyboard plays the track's instrument while stopped, and releasing stops it");
        AudioEngine engine;
        auto& dm = engine.getTracktion().getDeviceManager();
        auto& io = dm.getHostedAudioDeviceInterface();
        te::HostedAudioDeviceInterface::Parameters settings;
        settings.sampleRate = 48000;
        settings.blockSize = 128;
        io.initialise(settings);
        io.prepareToPlay(settings.sampleRate, settings.blockSize);
        dm.dispatchPendingUpdates();
        Project project(engine);
        engine.setTrackMidi(0, true);
        juce::String error;
        expect(engine.setInstrument(0, AnalogSynth::xmlTypeName, error) != nullptr, error);
        auto* midiClip = project.addMidiBar(0, 0);
        expect(midiClip != nullptr);
        if (midiClip == nullptr)
            return;

        struct Listener : te::AudioTrack::Listener
        {
            void injectLiveMidiMessage(te::AudioTrack&, const te::MidiMessageWithSource& m, bool&) override
            {
                sent.add((m.isNoteOn() ? 1 : -1) * m.getNoteNumber());
            }
            void recordedMidiMessageSentToPlugins(te::AudioTrack&, const juce::MidiMessage&) override {}
            juce::Array<int> sent;
        } listener;
        auto* track = engine.getAudioTrack(0);
        track->addListener(&listener);
        engine.syncNow();
        dm.dispatchPendingUpdates();
        project.getEdit().dispatchPendingUpdatesSynchronously();

        auto peak = [&](int blocks)
        {
            juce::AudioBuffer<float> block(2, settings.blockSize);
            juce::MidiBuffer midi;
            float p = 0;
            for (int i = 0; i < blocks; ++i)
            {
                block.clear();
                io.processBlock(block, midi);
                p = juce::jmax(p, block.getMagnitude(0, settings.blockSize));
            }
            return p;
        };
        {
            PianoRoll roll(engine, project);
            roll.setSize(980, 406);
            roll.setVisible(true);
            roll.setClip((juce::int64) midiClip->itemID.getRawID());
            auto mouse = [&](int pitch, int buttons)
            {
                const juce::Point<float> p(20.0f, roll.yForNote(pitch) + 4.0f);
                const auto now = juce::Time::getCurrentTime();
                return juce::MouseEvent(juce::Desktop::getInstance().getMainMouseSource(), p, juce::ModifierKeys(buttons),
                                        0, 0, 0, 0, 0, &roll, &roll, now, p, now, 1, false);
            };
            constexpr int left = juce::ModifierKeys::leftButtonModifier;
            auto waitForKeys = [] { juce::MessageManager::getInstance()->runDispatchLoopUntil(250); };
            peak(50);
            expect(peak(50) < 1.0e-4f, "silent to start with");
            roll.mouseDown(mouse(60, left));
            expect(peak(100) > 0.005f, "the key sounds");
            expect(engine.getState() == AudioEngine::State::Stopped);
            roll.mouseDrag(mouse(60, left));
            roll.mouseDrag(mouse(64, left));
            roll.mouseUp(mouse(64, 0));
            // Both releases are within one audio block, so they wait until a later one.
            expect(listener.sent == juce::Array<int>({ 60, 64 }));
            peak(20);
            waitForKeys();
            expect(listener.sent == juce::Array<int>({ 60, 64, -60, -64 }), "each key is pressed and released once");
            peak(2000);
            expect(peak(50) < 1.0e-3f, "and stops");

            roll.mouseDown(mouse(62, juce::ModifierKeys::rightButtonModifier));
            expectEquals(listener.sent.size(), 4, "a right-click plays nothing");
            roll.mouseDown(mouse(62, left));
            roll.setVisible(false);
            waitForKeys();
            expect(listener.sent.size() == 6 && listener.sent.getLast() == -62, "closing the editor releases the key");
            expectEquals(midiClip->getSequence().getNumNotes(), 0, "playing keys adds no notes");
        }
        track->removeListener(&listener);
    }
};

class ShortcutTests : public juce::UnitTest
{
public:
    ShortcutTests() : UnitTest("Keyboard shortcuts", "hachi") {}

    void runTest() override
    {
        using namespace Shortcuts;
        beginTest("Identical keys dispatch according to focus and text input keeps its keys");
        const auto key = [](int code, int flags = 0) { return juce::KeyPress(code, flags, 0); };
        const auto verify = [&](Context context, const juce::KeyPress& k, Command command)
        {
            const auto* binding = Shortcuts::find(context, k);
            expect(binding != nullptr && binding->context == context && binding->command == command);
        };
        verify(Context::Arrangement, key(juce::KeyPress::leftKey), cmdPrevious);
        verify(Context::PianoRoll, key(juce::KeyPress::leftKey), cmdPrevious);
        verify(Context::Songwriting, key(juce::KeyPress::leftKey), cmdPrevious);
        verify(Context::PianoRoll, key('d', juce::ModifierKeys::commandModifier), cmdDuplicate);
        verify(Context::Songwriting, key(juce::KeyPress::returnKey), cmdEditSongNote);
        expect(Shortcuts::find(Context::PianoRoll, key('S')) == nullptr);
        expect(Shortcuts::find(Context::Mixer, key(juce::KeyPress::backspaceKey)) == nullptr);
        expect(Shortcuts::find(Context::Text, key(juce::KeyPress::spaceKey)) == nullptr);
        expect(Shortcuts::find(Context::Text, key('Z', juce::ModifierKeys::commandModifier)) == nullptr);
        expect(Shortcuts::find(Context::Arrangement, key('S', juce::ModifierKeys::altModifier)) == nullptr);
        const auto* help = Shortcuts::find(Context::PianoRoll, key('/', juce::ModifierKeys::commandModifier));
        expect(help != nullptr && help->command == cmdShowShortcuts);
        const auto* tuner = Shortcuts::find(Context::PianoRoll, key('t'));
        expect(tuner != nullptr && tuner->command == cmdShowTuner);
        expect(Shortcuts::find(Context::Text, key('t')) == nullptr);

        beginTest("The songwriting cursor deletes only the selected entry and clears the target on navigation");
        AudioEngine engine;
        Project project(engine);
        TimelineView timeline;
        Ruler ruler(engine, project, timeline);
        ruler.setSize(800, 160);
        ruler.setSongwritingExpanded(true);
        using Entry = Project::SongEntry;
        const auto first = te::BeatPosition::fromBeats(2), second = te::BeatPosition::fromBeats(3);
        project.setSongNote(Entry::Chord, first, "Cm");
        project.setSongNote(Entry::Chord, second, "G7");
        project.setSongNote(Entry::Lyric, first, "This line stays");
        const auto clickChord = [&](te::BeatPosition beat)
        {
            const auto x = timeline.xFor(engine.toSamples(project.getEdit().tempoSequence.toTime(beat)));
            const juce::Point<float> point(x + 3.0f, Ruler::baseHeight + 10.0f);
            const auto now = juce::Time::getCurrentTime();
            const juce::MouseEvent e(juce::Desktop::getInstance().getMainMouseSource(), point,
                                     juce::ModifierKeys::leftButtonModifier, 0, 0, 0, 0, 0,
                                     &ruler, &ruler, now, point, now, 1, false);
            ruler.mouseDown(e);
            ruler.mouseUp(e);
        };
        clickChord(first);
        expect(ruler.hasSelectedSongNote());
        ruler.performSongShortcut(cmdNext);
        expect(!ruler.hasSelectedSongNote());
        ruler.performSongShortcut(cmdDelete);
        expectEquals(static_cast<int>(project.songNotes(Entry::Chord).size()), 2);
        clickChord(second);
        ruler.performSongShortcut(cmdDelete);
        const auto remaining = project.songNotes(Entry::Chord);
        expectEquals(static_cast<int>(remaining.size()), 1);
        if (!remaining.empty())
            expectEquals(remaining.front().text, juce::String("Cm"));
        expectEquals(static_cast<int>(project.songNotes(Entry::Lyric).size()), 1);
        expect(project.undo());
        expectEquals(static_cast<int>(project.songNotes(Entry::Chord).size()), 2);

        beginTest("Shortcut help shows the shared bindings and filters the list");
        ShortcutHelp page;
        auto* search = page.findChildWithID("shortcut-search");
        juce::ListBox* list = nullptr;
        for (auto* child : page.getChildren())
            if (auto* box = dynamic_cast<juce::ListBox*>(child))
                list = box;
        expect(search != nullptr && list != nullptr);
        if (auto* editor = dynamic_cast<juce::TextEditor*>(search); editor != nullptr && list != nullptr)
        {
            auto* model = list->getListBoxModel();
            const auto allRows = model->getNumRows();
            editor->setText("Quantize", false);
            editor->onTextChange();
            expect(allRows > 2);
            expectEquals(model->getNumRows(), 2);
            expect(model->getNameForRow(1).contains("Quantize"));
            editor->setText(Shortcuts::isMac ? "Cmd+E" : "Ctrl+E", false);
            editor->onTextChange();
            expect(model->getNumRows() >= 2);   // a Mac's Shift+Cmd+E contains "Cmd+E"; Linux spells it differently
            expect(model->getNameForRow(1).contains("Export audio"));
            editor->setText("Export", false);
            editor->onTextChange();
            expectEquals(model->getNumRows(), 3, "Export audio and Export stems");
        }
    }
};

class PluginModulationTests : public juce::UnitTest
{
public:
    PluginModulationTests() : juce::UnitTest("Plugin modulation", "hachi") {}

    void runTest() override
    {
        beginTest("A synced bipolar LFO is heard in the export");
        const auto dir = juce::File::createTempFile("hachi-plugin-modulation");
        dir.createDirectory();
        {
            AudioEngine engine;
            Project project(engine);
            auto& edit = project.getEdit();
            const double rate = engine.getSampleRate();
            const auto input = writeWav(dir.getChildFile("tone.wav"), rate, (int) rate, 0.5f);
            juce::String error;
            expect(project.importAudio(input, 0, 0, error), error);

            auto plugin = engine.getAudioTrack(0)->getVolumePlugin();
            expect(PluginModulation::apply(*plugin, *plugin->volParam, te::LFOModifier::waveSquare,
                                           true, 1.f, te::ModifierCommon::quarter, 0.7f));
            auto assignment = PluginModulation::find(*plugin);
            expect(assignment.parameter == plugin->volParam);
            if (assignment.source != nullptr)
            {
                expectEquals((int) assignment.source->bipolar.get(), 1);
                expectEquals((int) assignment.source->syncType.get(), (int) te::ModifierCommon::transport);
            }

            const auto output = dir.getChildFile("modulated.wav");
            expect(project.exportMix(output, error), error);
            auto reader = std::unique_ptr<juce::AudioFormatReader>(
                juce::WavAudioFormat().createReaderFor(output.createInputStream().release(), true));
            expect(reader != nullptr);
            if (reader != nullptr && reader->lengthInSamples >= (int) (0.45 * rate))
            {
                juce::AudioBuffer<float> audio(2, (int) reader->lengthInSamples);
                reader->read(&audio, 0, audio.getNumSamples(), 0, true, true);
                const int window = (int) (0.06 * rate);
                const float early = audio.getMagnitude(0, (int) (0.08 * rate), window);
                const float late = audio.getMagnitude(0, (int) (0.34 * rate), window);
                expect(std::abs(early - late) > 0.15f, "the two halves of the LFO cycle have different gain");
            }

            beginTest("Retargeting reuses the LFO and is undoable");
            expect(PluginModulation::apply(*plugin, *plugin->panParam, te::LFOModifier::waveTriangle,
                                           false, 2.5f, te::ModifierCommon::hertz, 0.25f));
            auto retargeted = PluginModulation::find(*plugin);
            expect(retargeted.parameter == plugin->panParam);
            expect(retargeted.source == assignment.source);
            if (retargeted.source != nullptr)
            {
                expectWithinAbsoluteError(retargeted.source->rate.get(), 2.5f, 0.001f);
                expectEquals((int) retargeted.source->bipolar.get(), 0);
            }
            expect(edit.getUndoManager().undo());
            expect(PluginModulation::find(*plugin).parameter == plugin->volParam);

            beginTest("Master inserts have an LFO and removing an insert removes its LFO");
            auto* filter = engine.addEffect(AudioEngine::kMasterBus, FilterEffect::xmlTypeName, error);
            expect(filter != nullptr, error);
            if (filter != nullptr && !filter->getAutomatableParameters().isEmpty())
            {
                auto* target = filter->getAutomatableParameters()[0];
                expect(PluginModulation::apply(*filter, *target, te::LFOModifier::waveSine,
                                               true, 1.f, te::ModifierCommon::hertz, 0.25f));
                auto* modifiers = PluginModulation::getModifierList(*filter);
                const int count = modifiers != nullptr ? modifiers->getModifiers().size() : 0;
                expect(count > 0);
                engine.removeInsert(*filter);
                if (modifiers != nullptr)
                    expectEquals(modifiers->getModifiers().size(), count - 1);
                expect(edit.getUndoManager().undo());
                expectEquals((int) engine.getInserts(AudioEngine::kMasterBus).size(), 1);
            }
        }
        dir.deleteRecursively();
    }
};

static PluginModulationTests pluginModulationTests;

class MidiPatchListTests : public juce::UnitTest
{
public:
    MidiPatchListTests() : juce::UnitTest("MIDI patch lists", "hachi") {}

    void runTest() override
    {
        constexpr auto json = R"({"version":1,"instrument":"Example Keyboard","patches":[
            {"name":"Studio Piano","msb":0,"lsb":0,"program":0,"group":"Pianos"},
            {"name":"Warm Pad","msb":2,"lsb":5,"program":127}
        ]})";
        beginTest("Validate patch names and raw MIDI addresses");
        MidiControlEffect::PatchList list;
        const auto parsed = MidiControlEffect::parsePatchList(json, list);
        expect(parsed.wasOk(), parsed.getErrorMessage());
        expectEquals((int) list.patches.size(), 2);
        if (list.patches.size() != 2)
            return;
        expect(list.patches[1].address == MidiControlEffect::PatchAddress { 2, 5, 127 });
        expectEquals(list.patches[0].group, juce::String("Pianos"));
        const auto parse = [&](juce::String text) { return MidiControlEffect::parsePatchList(text, list); };
        expect(parse(juce::String(json).replace("127", "128")).failed());
        expect(parse(juce::String(json).replace("\"program\":127", "\"program\":\"127\"")).failed());
        expect(parse(juce::String(json).replace("\"msb\":2,\"lsb\":5,\"program\":127",
                                              "\"msb\":0,\"lsb\":0,\"program\":0")).failed());
        expectEquals((int) list.patches.size(), 2, "Invalid input leaves the existing list intact");

        beginTest("Import, recall and select a named patch");
        AudioEngine engine;
        Project project(engine);
        engine.setTrackMidi(0, true);
        juce::String error;
        auto* control = dynamic_cast<MidiControlEffect*>(engine.addEffect(0, MidiControlEffect::xmlTypeName, error));
        expect(control != nullptr, error);
        if (control == nullptr)
            return;

        const auto file = juce::File::createTempFile(".json");
        expect(file.replaceWithText(json));
        const auto loaded = control->loadPatchList(file);
        expect(loaded.wasOk(), loaded.getErrorMessage());
        const auto imported = control->getPatchListText();
        expect(imported.isNotEmpty());
        expect(file.replaceWithText("{}"));
        expect(control->loadPatchList(file).failed());
        file.deleteFile();

        control->selectPatch(list.patches[1].address);
        expect(control->getPatchAddress() == list.patches[1].address);
        auto saved = juce::ValueTree::fromXml(control->state.toXmlString());
        expect(saved.isValid());
        control->clearPatchList();
        expect(control->getPatchListText().isEmpty());
        control->restorePluginStateFromValueTree(saved);
        expectEquals(control->getPatchListText(), imported);

        te::MidiMessageArray midi;
        juce::AudioBuffer<float> audio(2, 512);
        const te::TimeRange range(te::TimePosition(), te::TimeDuration::fromSeconds(512.0 / 48000.0));
        const te::PluginRenderContext context(&audio, 0, 512, &midi, 0.0, range, true, false, false, false);
        control->applyToBuffer(context);
        expectEquals(midi.size(), 48);
        if (midi.size() >= 3)
        {
            expect(midi[0].isControllerOfType(0) && midi[0].getControllerValue() == 2);
            expect(midi[1].isControllerOfType(32) && midi[1].getControllerValue() == 5);
            expect(midi[2].isProgramChange() && midi[2].getProgramChangeNumber() == 127);
        }
    }
};

static MidiPatchListTests midiPatchListTests;

/** Hachi Studio's own effects: in the insert slots like any plugin, and what each one does to sound. */
class EffectTests : public juce::UnitTest
{
public:
    EffectTests() : juce::UnitTest("Effects", "hachi") {}

    static constexpr double kRate = 48000.0;

    /** An effect outside any track, initialised for offline processing. */
    template <typename T>
    struct Standalone
    {
        Standalone(te::Edit& edit)
        {
            plugin = edit.getPluginCache().createNewPlugin(T::xmlTypeName, {});
            effect = dynamic_cast<T*>(plugin.get());
            plugin->baseClassInitialise({ te::TimePosition(), kRate, 512 });
        }
        ~Standalone() { plugin->baseClassDeinitialise(); }
        te::Plugin::Ptr plugin;
        T* effect = nullptr;
        T* operator->() { return effect; }
    };

    static void set(te::AutomatableParameter* p, float v) { p->setParameter(v, juce::sendNotification); }

    static void render(te::Plugin& p, juce::AudioBuffer<float>& b, bool playing = false, double startSeconds = 0.0)
    {
        for (int s = 0; s < b.getNumSamples(); s += 512)
        {
            const int n = juce::jmin(512, b.getNumSamples() - s);
            const te::TimeRange range(te::TimePosition::fromSeconds(startSeconds + s / kRate), te::TimeDuration::fromSeconds(n / kRate));
            te::PluginRenderContext fc(&b, s, n, nullptr, 0.0, range, playing, false, false, false);
            p.applyToBuffer(fc);
        }
    }

    static float sampleAt(const juce::File& file, double seconds)
    {
        juce::WavAudioFormat wav;
        std::unique_ptr<juce::AudioFormatReader> reader(wav.createReaderFor(file.createInputStream().release(), true));
        if (reader == nullptr)
            return -100.0f;
        juce::AudioBuffer<float> buffer((int) reader->numChannels, 1);
        reader->read(&buffer, 0, 1, (juce::int64) (seconds * reader->sampleRate), true, true);
        return buffer.getSample(0, 0);
    }

    static juce::AudioBuffer<float> sine(double hz, double seconds, float level = 0.5f, int channels = 2)
    {
        juce::AudioBuffer<float> b(channels, (int) (seconds * kRate));
        for (int i = 0; i < b.getNumSamples(); ++i)
            for (int ch = 0; ch < channels; ++ch)
                b.setSample(ch, i, level * (float) std::sin(juce::MathConstants<double>::twoPi * hz * i / kRate));
        return b;
    }

    static float rms(const juce::AudioBuffer<float>& b, int ch, double from, double to)
    {
        const int start = (int) (from * kRate), end = juce::jmin(b.getNumSamples(), (int) (to * kRate));
        return b.getRMSLevel(ch, start, end - start);
    }

    /** The strongest frequency within 10% of a guess: a DFT scanned in 0.05 Hz steps. */
    static double frequency(const juce::AudioBuffer<float>& b, double from, double to, double guess)
    {
        const int start = (int) (from * kRate), end = (int) (to * kRate);
        double best = 0, bestPower = -1;
        for (double hz = guess * 0.9; hz <= guess * 1.1; hz += 0.05)
        {
            double re = 0, im = 0;
            const double w = juce::MathConstants<double>::twoPi * hz / kRate;
            for (int i = start; i < end; ++i)
            {
                re += b.getSample(0, i) * std::cos(w * i);
                im += b.getSample(0, i) * std::sin(w * i);
            }
            if (re * re + im * im > bestPower)
                bestPower = re * re + im * im, best = hz;
        }
        return best;
    }

    /** Level of one frequency in dB (a DFT bin, Hann windowed), relative to full scale. */
    static float levelAt(const juce::AudioBuffer<float>& b, double hz, double from, double to)
    {
        const int start = (int) (from * kRate), end = (int) (to * kRate), n = end - start;
        double re = 0, im = 0, wsum = 0;
        for (int i = 0; i < n; ++i)
        {
            const double w = 0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * i / n);
            const double x = b.getSample(0, start + i) * w;
            re += x * std::cos(juce::MathConstants<double>::twoPi * hz * (start + i) / kRate);
            im += x * std::sin(juce::MathConstants<double>::twoPi * hz * (start + i) / kRate);
            wsum += w;
        }
        return juce::Decibels::gainToDecibels((float) (2.0 * std::sqrt(re * re + im * im) / wsum), -200.0f);
    }

    void expectNear(double actual, double expected, double relative, const juce::String& what)
    {
        expect(std::abs(actual - expected) <= relative * expected, what + ": " + juce::String(actual) + ", expected " + juce::String(expected));
    }

    void runTest() override
    {
        AudioEngine engine;
        auto dir = juce::File::createTempFile("hachi-effects");
        dir.createDirectory();
        {
            Project project(engine);
            auto& edit = project.getEdit();
            juce::String error;

            beginTest("Each effect goes in an insert slot, undoes, and offers its controls for automation");
            std::vector<EffectPlugin::Type> types;
            for (auto& t : EffectPlugin::getTypes())
                if (t.kind == EffectPlugin::Kind::Effect)
                    types.push_back(t);
            expect(types.size() >= 7);
            std::map<juce::String, int> trackOf;   // the track each effect went on
            for (size_t i = 0; i < types.size(); ++i)
            {
                const int track = (int) i % kNumTracks;
                trackOf[types[i].xmlType] = track;
                auto* plugin = engine.addEffect(track, types[i].xmlType, error);
                expect(plugin != nullptr, error);
                const auto inserts = engine.getInserts(track);
                expect(!inserts.empty() && inserts.back() == plugin, types[i].name);
                expectEquals(plugin->getName(), types[i].name);
                const auto targets = engine.getAutomationTargets(track);
                expect(std::any_of(targets.begin(), targets.end(), [&](auto& t) { return t.group == types[i].name; }),
                       types[i].name + " can be automated");
            }
            auto find = [&](const char* xmlType) -> te::Plugin*
            {
                for (auto* p : engine.getInserts(trackOf[xmlType]))
                    if (p->getPluginType() == xmlType)
                        return p;
                return nullptr;
            };
            expect(engine.addEffect(7, "hachiNothing", error) == nullptr && error.isNotEmpty());
            const int lastTrack = trackOf[types.back().xmlType];
            const auto before = engine.getInserts(lastTrack).size();
            edit.getUndoManager().undo();
            expectEquals((int) engine.getInserts(lastTrack).size(), (int) before - 1, "undo removes the last one");
            edit.getUndoManager().redo();
            expectEquals((int) engine.getInserts(lastTrack).size(), (int) before, "and redo brings it back");

            beginTest("Effects follow the song tempo");
            auto* delay = dynamic_cast<DelayEffect*>(find(DelayEffect::xmlTypeName));
            expect(delay != nullptr);
            engine.bpm = 90.0;
            engine.syncNow();
            expectWithinAbsoluteError(delay->getTempo(), 90.0, 1.0e-6);
            expectWithinAbsoluteError(delay->getDelaySeconds(), 60.0 / 90.0, 1.0e-6, "a synced quarter note");

            beginTest("Effect settings and bypass survive save and reopen");
            set(delay->feedback, 0.6f);
            set(delay->pingPong, 1.0f);
            dynamic_cast<FilterEffect*>(find(FilterEffect::xmlTypeName))->mode->setParameter(2.0f, juce::sendNotification);
            find(GateEffect::xmlTypeName)->setEnabled(false);
            auto saved = dir.getChildFile("WithEffects");
            expect(project.saveAs(saved, error), error);
            project.newProject();
            expect(project.load(saved, error), error);
            if (auto* reopened = dynamic_cast<DelayEffect*>(find(DelayEffect::xmlTypeName)))
            {
                expectWithinAbsoluteError(reopened->feedback->getCurrentValue(), 0.6f, 1.0e-4f);
                expect(reopened->pingPong->getCurrentValue() > 0.5f);
                expectWithinAbsoluteError(reopened->getTempo(), 90.0, 1.0e-6, "and the tempo");
            }
            else expect(false, "the delay came back");
            if (auto* filter = dynamic_cast<FilterEffect*>(find(FilterEffect::xmlTypeName)))
                expectEquals(juce::roundToInt(filter->mode->getCurrentValue()), 2, "band pass");
            expect(!find(GateEffect::xmlTypeName)->isEnabled(), "the gate is still bypassed");

            auto& fresh = project.getEdit();

            beginTest("Dynamic bell responds to a loud tone and releases its cut when disabled");
            {
                Standalone<EqEffect> eq(fresh);
                auto& band = eq->bands[2];
                set(band.freq, 1000.f);
                set(band.maxCut, 12.f);
                set(band.threshold, -24.f);
                auto buffer = sine(1000, 0.5, 0.5f);
                render(*eq.plugin, buffer);
                expectWithinAbsoluteError(buffer.getMagnitude(0, 16000, 2048), 0.126f, 0.012f);
                set(band.maxCut, 0);
                buffer = sine(1000, 0.5, 0.5f);
                render(*eq.plugin, buffer);
                expectWithinAbsoluteError(buffer.getMagnitude(0, 16000, 2048), 0.5f, 0.005f);
            }
            beginTest("The mastering EQ presets cut only when their range gets loud");
            {
                Standalone<EqEffect> eq(fresh);
                int dynamicPresets = 0;
                for (auto& info : Presets::list(*eq.effect))
                {
                    if (!info.name.startsWith("Master: "))
                        continue;
                    juce::String err;
                    expect(Presets::apply(*eq.effect, info, err), err);
                    // Each one has a dynamic bell; find the first.
                    const EqEffect::Band* dynamic = nullptr;
                    for (auto& b : eq->bands)
                        if (b.isOn() && b.getType() == EqEffect::Bell && b.maxCut->getCurrentValue() > 0.0f)
                            dynamic = dynamic != nullptr ? dynamic : &b;
                    expect(dynamic != nullptr, info.name + " has a dynamic band");
                    if (dynamic == nullptr)
                        continue;
                    ++dynamicPresets;
                    const double hz = dynamic->freq->getCurrentValue();
                    eq.plugin->reset();   // no cut left over from the last preset
                    const double staticDb = eq->responseDb(hz);
                    const auto gainAt = [&](float level)
                    {
                        eq.plugin->reset();
                        auto buffer = sine(hz, 0.5, level);
                        render(*eq.plugin, buffer);
                        return juce::Decibels::gainToDecibels(buffer.getMagnitude(0, 16000, 4096) / level);
                    };
                    const float quiet = gainAt(0.003f), loud = gainAt(0.7f);
                    expectWithinAbsoluteError((double) quiet, staticDb, 0.75, info.name + ": a quiet mix is just EQ'd");
                    expect(loud < quiet - 0.5f * dynamic->maxCut->getCurrentValue(),
                           info.name + ": a loud " + juce::String(juce::roundToInt(hz)) + " Hz is turned down (" + juce::String(quiet, 1)
                               + " dB quiet, " + juce::String(loud, 1) + " dB loud)");
                }
                expectEquals(dynamicPresets, 6);
            }
            beginTest("Stereo Utility swaps channels, sums mono and inverts polarity");
            {
                Standalone<StereoUtility> u(fresh);
                juce::AudioBuffer<float> buffer(2, 1);
                buffer.setSample(0, 0, 0.25f);
                buffer.setSample(1, 0, -0.5f);
                set(u->source, 1);
                render(*u.plugin, buffer);
                expectEquals(buffer.getSample(0, 0), -0.5f);
                expectEquals(buffer.getSample(1, 0), 0.25f);
                set(u->source, 4);
                set(u->invertL, 1);
                render(*u.plugin, buffer);
                expectEquals(buffer.getSample(0, 0), 0.375f);
                expectEquals(buffer.getSample(1, 0), 0.375f);
            }
            beginTest("Transient Shaper separates a leading edge from a sustained signal");
            {
                Standalone<TransientShaper> shaper(fresh);
                juce::AudioBuffer<float> buffer(2, 24000);
                for (int ch = 0; ch < 2; ++ch)
                    std::fill_n(buffer.getWritePointer(ch), buffer.getNumSamples(), 0.2f);
                set(shaper->attack, 6);
                set(shaper->sustain, -6);
                render(*shaper.plugin, buffer);
                expect(buffer.getSample(0, 0) > 0.35f);
                expectWithinAbsoluteError(buffer.getSample(1, 23999), 0.1f, 0.002f);
            }

            beginTest("Noise Gate: closes on quiet noise, opens for a note, and closes after it");
            {
                Standalone<GateEffect> gate(fresh);
                juce::AudioBuffer<float> b(2, (int) kRate);
                juce::Random r(1);
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const bool note = i >= kRate * 0.25 && i < kRate * 0.5;
                    const float v = note ? 0.5f * (float) std::sin(juce::MathConstants<double>::twoPi * 440.0 * i / kRate)
                                         : 0.001f * (r.nextFloat() * 2.0f - 1.0f);
                    b.setSample(0, i, v);
                    b.setSample(1, i, v);
                }
                render(*gate.plugin, b);
                expect(rms(b, 0, 0.0, 0.25) < 1.0e-6f, "quiet noise is gated");
                expectWithinAbsoluteError(rms(b, 0, 0.27, 0.5), 0.5f / std::sqrt(2.0f), 0.01f, "the note passes untouched");
                expect(rms(b, 1, 0.9, 1.0) < 1.0e-5f, "silent again after hold and release");

                set(gate->range, -20.0f);
                juce::AudioBuffer<float> quiet(2, (int) kRate / 2);
                for (int i = 0; i < quiet.getNumSamples(); ++i)
                    quiet.setSample(0, i, 0.001f), quiet.setSample(1, i, 0.001f);
                render(*gate.plugin, quiet);
                expectWithinAbsoluteError(quiet.getSample(0, quiet.getNumSamples() - 1), 0.0001f, 1.0e-5f, "Floor turns it down by 20 dB");
            }

            beginTest("Delay: echoes on the beat, repeats with feedback, and ping-pongs");
            {
                Standalone<DelayEffect> d(fresh);
                d->setTempo(120.0);
                set(d->mix, 1.0f);   // echoes only
                set(d->feedback, 0.5f);
                set(d->lowCut, 20.0f);
                set(d->highCut, 20000.0f);
                juce::AudioBuffer<float> b(2, (int) (kRate * 1.1));
                b.clear();
                b.setSample(0, 0, 1.0f);
                b.setSample(1, 0, 1.0f);
                render(*d.plugin, b);
                expectEquals(b.findMinMax(0, 0, 23000).getEnd(), 0.0f, "nothing before the first echo");
                expectWithinAbsoluteError(b.getSample(0, 24000), 1.0f, 1.0e-3f, "a quarter note at 120 bpm is 24000 samples");
                expectWithinAbsoluteError(b.getSample(0, 48000), 0.5f, 1.0e-3f, "the second echo at half level");
                expect(d->getTailLength() > 2.0, "renders keep the echoes");

                d.plugin->reset();
                set(d->sync, 0.0f);
                set(d->time, 100.0f);
                set(d->pingPong, 1.0f);
                b.clear();
                b.setSample(0, 0, 1.0f);
                b.setSample(1, 0, 1.0f);
                render(*d.plugin, b);
                expectWithinAbsoluteError(b.getSample(0, 4800), 1.0f, 1.0e-3f, "100 ms, first echo on the left");
                expectWithinAbsoluteError(b.getSample(1, 4800), 0.0f, 1.0e-3f);
                expectWithinAbsoluteError(b.getSample(1, 9600), 0.5f, 1.0e-3f, "then the right");
                expectWithinAbsoluteError(b.getSample(0, 9600), 0.0f, 1.0e-3f);
            }

            beginTest("Delay blends normal and pitched echoes and can snap the shifted pitch to a scale");
            {
                Standalone<DelayEffect> d(fresh);
                set(d->sync, 0.f);
                set(d->time, 250.f);
                set(d->feedback, 0.f);
                set(d->lowCut, 20.f);
                set(d->highCut, 20000.f);
                set(d->mix, 1.f);

                const auto play = [&](double hz)
                {
                    d.plugin->reset();
                    auto audio = sine(hz, 1.2);
                    render(*d.plugin, audio);
                    return audio;
                };

                set(d->pitchSemitones, 12.f);
                set(d->pitchMix, 0.5f);
                const auto blended = play(440.0);
                const float normal = levelAt(blended, 440.0, 0.45, 1.1);
                const float octave = levelAt(blended, 880.0, 0.45, 1.1);
                expect(normal > -16.f && octave > -22.f,
                       "Both repeat pitches are present (normal " + juce::String(normal, 1)
                           + " dB, octave " + juce::String(octave, 1) + " dB)");
                expect(rms(blended, 0, 0.0, 0.225) < 0.005f, "The shifter stays on the delayed branch");

                set(d->pitchMix, 1.f);
                set(d->pitchUnit, 0.f);
                set(d->pitchCents, -50.f);
                const auto cents = play(440.0);
                const double expected = 440.0 * std::exp2(-0.5 / 12.0);
                expectNear(frequency(cents, 0.45, 1.1, expected), expected, 0.006, "50 cents down");
                expect(levelAt(cents, expected, 0.45, 1.1) > levelAt(cents, 440.0, 0.45, 1.1) + 15.f,
                       "100% Pitch Mix leaves the shifted branch");

                set(d->pitchUnit, 1.f);
                set(d->pitchSemitones, 1.f);
                set(d->scaleSnap, 1.f);
                set(d->pitchKey, 0.f);
                set(d->pitchScale, 1.f);
                const auto snapped = play(450.0);
                const double b4 = 440.0 * std::exp2(2.0 / 12.0);
                expectNear(frequency(snapped, 0.45, 1.1, b4), b4, 0.006,
                           "The shifted target lands on B in C major");
            }

            beginTest("Auto Pan: sweeps left and right, and locks to the song position");
            {
                Standalone<AutoPanEffect> pan(fresh);
                set(pan->sync, 0.0f);
                set(pan->rate, 1.0f);
                juce::AudioBuffer<float> b(2, (int) kRate);
                for (int ch = 0; ch < 2; ++ch)
                    juce::FloatVectorOperations::fill(b.getWritePointer(ch), 1.0f, b.getNumSamples());
                render(*pan.plugin, b);
                expectWithinAbsoluteError(b.getSample(0, 0), 1.0f, 0.01f, "starts centred");
                expect(b.getSample(0, 12000) < 0.05f && b.getSample(1, 12000) > 1.35f, "a quarter cycle in: right");
                expect(b.getSample(1, 36000) < 0.05f && b.getSample(0, 36000) > 1.35f, "three quarters: left");

                pan.plugin->reset();
                set(pan->sync, 1.0f);
                pan->division->setParameter((float) EffectPlugin::divisionNames().indexOf("1/1"), juce::sendNotification);
                pan->setTempo(120.0);
                juce::AudioBuffer<float> c(2, 4096);
                for (int ch = 0; ch < 2; ++ch)
                    juce::FloatVectorOperations::fill(c.getWritePointer(ch), 1.0f, c.getNumSamples());
                render(*pan.plugin, c, true, 0.5);   // one beat into a four-beat cycle
                expect(c.getSample(0, 2000) < 0.05f && c.getSample(1, 2000) > 1.35f, "synced: right on beat 2");
            }

            beginTest("Filter: low, high pass and notch, with a tempo-synced LFO on the cutoff");
            {
                Standalone<FilterEffect> f(fresh);
                set(f->cutoff, 500.0f);
                set(f->slope, 1.0f);
                auto high = sine(5000.0, 0.5), low = sine(100.0, 0.5);
                render(*f.plugin, high);
                f.plugin->reset();
                render(*f.plugin, low);
                expect(juce::Decibels::gainToDecibels(rms(high, 0, 0.1, 0.5) / 0.3536f) < -60.0f, "24 dB low pass removes 5 kHz");
                expectWithinAbsoluteError(rms(low, 0, 0.1, 0.5), 0.3536f, 0.02f, "and keeps 100 Hz");

                set(f->mode, (float) EffectSvf::HighPass);
                f.plugin->reset();
                low = sine(100.0, 0.5);
                render(*f.plugin, low);
                expect(juce::Decibels::gainToDecibels(rms(low, 0, 0.1, 0.5) / 0.3536f) < -30.0f, "high pass removes 100 Hz");

                set(f->mode, (float) EffectSvf::Notch);
                set(f->cutoff, 1000.0f);
                set(f->slope, 0.0f);
                f.plugin->reset();
                auto mid = sine(1000.0, 0.5);
                render(*f.plugin, mid);
                expect(juce::Decibels::gainToDecibels(rms(mid, 0, 0.2, 0.5) / 0.3536f) < -30.0f, "notch removes its frequency");

                set(f->mode, (float) EffectSvf::LowPass);
                set(f->lfoDepth, 2.0f);
                set(f->lfoSync, 1.0f);
                f->lfoDivision->setParameter((float) EffectPlugin::divisionNames().indexOf("1/1"), juce::sendNotification);
                f->setTempo(120.0);
                f.plugin->reset();
                juce::AudioBuffer<float> b(2, 512);
                b.clear();
                render(*f.plugin, b, true, 0.5);   // the sine LFO's peak
                const float hz = FilterEffect::kMinHz * std::pow(FilterEffect::kMaxHz / FilterEffect::kMinHz, f->getDisplay().value);
                expectWithinAbsoluteError(hz, 4000.0f, 100.0f, "+2 octaves at the LFO's peak");
            }

            beginTest("Pitch Shifter: shifts by semitones, keeps pitch when shifting formants, and lines dry up with wet");
            {
                Standalone<PitchEffect> p(fresh);
                const double latency = p.plugin->getLatencySeconds();
                expect(latency > 0.01 && latency < 0.15, "latency " + juce::String(latency));

                // Signalsmith Stretch tracks peaks between FFT bins, so a pure tone can land up to
                // about 20 cents off: allow 1.5%.
                set(p->pitch, 12.0f);
                auto b = sine(220.0, 2.0);
                render(*p.plugin, b);
                expectNear(frequency(b, 0.5, 1.9, 440.0), 440.0, 0.015, "an octave up");

                set(p->pitch, -7.0f);
                p.plugin->reset();
                b = sine(220.0, 2.0);
                render(*p.plugin, b);
                expectNear(frequency(b, 0.5, 1.9, 146.8), 220.0 * std::pow(2.0, -7.0 / 12.0), 0.015, "a fifth down");

                set(p->pitch, 0.0f);
                set(p->formant, 5.0f);
                p.plugin->reset();
                b = sine(220.0, 2.0);
                render(*p.plugin, b);
                expectNear(frequency(b, 0.5, 1.9, 220.0), 220.0, 0.002, "formants move, pitch doesn't");

                set(p->mix, 0.0f);
                p.plugin->reset();
                const auto in = sine(220.0, 1.0);
                b = in;
                render(*p.plugin, b);
                const int offset = juce::roundToInt(latency * kRate);
                float worst = 0.0f;
                for (int i = offset; i < b.getNumSamples(); ++i)
                    worst = juce::jmax(worst, std::abs(b.getSample(0, i) - in.getSample(0, i - offset)));
                expect(worst < 1.0e-6f, "dry is the input, delayed by the reported latency");
            }

            beginTest("Noise Reduction: learns a noise profile from a quiet bit and takes the noise out");
            {
                const auto noise = [](double seconds, int seed, float level)
                {
                    juce::AudioBuffer<float> b(2, (int) (seconds * kRate));
                    juce::Random random(seed);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < b.getNumSamples(); ++i)
                            b.setSample(ch, i, level * (2.0f * random.nextFloat() - 1.0f));
                    return b;
                };
                // The level of a sine at hz, from its projection over [from, to).
                const auto toneLevel = [](const juce::AudioBuffer<float>& b, double hz, double from, double to)
                {
                    double re = 0, im = 0;
                    const int start = (int) (from * kRate), end = (int) (to * kRate);
                    for (int i = start; i < end; ++i)
                    {
                        const double ph = juce::MathConstants<double>::twoPi * hz * i / kRate;
                        re += b.getSample(0, i) * std::cos(ph);
                        im += b.getSample(0, i) * std::sin(ph);
                    }
                    return 2.0 * std::sqrt(re * re + im * im) / (end - start);
                };

                Standalone<NoiseReductionEffect> p(fresh);
                const int latency = juce::roundToInt(p.plugin->getLatencySeconds() * kRate);
                expectEquals(latency, NoiseReductionEffect::kFftSize);

                // Without a profile it lets everything through, a frame late.
                const auto in = noise(1.0, 1, 0.3f);
                auto b = in;
                render(*p.plugin, b);
                float worst = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = latency; i < b.getNumSamples(); ++i)
                        worst = juce::jmax(worst, std::abs(b.getSample(ch, i) - in.getSample(ch, i - latency)));
                expect(worst < 1.0e-4f, "no profile: the input, delayed by the latency (" + juce::String(worst) + ")");

                // Learning from silence keeps nothing.
                p.plugin->reset();
                p->startLearning();
                juce::AudioBuffer<float> silence(2, (int) kRate);
                silence.clear();
                render(*p.plugin, silence);
                expect(!p->stopLearning() && !p->hasProfile(), "silence isn't a noise profile");

                // Learn the hiss.
                p->startLearning();
                b = noise(2.0, 2, 0.05f);
                render(*p.plugin, b);
                expectNear(p->getSecondsLearnt(), 2.0, 0.1, "seconds heard");
                expect(p->stopLearning() && p->hasProfile(), "learnt");
                expect(!p->isLearning());
                expectNear(p->getProfileSeconds(), 2.0, 0.1, "seconds kept");
                fresh.getUndoManager().undo();
                expect(!p->hasProfile(), "Learn is one undo step");
                fresh.getUndoManager().redo();
                expect(p->hasProfile(), "and redo brings it back");

                // Hiss alone (not the same hiss it learnt from) comes down by about Reduction.
                p.plugin->reset();
                const auto hiss = noise(3.0, 3, 0.05f);
                b = hiss;
                render(*p.plugin, b);
                const float hissDb = juce::Decibels::gainToDecibels(rms(hiss, 0, 1.0, 3.0));
                const float leftDb = juce::Decibels::gainToDecibels(rms(b, 0, 1.0, 3.0));
                logMessage("hiss " + juce::String(hissDb, 1) + " dB, left " + juce::String(leftDb, 1) + " dB");
                expect(hissDb - leftDb > 14.0f && hissDb - leftDb < 20.0f, "Reduction 18 dB takes it down about that much");

                // A tone over the hiss keeps its level.
                p.plugin->reset();
                auto mixed = sine(1000.0, 3.0, 0.3f);
                for (int ch = 0; ch < 2; ++ch)
                    mixed.addFrom(ch, 0, hiss, ch, 0, mixed.getNumSamples());
                b = mixed;
                render(*p.plugin, b);
                const double kept = toneLevel(b, 1000.0, 1.0, 3.0);
                logMessage("tone " + juce::String(kept, 4));
                expectNear(kept, 0.3, 0.3 * 0.06, "the tone comes through");

                // Listen plays what it takes away: most of the hiss, none of the tone.
                set(p->listen, 1.0f);
                p.plugin->reset();
                b = mixed;
                render(*p.plugin, b);
                expect(toneLevel(b, 1000.0, 1.0, 3.0) < 0.3 * 0.1, "the tone isn't in what's removed");
                expect(rms(b, 0, 1.0, 3.0) > 0.5f * rms(hiss, 0, 1.0, 3.0), "the hiss is");
                set(p->listen, 0.0f);

                // Kept with the effect, and read back at another sample rate.
                const auto stored = p->state["noiseProfile"].toString();
                expectEquals((int) NoiseReductionEffect::decodeProfile(stored).size(), NoiseReductionEffect::kBins);
                const float at1k = p->noisePower(juce::roundToInt(1000.0 * NoiseReductionEffect::kFftSize / kRate));
                p.plugin->baseClassDeinitialise();
                p.plugin->baseClassInitialise({ te::TimePosition(), kRate * 2, 512 });
                const float at1kDouble = p->noisePower(juce::roundToInt(1000.0 * NoiseReductionEffect::kFftSize / (kRate * 2)));
                expectNear(at1kDouble, at1k, at1k * 0.5f, "the profile is read by frequency at another rate");
                p.plugin->baseClassDeinitialise();
                p.plugin->baseClassInitialise({ te::TimePosition(), kRate, 512 });

                p->clearProfile();
                expect(!p->hasProfile(), "Clear forgets it");
            }

            beginTest("Pitch Correct: finds a voice's pitch, picks the scale's nearest note, and tunes to it");
            {
                // A voice-like tone: a fundamental with a few harmonics.
                const auto voice = [](double hz, double seconds)
                {
                    juce::AudioBuffer<float> b(2, (int) (seconds * kRate));
                    for (int i = 0; i < b.getNumSamples(); ++i)
                    {
                        const double ph = juce::MathConstants<double>::twoPi * hz * i / kRate;
                        const auto v = (float) (0.3 * std::sin(ph) + 0.15 * std::sin(2 * ph) + 0.08 * std::sin(3 * ph) + 0.04 * std::sin(4 * ph));
                        b.setSample(0, i, v);
                        b.setSample(1, i, v);
                    }
                    return b;
                };

                for (double hz : { 82.0, 147.0, 330.0, 440.0, 990.0 })
                {
                    const auto b = voice(hz, 0.1);
                    std::vector<float> decimated;
                    for (int i = 0; i + 4 <= b.getNumSamples(); i += 4)
                        decimated.push_back(b.getSample(0, i));
                    const double found = PitchCorrectEffect::detectPitch(decimated.data(), 512, kRate / 4, 65.0, 1050.0);
                    expectNear(found, hz, 0.004, "detects " + juce::String(hz) + " Hz");
                }
                std::vector<float> noise(512);
                juce::Random random(3);
                for (auto& v : noise)
                    v = random.nextFloat() - 0.5f;
                expectEquals(PitchCorrectEffect::detectPitch(noise.data(), 512, kRate / 4, 65.0, 1050.0), 0.0, "noise has no pitch");

                const auto cMajor = PitchCorrectEffect::scaleNotes(0, 1);
                expectEquals(PitchCorrectEffect::nearestNote(61.2, cMajor), 62, "C# is not in C major: D is nearer");
                expectEquals(PitchCorrectEffect::nearestNote(60.8, cMajor), 60);
                const auto aMinorPentatonic = PitchCorrectEffect::scaleNotes(9, 5);   // A C D E G
                expectEquals(PitchCorrectEffect::nearestNote(70.0, aMinorPentatonic), 69, "B flat goes to A");
                const auto chromatic = PitchCorrectEffect::scaleNotes(0, 0);
                expectEquals(PitchCorrectEffect::nearestNote(60.6, chromatic, 60), 60, "a note sung between two stays on the one it was on");
                expectEquals(PitchCorrectEffect::nearestNote(60.7, chromatic, 60), 61, "until it's clearly past halfway");

                Standalone<PitchCorrectEffect> p(fresh);
                const double latency = p.plugin->getLatencySeconds();
                expect(latency > 0.01 && latency < 0.09, "latency " + juce::String(latency));

                // A4 sung 40 cents sharp, corrected at once.
                set(p->speed, 0.0f);
                auto b = voice(440.0 * std::pow(2.0, 0.4 / 12.0), 2.0);
                render(*p.plugin, b);
                const double tuned = frequency(b, 0.5, 1.9, 440.0);
                logMessage("tuned " + juce::String(tuned, 2));
                expectNear(tuned, 440.0, 0.004, "to A4");
                expect(p->getDisplay().name == "A4", p->getDisplay().name);

                // Across a singer's range, each note sung 35 cents sharp.
                for (int note : { 43, 50, 57, 64, 76 })   // G2 D3 A3 E4 E5
                {
                    const double in = 440.0 * std::pow(2.0, (note - 69 + 0.35) / 12.0);
                    const double want = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                    p.plugin->reset();
                    b = voice(in, 2.0);
                    render(*p.plugin, b);
                    const double got = frequency(b, 0.5, 1.9, want);
                    logMessage("note " + juce::String(note) + ": " + juce::String(got, 2) + " / " + juce::String(want, 2));
                    expectNear(got, want, 0.004, "MIDI note " + juce::String(note));
                }

                // C major: C#4 sung 30 cents sharp goes to D4; with Amount at zero it stays where it is.
                set(p->scale, 1.0f);
                p.plugin->reset();
                b = voice(277.18 * std::pow(2.0, 0.3 / 12.0), 2.0);
                render(*p.plugin, b);
                const double toD = frequency(b, 0.5, 1.9, 293.66);
                logMessage("to D " + juce::String(toD, 2));
                expectNear(toD, 293.66, 0.004, "a sharp C# in C major goes to D");

                set(p->amount, 0.0f);
                p.plugin->reset();
                b = voice(450.0, 2.0);
                render(*p.plugin, b);
                expectNear(frequency(b, 0.5, 1.9, 450.0), 450.0, 0.004, "Amount 0 leaves it alone");

                // The jumps back along the delay line land in phase: no clicks on a pure tone.
                set(p->amount, 1.0f);
                set(p->scale, 0.0f);
                p.plugin->reset();
                const auto pure = sine(220.0 * std::pow(2.0, 0.45 / 12.0), 2.0, 0.5f);
                b = pure;
                render(*p.plugin, b);
                float steepestIn = 0.0f, steepestOut = 0.0f;
                for (int i = 1; i < b.getNumSamples(); ++i)
                {
                    steepestIn = juce::jmax(steepestIn, std::abs(pure.getSample(0, i) - pure.getSample(0, i - 1)));
                    if (i > (int) (0.2 * kRate))
                        steepestOut = juce::jmax(steepestOut, std::abs(b.getSample(0, i) - b.getSample(0, i - 1)));
                }
                expect(steepestOut < steepestIn * 1.2f, "smooth: " + juce::String(steepestOut) + " vs " + juce::String(steepestIn));
                expectNear(frequency(b, 0.5, 1.9, 220.0), 220.0, 0.004, "and in tune");

                // A slow Speed glides there.
                set(p->amount, 1.0f);
                set(p->scale, 0.0f);
                set(p->speed, 300.0f);
                p.plugin->reset();
                b = voice(440.0 * std::pow(2.0, 0.4 / 12.0), 2.0);
                render(*p.plugin, b);
                const double early = frequency(b, latency + 0.05, latency + 0.12, 445.0);
                const double late = frequency(b, 1.2, 1.9, 440.0);
                logMessage("early " + juce::String(early, 2) + " late " + juce::String(late, 2));
                expect(early > 443.0, "not there yet at first: " + juce::String(early));
                expectNear(late, 440.0, 0.004, "but there in the end");
            }

            beginTest("Compressor: turns down what goes over the threshold by the ratio");
            {
                Standalone<CompressorEffect> c(fresh);
                set(c->threshold, -18.0f);
                set(c->ratio, 4.0f);
                set(c->knee, 0.0f);
                set(c->attack, 1.0f);
                set(c->detect, 1.0f);   // RMS, so a sine reads steadily
                auto b = sine(200.0, 1.0);   // peaks at -6 dB: 12 dB over
                render(*c.plugin, b);
                const float outDb = juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) * std::sqrt(2.0f));
                expectWithinAbsoluteError(outDb, -15.0f, 0.75f, "12 dB over at 4:1 comes out 3 dB over");
                expectWithinAbsoluteError(c->getDisplay().value * 24.0f, 9.0f, 1.0f, "9 dB of reduction shown");

                set(c->ratio, 20.0f);
                c.plugin->reset();
                b = sine(200.0, 1.0);
                render(*c.plugin, b);
                expectWithinAbsoluteError(juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) * std::sqrt(2.0f)), -18.0f, 0.75f,
                                          "infinite ratio holds it at the threshold");

                set(c->ratio, 4.0f);
                c.plugin->reset();
                b = sine(200.0, 1.0, 0.05f);   // -26 dB: under
                render(*c.plugin, b);
                expectWithinAbsoluteError(rms(b, 0, 0.5, 1.0), 0.05f / std::sqrt(2.0f), 0.001f, "under the threshold: untouched");
            }

            beginTest("Compressor key sources: other tracks and buses, never a loop");
            {
                juce::String err;
                auto* comp = dynamic_cast<CompressorEffect*>(engine.addEffect(5, CompressorEffect::xmlTypeName, err));
                expect(comp != nullptr, err);
                if (comp != nullptr)
                {
                    engine.setTrackRoute(5, AudioEngine::Route::Bus1, true);
                    engine.syncNow();
                    auto* own = engine.getAudioTrack(5);
                    auto* bus1 = engine.getAudioTrack(AudioEngine::kFirstStereoBus);
                    auto* bus2 = engine.getAudioTrack(AudioEngine::kFirstStereoBus + 1);
                    const auto sources = comp->getKeySources();
                    auto has = [&](te::AudioTrack* t) { return std::find(sources.begin(), sources.end(), t) != sources.end(); };
                    expect(!has(own), "not its own track");
                    expect(!has(bus1), "not a bus the track feeds");
                    expect(has(engine.getAudioTrack(0)) && has(engine.getAudioTrack(7)), "the other tracks");

                    expect(has(bus2), "Bus 2: the track's send to it is off");
                    comp->setKeySource(bus2);
                    engine.setTrackRoute(5, AudioEngine::Route::Bus2, true);
                    expect(comp->getKeySource() == nullptr, "sending to the key bus disconnects the key: no loop");
                    fresh.getUndoManager().undo();
                    expect(comp->getKeySource() == bus2 && !engine.hasTrackRoute(5, AudioEngine::Route::Bus2),
                           "one undo puts back both");

                    comp->setKeySource(engine.getAudioTrack(0));
                    expect(comp->getKeySource() == engine.getAudioTrack(0));
                    expectEquals(comp->getNumWires(), 4, "main and key wired");
                    expectEquals(comp->getSelectors().front().get(), 1, "the menu shows the first track");
                    fresh.getUndoManager().undo();
                    expect(comp->getKeySource() == bus2, "undo goes back to the previous key");
                    comp->setKeySource(nullptr);
                    expect(comp->getKeySource() == nullptr && comp->getSelectors().front().get() == 0, "back to this track");
                    auto* gate = dynamic_cast<GateEffect*>(engine.addEffect(0, GateEffect::xmlTypeName, err));
                    expect(gate != nullptr, err);
                    if (gate != nullptr)
                    {
                        gate->setKeySource(own);
                        expect(gate->getKeySource() == own);
                        comp->setKeySource(engine.getAudioTrack(0));
                        expect(comp->getKeySource() == nullptr, "a gate and compressor cannot key each other");

                        gate->setKeySource(bus2);
                        expect(gate->getKeySource() == bus2);
                        engine.setTrackRoute(0, AudioEngine::Route::Bus2, true);
                        expect(gate->getKeySource() == nullptr, "a new send disconnects a looping gate key");
                        expect(project.undo());
                        expect(gate->getKeySource() == bus2 && !engine.hasTrackRoute(0, AudioEngine::Route::Bus2));
                        engine.removeInsert(*gate);
                    }
                    engine.removeInsert(*comp);
                    engine.setTrackRoute(5, AudioEngine::Route::Bus1, false);
                }
            }

            beginTest("Limiter: nothing over the ceiling, with the latency it reports");
            {
                Standalone<LimiterEffect> l(fresh);
                set(l->gain, 12.0f);
                set(l->ceiling, -1.0f);
                set(l->release, 5.0f);
                juce::AudioBuffer<float> b(2, (int) kRate);
                juce::Random r(3);
                for (int i = 0; i < b.getNumSamples(); ++i)
                {
                    const float burst = (i / 4800) % 2 == 0 ? 0.9f : 0.1f;   // loud and quiet every 100 ms
                    const float v = burst * (float) std::sin(i * 0.3) + 0.05f * (r.nextFloat() - 0.5f);
                    b.setSample(0, i, v);
                    b.setSample(1, i, -v);
                }
                const auto input = b;
                render(*l.plugin, b);
                const float limit = juce::Decibels::decibelsToGain(-1.0f);
                float peak = 0.0f, truePeak = 0.0f;
                for (int i = 1; i + 2 < b.getNumSamples(); ++i)
                {
                    peak = juce::jmax(peak, std::abs(b.getSample(0, i)));
                    // A 4x Hermite reconstruction between samples
                    const float y0 = b.getSample(0, i - 1), y1 = b.getSample(0, i), y2 = b.getSample(0, i + 1), y3 = b.getSample(0, i + 2);
                    for (float t : { 0.25f, 0.5f, 0.75f })
                    {
                        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
                        truePeak = juce::jmax(truePeak, std::abs(((c3 * t + c2) * t + c1) * t + y1));
                    }
                }
                expect(peak <= limit + 1.0e-6f, "sample peak " + juce::String(peak));
                expect(truePeak <= limit * 1.01f, "inter-sample peak " + juce::String(truePeak));
                const int latency = juce::roundToInt(l.plugin->getLatencySeconds() * kRate);
                expectEquals(latency, 144, "3 ms at 48 kHz");
                // Quiet parts come through at the gain, delayed by the latency.
                const int quiet = 4800 + 2400;   // the middle of the first quiet burst
                expectWithinAbsoluteError(b.getSample(0, quiet + latency), input.getSample(0, quiet) * 3.98f, 0.02f,
                                          "below the ceiling: just the gain (after the release)");
            }

            beginTest("Limiter catches a reconstructed quarter-rate sine peak");
            {
                Standalone<LimiterEffect> l(fresh);
                set(l->ceiling, -1.0f);
                juce::AudioBuffer<float> signal(2, 8192);
                const float sample = std::sqrt(0.5f);
                for (int i = 0; i < signal.getNumSamples(); ++i)
                    for (int ch = 0; ch < 2; ++ch)
                        signal.setSample(ch, i, i % 4 < 2 ? sample : -sample);
                render(*l.plugin, signal);
                // An ideal reconstruction of this steady quarter-rate sine has a
                // peak sqrt(2) times its sample amplitude.
                const float reconstructed = signal.getMagnitude(0, 4096, 2048) / sample;
                expect(reconstructed <= juce::Decibels::decibelsToGain(-1.0f) + 0.002f,
                       "reconstructed peak " + juce::String(reconstructed));
            }

            beginTest("Drive: every model adds harmonics; the lopsided ones add even harmonics");
            {
                Standalone<DriveEffect> d(fresh);
                set(d->cab, (float) DriveEffect::NoCab);
                set(d->tone, 1.0f);
                set(d->drive, 24.0f);
                set(d->bias, 0.5f);
                for (int m = 0; m < 4; ++m)
                {
                    set(d->model, (float) m);
                    d.plugin->reset();
                    auto b = sine(250.0, 0.5, 0.3f);
                    render(*d.plugin, b);
                    const float f1 = levelAt(b, 250.0, 0.1, 0.5), h2 = levelAt(b, 500.0, 0.1, 0.5), h3 = levelAt(b, 750.0, 0.1, 0.5);
                    const auto name = DriveEffect::modelNames()[m];
                    // Overdrive clips the mids (above ~700 Hz) and keeps the lows clean, so 250 Hz drives it less.
                    expect(h3 - f1 > (m == DriveEffect::Overdrive ? -36.0f : -30.0f), name + ": 3rd harmonic " + juce::String(h3 - f1, 1) + " dB");
                    if (m == DriveEffect::Fuzz || m == DriveEffect::Tube)
                        expect(h2 - f1 > -30.0f, name + ": 2nd harmonic " + juce::String(h2 - f1, 1) + " dB");
                    else
                        expect(h2 - f1 < -50.0f, name + ": symmetric, no 2nd harmonic: " + juce::String(h2 - f1, 1) + " dB");
                }

                beginTest("Drive: oversampled, so a loud high note doesn't alias");
                set(d->model, (float) DriveEffect::Distortion);
                set(d->drive, 36.0f);
                d.plugin->reset();
                auto high = sine(7000.0, 0.5, 0.5f);
                render(*d.plugin, high);
                // The 5th harmonic (35 kHz) would fold back to 13 kHz without oversampling.
                const float alias = levelAt(high, 13000.0, 0.1, 0.5) - levelAt(high, 7000.0, 0.1, 0.5);
                expect(alias < -45.0f, "alias at 13 kHz: " + juce::String(alias, 1) + " dB");

                beginTest("Drive: the 4x12 cabinet rolls off the top");
                set(d->drive, 0.0f);
                set(d->model, (float) DriveEffect::Tube);
                set(d->bias, 0.0f);
                set(d->cab, (float) DriveEffect::ClosedStack);
                d.plugin->reset();
                auto mid = sine(1000.0, 0.5, 0.01f), top = sine(9000.0, 0.5, 0.01f);
                render(*d.plugin, mid);
                d.plugin->reset();
                render(*d.plugin, top);
                const float rolloff = levelAt(top, 9000.0, 0.1, 0.5) - levelAt(mid, 1000.0, 0.1, 0.5);
                expect(rolloff < -20.0f, "9 kHz vs 1 kHz: " + juce::String(rolloff, 1) + " dB");
            }

            beginTest("Drive: pedal voices produce harmonics and the Pi tone stack shifts from bass to treble");
            {
                Standalone<DriveEffect> d(fresh);
                set(d->cab, (float) DriveEffect::NoCab);
                set(d->tone, 0.65f);
                set(d->drive, 32.0f);
                const auto names = DriveEffect::modelNames();
                for (int m = DriveEffect::GreenOverdrive; m < names.size(); ++m)
                {
                    set(d->model, (float) m);
                    d.plugin->reset();
                    auto b = sine(1000.0, 0.5, 0.2f);
                    render(*d.plugin, b);
                    const float fundamental = levelAt(b, 1000.0, 0.1, 0.5);
                    const float third = levelAt(b, 3000.0, 0.1, 0.5);
                    expect(fundamental > -40.0f && third - fundamental > -35.0f,
                           names[m] + " produces an audible driven signal with a third harmonic");
                }

                set(d->model, (float) DriveEffect::PiFuzz);
                set(d->drive, 0.0f);
                auto balance = [&](float tone)
                {
                    set(d->tone, tone);
                    d.plugin->reset();
                    auto low = sine(200.0, 0.5, 0.01f);
                    render(*d.plugin, low);
                    d.plugin->reset();
                    auto high = sine(2000.0, 0.5, 0.01f);
                    render(*d.plugin, high);
                    return levelAt(high, 2000.0, 0.1, 0.5) - levelAt(low, 200.0, 0.1, 0.5);
                };
                const float dark = balance(0.0f);
                const float bright = balance(1.0f);
                expect(bright - dark > 15.0f, "the tone stack shifts the spectral balance");
            }

            beginTest("Drive: Tight cuts bass before clipping and each EQ band boosts its range");
            {
                Standalone<DriveEffect> d(fresh);
                set(d->model, (float) DriveEffect::Tube);
                set(d->cab, (float) DriveEffect::NoCab);
                set(d->drive, 0.0f);
                set(d->tone, 1.0f);
                auto measure = [&](double hz)
                {
                    d.plugin->reset();
                    auto b = sine(hz, 0.5, 0.01f);
                    render(*d.plugin, b);
                    return levelAt(b, hz, 0.1, 0.5);
                };

                const float low = measure(80.0);
                const float mid = measure(850.0);
                set(d->tight, 300.0f);
                expect(measure(80.0) < low - 20.0f, "Tight attenuates an 80 Hz input");
                expectWithinAbsoluteError(measure(850.0), mid, 0.5f, "Tight passes upper frequencies");
                set(d->tight, 0.0f);

                const std::pair<te::AutomatableParameter*, double> bands[] {
                    { d->bass, 80.0 }, { d->mids, 850.0 }, { d->treble, 8000.0 }
                };
                for (const auto& [control, hz] : bands)
                {
                    const float flat = measure(hz);
                    set(control, 12.0f);
                    expect(measure(hz) > flat + 9.0f, "the EQ band boosts its own range");
                    set(control, 0.0f);
                }
            }

            beginTest("Drive: bundled Nave cabinets render immediately and save by choice");
            {
                Standalone<DriveEffect> d(fresh);
                set(d->drive, 0.0f);
                set(d->model, (float) DriveEffect::Tube);
                set(d->tone, 1.0f);

                auto renderCab = [&](int cabinet)
                {
                    set(d->cab, (float) cabinet);
                    d.plugin->reset();
                    juce::AudioBuffer<float> click(2, 16384);
                    click.clear();
                    click.setSample(0, 128, 0.1f);
                    click.setSample(1, 128, 0.1f);
                    render(*d.plugin, click);
                    return click;
                };

                const auto names = DriveEffect::cabNames();
                expectEquals(names.size() - (int) DriveEffect::FirstFactoryCab, 9);
                const auto bypass = renderCab(DriveEffect::NoCab);
                auto previous = bypass;
                for (int i = DriveEffect::FirstFactoryCab; i < names.size(); ++i)
                {
                    auto response = renderCab(i);
                    const int count = response.getNumSamples();
                    expect(response.getMagnitude(0, 0, count) > 1.0e-5f, names[i] + " produces audio");
                    response.addFrom(1, 0, bypass, 1, 0, count, -1.0f);
                    expect(response.getMagnitude(1, 0, count) > 1.0e-5f, names[i] + " filters the right channel");
                    const auto original = response;
                    response.addFrom(0, 0, previous, 0, 0, count, -1.0f);
                    expect(response.getMagnitude(0, 0, count) > 1.0e-5f, names[i] + " changes the response");
                    previous = original;
                }

                Standalone<DriveEffect> restored(fresh);
                restored.plugin->restorePluginStateFromValueTree(d.plugin->state.createCopy());
                expectEquals(juce::roundToInt(restored->cab->getCurrentValue()), names.size() - 1);
                expect(restored->getImpulseResponse() == juce::File(), "a factory cabinet needs no project audio file");
            }

            beginTest("Drive: an impulse response loads into the project and is the cabinet");
            {
                Standalone<DriveEffect> d(fresh);
                auto ir = dir.getChildFile("cab-ir.wav");
                {
                    juce::AudioBuffer<float> impulse(1, 1000);
                    impulse.clear();
                    impulse.setSample(0, 0, 1.0f);
                    impulse.setSample(0, 480, 1.0f);   // and an echo 10 ms later
                    ir.deleteFile();
                    std::unique_ptr<juce::OutputStream> stream = ir.createOutputStream();
                    juce::WavAudioFormat wav;
                    auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(kRate).withNumChannels(1).withBitsPerSample(24));
                    writer->writeFromAudioSampleBuffer(impulse, 0, impulse.getNumSamples());
                }
                juce::String err;
                expect(d->loadImpulseResponse(ir, err), err);
                expectEquals(juce::roundToInt(d->cab->getCurrentValue()), (int) DriveEffect::ImpulseResponse, "the cabinet switches to it");
                const auto loaded = d->getImpulseResponse();
                expect(loaded.existsAsFile() && loaded != ir, "copied into the project: " + loaded.getFullPathName());
                std::vector<EffectPlugin::FileReference> refs;
                d->getFileReferences(refs);
                expect(refs.size() == 1 && refs.front().state[refs.front().property].toString().isNotEmpty(), "Save As will copy it");

                set(d->drive, 0.0f);
                set(d->model, (float) DriveEffect::Tube);
                set(d->bias, 0.0f);
                set(d->tone, 1.0f);
                juce::AudioBuffer<float> silence(2, 4800);
                for (int i = 0; i < 20; ++i)   // the convolution loads its IR in the background
                {
                    silence.clear();
                    render(*d.plugin, silence);
                    juce::Thread::sleep(20);
                }
                juce::AudioBuffer<float> click(2, 4800);
                click.clear();
                for (int i = 1000; i < 1010; ++i)
                    click.setSample(0, i, 0.01f), click.setSample(1, i, 0.01f);
                render(*d.plugin, click);
                const int latency = juce::roundToInt(d.plugin->getLatencySeconds() * kRate);
                auto energy = [&](int from, int to)
                {
                    float e = 0.0f;
                    for (int i = from; i < to; ++i)
                        e += click.getSample(0, i) * click.getSample(0, i);
                    return e;
                };
                const float direct = energy(1000 + latency - 5, 1000 + latency + 30);
                const float echo = energy(1480 + latency - 5, 1480 + latency + 30);
                const float between = energy(1000 + latency + 100, 1480 + latency - 50);
                expect(direct > 1.0e-8f && echo > direct * 0.5f, "the click and its echo 10 ms later");
                expect(between < echo * 0.05f, "nothing much in between (just the filters' tail)");

                expect(d->loadImpulseResponse({}, err));
                expect(d->getImpulseResponse() == juce::File(), "cleared");
            }

            beginTest("Chorus: Juno is wide stereo at the input's level; CE-2 is mono and moving; Dimension is wide; Mix 0 is dry");
            {
                Standalone<ChorusEffect> c(fresh);
                auto correlation = [](const juce::AudioBuffer<float>& b, int from)
                {
                    double lr = 0, ll = 0, rr = 0;
                    for (int i = from; i < b.getNumSamples(); ++i)
                    {
                        const double l = b.getSample(0, i), r = b.getSample(1, i);
                        lr += l * r; ll += l * l; rr += r * r;
                    }
                    return lr / std::sqrt(ll * rr + 1.0e-20);
                };
                auto wobble = [](const juce::AudioBuffer<float>& b, int ch)   // how much the level moves, 20 ms windows
                {
                    float lo = 1e9f, hi = 0.0f;
                    for (int start = (int) kRate / 4; start + 960 < b.getNumSamples(); start += 960)
                    {
                        const float level = b.getRMSLevel(ch, start, 960);
                        lo = juce::jmin(lo, level); hi = juce::jmax(hi, level);
                    }
                    return juce::Decibels::gainToDecibels(hi / juce::jmax(lo, 1.0e-9f));
                };

                set(c->mode, (float) ChorusEffect::JunoI);
                set(c->hiss, 0.0f);
                auto b = sine(440.0, 2.0, 0.3f);
                render(*c.plugin, b);
                expect(correlation(b, (int) kRate / 4) < 0.9, "Juno I: left and right differ");
                expectWithinAbsoluteError(juce::Decibels::gainToDecibels(rms(b, 0, 0.25, 2.0) / (0.3f / std::sqrt(2.0f))), 0.0f, 3.0f,
                                          "about the input's level");

                set(c->mode, (float) ChorusEffect::CE2);
                set(c->depth, 1.0f);
                set(c->rate, 1.0f);
                c.plugin->reset();
                b = sine(1000.0, 2.0, 0.3f);
                render(*c.plugin, b);
                expectWithinAbsoluteError((float) correlation(b, (int) kRate / 4), 1.0f, 1.0e-4f, "CE-2 is mono");
                expect(wobble(b, 0) > 3.0f, "CE-2 beats as the delay moves: " + juce::String(wobble(b, 0), 1) + " dB");

                set(c->mode, (float) ChorusEffect::Dimension3);
                c.plugin->reset();
                b = sine(1000.0, 2.0, 0.3f);
                render(*c.plugin, b);
                expect(correlation(b, (int) kRate / 4) < 0.95, "Dimension is wide");

                set(c->mix, 0.0f);
                c.plugin->reset();
                const auto in = sine(330.0, 0.5, 0.3f);
                b = in;
                render(*c.plugin, b);
                float diff = 0.0f;
                for (int i = 0; i < b.getNumSamples(); ++i)
                    diff = juce::jmax(diff, std::abs(b.getSample(0, i) - in.getSample(0, i)));
                expect(diff < 1.0e-6f, "Mix 0: dry");
            }

            beginTest("Modulation factory presets select and render all five new modes");
            {
                Standalone<ChorusEffect> mod(fresh);
                expectEquals(mod.effect->getName(), juce::String("Modulation"));
                expectEquals(Presets::folderFor(*mod.effect).getFileName(), juce::String("Chorus"));
                const auto legacy = Presets::find(*mod.effect, "CE-2 Guitar", true);
                expect(legacy.has_value());
                if (legacy)
                {
                    juce::String error;
                    expect(Presets::apply(*mod.effect, *legacy, error), error);
                    expectEquals(juce::roundToInt(mod->mode->getCurrentValue()), (int) ChorusEffect::CE2);
                    expectWithinAbsoluteError(mod->rate->getCurrentValue(), 0.9f, 0.001f);
                }

                int newPresets = 0;
                std::set<int> modes;
                for (const auto& preset : Presets::list(*mod.effect))
                {
                    if (!preset.factory || preset.tree["category"].toString().isEmpty()
                        || preset.tree["category"].toString() == "Chorus")
                        continue;
                    ++newPresets;
                    juce::String error;
                    expect(Presets::apply(*mod.effect, preset, error), preset.name + " " + error);
                    modes.insert(juce::roundToInt(mod->mode->getCurrentValue()));
                    mod.plugin->reset();
                    const auto input = sine(660.0, 1.0f, 0.3f);
                    auto output = input;
                    render(*mod.plugin, output);
                    float difference = 0.0f;
                    bool finite = true;
                    for (int ch = 0; ch < output.getNumChannels(); ++ch)
                        for (int i = 0; i < output.getNumSamples(); ++i)
                        {
                            const auto sample = output.getSample(ch, i);
                            finite = finite && std::isfinite(sample) && std::abs(sample) < 2.0f;
                            difference = std::max(difference, std::abs(sample - input.getSample(ch, i)));
                        }
                    expect(finite, preset.name + " remains bounded");
                    expect(difference > 0.02f, preset.name + " changes the signal");
                }
                expectEquals(newPresets, 12);
                expect(modes == std::set<int> { ChorusEffect::Flanger, ChorusEffect::Phaser, ChorusEffect::Vibrato,
                                                ChorusEffect::Tremolo, ChorusEffect::AutoPan });

                for (const auto mode : modes)
                {
                    set(mod->mode, (float) mode);
                    set(mod->mix, 0.0f);
                    mod.plugin->reset();
                    const auto input = sine(440.0, 0.25, 0.3f, 1);
                    auto output = input;
                    render(*mod.plugin, output);
                    expect(std::equal(input.getReadPointer(0), input.getReadPointer(0) + input.getNumSamples(),
                                      output.getReadPointer(0)), "Mix 0 passes mono input through unchanged");
                }
            }

            beginTest("Doubler: the double comes in late and detuned, wide in stereo; Mix 0 is dry; 1 voice is mono");
            {
                Standalone<DoublerEffect> d(fresh);
                set(d->variation, 0.0f);
                set(d->lowCut, 20.0f);
                set(d->highCut, 20000.0f);

                // A click: with Mix all the way up, only the doubles, about Delay later.
                set(d->mix, 1.0f);
                set(d->voices, (float) DoublerEffect::One);
                set(d->detune, 0.0f);
                set(d->delay, 25.0f);
                juce::AudioBuffer<float> click(2, 9600);
                click.clear();
                click.setSample(0, 1000, 1.0f), click.setSample(1, 1000, 1.0f);
                render(*d.plugin, click);
                int peakAt = 0;
                for (int i = 0; i < click.getNumSamples(); ++i)
                    if (std::abs(click.getSample(0, i)) > std::abs(click.getSample(0, peakAt)))
                        peakAt = i;
                expectWithinAbsoluteError(peakAt - 1000, juce::roundToInt(0.025 * kRate), 4, "the double is 25 ms late");
                expect(std::abs(click.getSample(0, 1000)) < 1.0e-6f, "no lead at Mix 100%");

                // Detuned: a sine through the double comes out a few cents off.
                set(d->detune, 20.0f);
                d.plugin->reset();
                auto b = sine(440.0, 2.0, 0.3f);
                render(*d.plugin, b);
                int crossings = 0;
                const int from = (int) kRate / 2, to = (int) (kRate * 1.9);
                for (int i = from + 1; i < to; ++i)
                    if (b.getSample(0, i - 1) < 0.0f && b.getSample(0, i) >= 0.0f)
                        ++crossings;
                const double hz = crossings / ((to - from) / kRate);
                const double cents = 1200.0 * std::log2(hz / 440.0);
                expectWithinAbsoluteError((float) cents, 20.0f, 4.0f, "+20 cents: " + juce::String(cents, 1));
                float diff = 0.0f;
                for (int i = from; i < to; ++i)
                    diff = juce::jmax(diff, std::abs(b.getSample(0, i) - b.getSample(1, i)));
                expect(diff < 1.0e-6f, "1 voice is in the centre");

                // Two voices, spread: left and right differ.
                set(d->voices, (float) DoublerEffect::Two);
                set(d->variation, 0.5f);
                set(d->width, 1.0f);
                set(d->mix, 0.5f);
                d.plugin->reset();
                b = sine(300.0, 2.0, 0.3f);
                render(*d.plugin, b);
                double lr = 0, ll = 0, rr = 0;
                for (int i = from; i < to; ++i)
                {
                    const double l = b.getSample(0, i), r = b.getSample(1, i);
                    lr += l * r; ll += l * l; rr += r * r;
                }
                expect(lr / std::sqrt(ll * rr) < 0.95, "2 voices are wide");
                expect(b.getMagnitude(0, b.getNumSamples()) < 1.0f, "and don't blow up");

                set(d->mix, 0.0f);
                d.plugin->reset();
                const auto in = sine(330.0, 0.5, 0.3f);
                b = in;
                render(*d.plugin, b);
                diff = 0.0f;
                for (int i = 0; i < b.getNumSamples(); ++i)
                    diff = juce::jmax(diff, std::abs(b.getSample(0, i) - in.getSample(0, i)));
                expect(diff < 1.0e-6f, "Mix 0: dry");
            }

            beginTest("EQ: flat by default; a bell, a cut and Output do what the curve says; a band that's off does nothing");
            {
                Standalone<EqEffect> q(fresh);
                auto levelDb = [&](double hz)
                {
                    q.plugin->reset();
                    auto b = sine(hz, 1.0, 0.25f);
                    render(*q.plugin, b);
                    return juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) / (0.25f / std::sqrt(2.0f)));
                };
                for (double hz : { 50.0, 1000.0, 12000.0 })
                    expectWithinAbsoluteError(levelDb(hz), 0.0f, 0.01f, "flat at " + juce::String(hz) + " Hz");

                auto& bell = q->bands[2];
                set(bell.type, (float) EqEffect::Bell);
                set(bell.freq, 1000.0f);
                set(bell.gain, 6.0f);
                set(bell.q, 1.0f);
                expectWithinAbsoluteError(levelDb(1000.0), 6.0f, 0.1f, "+6 dB at the bell's frequency");
                expectWithinAbsoluteError(levelDb(60.0), 0.0f, 0.2f, "nothing far below it");
                expectWithinAbsoluteError((float) q->responseDb(1000.0), 6.0f, 0.01f, "the curve agrees");
                expectWithinAbsoluteError(levelDb(2000.0), (float) q->responseDb(2000.0), 0.1f, "the curve agrees off-centre");

                auto& cut = q->bands[0];
                set(cut.on, 1.0f);
                set(cut.type, (float) EqEffect::LowCut);
                set(cut.freq, 400.0f);
                expect(levelDb(50.0) < -30.0f, "the low cut removes 50 Hz");
                set(cut.on, 0.0f);
                expectWithinAbsoluteError(levelDb(50.0), 0.0f, 0.2f, "switched off, it doesn't");
                expect(!q->isControlActive(*cut.freq) && q->isControlActive(*cut.on), "an off band's controls are dimmed, not its switch");
                set(cut.on, 1.0f);
                expect(!q->isControlActive(*cut.gain) && q->isControlActive(*bell.gain), "a cut has no gain");

                set(cut.on, 0.0f);
                set(bell.gain, 0.0f);
                set(q->output, -6.0f);
                q.plugin->reset();
                auto b = sine(1000.0, 1.0, 0.25f);
                render(*q.plugin, b);
                render(*q.plugin, b);   // the ramp has settled by the second pass
                expectWithinAbsoluteError(juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) / (0.25f / std::sqrt(2.0f))), -12.0f, 0.05f,
                                          "Output -6 dB, twice");

                q->after.active = true;
                q.plugin->reset();
                b = sine(1000.0, 0.2, 0.25f);
                render(*q.plugin, b);
                std::vector<float> seen(1024);
                q->after.read(seen.data(), (int) seen.size());
                expectWithinAbsoluteError(seen.back(), b.getSample(0, b.getNumSamples() - 1), 1.0e-6f, "the analyser sees the output");
            }

            beginTest("De-Esser: turns down loud highs by up to Range, leaves the lows; Split keeps the lows under an S; Listen plays the highs");
            {
                Standalone<DeEsserEffect> d(fresh);
                auto levelDb = [&](std::function<float(int)> signal)
                {
                    d.plugin->reset();
                    juce::AudioBuffer<float> b(2, (int) kRate);
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        b.setSample(0, i, signal(i)), b.setSample(1, i, signal(i));
                    const auto in = b;
                    render(*d.plugin, b);
                    return juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) / rms(in, 0, 0.5, 1.0));
                };
                auto tone = [](double hz, float level) { return [=](int i) { return level * (float) std::sin(juce::MathConstants<double>::twoPi * hz * i / kRate); }; };

                set(d->threshold, -30.0f);
                set(d->range, 10.0f);
                set(d->mode, (float) DeEsserEffect::Wide);
                expectWithinAbsoluteError(levelDb(tone(9000.0, 0.5f)), -10.0f, 0.5f, "Wide: a loud 9 kHz tone is down by Range");
                set(d->mode, (float) DeEsserEffect::Split);
                const float split = levelDb(tone(14000.0, 0.5f));
                expect(split < -8.5f && split > -10.5f, "Split: a loud 14 kHz tone is down by about Range: " + juce::String(split, 1) + " dB");
                expectWithinAbsoluteError(levelDb(tone(200.0, 0.5f)), 0.0f, 0.1f, "200 Hz: untouched");
                expectWithinAbsoluteError(levelDb(tone(9000.0, 0.01f)), 0.0f, 0.2f, "a quiet 9 kHz tone: under the threshold");

                // A loud S over a low note: Split turns down only the S; Wide turns down both
                auto mixture = [](int i)
                {
                    const double t = i / kRate;
                    return 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * 150.0 * t)
                         + 0.4f * (float) std::sin(juce::MathConstants<double>::twoPi * 9000.0 * t);
                };
                auto lowsAfter = [&](int modeValue)
                {
                    set(d->mode, (float) modeValue);
                    d.plugin->reset();
                    juce::AudioBuffer<float> b(2, (int) kRate);
                    for (int i = 0; i < b.getNumSamples(); ++i)
                        b.setSample(0, i, mixture(i)), b.setSample(1, i, mixture(i));
                    render(*d.plugin, b);
                    juce::IIRFilter lp;
                    lp.setCoefficients(juce::IIRCoefficients::makeLowPass(kRate, 1000.0));
                    lp.processSamples(b.getWritePointer(0), b.getNumSamples());
                    juce::IIRFilter lp2;
                    lp2.setCoefficients(juce::IIRCoefficients::makeLowPass(kRate, 1000.0));
                    lp2.processSamples(b.getWritePointer(0), b.getNumSamples());
                    return juce::Decibels::gainToDecibels(rms(b, 0, 0.5, 1.0) / (0.4f / std::sqrt(2.0f)));
                };
                expectWithinAbsoluteError(lowsAfter(DeEsserEffect::Split), 0.0f, 0.5f, "Split: the low note stays");
                expect(lowsAfter(DeEsserEffect::Wide) < -6.0f, "Wide: the low note dips with the S");

                set(d->mode, (float) DeEsserEffect::Split);
                set(d->listen, 1.0f);
                expect(levelDb(tone(150.0, 0.5f)) < -20.0f, "Listen: the lows are gone");
                expect(levelDb(tone(12000.0, 0.5f)) > -1.0f, "Listen: the highs are there");
            }

            beginTest("Reverb: the tail follows Decay, waits for Pre-delay, and Mix 0 is dry");
            {
                Standalone<ReverbEffect> rv(fresh);
                auto db = [](float v) { return juce::Decibels::gainToDecibels(v, -200.0f); };
                auto impulse = [](double seconds)
                {
                    juce::AudioBuffer<float> b(2, (int) (seconds * kRate));
                    b.clear();
                    b.setSample(0, 0, 1.0f);
                    b.setSample(1, 0, 1.0f);
                    return b;
                };
                set(rv->mix, 1.0f);
                set(rv->preDelay, 0.0f);
                auto drop = [&](float seconds)   // how far the tail falls from 0.3 s to 1.3 s
                {
                    set(rv->decay, seconds);
                    rv.plugin->reset();
                    auto b = impulse(1.5);
                    render(*rv.plugin, b);
                    return db(rms(b, 0, 0.25, 0.35)) - db(rms(b, 0, 1.25, 1.35));
                };
                const float shortDrop = drop(0.8f), longDrop = drop(5.0f);
                logMessage("REVERB short " + juce::String(shortDrop) + " long " + juce::String(longDrop));
                expect(shortDrop > 25.0f, "a 0.8 s decay falls " + juce::String(shortDrop, 1) + " dB in a second");
                expect(longDrop < 20.0f && longDrop > 3.0f, "a 5 s decay falls " + juce::String(longDrop, 1) + " dB");

                for (int sp = 0; sp < 6; ++sp)
                {
                    set(rv->space, (float) sp);
                    set(rv->decay, 2.0f);
                    rv.plugin->reset();
                    auto b = impulse(1.0);
                    render(*rv.plugin, b);
                    const float level = rms(b, 0, 0.0, 1.0);
                    expect(std::isfinite(level) && level > 1.0e-4f && level < 0.5f,
                           ReverbEffect::spaceNames()[sp] + " rings: " + juce::String(db(level), 1) + " dB");
                }

                set(rv->space, (float) ReverbEffect::Plate);
                set(rv->preDelay, 200.0f);
                rv.plugin->reset();
                auto b = impulse(0.5);
                render(*rv.plugin, b);
                expect(b.getMagnitude(0, 0, (int) (0.19 * kRate)) < 1.0e-4f, "nothing before the pre-delay");
                expect(b.getMagnitude(0, (int) (0.2 * kRate), (int) (0.3 * kRate)) > 1.0e-3f, "then the reverb");

                set(rv->mix, 0.0f);
                rv.plugin->reset();
                const auto in = sine(330.0, 0.5, 0.3f);
                b = in;
                render(*rv.plugin, b);
                float diff = 0.0f;
                for (int i = 0; i < b.getNumSamples(); ++i)
                    diff = juce::jmax(diff, std::abs(b.getSample(0, i) - in.getSample(0, i)));
                expect(diff < 1.0e-6f, "Mix 0: dry");
            }

            beginTest("Reverb: shimmer climbs an octave, and stays bounded at full shimmer and decay");
            {
                Standalone<ReverbEffect> rv(fresh);
                set(rv->mix, 1.0f);
                set(rv->decay, 4.0f);
                set(rv->preDelay, 0.0f);
                set(rv->lowCut, 20.0f);
                auto burstThenSilence = [&]
                {
                    auto b = sine(440.0, 3.0, 0.3f);
                    for (int ch = 0; ch < 2; ++ch)
                        b.clear(ch, (int) (0.4 * kRate), b.getNumSamples() - (int) (0.4 * kRate));
                    return b;
                };
                auto octaveOverRoot = [&](float amount)
                {
                    set(rv->shimmer, amount);
                    rv.plugin->reset();
                    auto b = burstThenSilence();
                    render(*rv.plugin, b);
                    return levelAt(b, 880.0, 1.5, 2.5) - levelAt(b, 440.0, 1.5, 2.5);
                };
                const float plain = octaveOverRoot(0.0f), shimmering = octaveOverRoot(0.8f);
                logMessage("SHIMMER " + juce::String(plain) + " " + juce::String(shimmering));
                expect(shimmering - plain > 10.0f, "the octave in the tail: " + juce::String(plain, 1) + " dB without shimmer, "
                                                   + juce::String(shimmering, 1) + " dB with");

                set(rv->space, (float) ReverbEffect::Cathedral);
                set(rv->decay, 30.0f);
                set(rv->shimmer, 1.0f);
                set(rv->interval, 4.0f);   // two octaves
                rv.plugin->reset();
                juce::Random random(7);
                juce::AudioBuffer<float> noise(2, (int) (10.0 * kRate));
                for (int i = 0; i < noise.getNumSamples(); ++i)
                {
                    const float v = i < (int) (2.0 * kRate) ? random.nextFloat() * 1.6f - 0.8f : 0.0f;
                    noise.setSample(0, i, v);
                    noise.setSample(1, i, v);
                }
                render(*rv.plugin, noise);
                const float peak = noise.getMagnitude(0, noise.getNumSamples());
                logMessage("PEAK " + juce::String(peak));
                expect(std::isfinite(peak) && peak < 8.0f, "bounded: peak " + juce::String(peak, 2));
            }

            beginTest("Arpeggiator: the patterns");
            {
                using A = ArpeggiatorEffect;
                const std::vector<int> held { 64, 60, 67 };
                expect(A::pattern(A::Up, held, 1) == std::vector<int> { 60, 64, 67 });
                expect(A::pattern(A::Up, held, 2) == std::vector<int> { 60, 64, 67, 72, 76, 79 });
                expect(A::pattern(A::Down, held, 1) == std::vector<int> { 67, 64, 60 });
                expect(A::pattern(A::UpDown, held, 1) == std::vector<int> { 60, 64, 67, 64 });
                expect(A::pattern(A::DownUp, held, 1) == std::vector<int> { 67, 64, 60, 64 });
                expect(A::pattern(A::UpAndDown, held, 1) == std::vector<int> { 60, 64, 67, 67, 64, 60 });
                expect(A::pattern(A::AsPlayed, held, 1) == std::vector<int> { 64, 60, 67 });
                expect(A::pattern(A::Chord, held, 3) == held, "chords ignore octaves");
                expect(A::pattern(A::Up, { 120 }, 2) == std::vector<int> { 120 }, "nothing above 127");
            }

            beginTest("Arpeggiator: in time with the song, stopping when you let go, latching, swinging");
            {
                Standalone<ArpeggiatorEffect> arp(fresh);
                arp->setTempo(120.0);   // a 1/16 step is 0.125 s
                struct Event { double time; int note; bool on; };
                // Runs the arp for a while; `play` gives the keys to press or release in each block.
                auto run = [&](double seconds, bool playing, std::function<void(double, te::MidiMessageArray&)> play)
                {
                    std::vector<Event> out;
                    juce::AudioBuffer<float> audio(2, 512);
                    for (int s0 = 0; s0 < (int) (seconds * kRate); s0 += 512)
                    {
                        const double t = s0 / kRate;
                        te::MidiMessageArray midi;
                        if (play)
                            play(t, midi);
                        audio.clear();
                        const te::TimeRange range(te::TimePosition::fromSeconds(t), te::TimeDuration::fromSeconds(512 / kRate));
                        te::PluginRenderContext fc(&audio, 0, 512, &midi, 0.0, range, playing, false, false, false);
                        arp.plugin->applyToBuffer(fc);
                        for (auto& m : midi)
                            if (m.isNoteOnOrOff() && (t + m.getTimeStamp() < seconds - 1.0e-9 || !m.isNoteOn()))
                                out.push_back({ t + m.getTimeStamp(), m.getNoteNumber(), m.isNoteOn() });   // the last block runs over
                    }
                    return out;
                };
                auto press = [](te::MidiMessageArray& midi, std::initializer_list<int> notes)
                {
                    for (int n : notes)
                        midi.addMidiMessage(juce::MidiMessage::noteOn(1, n, (juce::uint8) 100), 0.0, {});
                };
                auto onsOf = [](const std::vector<Event>& events)
                {
                    std::vector<Event> ons;
                    for (auto& e : events)
                        if (e.on)
                            ons.push_back(e);
                    return ons;
                };

                auto events = run(1.0, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, { 67, 60, 64 }); });
                auto ons = onsOf(events);
                expectEquals((int) ons.size(), 8, "eight sixteenths in a second at 120");
                const int expected[] = { 60, 64, 67, 60, 64, 67, 60, 64 };
                for (size_t i = 0; i < ons.size() && i < 8; ++i)
                {
                    expectEquals(ons[i].note, expected[i]);
                    expectWithinAbsoluteError(ons[i].time, 0.125 * (double) i, 1.0e-6, "on the grid");
                }
                int offs = 0;
                for (auto& e : events)
                    if (!e.on && std::abs(std::fmod(e.time, 0.125) - 0.0625) < 1.0e-6)
                        ++offs;
                expect(offs >= 7, "half-step gates: " + juce::String(offs));

                arp.plugin->reset();
                events = run(0.6, false, [&](double t, auto& midi)
                {
                    if (t > 0.1 && t < 0.1 + 512 / kRate)
                        press(midi, { 60 });
                    if (t > 0.4 && t < 0.4 + 512 / kRate)
                        midi.addMidiMessage(juce::MidiMessage::noteOff(1, 60), 0.0, {});
                });
                ons = onsOf(events);
                expect(!ons.empty() && ons.front().time < 0.1 + 2 * 512 / kRate, "stopped: the first note comes at once");
                expect(!ons.empty() && ons.back().time < 0.41, "and it stops when you let go");
                int sounding = 0;
                for (auto& e : events)
                    sounding += e.on ? 1 : -1;
                expectEquals(sounding, 0, "every note is let go");

                arp.plugin->reset();
                set(arp->latch, 1.0f);
                events = run(1.0, true, [&](double t, auto& midi)
                {
                    if (t == 0.0)
                        press(midi, { 60, 64 });
                    if (t > 0.2 && t < 0.2 + 512 / kRate)
                        for (int n : { 60, 64 })
                            midi.addMidiMessage(juce::MidiMessage::noteOff(1, n), 0.0, {});
                    if (t > 0.5 && t < 0.5 + 512 / kRate)
                        press(midi, { 72 });   // a new chord replaces the latched one
                });
                ons = onsOf(events);
                expectEquals((int) ons.size(), 8, "latched: it keeps going");
                expect(ons.size() == 8 && ons[7].note == 72 && ons[5].note == 72, "the new key replaces the latched chord");
                set(arp->latch, 0.0f);

                arp.plugin->reset();
                set(arp->swing, 0.5f);
                ons = onsOf(run(0.5, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, { 60 }); }));
                expect(ons.size() >= 4, "swung notes");
                if (ons.size() >= 4)
                {
                    expectWithinAbsoluteError(ons[1].time, 0.125 + 0.03125, 1.0e-6, "the off-beat is late");
                    expectWithinAbsoluteError(ons[2].time, 0.25, 1.0e-6, "the beat isn't");
                }
                set(arp->swing, 0.0f);

                arp.plugin->reset();
                set(arp->rhythm, 2.0f); // Tresillo: steps 0, 3, 6
                set(arp->mode, ArpeggiatorEffect::Chord);
                set(arp->vamp, 1.0f);
                ons = onsOf(run(1.0, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, {64, 60, 67}); }));
                expectEquals((int) ons.size(), 4);
                if (ons.size() == 4)
                {
                    expect(ons[0].note == 60 && ons[3].note == 60);
                    expect(ons[1].note + ons[2].note == 64 + 67 && ons[1].note != ons[2].note);
                    expectWithinAbsoluteError(ons[1].time, 0.375, 1.0e-6);
                    expectWithinAbsoluteError(ons[2].time, 0.375, 1.0e-6);
                    expectWithinAbsoluteError(ons[3].time, 0.75, 1.0e-6);
                }

                arp.plugin->reset();
                set(arp->vamp, 0);
                set(arp->rhythm, 0);
                set(arp->strum, 3);
                set(arp->strumTime, 40);
                ons = onsOf(run(0.25, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, {67, 60, 64}); }));
                expectEquals((int) ons.size(), 6);
                if (ons.size() == 6)
                {
                    expect(ons[0].note == 60 && ons[2].note == 67 && ons[3].note == 67 && ons[5].note == 60);
                    expectWithinAbsoluteError(ons[2].time, 0.040, 1.0e-6);
                    expectWithinAbsoluteError(ons[5].time, 0.165, 1.0e-6);
                }

                // Ties: a tied step holds on the note before it, and the gate applies at the end.
                arp.plugin->reset();
                set(arp->strum, 0);
                set(arp->mode, ArpeggiatorEffect::Up);
                set(arp->ties[1], 1.0f);
                set(arp->ties[5], 1.0f);
                set(arp->ties[6], 1.0f);
                events = run(1.0, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, { 67, 60, 64 }); });
                ons = onsOf(events);
                expectEquals((int) ons.size(), 5, "steps 2, 6 and 7 are tied");
                if (ons.size() == 5)
                {
                    const int notes[] = { 60, 64, 67, 60, 64 };
                    const double times[] = { 0.0, 0.25, 0.375, 0.5, 0.875 };
                    for (size_t i = 0; i < 5; ++i)
                    {
                        expectEquals(ons[i].note, notes[i], "the cycle carries on after a tie");
                        expectWithinAbsoluteError(ons[i].time, times[i], 1.0e-6);
                    }
                }
                const auto offOf = [&](int note, double after)
                {
                    for (auto& e : events)
                        if (!e.on && e.note == note && e.time > after + 1.0e-9)
                            return e.time;
                    return -1.0;
                };
                expectWithinAbsoluteError(offOf(60, 0.0), 0.1875, 1.0e-6, "held over one tied step, then half a step");
                expectWithinAbsoluteError(offOf(60, 0.5), 0.8125, 1.0e-6, "held over two");
                int balance = 0;
                for (auto& e : events)
                    balance += e.on ? 1 : -1;
                expect(balance <= 1, "no notes left hanging");

                // A tie holds a whole chord, even over a rest of the rhythm; with nothing to hold
                // it changes nothing.
                arp.plugin->reset();
                for (auto* tie : arp->ties)
                    set(tie, 0.0f);
                set(arp->ties[0], 1.0f);   // after step 7... but at the start there's nothing to hold
                set(arp->ties[2], 1.0f);   // a rest of the rhythm, holding step 1's chord
                set(arp->mode, ArpeggiatorEffect::Chord);
                set(arp->rhythm, 1.0f);   // Offbeat: steps 1, 3, 5, 7
                events = run(0.5, true, [&](double t, auto& midi) { if (t == 0.0) press(midi, { 60, 64, 67 }); });
                ons = onsOf(events);
                expectEquals((int) ons.size(), 6, "chords on steps 1 and 3 only");
                for (size_t i = 0; i < ons.size(); ++i)
                    expectWithinAbsoluteError(ons[i].time, i < 3 ? 0.125 : 0.375, 1.0e-6);
                for (int note : { 60, 64, 67 })
                    expectWithinAbsoluteError(offOf(note, 0.0), 0.3125, 1.0e-6, "the chord holds over step 2");
                set(arp->rhythm, 0.0f);
                for (auto* tie : arp->ties)
                    set(tie, 0.0f);
            }

            beginTest("Arpeggiator: only on MIDI tracks, ahead of the instrument");
            {
                error.clear();
                expect(engine.addEffect(0, ArpeggiatorEffect::xmlTypeName, error) == nullptr && error.contains("MIDI"),
                       "not on an audio track");
                engine.setTrackMidi(7, true);
                auto* a = engine.addEffect(7, ArpeggiatorEffect::xmlTypeName, error);
                expect(a != nullptr, error);
                auto& list = engine.getAudioTrack(7)->pluginList;
                expect(list.indexOf(a) == 0, "first in the chain, so the instrument hears it");
                project.getEdit().getUndoManager().undo();
                expect(list.indexOf(a) < 0, "and it undoes");
                engine.setTrackMidi(7, false);
            }

            beginTest("MIDI Control sends setup before notes and preserves held pitches through edits");
            {
                Standalone<MidiControlEffect> control(fresh);
                const auto configure = [&](const juce::String& name, float value)
                {
                    for (const auto& entry : control->getControls())
                        if (entry.param->paramID == name)
                        {
                            set(entry.param, value);
                            return;
                        }
                    expect(false, "Missing MIDI Control parameter " + name);
                };
                configure("channel", 2);
                configure("transpose", 12);
                configure("scale", 1);
                configure("bankEnabled", 1);
                configure("bankMsb", 4);
                configure("bankLsb", 7);
                configure("program", 12);
                configure("ccEnabled", 1);
                configure("ccType1", 8);  // CC 7: channel volume
                configure("ccValue1", 16383);
                configure("ccType2", 121); // pitch wheel

                te::MidiMessageArray midi;
                juce::AudioBuffer<float> audio(2, 512);
                const te::TimeRange range(te::TimePosition(), te::TimeDuration::fromSeconds(512 / kRate));
                const te::PluginRenderContext context(&audio, 0, 512, &midi, 0.0, range, true, false, false, false);
                midi.addMidiMessage(juce::MidiMessage::noteOn(2, 61, (juce::uint8) 100), 0);
                midi.addMidiMessage(juce::MidiMessage::noteOn(1, 61, (juce::uint8) 100), 0);
                control->applyToBuffer(context);
                expectEquals(midi.size(), 7);
                if (midi.size() == 7)
                {
                    expect(midi[0].isControllerOfType(0) && midi[0].getControllerValue() == 4);
                    expect(midi[1].isControllerOfType(32) && midi[1].getControllerValue() == 7);
                    expect(midi[2].isProgramChange() && midi[2].getProgramChangeNumber() == 12);
                    expect(midi[3].isControllerOfType(7) && midi[3].getControllerValue() == 127);
                    expect(midi[4].isPitchWheel() && midi[4].getPitchWheelValue() == 8192);
                    expect(midi[5].isNoteOn() && midi[5].getChannel() == 2 && midi[5].getNoteNumber() == 72);
                    expect(midi[6].isNoteOn() && midi[6].getChannel() == 1 && midi[6].getNoteNumber() == 61);
                }

                configure("transpose", -12);
                midi.clear();
                midi.addMidiMessage(juce::MidiMessage::noteOff(2, 61), 0);
                control->applyToBuffer(context);
                expectEquals(midi.size(), 1);
                if (midi.size() == 1)
                    expect(midi[0].isNoteOff() && midi[0].getNoteNumber() == 72);

                midi.clear();
                control->midiPanic();
                control->applyToBuffer(context);
                expect(midi.isAllNotesOff);
                expectEquals(midi.size(), 32);
            }

            beginTest("Analog Synth: plays in tune, releases, is silent between notes, and goes mono");
            {
                Standalone<AnalogSynth> syn(fresh);
                set(syn->cutoff, 1.0f);
                set(syn->envAmount, 0.0f);
                set(syn->resonance, 0.0f);
                set(syn->sub, 0.0f);
                set(syn->chorus, 0.0f);
                set(syn->release, 0.1f);
                // Plays `notes` (on at `on`, off at `off`, seconds) into a fresh buffer.
                struct Note { int number; double on, off; };
                auto play = [&](std::vector<Note> notes, double seconds)
                {
                    juce::AudioBuffer<float> b(2, (int) (seconds * kRate));
                    b.clear();
                    for (int s0 = 0; s0 < b.getNumSamples(); s0 += 512)
                    {
                        const int n = juce::jmin(512, b.getNumSamples() - s0);
                        const double t0 = s0 / kRate, t1 = (s0 + n) / kRate;
                        te::MidiMessageArray midi;
                        for (auto& note : notes)
                        {
                            if (note.on >= t0 && note.on < t1)
                                midi.addMidiMessage(juce::MidiMessage::noteOn(1, note.number, (juce::uint8) 100), note.on - t0, {});
                            if (note.off >= t0 && note.off < t1)
                                midi.addMidiMessage(juce::MidiMessage::noteOff(1, note.number), note.off - t0, {});
                        }
                        const te::TimeRange range(te::TimePosition::fromSeconds(t0), te::TimeDuration::fromSeconds(n / kRate));
                        te::PluginRenderContext fc(&b, s0, n, &midi, 0.0, range, true, false, false, false);
                        syn.plugin->applyToBuffer(fc);
                    }
                    return b;
                };
                auto db = [](float v) { return juce::Decibels::gainToDecibels(v, -200.0f); };

                auto silent = play({}, 0.5);
                expect(db(rms(silent, 0, 0.0, 0.5)) < -90.0f, "no notes, no hiss: " + juce::String(db(rms(silent, 0, 0.0, 0.5)), 1) + " dB");

                auto a = play({ { 69, 0.1, 0.6 } }, 1.2);
                const double hz = frequency(a, 0.3, 0.55, 440.0);
                expectWithinAbsoluteError(hz, 440.0, 440.0 * 0.01, "A4 at 8'");
                expect(levelAt(a, 220.0, 0.3, 0.55) < levelAt(a, 440.0, 0.3, 0.55) - 40.0f, "not an octave down");
                expect(db(rms(a, 0, 0.3, 0.55)) > -30.0f, "and loud enough: " + juce::String(db(rms(a, 0, 0.3, 0.55)), 1) + " dB");
                expect(db(rms(a, 0, 1.0, 1.2)) < db(rms(a, 0, 0.3, 0.55)) - 50.0f, "it lets go");
                expect(rms(a, 0, 0.0, 0.095) < 1.0e-4f, "nothing before the note");
                int onset = -1;
                for (int i = 0; i < a.getNumSamples() && onset < 0; ++i)
                    if (std::abs(a.getSample(0, i)) > 1.0e-3f)
                        onset = i;
                expect(onset >= (int) (0.1 * kRate) && onset < (int) (0.1 * kRate) + 480, "the note starts on its sample: " + juce::String(onset));

                beginTest("Analog Synth editor enables live analysis only during its lifetime");
                {
                    const auto previousFactory = EffectPlugin::editorFactory;
                    EffectEditor::install(nullptr, nullptr);
                    {
                        const auto editor = syn.plugin->createEditor();
                        expect(editor != nullptr);
                        expect(syn->scope.active.load());
                        set(syn->pulse, 0.02f);
                        expect(!syn->isControlActive(*syn->pwm));
                        set(syn->pulse, 0.10f);
                        expect(syn->isControlActive(*syn->pwm));
                        set(syn->pulse, 0.0f);
                        play({ { 69, 0.0, 0.08 } }, 0.10);
                        expect(syn->displayCutoff.load() > 0.0f);
                        if (editor != nullptr)
                        {
                            auto image = editor->createComponentSnapshot(editor->getLocalBounds());
                            expect(image.isValid());
                        }
                    }
                    expect(!syn->scope.active.load());
                    EffectPlugin::editorFactory = previousFactory;
                }

                beginTest("Analog Synth LFO morph reaches both ramps and square in both models");
                {
                    Standalone<AnalogSynth> lfo(fresh);
                    lfo->scope.active = true;
                    set(lfo->lfoRate, 0.80f);
                    set(lfo->lfoPitch, 0.45f);
                    juce::AudioBuffer<float> audio(2, 128);
                    const auto trackShape = [&](float shape, bool morph)
                    {
                        set(lfo->lfoWave, morph ? 1.f : 0.f);
                        set(lfo->lfoShape, shape);
                        int ascending = 0, descending = 0, flatTops = 0, highs = 0, lows = 0;
                        float previous = lfo->displayLfo.load();
                        for (int block = 0; block < 640; ++block)
                        {
                            te::MidiMessageArray midi;
                            if (block == 0)
                                midi.addMidiMessage(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0.0, {});
                            const te::TimeRange time(te::TimePosition::fromSeconds(block * 128 / kRate),
                                                     te::TimeDuration::fromSeconds(128 / kRate));
                            const te::PluginRenderContext fc(&audio, 0, 128, &midi, 0.0, time, true, false, false, false);
                            lfo.plugin->applyToBuffer(fc);
                            const float wave = lfo->displayLfo.load();
                            if (block >= 16)
                            {
                                const auto delta = wave - previous;
                                ascending += delta > 0.001f && delta < 0.8f;
                                descending += delta < -0.001f && delta > -0.8f;
                                flatTops += std::abs(wave) >= 0.999f;
                                highs += wave > 0.85f;
                                lows += wave < -0.85f;
                            }
                            previous = wave;
                        }
                        return std::array { ascending, descending, flatTops, highs, lows };
                    };
                    for (float model : { 0.f, 1.f })
                    {
                        set(lfo->envModel, model);
                        const auto down = trackShape(-1.f, true);
                        const auto square = trackShape(0.f, true);
                        const auto up = trackShape(1.f, true);
                        const auto triangle = trackShape(0.f, false);
                        expect(down[1] > 10 * down[0] && down[1] > 30, "Ramp down falls between resets");
                        expect(up[0] > 10 * up[1] && up[0] > 30, "Ramp up rises between resets");
                        expect(square[2] == 624 && square[3] > 0 && square[4] > 0, "Square alternates between its rails");
                        expect(triangle[0] > 15 && triangle[1] > 15 && triangle[2] < 400, "Classic remains triangular");
                    }
                }

                beginTest("Analog Synth waveform faders blend both oscillators continuously");
                const auto level = [&](float saw, float pulse)
                {
                    set(syn->saw, saw);
                    set(syn->pulse, pulse);
                    syn.plugin->reset();
                    const auto signal = play({ { 69, 0.0, 0.65 } }, 0.95);
                    return rms(signal, 0, 0.4, 0.6);
                };
                const auto sawFull = level(1.f, 0.f);
                const auto sawHalf = level(0.5f, 0.f);
                const auto pulseFull = level(0.f, 1.f);
                const auto pulseHalf = level(0.f, 0.5f);
                expect(sawHalf > 0.1f * sawFull && sawHalf < 0.85f * sawFull);
                expect(pulseHalf > 0.1f * pulseFull && pulseHalf < 0.85f * pulseFull);
                set(syn->saw, 1.f);
                set(syn->pulse, 0.f);

                beginTest("Analog Synth factory patches have unique names and categories");
                {
                    juce::StringArray names, categories;
                    const auto patches = Presets::factoryPresets(*syn.effect);
                    for (const auto& patch : patches)
                    {
                        const auto name = patch["name"].toString();
                        expect(!names.contains(name), name);
                        names.add(name);
                        if (const auto category = patch["category"].toString(); category.isNotEmpty())
                            categories.addIfNotAlreadyThere(category);
                    }
                    expectEquals(names.size(), 108);
                    expectEquals(categories.size(), 10);
                    expect(Presets::factoryPresetProblems(*syn.effect).isEmpty());
                }

                set(syn->range, 2.0f);
                auto up = play({ { 69, 0.0, 0.5 } }, 0.5);
                expectWithinAbsoluteError(frequency(up, 0.2, 0.45, 880.0), 880.0, 880.0 * 0.01, "4' is an octave up");
                expect(levelAt(up, 440.0, 0.2, 0.45) < levelAt(up, 880.0, 0.2, 0.45) - 40.0f, "and nothing at 440");
                set(syn->range, 1.0f);

                set(syn->voiceMode, (float) AnalogSynth::Mono);
                auto mono = play({ { 57, 0.0, 0.8 }, { 64, 0.3, 0.8 } }, 0.8);
                expectWithinAbsoluteError(frequency(mono, 0.5, 0.75, 329.63), 329.63, 329.63 * 0.015, "Mono: the last key wins");
                expect(levelAt(mono, 220.0, 0.5, 0.75) < levelAt(mono, 329.63, 0.5, 0.75) - 30.0f, "and the first note's gone");

                set(syn->voiceMode, (float) AnalogSynth::PolyI);
                auto chord = play({ { 57, 0.0, 0.8 }, { 64, 0.0, 0.8 } }, 0.8);
                expect(levelAt(chord, 220.0, 0.3, 0.75) > -40.0f && levelAt(chord, 329.63, 0.3, 0.75) > -40.0f, "Poly: both notes");

                set(syn->chorus, 3.0f);
                auto wide = play({ { 60, 0.0, 0.8 } }, 0.8);
                double lr = 0, ll = 0, rr = 0;
                for (int i = (int) (0.2 * kRate); i < (int) (0.7 * kRate); ++i)
                {
                    lr += wide.getSample(0, i) * wide.getSample(1, i);
                    ll += wide.getSample(0, i) * wide.getSample(0, i);
                    rr += wide.getSample(1, i) * wide.getSample(1, i);
                }
                expect(lr / std::sqrt(ll * rr) < 0.95, "the chorus spreads it");
            }

            // Plays MIDI notes into an instrument: { note, on, off } in seconds.
            struct Hit { int note; double on, off; };
            auto playInto = [&](te::Plugin& p, std::vector<Hit> notes, double seconds)
            {
                p.reset();   // nothing left sounding from the last go
                juce::AudioBuffer<float> b(2, (int) (seconds * kRate));
                b.clear();
                for (int s0 = 0; s0 < b.getNumSamples(); s0 += 512)
                {
                    const int n = juce::jmin(512, b.getNumSamples() - s0);
                    const double t0 = s0 / kRate, t1 = (s0 + n) / kRate;
                    te::MidiMessageArray midi;
                    for (auto& h : notes)
                    {
                        if (h.on >= t0 && h.on < t1)
                            midi.addMidiMessage(juce::MidiMessage::noteOn(1, h.note, (juce::uint8) 127), h.on - t0, {});
                        if (h.off >= t0 && h.off < t1)
                            midi.addMidiMessage(juce::MidiMessage::noteOff(1, h.note), h.off - t0, {});
                    }
                    const te::TimeRange range(te::TimePosition::fromSeconds(t0), te::TimeDuration::fromSeconds(n / kRate));
                    te::PluginRenderContext fc(&b, s0, n, &midi, 0.0, range, true, false, false, false);
                    p.applyToBuffer(fc);
                }
                return b;
            };
            auto writeTone = [&](const juce::String& name, double hz, double seconds)
            {
                auto f = dir.getChildFile(name);
                f.deleteFile();
                auto tone = sine(hz, seconds, 0.5f, 1);
                std::unique_ptr<juce::OutputStream> stream = f.createOutputStream();
                juce::WavAudioFormat wav;
                auto writer = wav.createWriterFor(stream, juce::AudioFormatWriterOptions().withSampleRate(kRate).withNumChannels(1).withBitsPerSample(24));
                writer->writeFromAudioSampleBuffer(tone, 0, tone.getNumSamples());
                return f;
            };

            beginTest("Noise Generator produces coloured noise and plays only held notes when gated");
            {
                Standalone<NoiseGenerator> noise(fresh);
                expect(noise->midiGate->getCurrentValue() > 0.5f);
                set(noise->midiGate, 0.f);
                for (const auto flavour : { NoiseGenerator::White, NoiseGenerator::Pink,
                                           NoiseGenerator::Brown, NoiseGenerator::Blue, NoiseGenerator::Digi })
                {
                    set(noise->flavour, (float) flavour);
                    noise.plugin->reset();
                    juce::AudioBuffer<float> signal(2, 2048);
                    signal.clear();
                    render(*noise.plugin, signal);
                    expect(signal.getRMSLevel(0, 512, 1024) > 1.0e-4f);
                }

                set(noise->flavour, (float) NoiseGenerator::Digi);
                set(noise->midiGate, 1.f);
                noise.plugin->reset();
                juce::AudioBuffer<float> signal(2, 2048);
                for (int ch = 0; ch < 2; ++ch)
                    std::fill_n(signal.getWritePointer(ch), 2048, 0.125f);
                te::MidiMessageArray midi;
                midi.addMidiMessage(juce::MidiMessage::noteOn(1, 69, (juce::uint8) 100), 256.0 / kRate, {});
                midi.addMidiMessage(juce::MidiMessage::noteOn(1, 81, (juce::uint8) 100), 512.0 / kRate, {});
                midi.addMidiMessage(juce::MidiMessage::noteOff(1, 81), 896.0 / kRate, {});
                midi.addMidiMessage(juce::MidiMessage::noteOff(1, 69), 1500.0 / kRate, {});
                const te::TimeRange duration(te::TimePosition(), te::TimeDuration::fromSeconds(2048.0 / kRate));
                const te::PluginRenderContext fc(&signal, 0, 2048, &midi, 0.0, duration, true, false, false, false);
                noise.plugin->applyToBuffer(fc);
                expectEquals(midi.size(), 4, "MIDI passes through");
                expectWithinAbsoluteError(signal.getRMSLevel(0, 0, 256), 0.f, 0.00001f, "silent before key down");
                expectWithinAbsoluteError(signal.getRMSLevel(0, 1800, 200), 0.f, 0.00001f, "silent after release");

                const auto periodicError = [&](int start, int lag)
                {
                    float difference = 0.f;
                    for (int i = start; i < start + 160; ++i)
                        difference += std::abs(signal.getSample(0, i) - signal.getSample(0, i + lag));
                    return difference;
                };
                expect(periodicError(600, 55) < periodicError(600, 70) * 0.3f, "upper A has the shorter period");
                expect(periodicError(1000, 109) < periodicError(1000, 55) * 0.3f,
                       "releasing the upper key returns to the held lower A");
            }

            beginTest("A MIDI clip plays gated Digi noise through the instrument slot");
            {
                AudioEngine noiseEngine;
                Project song(noiseEngine);
                noiseEngine.setTrackMidi(0, true);
                juce::String error;
                auto* noise = dynamic_cast<NoiseGenerator*>(noiseEngine.setInstrument(0, NoiseGenerator::xmlTypeName, error));
                expect(noiseEngine.getInstrument(0) == noise);
                expect(noiseEngine.getInserts(0).empty());
                auto* clip = song.addMidiBar(0, 0);
                expect(noise != nullptr && clip != nullptr, error);
                if (noise != nullptr && clip != nullptr)
                {
                    set(noise->flavour, (float) NoiseGenerator::Digi);
                    set(noise->midiGate, 1.f);
                    clip->getSequence().addNote(69, te::BeatPosition::fromBeats(1.0),
                                               te::BeatDuration::fromBeats(1.0), 100, 0,
                                               &song.getEdit().getUndoManager());
                    const auto file = dir.getChildFile("gated-noise.wav");
                    expect(song.exportMix(file, error), error);
                    std::unique_ptr<juce::AudioFormatReader> reader(
                        juce::WavAudioFormat().createReaderFor(file.createInputStream().release(), true));
                    expect(reader != nullptr);
                    if (reader != nullptr)
                    {
                        const int count = (int) (0.05 * reader->sampleRate);
                        juce::AudioBuffer<float> audio(2, count);
                        const auto levelAtBeat = [&](double beat)
                        {
                            const auto time = song.getEdit().tempoSequence.toTime(te::BeatPosition::fromBeats(beat));
                            reader->read(&audio, 0, count, juce::roundToInt(time.inSeconds() * reader->sampleRate), true, true);
                            return audio.getMagnitude(0, count);
                        };
                        expect(levelAtBeat(0.25) < 0.00001f && levelAtBeat(2.25) < 0.00001f);
                        expect(levelAtBeat(1.25) > 0.005f);
                    }
                }
                song.getFolder().deleteRecursively();
            }

            beginTest("MIDI panic: a held note on Hachi Studio's instruments lets go");
            {
                Standalone<AnalogSynth> syn(fresh);
                set(syn->release, 0.1f);
                juce::AudioBuffer<float> b(2, (int) kRate);
                b.clear();
                for (int s0 = 0; s0 < b.getNumSamples(); s0 += 512)
                {
                    const int n = juce::jmin(512, b.getNumSamples() - s0);
                    te::MidiMessageArray midi;
                    if (s0 == 0)
                        midi.addMidiMessage(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0.0, {});   // never let go
                    if (s0 <= (int) (0.4 * kRate) && s0 + n > (int) (0.4 * kRate))
                        syn.plugin->midiPanic();
                    const te::TimeRange range(te::TimePosition::fromSeconds(s0 / kRate), te::TimeDuration::fromSeconds(n / kRate));
                    te::PluginRenderContext fc(&b, s0, n, &midi, 0.0, range, true, false, false, false);
                    syn.plugin->applyToBuffer(fc);
                }
                expect(rms(b, 0, 0.2, 0.4) > 1.0e-3f, "the note sounds");
                expect(rms(b, 0, 0.8, 1.0) < rms(b, 0, 0.2, 0.4) * 1.0e-3f, "and stops after the panic");
            }

            beginTest("Drum Sampler: pads play their sounds from C2 up, tuned, choked, copied into the project");
            {
                Standalone<DrumSampler> d(fresh);
                const auto hit = writeTone("hit.wav", 1000.0, 0.4);
                const auto hat = writeTone("hat.wav", 3000.0, 0.4);
                juce::String err;
                expect(d->loadPad(0, hit, err), err);
                expect(d->loadPad(2, hat, err), err);
                expect(d->getPadFile(0).existsAsFile() && d->getPadFile(0) != hit, "copied into the project");
                std::vector<EffectPlugin::FileReference> refs;
                d->getFileReferences(refs);
                expectEquals((int) refs.size(), (int) DrumSampler::kPads, "every pad's file goes with Save As");
                expect(!d->loadPad(1, dir.getChildFile("nothing.wav"), err) && err.isNotEmpty(), "a missing file says why");

                auto b = playInto(*d.plugin, { { 36, 0.0, 0.1 } }, 0.2);
                expect(b.getMagnitude(0, b.getNumSamples()) < 1.0e-6f, "the previous C1 trigger is silent");
                b = playInto(*d.plugin, { { 48, 0.0, 0.05 } }, 0.5);
                expectWithinAbsoluteError(frequency(b, 0.05, 0.35, 1000.0), 1000.0, 10.0, "C2 plays pad 1, all the way (note-off doesn't stop it)");
                expect(rms(b, 0, 0.42, 0.5) < 1.0e-4f, "then stops at the end of the sound");
                b = playInto(*d.plugin, { { 49, 0.0, 0.1 } }, 0.2);
                expect(b.getMagnitude(0, b.getNumSamples()) < 1.0e-6f, "an empty pad is silent");

                set(d->pads[0].tune, 12.0f);
                b = playInto(*d.plugin, { { 48, 0.0, 0.1 } }, 0.3);
                expectWithinAbsoluteError(frequency(b, 0.02, 0.18, 2000.0), 2000.0, 20.0, "+12 is an octave up");
                set(d->pads[0].tune, 0.0f);

                d.plugin->reset();
                d->audition(0);
                b = juce::AudioBuffer<float>(2, (int) (0.1 * kRate));
                b.clear();
                render(*d.plugin, b);
                set(d->pads[0].tune, -12.0f);
                render(*d.plugin, b);
                expectWithinAbsoluteError(frequency(b, 0.02, 0.09, 500.0), 500.0, 5.0, "Pitch changes the sample already playing");
                set(d->pads[0].tune, 0.0f);

                set(d->pads[0].decay, 0.25f);
                b = playInto(*d.plugin, { { 48, 0.0, 0.1 } }, 0.4);
                expect(rms(b, 0, 0.15, 0.3) < 1.0e-3f && rms(b, 0, 0.01, 0.05) > 0.1f, "a quarter decay fades it in the first quarter");
                set(d->pads[0].decay, 1.0f);

                set(d->pads[0].choke, 1.0f);
                set(d->pads[2].choke, 1.0f);
                b = playInto(*d.plugin, { { 50, 0.0, 0.1 }, { 48, 0.1, 0.2 } }, 0.35);
                expect(levelAt(b, 3000.0, 0.15, 0.3) < levelAt(b, 1000.0, 0.15, 0.3) - 40.0f, "the second pad chokes the first");

                set(d->pads[0].pan, -1.0f);
                b = playInto(*d.plugin, { { 48, 0.0, 0.1 } }, 0.2);
                expect(rms(b, 1, 0.02, 0.18) < 1.0e-4f && rms(b, 0, 0.02, 0.18) > 0.1f, "panned hard left");

                d->audition(0, 127);
                b = juce::AudioBuffer<float>(2, (int) (0.1 * kRate));
                b.clear();
                render(*d.plugin, b);
                expect(rms(b, 0, 0.0, 0.1) > 0.1f, "clicking a pad plays it");
                expect(d->getActivity(0) > 0.1f, "and lights it");

                const auto padState = d.plugin->state.createCopy();
                Standalone<DrumSampler> again(fresh);
                again.plugin->restorePluginStateFromValueTree(padState);
                expect(again->getPadSample(0) != nullptr && again->getPadSample(2) != nullptr, "the pads come back with the project");
            }

            beginTest("Sampler factory sounds load their embedded waveforms offline, in tune");
            {
                Standalone<KeySampler> keys(fresh);
                const auto names = keys->getControls()[0].choices;
                expect(names.size() == 6 && names[3] == "Harpsichord" && names[4] == "Strings" && names[5] == "Finger Bass", names.joinIntoString(", "));
                for (int bank = 1; bank < names.size(); ++bank)
                {
                    set(keys->sound, (float) bank);
                    // A note between two recordings, so one of them is played off its root.
                    const int note = bank == 5 ? 41 : 65;
                    const double hz = 440.0 * std::pow(2.0, (note - 69) / 12.0);
                    auto b = playInto(*keys.plugin, { { note, 0.0, 1.0 } }, 1.0);
                    expect(b.getMagnitude(0, 0, b.getNumSamples()) > 0.01f, names[bank] + " plays");
                    expectWithinAbsoluteError(frequency(b, 0.2, 0.7, hz), hz, hz * 0.01, names[bank] + " in tune");
                }
                for (int bank = 1; bank < names.size(); ++bank)
                {
                    set(keys->sound, (float) bank);
                    expect(keys->getSample() != nullptr);
                    keys->playKey(60, true);
                    juce::AudioBuffer<float> buffer(2, 8192);
                    buffer.clear();
                    render(*keys.plugin, buffer);
                    expect(buffer.getMagnitude(0, 8192) > 0.001f);
                    keys->reset();
                }
            }

            beginTest("Sampler: plays one sound up the keyboard from its root, loops, and keeps a recording");
            {
                Standalone<KeySampler> k(fresh);
                const auto a = writeTone("a440.wav", 440.0, 0.5);
                juce::String err;
                expect(k->loadFile(a, err), err);
                set(k->root, 69.0f);
                auto b = playInto(*k.plugin, { { 81, 0.0, 0.3 } }, 0.3);
                expectWithinAbsoluteError(frequency(b, 0.02, 0.2, 880.0), 880.0, 9.0, "an octave above the root");
                b = playInto(*k.plugin, { { 57, 0.0, 0.3 } }, 0.3);
                expectWithinAbsoluteError(frequency(b, 0.02, 0.2, 220.0), 220.0, 3.0, "an octave below");
                expect(levelAt(b, 440.0, 0.02, 0.2) < levelAt(b, 220.0, 0.02, 0.2) - 40.0f, "and not the original");

                b = playInto(*k.plugin, { { 69, 0.0, 1.5 } }, 1.0);
                expect(rms(b, 0, 0.6, 0.9) < 1.0e-4f, "without Loop, it stops at the end");
                set(k->loop, 1.0f);
                b = playInto(*k.plugin, { { 69, 0.0, 1.5 } }, 1.0);
                expect(rms(b, 0, 0.6, 0.9) > 0.1f, "with Loop, it keeps going while held");
                set(k->release, 0.01f);
                b = playInto(*k.plugin, { { 69, 0.0, 0.6 } }, 1.0);
                expect(rms(b, 0, 0.7, 1.0) < 1.0e-4f, "and stops when let go");
                set(k->loop, 0.0f);

                // A recording (as if from an input): kept in the project, its note found.
                auto tone = sine(329.63, 1.0, 0.4f, 1);
                auto take = Sample::fromBuffer(std::move(tone), kRate, "take");
                expect(k->useRecording(take, err), err);
                expect(k->getFile().existsAsFile() && k->getFile().getParentDirectory().getFileName() == "Audio",
                       "saved into the project's Audio folder: " + k->getFile().getFullPathName());
                expectEquals(juce::roundToInt(k->root->getCurrentValue()), 64, "Root is E4, heard from the recording");
                b = playInto(*k.plugin, { { 76, 0.0, 0.3 } }, 0.3);
                expectWithinAbsoluteError(frequency(b, 0.02, 0.2, 659.26), 659.26, 7.0, "and it plays in tune from there");
                expect(!k->useRecording(nullptr, err) && err.isNotEmpty(), "a silent take says so");
            }

            beginTest("Presets: every factory preset fits its effect and applies cleanly");
            {
                for (auto& type : EffectPlugin::getTypes())
                {
                    auto plugin = fresh.getPluginCache().createNewPlugin(type.xmlType, {});
                    auto* effect = dynamic_cast<EffectPlugin*>(plugin.get());
                    expect(effect != nullptr, type.name);
                    if (effect == nullptr)
                        continue;
                    const auto problems = Presets::factoryPresetProblems(*effect);
                    expect(problems.isEmpty(), type.name + ": " + problems.joinIntoString("; "));
                    const auto presets = Presets::list(*effect);
                    expect(!presets.empty() && presets.front().name == "Default" && presets.front().factory, type.name + " starts with Default");
                    for (auto& info : presets)
                    {
                        if (!info.factory)
                            continue;
                        juce::String err;
                        expect(Presets::apply(*effect, info, err) && err.isEmpty(), type.name + " / " + info.name + ": " + err);
                        expectEquals(effect->getPresetName(), info.name);
                        expect(effect->matchesPreset(Presets::load(info), {}), type.name + " / " + info.name + " is unchanged after loading");
                    }
                }
            }

            beginTest("Presets: save, change, reload, undo, rename and delete");
            {
                const auto root = dir.getChildFile("Presets");
                root.deleteRecursively();
                Presets::setRootFolder(root);
                juce::String err;
                auto* plugin = engine.addEffect(0, FilterEffect::xmlTypeName, err);
                auto* filter = dynamic_cast<FilterEffect*>(plugin);
                expect(filter != nullptr, err);
                set(filter->cutoff, 500.0f);
                set(filter->mode, (float) EffectSvf::Notch);
                const auto saved = Presets::save(*filter, "My: Notch", err);
                expect(saved.has_value(), err);
                expectEquals(saved->name, juce::String("My Notch"), "characters a file can't have are taken out");
                expect(saved->file.existsAsFile() && saved->file.isAChildOf(root), saved->file.getFullPathName());
                expect(Presets::find(*filter, "My Notch", false).has_value());
                expect(Presets::current(*filter).has_value() && !filter->isFactoryPreset(), "it's now the effect's preset");
                expect(filter->matchesPreset(Presets::load(*saved), {}), "unchanged right after saving");

                set(filter->cutoff, 3000.0f);
                expect(!filter->matchesPreset(Presets::load(*saved), {}), "a moved knob shows as a change");
                const auto list = Presets::list(*filter);
                expect(!list.back().factory && list.back().name == "My Notch", "yours come after the factory presets");

                expect(Presets::apply(*filter, *Presets::find(*filter, "Default", true), err), err);
                expectWithinAbsoluteError(filter->cutoff->getCurrentValue(), 1000.0f, 0.5f, "Default resets the cutoff");
                expectEquals(juce::roundToInt(filter->mode->getCurrentValue()), (int) EffectSvf::LowPass, "and the type");
                expect(Presets::apply(*filter, *saved, err), err);
                expectWithinAbsoluteError(filter->cutoff->getCurrentValue(), 500.0f, 0.5f, "loading it brings the cutoff back");
                expectEquals(juce::roundToInt(filter->mode->getCurrentValue()), (int) EffectSvf::Notch);
                expectEquals(project.getEdit().getUndoManager().getUndoDescription(), juce::String("Load preset My Notch"));
                project.getEdit().getUndoManager().undo();   // the knob follows the stored value on the message loop
                expectWithinAbsoluteError((float) filter->state["cutoff"], 1000.0f, 0.5f, "loading is one undo step");
                expectEquals(filter->getPresetName(), juce::String("Default"), "and undo puts the name back");
                project.getEdit().getUndoManager().redo();

                const auto renamed = Presets::rename(*filter, *saved, "Deep Notch", err);
                expect(renamed.has_value() && renamed->file.existsAsFile() && !saved->file.exists(), err);
                expectEquals(filter->getPresetName(), juce::String("Deep Notch"), "renaming the effect's preset follows it");
                expect(!Presets::rename(*filter, *Presets::find(*filter, "Default", true), "X", err), "factory presets can't be renamed");
                auto other = Presets::save(*filter, "Other", err);
                expect(other.has_value() && !Presets::rename(*filter, *other, "Deep Notch", err) && err.contains("already"), "no clashes");
                expect(Presets::remove(*filter, *renamed) && !renamed->file.exists(), "delete moves it to the Trash");
                expect(!Presets::find(*filter, "Deep Notch", false).has_value());
                Presets::remove(*filter, *other);
                engine.removeInsert(*plugin);
            }

            beginTest("Presets: a kit keeps copies of its sounds, and shaping presets keep yours");
            {
                Standalone<DrumSampler> d(fresh);
                const auto hit = writeTone("preset-hit.wav", 800.0, 0.3);
                juce::String err;
                expect(d->loadPad(0, hit, err), err);
                set(d->pads[0].tune, 5.0f);
                const auto kit = Presets::save(*d.effect, "My Kit", err);
                expect(kit.has_value(), err);
                const auto sounds = kit->file.getSiblingFile("My Kit Sounds");
                expectEquals(sounds.getNumberOfChildFiles(juce::File::findFiles), 1, "the pad's sound is copied beside the preset");

                expect(Presets::apply(*d.effect, *Presets::find(*d.effect, "Acoustic Kit", true), err), err);
                expect(d->getFactoryKit() == DrumSampler::FactoryKit::acoustic, "a factory kit preset loads the kit");
                expect(d->getPadFile(0) == juce::File(), "and replaces your pad");
                expectWithinAbsoluteError(d->pads[0].tune->getCurrentValue(), 0.0f, 0.01f);

                hit.deleteFile();   // the preset doesn't need the original any more
                expect(Presets::apply(*d.effect, *kit, err) && err.isEmpty(), err);
                expect(d->getPadFile(0).existsAsFile() && !d->getPadFile(0).isAChildOf(sounds), "the sound comes back, as a copy outside the preset");
                expect(d->getFactoryKit() == DrumSampler::FactoryKit::empty, "and the kit it had");
                expect(d->getPadSample(0) != nullptr, "and it's loaded");
                expectWithinAbsoluteError(d->pads[0].tune->getCurrentValue(), 5.0f, 0.01f);
                expect(d->matchesPreset(Presets::load(*kit), sounds), "unchanged after loading it");
                expect(Presets::apply(*d.effect, *kit, err), err);
                expect(d->getPadFile(0).getParentDirectory().getNumberOfChildFiles(juce::File::findFiles, "preset-hit*") == 1,
                       "loading it again reuses the copy");

                Standalone<KeySampler> k(fresh);
                const auto tone = writeTone("preset-tone.wav", 440.0, 0.3);
                expect(k->loadFile(tone, err), err);
                expect(Presets::apply(*k.effect, *Presets::find(*k.effect, "Pluck", true), err), err);
                expect(k->getSample() != nullptr && k->getFile().existsAsFile(), "a shaping preset keeps your sound");
                expect(Presets::apply(*k.effect, *Presets::find(*k.effect, "Default", true), err), err);
                expect(k->getSample() != nullptr, "and so does Default");

                Presets::remove(*d.effect, *kit);
                Presets::setRootFolder({});
            }

            beginTest("Automation lanes: four per track, assign, move, replace, undo, and older songs adopt");
            {
                juce::String err;
                auto* plugin = engine.addEffect(1, FilterEffect::xmlTypeName, err);
                auto* filter = dynamic_cast<FilterEffect*>(plugin);
                expect(filter != nullptr, err);
                auto keyOf = [&](te::AutomatableParameter* p)
                {
                    for (auto& t : engine.getAutomationTargets(1))
                        if (t.param == p)
                            return t.key;
                    return juce::String();
                };
                const auto cutoffKey = keyOf(filter->cutoff), modeKey = keyOf(filter->mode);
                expect(cutoffKey.isNotEmpty() && modeKey.isNotEmpty());
                for (int lane = 0; lane < AudioEngine::kAutomationLanes; ++lane)
                    expect(engine.getLaneTarget(1, lane) == nullptr, "lanes start empty");

                engine.setLane(1, 0, cutoffKey);
                expect(engine.getLaneTarget(1, 0) == filter->cutoff && engine.findLane(1, cutoffKey) == 0);
                engine.setLane(1, 2, cutoffKey);
                expect(engine.findLane(1, cutoffKey) == 2 && engine.getLaneKey(1, 0).isEmpty(), "a target on another lane moves");

                auto& um = project.getEdit().getUndoManager();
                filter->cutoff->getCurve().addPoint(te::TimePosition(), 500.0f, 0.0f, &um);
                filter->cutoff->getCurve().addPoint(te::TimePosition::fromSeconds(2.0), 4000.0f, 0.0f, &um);
                engine.setLane(1, 2, modeKey);
                expect(engine.getLaneTarget(1, 2) == filter->mode, "replaced");
                expect(!filter->cutoff->hasAutomationPoints(), "the replaced control's automation goes with it");
                um.undo();
                expect(engine.getLaneTarget(1, 2) == filter->cutoff && filter->cutoff->getCurve().getNumPoints() == 2,
                       "undo brings the lane and its curve back");

                // State lanes hold one state at a time: a change is a jump, not a slide.
                const auto shape = Automation::shapeOf(*filter->mode);
                expect(shape.states && shape.stateNames.size() == 4 && shape.stateNames[3] == "Notch", "the filter type is four named states");
                expect(Automation::shapeOf(*filter->lfoSync).toggle, "a switch is a toggle");
                expect(!Automation::shapeOf(*filter->cutoff).states, "a knob is a curve");
                const auto cutoffShape = Automation::shapeOf(*filter->cutoff);
                expectWithinAbsoluteError(cutoffShape.proportionOf(632.0f), 0.5f, 0.01f, "the curve follows the knob's taper");

                Automation::writeBlocks(*filter->mode, { { 0.0, 0.0f }, { 1.0, 3.0f }, { 2.0, 1.0f } }, &um);
                auto& curve = filter->mode->getCurve();
                for (double t = 0.0; t < 3.0; t += 0.01)
                {
                    const float v = curve.getValueAt(te::TimePosition::fromSeconds(t), 0.0f);
                    expectWithinAbsoluteError(v, (float) juce::roundToInt(v), 1.0e-5f, "always exactly a state, at " + juce::String(t));
                }
                expectEquals(curve.getValueAt(te::TimePosition::fromSeconds(0.999), 0.0f), 0.0f, "Low Pass up to the change");
                expectEquals(curve.getValueAt(te::TimePosition::fromSeconds(1.001), 0.0f), 3.0f, "Notch from it");
                expectEquals(curve.getValueAt(te::TimePosition::fromSeconds(2.5), 0.0f), 1.0f, "then High Pass");
                {
                    te::AutomationIterator playback(*filter->mode);
                    playback.setPosition(te::EditPosition(te::TimePosition::fromSeconds(1.5)));
                    expectEquals(playback.getCurrentValue(), 3.0f, "playback reads the same state");
                }

                Automation::setStateFrom(*filter->mode, 1.5, 2.0f, &um);
                auto b = Automation::blocks(*filter->mode);
                expect(b.size() == 4 && std::abs(b[2].start - 1.5) < 1.0e-6 && b[2].value == 2.0f && b[3].value == 1.0f,
                       "setting a state from the middle of a block splits it");
                Automation::setStateFrom(*filter->mode, 1.5, 3.0f, &um);
                expectEquals((int) Automation::blocks(*filter->mode).size(), 3, "and the same state merges back");
                Automation::moveBoundary(*filter->mode, 1, 0.5, &um);
                expectWithinAbsoluteError(Automation::blocks(*filter->mode)[1].start, 0.5, 1.0e-6, "a change can be moved");
                Automation::moveBoundary(*filter->mode, 1, 9.0, &um);
                expect(Automation::blocks(*filter->mode)[1].start < 2.0, "but not past the next one");

                // A song from before lanes: automation on no lane gets one.
                engine.setLane(1, 2, {});
                filter->resonance->getCurve().addPoint(te::TimePosition(), 0.5f, 0.0f, &um);
                const auto resonanceKey = keyOf(filter->resonance);
                engine.setLanesOpen(1, false);
                engine.setShownLane(1, 3);
                expectEquals(engine.getShownLane(1), 3);
                engine.setShownLane(1, AudioEngine::kAutomationLanes);
                expectEquals(engine.getShownLane(1), 3, "there's no such lane to show");
                {
                    TimelineView view;
                    TrackLanes lanes(engine, project, view);
                    const int top = lanes.trackTop(1);
                    const float inRow = (float) (top + TrackLanes::kTrackHeight + TrackLanes::kLaneHeight / 2);
                    expectEquals(lanes.trackHeight(1), TrackLanes::kTrackHeight, "closed");
                    engine.setLanesOpen(1, true);
                    expectEquals(lanes.trackHeight(1), 2 * TrackLanes::kTrackHeight, "one row, as tall as the clips");
                    expectEquals(lanes.laneAtY(1, inRow), 3, "the row is the shown lane");
                    expectEquals(lanes.laneAtY(1, (float) top + 10.0f), -1, "above it are the clips");
                    engine.setShownLane(1, 0);
                    expectEquals(lanes.laneAtY(1, inRow), 0);
                    engine.setShownLane(1, 3);
                    engine.setLanesOpen(1, false);
                }
                engine.adoptAutomation(1);
                expect(engine.findLane(1, resonanceKey) >= 0 && engine.findLane(1, modeKey) >= 0, "automated controls get lanes");
                expect(engine.areLanesOpen(1), "and the lanes open to show them");
                expect(engine.getLaneTarget(1, engine.getShownLane(1)) != nullptr, "on one that has automation");
                engine.removeInsert(*plugin);
            }

            beginTest("Inserts can be moved up and down the chain");
            {
                project.newProject();
                juce::String err;
                for (int strip : { 0, AudioEngine::kFirstStereoBus, AudioEngine::kMasterBus })
                {
                    const auto name = "strip " + juce::String(strip);
                    te::Plugin::Ptr a = engine.addEffect(strip, FilterEffect::xmlTypeName, err);
                    te::Plugin::Ptr b = engine.addEffect(strip, CompressorEffect::xmlTypeName, err);
                    te::Plugin::Ptr c = engine.addEffect(strip, LimiterEffect::xmlTypeName, err);
                    expect(a != nullptr && b != nullptr && c != nullptr, err);
                    using Chain = std::vector<te::Plugin*>;
                    const auto mixerPlugins = [&]
                    {
                        // The rest of the strip, which has to stay as it was.
                        Chain rest;
                        auto& list = strip == AudioEngine::kMasterBus ? project.getEdit().getMasterPluginList()
                                                                      : engine.getAudioTrack(strip)->pluginList;
                        for (auto* p : list.getPlugins())
                            if (p != a.get() && p != b.get() && p != c.get())
                                rest.push_back(p);
                        return rest;
                    };
                    const auto rest = mixerPlugins();
                    dynamic_cast<FilterEffect*>(a.get())->cutoff->getCurve().addPoint(te::TimePosition(), 500.0f, 0.0f, nullptr);

                    expect(engine.moveInsert(strip, 0, 1), name);
                    expect(engine.getInserts(strip) == Chain { b.get(), a.get(), c.get() }, name + ": down one");
                    expect(engine.moveInsert(strip, 0, 2), name);
                    expect(engine.getInserts(strip) == Chain { a.get(), c.get(), b.get() }, name + ": down to the end");
                    expect(engine.moveInsert(strip, 2, 0), name);
                    expect(engine.getInserts(strip) == Chain { b.get(), a.get(), c.get() }, name + ": up to the top");
                    expect(mixerPlugins() == rest, name + ": the rest of the strip hasn't moved");
                    expect(dynamic_cast<FilterEffect*>(a.get())->cutoff->hasAutomationPoints(), name + ": automation goes with it");
                    if (strip != AudioEngine::kMasterBus)
                    {
                        auto& list = engine.getAudioTrack(strip)->pluginList;
                        expect(list.indexOf(c.get()) < list.indexOf(engine.getAudioTrack(strip)->getVolumePlugin()), name + ": still pre-fader");
                    }
                    expect(project.undo());
                    expect(engine.getInserts(strip) == Chain { a.get(), c.get(), b.get() }, name + ": one undo step");
                    expect(project.redo());
                    expect(engine.getInserts(strip) == Chain { b.get(), a.get(), c.get() }, name + ": redo");
                    expect(!engine.moveInsert(strip, 0, 0) && !engine.moveInsert(strip, 0, -1) && !engine.moveInsert(strip, 2, 3), name + ": nowhere to go");
                }

                // MIDI effects come before the instrument, the rest after it.
                engine.setTrackMidi(2, true);
                expect(engine.setInstrument(2, "hachiAnalogSynth", err) != nullptr, err);
                te::Plugin::Ptr filter = engine.addEffect(2, FilterEffect::xmlTypeName, err);
                int midiCount = 0;
                for (auto& type : EffectPlugin::getTypes())
                    if (type.kind == EffectPlugin::Kind::MidiEffect)
                    {
                        expect(engine.addEffect(2, type.xmlType, err) != nullptr, err);
                        ++midiCount;
                    }
                expect(midiCount > 1 && filter != nullptr, err);
                expect(engine.canMoveInsert(2, 0, 1), "MIDI effects can be reordered");
                expect(!engine.canMoveInsert(2, midiCount - 1, midiCount)
                           && !engine.canMoveInsert(2, midiCount, midiCount - 1),
                       "a MIDI effect can't pass the instrument");
            }

            beginTest("Sidechain in the real mix: a muted key track ducks another track");
            {
                const double sr = engine.getSampleRate();
                auto loud = writeWav(dir.getChildFile("key.wav"), sr, (int) sr * 2, 0.5f);
                auto soft = writeWav(dir.getChildFile("soft.wav"), sr, (int) sr * 2, 0.05f);
                project.newProject();
                juce::String err;
                expect(project.importAudio(loud, 0, 0, err), err);
                expect(project.importAudio(soft, 1, 0, err), err);
                engine.getTrack(0).mute = true;   // the key still feeds the compressor
                engine.syncNow();
                auto* comp = dynamic_cast<CompressorEffect*>(engine.addEffect(1, CompressorEffect::xmlTypeName, err));
                expect(comp != nullptr, err);
                set(comp->threshold, -20.0f);
                set(comp->ratio, 20.0f);
                set(comp->attack, 0.1f);
                set(comp->knee, 0.0f);

                auto unkeyed = dir.getChildFile("unkeyed.wav"), keyed = dir.getChildFile("keyed.wav");
                expect(project.exportMix(unkeyed, err), err);
                comp->setKeySource(engine.getAudioTrack(0));
                expect(project.exportMix(keyed, err), err);
                const float plain = std::abs(sampleAt(unkeyed, 1.0)), ducked = std::abs(sampleAt(keyed, 1.0));
                expect(plain > 0.01f, "the soft track is under the threshold: " + juce::String(plain));
                // The key is 14 dB over -20 dB, so at (nearly) infinite ratio the soft track drops ~14 dB.
                expectWithinAbsoluteError(juce::Decibels::gainToDecibels(ducked / plain), -14.0f, 1.5f,
                                          "keyed: ducked by the muted track");

                beginTest("Limiter on the master: the export never goes over the ceiling");
                auto* limiter = dynamic_cast<LimiterEffect*>(engine.addEffect(AudioEngine::kMasterBus, LimiterEffect::xmlTypeName, err));
                expect(limiter != nullptr, err);
                engine.removeInsert(*comp);
                engine.getTrack(0).mute = false;
                engine.syncNow();
                set(limiter->gain, 12.0f);
                set(limiter->ceiling, -3.0f);
                auto limited = dir.getChildFile("limited.wav");
                expect(project.exportMix(limited, err), err);
                expectWithinAbsoluteError(std::abs(sampleAt(limited, 1.0)), juce::Decibels::decibelsToGain(-3.0f), 0.01f,
                                          "held at -3 dB");
            }

            beginTest("Gate keys from a muted track and saves its detector source");
            {
                const double sr = engine.getSampleRate();
                const auto key = writeWav(dir.getChildFile("gate-key.wav"), sr, (int) (sr * 0.5), 0.5f);
                const auto source = writeWav(dir.getChildFile("gate-source.wav"), sr, (int) (sr * 2), 0.08f);
                project.newProject();
                juce::String error;
                expect(project.importAudio(key, 0, (juce::int64) (sr * 0.5), error), error);
                expect(project.importAudio(source, 1, 0, error), error);
                engine.getTrack(0).mute = true;
                engine.syncNow();

                auto* gate = dynamic_cast<GateEffect*>(engine.addEffect(1, GateEffect::xmlTypeName, error));
                expect(gate != nullptr, error);
                if (gate != nullptr)
                {
                    set(gate->threshold, -18.0f);
                    set(gate->hold, 0.0f);
                    set(gate->release, 20.0f);
                    gate->setEnabled(false);
                    const auto dry = dir.getChildFile("gate-dry.wav");
                    expect(project.exportMix(dry, error), error);
                    gate->setEnabled(true);
                    gate->setKeySource(engine.getAudioTrack(0));
                    expect(gate->getKeySource() == engine.getAudioTrack(0));
                    expectEquals(gate->getNumWires(), 4);

                    const auto destination = dir.getChildFile("gate-project");
                    expect(project.saveAs(destination, error), error);
                    expect(project.load(destination, error), error);
                    const auto inserts = engine.getInserts(1);
                    auto* restored = inserts.empty() ? nullptr : dynamic_cast<GateEffect*>(inserts.front());
                    expect(restored != nullptr && restored->getKeySource() == engine.getAudioTrack(0));

                    const auto keyed = dir.getChildFile("gate-keyed.wav");
                    expect(project.exportMix(keyed, error), error);
                    const auto audible = sampleAt(dry, 0.75);
                    expect(audible > 0.01f, "there is signal for the gate to open");
                    expectWithinAbsoluteError(sampleAt(keyed, 0.25), 0.0f, 0.001f, "closed before the key");
                    expectWithinAbsoluteError(sampleAt(keyed, 0.75), audible, 0.001f, "the key opens the gate without mixing into the output");
                    expectWithinAbsoluteError(sampleAt(keyed, 1.5), 0.0f, 0.001f, "closed after the key");
                }
            }

            beginTest("Every effect handles mono, and never makes NaNs");
            for (auto& type : types)
            {
                auto plugin = project.getEdit().getPluginCache().createNewPlugin(type.xmlType, {});
                plugin->baseClassInitialise({ te::TimePosition(), kRate, 512 });
                for (auto* param : plugin->getAutomatableParameters())
                    param->setParameter(param->getValueRange().getEnd(), juce::sendNotification);   // everything up
                auto mono = sine(330.0, 0.5, 0.9f, 1);
                render(*plugin, mono, true);
                bool finite = true;
                for (int i = 0; i < mono.getNumSamples(); ++i)
                    finite = finite && std::isfinite(mono.getSample(0, i));
                expect(finite, type.name);
                plugin->baseClassDeinitialise();
            }
        }
        dir.deleteRecursively();
    }
};

class MasterAnalysisTests : public juce::UnitTest
{
public:
    MasterAnalysisTests() : juce::UnitTest("Main loudness", "hachi") {}

    void runTest() override
    {
        constexpr double rate = 48000.0;
        const auto feed = [&](MasterAnalysis& analysis, MasterAnalysis::Tap& tap, double seconds, float leftGain, float rightGain, bool integrate = true)
        {
            // In 100 ms pieces, collecting after each, as the UI timer would.
            const int piece = (int) (rate * 0.1);
            std::vector<float> left((size_t) piece), right((size_t) piece);
            for (int done = 0; done < (int) (seconds * rate); done += piece)
            {
                for (int i = 0; i < piece; ++i)
                {
                    const auto s = (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * (done + i) / rate);
                    left[(size_t) i] = leftGain * s;
                    right[(size_t) i] = rightGain * s;
                }
                tap.process(left.data(), right.data(), piece);
                analysis.update(integrate);
            }
        };
        const float minus23 = juce::Decibels::decibelsToGain(-23.0f);

        beginTest("A 1 kHz stereo tone at -23 dBFS reads -23 LUFS, at 44.1 kHz too");
        {
            for (double r : { rate, 44100.0 })
            {
                MasterAnalysis analysis;
                MasterAnalysis::Tap tap(analysis);
                tap.prepare(r);
                const int piece = (int) (r * 0.1);
                std::vector<float> tone((size_t) piece);
                for (int done = 0; done < (int) (5.0 * r); done += piece)
                {
                    for (int i = 0; i < piece; ++i)
                        tone[(size_t) i] = minus23 * (float) std::sin(2.0 * juce::MathConstants<double>::pi * 1000.0 * (done + i) / r);
                    tap.process(tone.data(), tone.data(), piece);
                    analysis.update(true);
                }
                expectWithinAbsoluteError(analysis.getMomentary(), -23.0f, 0.1f, "momentary");
                expectWithinAbsoluteError(analysis.getShortTerm(), -23.0f, 0.1f, "short-term");
                expectWithinAbsoluteError(analysis.getIntegrated(), -23.0f, 0.1f, "integrated");
                expectWithinAbsoluteError(analysis.getPeakDb(), -23.0f, 0.05f, "peak");
                expectWithinAbsoluteError(*analysis.getCorrelation(), 1.0f, 0.001f, "the same on both sides");
                expect(!analysis.getScope().empty(), "the scope has points");
            }
        }

        beginTest("Integrated loudness gates out quiet passages, and starts again on reset");
        {
            MasterAnalysis analysis;
            MasterAnalysis::Tap tap(analysis);
            tap.prepare(rate);
            feed(analysis, tap, 10.0, minus23, minus23);
            const float quiet = juce::Decibels::decibelsToGain(-45.0f);
            feed(analysis, tap, 10.0, quiet, quiet);
            // Ungated, the average of the two would be about -26 LUFS.
            expectWithinAbsoluteError(analysis.getIntegrated(), -23.0f, 0.2f, "the relative gate ignores the quiet half");
            expectWithinAbsoluteError(analysis.getShortTerm(), -45.0f, 0.2f);

            feed(analysis, tap, 5.0, 0.0f, 0.0f);
            expectEquals(analysis.getMomentary(), MasterAnalysis::kSilence, "silence");
            expect(!analysis.getCorrelation().has_value(), "no phase reading in silence");
            expectWithinAbsoluteError(analysis.getIntegrated(), -23.0f, 0.2f, "silence is gated out");

            analysis.reset();
            expectEquals(analysis.getIntegrated(), MasterAnalysis::kSilence);
            expectEquals(analysis.getPeakDb(), MasterAnalysis::kSilence);
            feed(analysis, tap, 3.0, quiet, quiet, false);
            expectEquals(analysis.getIntegrated(), MasterAnalysis::kSilence, "only counts while playing");
            feed(analysis, tap, 3.0, quiet, quiet);
            expectWithinAbsoluteError(analysis.getIntegrated(), -45.0f, 0.2f);
        }

        beginTest("Correlation: out of phase reads -1, one side alone reads 0");
        {
            MasterAnalysis analysis;
            MasterAnalysis::Tap tap(analysis);
            tap.prepare(rate);
            feed(analysis, tap, 1.0, minus23, -minus23);
            expectWithinAbsoluteError(*analysis.getCorrelation(), -1.0f, 0.001f);
            feed(analysis, tap, 1.0, minus23, 0.0f);
            expectWithinAbsoluteError(*analysis.getCorrelation(), 0.0f, 0.001f);
            // A left-only tone: 3 dB quieter than the same tone on both sides.
            expectWithinAbsoluteError(analysis.getMomentary(), -26.0f, 0.1f);
        }

        beginTest("Mono audition fades to (L + R) / 2 on both sides and back, without a jump");
        {
            MasterAnalysis analysis;
            MasterAnalysis::Tap tap(analysis);
            tap.prepare(rate);
            const int n = (int) (rate * 0.02);   // longer than the 10 ms fade
            std::vector<float> left((size_t) n), right((size_t) n);
            const auto run = [&]
            {
                std::fill(left.begin(), left.end(), 0.8f);
                std::fill(right.begin(), right.end(), 0.2f);
                tap.monitor(left.data(), right.data(), n);
            };

            run();
            expectEquals(left.back(), 0.8f, "stereo while it's off");
            expectEquals(right.back(), 0.2f);

            analysis.setMonoAudition(true);
            run();
            expectWithinAbsoluteError(left.front(), 0.8f, 0.01f, "it fades rather than jumps");
            expectWithinAbsoluteError(left.back(), 0.5f, 1.0e-5f, "mono");
            expectWithinAbsoluteError(right.back(), 0.5f, 1.0e-5f);
            float biggestStep = 0.0f;
            for (int i = 1; i < n; ++i)
                biggestStep = juce::jmax(biggestStep, std::abs(left[(size_t) i] - left[(size_t) i - 1]));
            expect(biggestStep < 0.001f, "smoothly");

            analysis.setMonoAudition(false);
            run();
            expectWithinAbsoluteError(left.back(), 0.8f, 1.0e-5f, "and back to stereo");
            expectWithinAbsoluteError(right.back(), 0.2f, 1.0e-5f);
        }
    }
};
static MasterAnalysisTests masterAnalysisTests;
static ShortcutTests shortcutTests;
static PianoRollTests pianoRollTests;
static SongwritingTests songwritingTests;
static LoopTests loopTests;
static MidiAssignTests midiAssignTests;
static MidiInputRoutingTests midiInputRoutingTests;
static ClipOperationTests clipOperationTests;
static ArrangementTests arrangementTests;
static TracktionProjectTests tracktionProjectTests;
static PluginInsertTests pluginInsertTests;
static StereoBusTests stereoBusTests;
static StereoInputTests stereoInputTests;
static MidiTrackTests midiTrackTests;
static AutomationTests automationTests;
static EffectTests effectTests;

/** How much of one core each of Hachi Studio's effects and instruments takes, at its default settings
    and at its heaviest factory preset. Not part of the normal run: HACHI_BENCH=1 runs it
    (in a Release build, for numbers that mean anything). */
class BenchmarkTests : public juce::UnitTest
{
public:
    BenchmarkTests() : juce::UnitTest("Benchmark", "hachi-bench") {}

    static constexpr double kRate = 48000.0;
    int blockSize = 256;
    static constexpr double kSeconds = 4.0;

    /** Percent of one core to process kSeconds of stereo audio (noise, or a held chord). */
    double measure(te::Plugin& p, bool instrument, const juce::String& label = {}) const
    {
        juce::AudioBuffer<float> b(2, blockSize);
        juce::Random random(1);
        te::MidiMessageArray midi;
        const int blocks = (int) (kSeconds * kRate / blockSize);
        const bool details = label.isNotEmpty() && std::getenv("HACHI_BENCH_TIMING") != nullptr;
        std::vector<double> times(details ? (size_t) blocks : 0);
        double busy = 0.0;
        for (int k = 0; k < blocks; ++k)
        {
            for (int ch = 0; ch < 2; ++ch)
                for (int i = 0; i < blockSize; ++i)
                    b.setSample(ch, i, instrument ? 0.0f : (random.nextFloat() * 2.0f - 1.0f) * 0.3f);
            midi.clear();
            if (instrument && k % 94 == 0)   // a four-note chord about every half second
                for (int note : { 48, 55, 60, 64 })
                {
                    midi.addMidiMessage(juce::MidiMessage::noteOff(1, note), 0.0, {});
                    midi.addMidiMessage(juce::MidiMessage::noteOn(1, note, (juce::uint8) 100), 0.0, {});
                }
            const te::TimeRange range(te::TimePosition::fromSeconds(k * blockSize / kRate), te::TimeDuration::fromSeconds(blockSize / kRate));
            te::PluginRenderContext fc(&b, 0, blockSize, &midi, 0.0, range, true, false, false, false);
            const auto start = juce::Time::getHighResolutionTicks();
            p.applyToBuffer(fc);
            const double elapsed = juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start);
            busy += elapsed;
            if (details)
                times[(size_t) k] = elapsed;
        }
        const double percent = 100.0 * busy * kRate / (blocks * blockSize);
        if (details)
        {
            std::sort(times.begin(), times.end());
            const double budget = blockSize / kRate;
            const auto late = times.end() - std::upper_bound(times.begin(), times.end(), budget);
            std::printf("    %s (%d frames)  mean %.2f%%  p99 %.1f us  max %.1f us  over %.1f us %d/%d\n",
                        label.toRawUTF8(), blockSize, percent,
                        times[(times.size() * 99 - 1) / 100] * 1e6, times.back() * 1e6, budget * 1e6, (int) late, blocks);
        }
        return percent;
    }

    void runTest() override
    {
        beginTest("CPU per effect");
        if (auto* size = std::getenv("HACHI_BENCH_BLOCK"))
        {
            blockSize = juce::String(size).getIntValue();
            if (blockSize < 16 || blockSize > 4096)
            {
                expect(false, "HACHI_BENCH_BLOCK must be between 16 and 4096 frames");
                return;
            }
        }
        const auto* preset = std::getenv("HACHI_BENCH_PRESET");
        bool matched = false;
        AudioEngine engine;
        Project project(engine);
        auto& edit = project.getEdit();
        std::cout << "\n  effect               default   highest measured\n";
        double total = 0.0;
        for (auto& type : EffectPlugin::getTypes())
        {
            if (auto* only = std::getenv("HACHI_BENCH_ONLY"); only != nullptr && type.name != only)
                continue;   // HACHI_BENCH_ONLY="Analog Synth": just that one
            auto plugin = edit.getPluginCache().createNewPlugin(type.xmlType, {});
            auto* effect = dynamic_cast<EffectPlugin*>(plugin.get());
            if (effect == nullptr)
                continue;
            plugin->baseClassInitialise({ te::TimePosition(), kRate, blockSize });
            const bool instrument = type.kind != EffectPlugin::Kind::Effect;
            measure(*plugin, instrument);   // warm up: caches, first-use setup
            const double base = measure(*plugin, instrument, type.name + " / Default");
            if (auto* synth = dynamic_cast<AnalogSynth*>(effect))
            {
                synth->scope.active = true;
                const double scoped = measure(*plugin, instrument);
                synth->scope.active = false;
                std::printf("  Analog Synth with scope capture: %.2f%% of one core\n", scoped);
            }
            double worst = base;
            juce::String worstName = "Default";
            for (auto& info : Presets::list(*effect))
            {
                if (!info.factory || (preset != nullptr && info.name != preset))
                    continue;
                juce::String error;
                matched = true;
                const bool applied = Presets::apply(*effect, info, error);
                expect(applied, error);
                if (!applied)
                    continue;
                const double cost = measure(*plugin, instrument, type.name + " / " + info.name);
                if (cost > worst)
                {
                    worst = cost;
                    worstName = info.name;
                }
            }
            plugin->baseClassDeinitialise();
            total += worst;
            std::printf("  %-18s %6.2f%%   %6.2f%%  (%s)\n", type.name.toRawUTF8(), base, worst, worstName.toRawUTF8());
        }
        std::printf("  sum of highest measured costs: %.1f%% of one core\n", total);
        expect(total > 0.0);
        expect(preset == nullptr || matched, "No matching factory preset");
    }
};

static BenchmarkTests benchmarkTests;

class BounceTests : public juce::UnitTest
{
public:
    BounceTests() : juce::UnitTest("Bounce", "hachi") {}

    void runTest() override
    {
        auto dir = juce::File::createTempFile("hachi-bounce");
        dir.createDirectory();
        AudioEngine engine;
        const double sr = engine.getSampleRate();
        const auto second = (juce::int64) sr;
        auto tone = writeWav(dir.getChildFile("tone.wav"), sr, (int) (2 * sr), 0.2f);
        auto other = writeWav(dir.getChildFile("other.wav"), sr, (int) sr, 0.4f);
        {
            Project project(engine);
            const auto untitledFolder = project.getFolder();
            juce::String error;
            using Settings = Project::BounceSettings;

            const auto mix = [&]
            {
                const auto out = dir.getChildFile("mix.wav");
                expect(project.exportMix(out, error), error);
                juce::AudioBuffer<float> buffer(2, (int) (8 * sr));
                buffer.clear();
                if (auto reader = std::unique_ptr<juce::AudioFormatReader>(
                        juce::WavAudioFormat().createReaderFor(out.createInputStream().release(), true)))
                    reader->read(&buffer, 0, (int) std::min<juce::int64>(buffer.getNumSamples(), reader->lengthInSamples), 0, true, true);
                return buffer;
            };
            const auto expectSame = [&](const juce::AudioBuffer<float>& a, const juce::AudioBuffer<float>& b, const juce::String& what)
            {
                float worst = 0.0f;
                for (int ch = 0; ch < 2; ++ch)
                    for (int i = 0; i < a.getNumSamples(); ++i)
                        worst = juce::jmax(worst, std::abs(a.getSample(ch, i) - b.getSample(ch, i)));
                expect(worst < 0.002f, what + ": differs by " + juce::String(worst, 5));
            };

            beginTest("What can't be bounced says why");
            expect(project.whyCannotBounce({ {}, 0 }).isNotEmpty(), "no tracks");
            expect(project.whyCannotBounce({ { 0, 1 }, 2 }).isNotEmpty(), "empty tracks");
            expect(!project.bounce({ { 0 }, 2 }, error) && error.isNotEmpty());
            expect(!project.canUndo(), "nothing happened");

            beginTest("A bounce sounds like the tracks did, through faders, EQ, effects, automation and buses");
            expect(project.importAudio(tone, 0, second, error), error);
            expect(project.importAudio(other, 1, 2 * second, error), error);
            expect(project.importAudio(other, 2, 0, error), error);
            auto& a = engine.getTrack(0);
            auto& b = engine.getTrack(1);
            auto& c = engine.getTrack(2);
            a.volumeDb = -4.0f;
            a.pan = -0.6f;
            b.midGainDb = 3.0f;
            b.volumeDb = -2.0f;
            b.pan = 0.3f;
            b.lowCut = 60.0f;
            b.highCut = 9000.0f;
            engine.syncNow();
            expect(engine.addEffect(1, FilterEffect::xmlTypeName, error) != nullptr, error);
            engine.setBusReverbEnabled(false);
            engine.setTrackRoute(0, AudioEngine::Route::Bus1, true);
            engine.getBus(0).volumeDb = -6.0f;
            for (auto& target : engine.getAutomationTargets(0))
                if (target.name == "Volume")
                {
                    auto& curve = target.param->getCurve();
                    auto* um = &project.getEdit().getUndoManager();
                    curve.addPoint(te::TimePosition::fromSeconds(1.5), target.param->getCurrentValue(), 0.0f, um);
                    curve.addPoint(te::TimePosition::fromSeconds(2.5), target.param->getCurrentValue() * 0.5f, 0.0f, um);
                    engine.setLane(0, 0, target.key);
                }
            engine.getMaster().volumeDb = -3.0f;   // stays on the master: not in the bounce
            c.mute = true;
            const auto before = mix();
            c.mute = false;
            a.mute = true;                         // chosen tracks are bounced even if muted
            c.solo = true;
            engine.syncNow();
            const auto clipsBefore = project.getArrangement();

            expect(project.bounce({ { 0, 1 }, 1, Settings::After::mute }, error), error);   // Track 2 is a source too
            auto& lane = project.getArrangement().tracks[1];
            expectEquals((int) lane.size(), 1);
            expectEquals(lane.front().start, second);
            expect(lane.front().length >= 2 * second - 2 && lane.front().length < 3 * second, "the silent tail is trimmed");
            expect(lane.front().file.isAChildOf(project.getAudioFolder()));
            expectEquals((int) project.getArrangement().tracks[0].size(), 1, "the other source keeps its clips");
            expect(a.mute.load() && !b.mute.load() && !c.mute.load(), "the other source is muted, and nothing else");
            expect(!c.solo.load(), "a solo doesn't hide the bounce");
            expect(engine.getInserts(1).empty(), "the destination's effects are in the bounce");
            expectWithinAbsoluteError(b.midGainDb.load(), 0.0f, 0.01f);
            c.mute = true;
            expectSame(before, mix(), "before and after");
            c.mute = false;
            engine.syncNow();

            beginTest("Undo and redo a bounce in one step");
            expect(project.undo());
            for (size_t t = 0; t < 3; ++t)
            {
                expectEquals(project.getArrangement().tracks[t].size(), clipsBefore.tracks[t].size());
                if (!project.getArrangement().tracks[t].empty())
                    expect(project.getArrangement().tracks[t].front().file == clipsBefore.tracks[t].front().file);
            }
            expectEquals((int) engine.getInserts(1).size(), 1, "the effect is back");
            expectWithinAbsoluteError(b.midGainDb.load(), 3.0f, 0.01f);
            expectWithinAbsoluteError(b.volumeDb.load(), -2.0f, 0.01f);
            expectWithinAbsoluteError(b.pan.load(), 0.3f, 0.01f);
            expectWithinAbsoluteError(b.lowCut.load(), 60.0f, 0.1f);
            expectWithinAbsoluteError(b.highCut.load(), 9000.0f, 1.0f);
            expect(c.solo.load() && a.mute.load(), "solo and mute are back");
            c.solo = false;
            a.mute = false;
            c.mute = true;
            expectSame(before, mix(), "undone");
            expect(project.redo());
            expect(engine.getInserts(1).empty());
            expect(project.undo());

            beginTest("Bouncing to another track replaces its clips, and can clear the sources");
            expect(project.bounce({ { 0, 1 }, 2, Settings::After::clear }, error), error);
            expect(project.getArrangement().tracks[0].empty() && project.getArrangement().tracks[1].empty());
            expectEquals((int) project.getArrangement().tracks[2].size(), 1);
            expect(!c.mute.load(), "the destination is heard");
            expectSame(before, mix(), "bounced to another track");
            expect(project.undo());

            beginTest("A track that keys a compressor still does, without being heard");
            if (auto* comp = dynamic_cast<CompressorEffect*>(engine.addEffect(0, CompressorEffect::xmlTypeName, error)))
            {
                engine.setLane(0, 0, {});   // its fade would hide the ducking
                comp->threshold->setParameter(-40.0f, juce::sendNotification);
                comp->setKeySource(engine.getAudioTrack(3));
                expect(project.importAudio(other, 3, second, error), error);
                engine.setTrackRoute(3, AudioEngine::Route::Bus2, true);
                expect(project.bounce({ { 0 }, 4, Settings::After::mute }, error), error);
                engine.getTrack(1).mute = engine.getTrack(3).mute = true;
                engine.getTrack(4).mute = true;
                const auto silent = mix();
                expect(silent.getMagnitude(0, silent.getNumSamples()) < 0.0001f, "a muted key isn't heard through its bus");
                engine.getTrack(4).mute = false;
                const auto keyed = mix();
                const int keyedAt = (int) (1.8 * sr), freeAt = (int) (2.8 * sr);
                expect(keyed.getMagnitude(0, keyedAt, 1000) < keyed.getMagnitude(0, freeAt, 1000) * 0.5f, "ducked while the key plays");
                expect(keyed.getMagnitude(0, freeAt, 1000) > 0.01f, "audible afterwards");
                expect(project.undo());
            }
            else
                expect(false, error);

            beginTest("MIDI tracks render to audio, and a MIDI destination becomes an audio track");
            engine.setTrackMidi(5, true);
            auto* clip = project.createMidiClip(5, 0, 2 * second);
            expect(clip != nullptr);
            clip->getSequence().addNote(60, te::BeatPosition(), te::BeatDuration::fromBeats(1.0), 100, 0, nullptr);
            expect(!project.bounce({ { 5 }, 5 }, error) && error.contains("instrument"), "no instrument yet");
            expect(engine.setInstrument(5, AnalogSynth::xmlTypeName, error) != nullptr, error);
            expect(project.bounce({ { 5 }, 5 }, error), error);
            expect(!engine.isTrackMidi(5) && engine.getInstrument(5) == nullptr);
            expectEquals((int) project.getArrangement().tracks[5].size(), 1);
            expect(!project.getArrangement().tracks[5].front().midi);
            for (int t = 0; t < 5; ++t)
                engine.getTrack(t).mute = true;
            const auto synth = mix();
            expect(synth.getMagnitude(0, (int) (0.1 * sr), (int) (0.2 * sr)) > 0.01f, "the note is in the audio");
            expect(project.undo());
            expect(engine.isTrackMidi(5) && engine.getInstrument(5) != nullptr, "undo makes it a MIDI track again");
            expect(project.getArrangement().tracks[5].front().midi);
            untitledFolder.deleteRecursively();
        }
        dir.deleteRecursively();
    }
};

static BounceTests bounceTests;

//==============================================================================
class SongLibraryTests : public juce::UnitTest
{
public:
    SongLibraryTests() : juce::UnitTest("Song library", "hachi") {}

    void runTest() override
    {
        const auto dir = juce::File::createTempFile("hachi-library");
        const auto root = dir.getChildFile("projects");
        root.createDirectory();
        juce::PropertiesFile::Options options;
        juce::PropertiesFile settings(dir.getChildFile("settings.xml"), options);
        juce::String error;
        const auto name = juce::String::fromUTF8("Sigur R\xc3\xb3s <\"&> Co");

        AudioEngine engine;
        Project project(engine);

        beginTest("The artist saves with the song");
        expect(project.getArtist().isEmpty());
        project.setArtist("  ");
        expect(!project.isDirty());
        project.setArtist(" " + name + "\n");
        expectEquals(project.getArtist(), name);
        expect(project.isDirty());
        const auto first = root.getChildFile("First");
        expect(project.saveAs(first, error), error);
        expect(!project.isDirty());
        project.newProject();
        expect(project.getArtist().isEmpty());
        expect(project.load(first, error), error);
        expectEquals(project.getArtist(), name);
        expect(!project.isDirty());
        expectEquals(SongLibrary::readArtist(first.getChildFile(Project::kProjectFileName)), name);

        const auto make = [&](const juce::File& folder, const juce::String& artist)
        {
            project.newProject();
            project.setArtist(artist);
            expect(project.saveAs(folder, error), error);
        };
        make(root.getChildFile("Song 10"), "beta");
        make(root.getChildFile("Beta - Song 2"), "Beta");
        make(root.getChildFile("Alpha").getChildFile("Nested"), "Alpha");
        make(root.getChildFile("Nobody's"), "");
        make(root.getChildFile(".hidden"), "Hidden");
        const auto outside = dir.getChildFile("Outside");
        make(outside, "Alpha");
        root.getChildFile("Not a project").createDirectory();

        beginTest("Songs are grouped by artist");
        SongLibrary library(root, settings);
        const auto describe = [&]
        {
            juce::StringArray parts;
            for (const auto& artist : library.artists())
            {
                juce::StringArray songs;
                for (const auto& song : artist.songs)
                    songs.add(SongLibrary::nameUnderArtist(song));
                parts.add((artist.name.isEmpty() ? juce::String("-") : artist.name.toLowerCase()) + ": " + songs.joinIntoString(", "));
            }
            return parts.joinIntoString("; ");
        };
        expectEquals(describe(), "alpha: Nested; beta: Song 2, Song 10; " + name.toLowerCase() + ": First; -: Nobody's");
        expectEquals(library.artistNames().size(), 3);

        beginTest("Recent songs: latest first, once each, known when outside the folder");
        expect(library.recent().empty());
        library.songUsed(first);
        library.songUsed(outside);
        library.songUsed(first);
        expectEquals((int) library.recent().size(), 2);
        expect(library.recent()[0].folder == first && library.recent()[1].folder == outside);
        expectEquals(SongLibrary::nameWithArtist(library.recent()[1]), juce::String("Outside - Alpha"));
        expect(describe().startsWith("alpha: Nested, Outside;"));

        beginTest("Remembered next time, and a change of artist or a deleted song is noticed");
        {
            SongLibrary again(root, settings);
            expectEquals((int) again.recent().size(), 2);
        }
        expect(project.load(outside, error), error);
        project.setArtist("Gamma");
        expect(project.save(error), error);
        first.deleteRecursively();
        library.refresh();
        expectEquals((int) library.recent().size(), 1);
        expectEquals(describe(), juce::String("alpha: Nested; beta: Song 2, Song 10; gamma: Outside; -: Nobody's"));

        beginTest("Renaming a song keeps its audio, undo and place in the lists");
        {
            const auto wav = writeWav(dir.getChildFile("source.wav"), engine.getSampleRate(), (int) engine.getSampleRate(), 0.5f);
            project.newProject();
            const auto before = root.getChildFile("Before"), after = root.getChildFile("After");
            expect(project.saveAs(before, error), error);
            library.songUsed(before);
            expect(project.importAudio(wav, 0, 0, error), error);
            expect(project.save(error), error);
            expect(project.importAudio(wav, 1, 0, error), error);

            expect(!project.rename("Alpha", error), "another folder is there");
            expect(!project.rename("../Elsewhere", error) && !project.rename(" ", error));
            expect(project.getFolder() == before && before.isDirectory());

            const auto inSong = [&](const juce::File& folder, int track)
            {
                const auto& clips = project.getArrangement().tracks[(size_t) track];
                return clips.size() == 1 && clips.front().file.existsAsFile() && clips.front().file.isAChildOf(folder)
                    && clips.front().sourceLength > 0;
            };
            expect(project.rename("After", error), error);
            library.songMoved(before, after);
            expect(!before.exists() && project.getFolder() == after && project.getName() == "After");
            expect(project.isDirty(), "the second import still isn't saved");
            expect(inSong(after, 0) && inSong(after, 1));
            auto* clip = dynamic_cast<te::WaveAudioClip*>(engine.getAudioTrack(0)->getClips().getFirst());
            expect(clip != nullptr && clip->getAudioFile().getFile().isAChildOf(after), "playback uses the new place");
            expect(project.undo() && project.getArrangement().tracks[1].empty());
            expect(project.redo() && inSong(after, 1));
            expect(library.recent()[0].folder == after && library.recent()[0].name == "After");

            expect(project.rename("AFTER", error), error);   // only the case
            expectEquals(root.findChildFiles(juce::File::findDirectories, false, "AFTER").size(), 1);
            expectEquals(project.getName(), juce::String("AFTER"));
            expect(project.save(error), error);
            expect(project.load(root.getChildFile("AFTER"), error), error);
            expect(inSong(root.getChildFile("AFTER"), 0) && inSong(root.getChildFile("AFTER"), 1));
            expectEquals((int) root.findChildFiles(juce::File::findDirectories, false, "Before").size(), 0);
            project.newProject();
            root.getChildFile("AFTER").deleteRecursively();
            library.refresh();
        }

        beginTest("Clearing the recent songs keeps the artists, and the list has a limit");
        library.clearRecent();
        expect(library.recent().empty());
        expect(describe().contains("gamma: Outside"));
        for (int i = 0; i < SongLibrary::kMaxRecent + 3; ++i)
        {
            const auto folder = root.getChildFile("Copy " + juce::String(i));
            expect(outside.copyDirectoryTo(folder));
            library.songUsed(folder);
        }
        expectEquals((int) library.recent().size(), SongLibrary::kMaxRecent);
        dir.deleteRecursively();
    }
};

static SongLibraryTests songLibraryTests;

//==============================================================================
class ZoomScrollBarTests : public juce::UnitTest
{
public:
    ZoomScrollBarTests() : juce::UnitTest("Zoom scroll bar", "hachi") {}

    void runTest() override
    {
        using Geometry = ZoomScrollBar::Geometry;

        beginTest("A wide thumb's handle follows the mouse");
        const Geometry wide { 1000.0, 120.0, 30.0, 60.0 };
        expectWithinAbsoluteError(wide.thumbX(), 250.0, 1e-6);
        expectWithinAbsoluteError(wide.thumbWidth(), 500.0, 1e-6);
        Geometry after = wide;
        after.visible = wide.visibleAfterWidening(-100.0);
        expectWithinAbsoluteError(after.thumbX(), 250.0, 1e-6);
        expectWithinAbsoluteError(after.thumbWidth(), 400.0, 1e-6);
        expectWithinAbsoluteError(wide.startAfterMove(100.0), 42.0, 1e-6);
        expectWithinAbsoluteError(wide.startAfterMove(9999.0), 60.0, 1e-6);

        beginTest("Zooming goes on past the narrowest thumb, smoothly and reversibly");
        double last = wide.visible;
        for (int pixels = 1; pixels < 900; ++pixels)
        {
            const double visible = wide.visibleAfterWidening(-pixels);
            expect(visible > 0.0 && visible < last && visible > last * 0.97);
            last = visible;
        }
        Geometry narrow = wide;
        narrow.visible = 0.2;
        expectWithinAbsoluteError(narrow.thumbWidth(), ZoomScrollBar::kMinThumb, 1e-6);
        for (const double pixels : { -30.0, 20.0, 400.0 })
        {
            Geometry there = narrow;
            there.visible = narrow.visibleAfterWidening(pixels);
            expectWithinAbsoluteError(there.visibleAfterWidening(-pixels), narrow.visible, 1e-6);
        }

        beginTest("Both handles can be reached however far in or out the view is");
        for (const double visible : { 0.01, 5.0, 120.0 })
        {
            ZoomScrollBar bar;
            bar.setSize(1000, ZoomScrollBar::kHeight);
            bar.setRange(120.0, 0.0, visible);
            const Geometry g { 1000.0, 120.0, 0.0, visible };
            expect(bar.partAt(3.0f) == ZoomScrollBar::Part::leftHandle);
            expect(bar.partAt((float) g.thumbWidth() - 3.0f) == ZoomScrollBar::Part::rightHandle);
            expect(bar.partAt((float) g.thumbWidth() * 0.5f) == ZoomScrollBar::Part::thumb);
        }

        beginTest("A vertical bar is the same along its height");
        {
            ZoomScrollBar bar(true);
            bar.setSize(ZoomScrollBar::kHeight, 1000);
            bar.setRange(120.0, 0.0, 30.0);
            expect(bar.partAt(3.0f) == ZoomScrollBar::Part::leftHandle);
            expect(bar.partAt(247.0f) == ZoomScrollBar::Part::rightHandle);
            expect(bar.partAt(125.0f) == ZoomScrollBar::Part::thumb);
            expect(bar.partAt(600.0f) == ZoomScrollBar::Part::none);
        }
    }
};

static ZoomScrollBarTests zoomScrollBarTests;

class LegacyNamesTests : public juce::UnitTest
{
public:
    LegacyNamesTests() : juce::UnitTest("Legacy names", "hachi") {}

    /** Text as 8track would have written it. */
    static juce::String asOld(juce::String text)
    {
        for (int t = 1; t <= 8; ++t)
        {
            const juce::String now = "Hachi Studio Track " + juce::String(t), then = "8track Track " + juce::String(t);
            text = text.replace("vmidiin_" + juce::String::toHexString(now.hashCode()), "vmidiin_" + juce::String::toHexString(then.hashCode()))
                       .replace(now, then);
        }
        return text.replace("hachiMainOutput", "8trackMainOutput").replace("HACHI_", "EIGHTTRACK_").replace("hachi", "eightTrack");
    }

    void runTest() override
    {
        const auto dir = juce::File::createTempFile("hachi-legacy");
        dir.createDirectory();
        const juce::ScopeGuard cleanup { [&] { dir.deleteRecursively(); } };

        beginTest("A song saved by 8track opens with everything it had, and the old file is kept");
        {
            AudioEngine engine;
            Project project(engine);
            juce::String error;
            engine.setTrackMidi(2, true);
            expect(engine.setInstrument(2, AnalogSynth::xmlTypeName, error) != nullptr, error);
            expect(project.addMidiBar(2, 0) != nullptr);
            expect(engine.addEffect(0, FilterEffect::xmlTypeName, error) != nullptr, error);
            engine.setTrackRoute(1, AudioEngine::Route::Main, false);
            engine.setLanesOpen(0, true);
            engine.assignMidi("volume", 1, 20);
            DrumPattern pattern;
            pattern.setStep(0, 3, { true, DrumPattern::Hit::Flam });
            project.setDrumPattern(1, pattern);
            project.setArtist("Someone");
            project.setLyricDraft("my eightTrack 8track lyric");
            const auto folder = dir.getChildFile("Song");
            expect(project.saveAs(folder, error), error);

            const auto newFile = folder.getChildFile(Project::kProjectFileName), oldFile = folder.getChildFile("project.8track");
            const auto oldText = asOld(newFile.loadFileAsString());
            expect(oldText.contains("eightTrackAnalogSynth") && oldText.contains("8trackMainOutput") && oldText.contains("EIGHTTRACK_MIDI_ASSIGN")
                   && !oldText.contains("hachi"));
            oldFile.replaceWithText(oldText);
            newFile.deleteFile();
            expect(SongLibrary::projectFileIn(folder) == oldFile);
            expectEquals(SongLibrary::readArtist(oldFile), juce::String("Someone"));

            project.newProject();
            expect(project.load(folder, error), error);
            expect(newFile.existsAsFile() && oldFile.loadFileAsString() == oldText);
            expect(engine.isTrackMidi(2));
            expect(dynamic_cast<AnalogSynth*>(engine.getInstrument(2)) != nullptr);
            expectEquals((int) project.getArrangement().tracks[2].size(), 1);
            expect(engine.getInserts(0).size() == 1 && dynamic_cast<FilterEffect*>(engine.getInserts(0)[0]) != nullptr);
            expect(!engine.hasTrackRoute(1, AudioEngine::Route::Main) && engine.hasTrackRoute(0, AudioEngine::Route::Main));
            expectEquals((int) engine.getMidiAssignments().size(), 1);
            expect(project.getDrumPattern(1) == pattern);
            expectEquals(project.getArtist(), juce::String("Someone"));
            expectEquals(project.getLyricDraft(), juce::String("my eightTrack 8track lyric"), "words the user wrote are left alone");
            const auto text = newFile.loadFileAsString();
            expect(!text.contains("EIGHTTRACK") && !text.contains("8trackMainOutput") && !text.contains("\"8track Track"));
            project.newProject();
        }

        beginTest("Settings, presets and songs come over once, and the old settings and presets stay");
        {
            const LegacyNames::Folders f { dir.getChildFile("old/settings"), dir.getChildFile("new/settings"),
                                           dir.getChildFile("old/Presets"), dir.getChildFile("new/Presets"),
                                           dir.getChildFile("8track-projects"), dir.getChildFile("Hachi Studio Projects") };
            f.newPresets.getParentDirectory().createDirectory();
            expect(!LegacyNames::needsMigration(f));
            f.oldSettings.createDirectory();
            f.oldSettings.getChildFile("Settings.xml").replaceWithText("recent=" + f.oldSongs.getFullPathName() + "/A\nname=8track Track 3\nx=eightTrackEq", false, false, "\n");
            f.oldSettings.getChildFile("audioDevice.xml").replaceWithText("device");
            const auto oldPreset = f.oldPresets.getChildFile("Limiter/Mine.8trackpreset");
            oldPreset.getParentDirectory().createDirectory();
            oldPreset.replaceWithText("<PRESET type=\"eightTrackLimiter\" name=\"Mine\" version=\"1\"/>");
            f.oldSongs.getChildFile("A").createDirectory();
            f.oldSongs.getChildFile("A/project.8track").replaceWithText("song");

            expect(LegacyNames::needsMigration(f));
            const auto result = LegacyNames::migrate(f);
            expect(result.wasOk(), result.getErrorMessage());
            expect(!LegacyNames::needsMigration(f));
            expectEquals(f.newSettings.getChildFile("Settings.xml").loadFileAsString(),
                         "recent=" + f.newSongs.getFullPathName() + "/A\nname=Hachi Studio Track 3\nx=hachiEq");
            expect(f.newSettings.getChildFile("audioDevice.xml").existsAsFile() && f.oldSettings.getChildFile("Settings.xml").existsAsFile());
            const auto preset = juce::XmlDocument::parse(f.newPresets.getChildFile("Limiter/Mine.hachipreset"));
            expect(preset != nullptr && preset->getStringAttribute("type") == "hachiLimiter" && preset->getStringAttribute("name") == "Mine");
            expect(oldPreset.existsAsFile() && !f.newPresets.getChildFile("Limiter/Mine.8trackpreset").exists());
            expect(f.newSongs.getChildFile("A/project.8track").existsAsFile() && !f.oldSongs.exists());
        }

        // HACHI_OLD_SONG=<folder>: check a real 8track song (a copy of it: this converts it).
        if (const auto* path = std::getenv("HACHI_OLD_SONG"))
        {
            beginTest("A real 8track song");
            AudioEngine engine;
            Project project(engine);
            juce::String error;
            expect(project.load(juce::File(path), error), error);
            int clips = 0, plugins = 0;
            for (int t = 0; t < kNumTracks; ++t)
            {
                clips += (int) project.getArrangement().tracks[(size_t) t].size();
                plugins += (int) engine.getInserts(t).size() + (engine.getInstrument(t) != nullptr ? 1 : 0);
                for (auto* p : engine.getInserts(t))
                    logMessage("  insert " + juce::String(t + 1) + ": " + p->getName() + (p->isMissing() ? " MISSING" : ""));
            }
            logMessage("OLD SONG clips " + juce::String(clips) + ", plugins " + juce::String(plugins));
        }
    }
};

static LegacyNamesTests legacyNamesTests;

class StripEqTests : public juce::UnitTest
{
public:
    StripEqTests() : juce::UnitTest("Channel strip: drawn EQ and sends", "hachi") {}

    void runTest() override
    {
        beginTest("The drawn curve matches the strip's filters");
        {
            TrackParams p;
            constexpr double rate = 48000.0;
            expectWithinAbsoluteError(StripEq::responseDb(p, 1000.0, rate), 0.0, 0.001);
            p.lowCut = 100.0f;
            expectWithinAbsoluteError(StripEq::responseDb(p, 100.0, rate), -3.0, 0.2);
            expectWithinAbsoluteError(StripEq::responseDb(p, 25.0, rate), -24.0, 1.5);   // 12 dB an octave
            expectWithinAbsoluteError(StripEq::responseDb(p, 5000.0, rate), 0.0, 0.05);
            p.lowCut = StripEq::kLowCutOff;
            p.midFreq = 1000.0f;
            p.midGainDb = 6.0f;
            expectWithinAbsoluteError(StripEq::responseDb(p, 1000.0, rate), 6.0, 0.05);
            const double wide = StripEq::responseDb(p, 2000.0, rate);
            p.midQ = 4.0f;
            expect(StripEq::responseDb(p, 2000.0, rate) < wide - 2.0, "A narrow bell leaves the octave above alone");
            p.midGainDb = 0.0f;
            p.highCut = 5000.0f;
            expectWithinAbsoluteError(StripEq::responseDb(p, 5000.0, rate), -3.0, 0.3);
            expectWithinAbsoluteError(StripEq::responseDb(p, 100.0, rate), 0.0, 0.05);
        }

        AudioEngine engine;
        Project project(engine);
        using Route = AudioEngine::Route;
        auto& track = engine.getTrack(0);

        beginTest("Sends start at zero, and a send is on while its level is above zero");
        expectEquals(track.sendLevels[0].load(), 0.0f);
        expectEquals(track.sendLevels[1].load(), 0.0f);
        expect(!engine.hasTrackRoute(0, Route::Bus1) && !engine.hasTrackRoute(0, Route::Bus2));
        track.sendLevels[0] = 0.5f;
        engine.syncNow();
        expect(engine.hasTrackRoute(0, Route::Bus1));
        expect(!engine.hasTrackRoute(0, Route::Bus2));
        track.sendLevels[0] = 0.0f;
        engine.syncNow();
        expect(!engine.hasTrackRoute(0, Route::Bus1));
        engine.setTrackRoute(0, Route::Bus2, true);   // a song from before the knobs: on at full level
        engine.syncNow();
        expectWithinAbsoluteError(track.sendLevels[1].load(), 1.0f, 0.001f);

        beginTest("The bell's width reaches the Edit");
        auto* audioTrack = engine.getAudioTrack(0);
        auto eqs = audioTrack->pluginList.getPluginsOfType<te::EqualiserPlugin>();
        expectEquals(eqs.size(), 1);
        expectWithinAbsoluteError(track.midQ.load(), 0.5f, 0.001f);
        track.midQ = 2.0f;
        engine.syncNow();
        if (!eqs.isEmpty())
            expectWithinAbsoluteError(eqs[0]->midQ1->getCurrentValue(), 2.0f, 0.001f);

        beginTest("The analyser listens after the strip's EQ and isn't an insert");
        expect(engine.getTrackSpectrum(0) != nullptr);
        expect(engine.getInserts(0).empty());
        auto& list = audioTrack->pluginList;
        int highCut = -1, analyser = -1;
        for (int i = 0; i < list.size(); ++i)
        {
            if (auto* lp = dynamic_cast<te::LowPassPlugin*>(list[i]); lp != nullptr && lp->isLowPass())
                highCut = i;
            if (list[i]->getPluginType() == "hachiStripAnalyser")
                analyser = analyser < 0 ? i : -2;   // only one
        }
        expect(highCut >= 0 && analyser == highCut + 1);
    }
};

static StripEqTests stripEqTests;


class PedalboardTests final : public juce::UnitTest
{
public:
    PedalboardTests() : UnitTest("Pedalboard", "hachi") {}

    void runTest() override
    {
        using namespace Pedalboard;
        AudioEngine engine;
        Project project(engine);
        juce::String error;
        beginTest("Live monitoring uses supported smaller buffers for audio inputs only");
        {
            const juce::Array<int> sizes { 256, 32, 128, 64 };
            expectEquals(MonitorBuffer::choose(512, 64, sizes), 64);
            expectEquals(MonitorBuffer::choose(512, 32, sizes), 32);
            expectEquals(MonitorBuffer::choose(32, 64, sizes), 32);
            expectEquals(MonitorBuffer::choose(512, 0, sizes), 512);
            expectEquals(MonitorBuffer::choose(512, 64, { 128, 256 }), 128);
            TrackParams p;
            p.monitor = (int) MonitorMode::Auto;
            expect(!MonitorBuffer::listens(p));
            p.armed = true;
            expect(MonitorBuffer::listens(p));
            p.monitor = (int) MonitorMode::On;
            p.armed = false;
            expect(MonitorBuffer::listens(p));
            p.midi = true;
            expect(!MonitorBuffer::listens(p));
            p.midi = false;
            p.inputType = (int) InputType::Mix;
            expect(!MonitorBuffer::listens(p));
        }

        beginTest("Monitoring delay matches only the measured duplex setup");
        {
            const juce::StringArray results { "PASS Test Device 44100 Hz 32 frames 6.531 ms" };
            juce::AudioDeviceManager::AudioDeviceSetup setup;
            setup.inputDeviceName = setup.outputDeviceName = "Test Device";
            setup.sampleRate = 44100;
            setup.bufferSize = MonitorBuffer::defaultSize;
            expectWithinAbsoluteError(MonitorBuffer::loopbackMs(results, setup), 6.531, 0.001);
            setup.sampleRate = 48000;
            expectEquals(MonitorBuffer::loopbackMs(results, setup), 0.0);
            setup.sampleRate = 44100;
            setup.bufferSize = 64;
            expectEquals(MonitorBuffer::loopbackMs(results, setup), 0.0);
            setup.bufferSize = 32;
            setup.inputDeviceName = "Other Device";
            expectEquals(MonitorBuffer::loopbackMs(results, setup), 0.0);
        }

        beginTest("Dropouts prompt once after stopping and ignore old or unavailable counters");
        {
            MonitorBuffer::DropoutWatch watch;
            expect(!watch.poll(-1, true));
            expect(!watch.poll(8, true));
            expect(!watch.poll(0, true));
            expect(!watch.poll(1, false));
            expect(watch.poll(1, true));
            expect(!watch.poll(2, true));
        }

        beginTest("Full guitar board passes the pick attack through all rigs at 44.1 and 48 kHz");
        {
            expect(configure(engine, 0, Kind::Guitar));
            auto& transport = project.getEdit().getTransport();
            transport.freePlaybackContext();
            auto chain = pedals(engine, 0);
            std::vector<EffectPlugin*> stages { gate(engine, 0) };
            stages.insert(stages.end(), chain.begin(), chain.end());
            stages.push_back(cabinet(engine, 0));
            stages.push_back(mixEq(engine, 0));
            for (double rate : { 44100., 48000. })
            for (int block : { 32, 64 })
            {
                for (auto* stage : stages)
                    stage->baseClassInitialise({ te::TimePosition(), rate, block });
                int worst = 0;
                std::vector<double> times;
                const bool timing = std::getenv("HACHI_BOARD_TIMING") != nullptr;
                const int frames = timing ? 8192 : 512;
                const auto rigs = presets(Kind::Guitar);
                for (int rig = 0; rig <= rigs.size(); ++rig)
                {
                    if (rig < rigs.size())
                        expect(recall(engine, 0, rig));
                    else
                        for (auto* pedal : chain)
                            parameter(*pedal, "pedalOn")->setParameter(0.f, juce::sendNotification);
                    for (auto* stage : stages)
                        stage->reset();
                    juce::AudioBuffer<float> signal(2, frames);
                    signal.clear();
                    for (int i = 0; i < frames; ++i)
                        for (int ch = 0; ch < 2; ++ch)
                            signal.setSample(ch, i, 0.35f * std::cos(0.04f * (float) i));
                    for (int s = 0; s < frames; s += block)
                    {
                        const te::TimeRange range(te::TimePosition::fromSeconds(s / rate), te::TimeDuration::fromSeconds(block / rate));
                        te::PluginRenderContext fc(&signal, s, block, nullptr, 0., range, false, false, false, false);
                        const auto start = timing ? juce::Time::getHighResolutionTicks() : 0;
                        for (auto* stage : stages)
                            stage->applyToBuffer(fc);
                        if (timing)
                            times.push_back(1000 * juce::Time::highResolutionTicksToSeconds(juce::Time::getHighResolutionTicks() - start));
                    }
                    const float threshold = std::max(0.0001f, 0.05f * signal.getMagnitude(0, 512));
                    int onset = 0;
                    while (onset < 512 && std::abs(signal.getSample(0, onset)) < threshold)
                        ++onset;
                    worst = std::max(worst, onset);
                    expect(onset < 96, juce::String(rig) + " onset " + juce::String(onset));
                }
                if (timing)
                {
                    std::sort(times.begin(), times.end());
                    const double deadline = 1000. * block / rate;
                    logMessage("Board p99 " + juce::String(times[times.size() * 99 / 100], 3)
                               + " ms, over " + juce::String(deadline, 3) + " ms "
                               + juce::String((int) (times.end() - std::lower_bound(times.begin(), times.end(), deadline)))
                               + "/" + juce::String((int) times.size()));
                }
                logMessage(juce::String((int) rate) + " Hz Block " + juce::String(block) + " latest onset in samples " + juce::String(worst));
                for (auto* stage : stages)
                    stage->baseClassDeinitialise();
            }
            transport.ensureContextAllocated();
            expect(configure(engine, 0, Kind::None));
        }

        beginTest("Envelope filter follows stereo dynamics and has six standalone sounds");
        {
            EffectTests::Standalone<EnvelopeFilter> filter(project.getEdit());
            expectEquals((int) Presets::factoryPresets(*filter.effect).size(), 6);
            expect(Presets::factoryPresetProblems(*filter.effect).isEmpty());
            juce::AudioBuffer<float> audio(2, 4096);
            audio.clear();
            for (int i = 0; i < audio.getNumSamples(); ++i)
                audio.setSample(1, i, .35f * std::sin(.05f * (float) i));
            EffectTests::render(*filter.effect, audio);
            expect(filter->getDisplay().value > .2f);
            expect(audio.getMagnitude(0, 0, 4096) == 0.f);
            expect(audio.getMagnitude(1, 0, 4096) > .01f);
            filter->reset();
            expectEquals(filter->getDisplay().value, 0.f);
        }

        beginTest("Envelope filter keeps the attack and body of guitar and bass plucks");
        for (bool bass : { false, true })
        {
            EffectTests::Standalone<EnvelopeFilter> filter(project.getEdit());
            EffectTests::set(filter->mode, bass ? 0.f : 2.f);
            EffectTests::set(filter->cutoff, bass ? 115.f : 330.f);
            EffectTests::set(filter->resonance, 3.2f);
            EffectTests::set(filter->mix, bass ? .62f : .78f);
            EffectTests::set(filter->sensitivity, bass ? 18.f : 16.f);
            EffectTests::set(filter->sweep, 3.8f);
            EffectTests::set(filter->attack, 3.f);
            EffectTests::set(filter->release, 115.f);
            juce::AudioBuffer<float> pluck(1, 24000);
            for (int i = 0; i < pluck.getNumSamples(); ++i)
            {
                const double seconds = i / EffectTests::kRate;
                const double phase = juce::MathConstants<double>::twoPi * (bass ? 82 : 196) * seconds;
                double sample = 0;
                for (int harmonic = 1; harmonic <= 15; ++harmonic)
                    sample += std::sin(phase * harmonic) / harmonic;
                pluck.setSample(0, i, (float) (.16 * std::exp(-6 * seconds) * sample));
            }
            const float dry = pluck.getRMSLevel(0, 0, pluck.getNumSamples());
            EffectTests::render(*filter.effect, pluck);
            const float ratio = pluck.getRMSLevel(0, 0, pluck.getNumSamples()) / dry;
            expect(ratio > .65f && ratio < 1.35f, juce::String(juce::Decibels::gainToDecibels(ratio), 2) + " dB");
        }

        beginTest("All 55 rigs on each board recall without using regular inserts");
        auto* insert = engine.addEffect(0, "hachiGate", error);
        expect(insert != nullptr, error);
        for (auto type : { Kind::Guitar, Kind::Bass })
        {
            expect(configure(engine, 0, type));
            expect(kind(engine, 0) == type);
            expect(engine.getInserts(0) == std::vector<te::Plugin*> { insert });
            auto chain = pedals(engine, 0);
            for (auto* effect : chain)
                if (!effect) { expect(false, "Missing pedal"); return; }
            expectEquals(presets(type).size(), 55);
            {
                auto* noiseGate = dynamic_cast<GateEffect*>(gate(engine, 0));
                if (!noiseGate) { expect(false, "Missing noise gate"); return; }
                auto& list = engine.getAudioTrack(0)->pluginList;
                expect(list.indexOf(noiseGate) < list.indexOf(chain[0]), "The gate leads the chain");
                expect(noiseGate->isEnabled());
                expectWithinAbsoluteError(noiseGate->threshold->getCurrentValue(), -58.f, .01f);
                // A board saved before the gate existed gains one on load.
                noiseGate->deleteFromParent();
                expect(gate(engine, 0) == nullptr);
                // A board saved before the cabinet existed moves the drive pedal's cabinet to the end.
                auto* cab = cabinet(engine, 0);
                if (!cab) { expect(false, "Missing cabinet"); return; }
                expect(list.indexOf(cab) > list.indexOf(chain[5]), "The cabinet ends the chain");
                expectEquals(juce::roundToInt(parameter(*chain[2], "cab")->getCurrentValue()), (int) DriveEffect::NoCab);
                const int presetCab = juce::roundToInt(parameter(*cab, "cab")->getCurrentValue());
                expect(presetCab > 0, "Presets choose a cabinet");
                cab->deleteFromParent();
                parameter(*chain[2], "cab")->setParameter((float) DriveEffect::FirstFactoryCab, juce::sendNotification);
                addMissingStages(engine, 0);
                auto* added = gate(engine, 0);
                expect(added != nullptr && list.indexOf(added) < list.indexOf(chain[0]));
                auto* movedCab = cabinet(engine, 0);
                expect(movedCab != nullptr && list.indexOf(movedCab) > list.indexOf(chain[5]));
                if (movedCab)
                    expectEquals(juce::roundToInt(parameter(*movedCab, "cab")->getCurrentValue()),
                                 CabinetEffect::choiceFor(DriveEffect::FirstFactoryCab));
                expectEquals(juce::roundToInt(parameter(*chain[2], "cab")->getCurrentValue()), (int) DriveEffect::NoCab);
                expect(engine.getInserts(0) == std::vector<te::Plugin*> { insert });

                // The mix EQ finishes the board and follows the preset's genre.
                auto* eq = dynamic_cast<EqEffect*>(mixEq(engine, 0));
                if (!eq) { expect(false, "Missing mix EQ"); return; }
                expect(list.indexOf(eq) > list.indexOf(cabinet(engine, 0)), "The mix EQ comes after the cabinet");
                const int ironRhythm = presets(type).indexOf(type == Kind::Bass ? "Metal / Steel Cable" : "Metal / Iron Rhythm");
                expect(recall(engine, 0, ironRhythm));
                expectEquals(eq->bands[0].getType(), EqEffect::LowCut);
                expectWithinAbsoluteError(eq->bands[0].freq->getCurrentValue(), type == Kind::Bass ? 45.f : 95.f, .5f);
                if (type == Kind::Guitar)   // high gain: dynamic bands catch chug woof and fizz
                    for (int b : { 1, 3 })
                        expect(eq->bands[(size_t) b].maxCut->getCurrentValue() > 0, "dynamic band " + juce::String(b + 1));
                const int smoky = presets(type).indexOf(type == Kind::Bass ? "Jazz / Upright Shadow" : "Jazz / Smoky Hollow");
                expect(recall(engine, 0, smoky));
                expectWithinAbsoluteError(eq->bands[4].freq->getCurrentValue(), type == Kind::Bass ? 5000.f : 7000.f, 1.f);
                expectEquals(eq->bands[3].maxCut->getCurrentValue(), 0.f);
                // Old boards gain the EQ with their current preset's mix.
                eq->deleteFromParent();
                addMissingStages(engine, 0);
                auto* restored = dynamic_cast<EqEffect*>(mixEq(engine, 0));
                expect(restored != nullptr);
                if (restored)
                    expectWithinAbsoluteError(restored->bands[4].freq->getCurrentValue(), type == Kind::Bass ? 5000.f : 7000.f, 1.f);
            }
            auto* selector = parameter(*chain[0], "boardPreset");
            if (!selector) { expect(false, "Missing preset selector"); return; }
            {
                // Presets pick the drive and modulation types; tremolo runs fully wet.
                const int outlaw = presets(type).indexOf(type == Kind::Bass ? "Country / Truck Stop" : "Country / Outlaw Rhythm");
                expect(outlaw >= 50, "Country presets are appended");
                expect(recall(engine, 0, outlaw));
                expectEquals(juce::roundToInt(parameter(*chain[2], "model")->getCurrentValue()), (int) DriveEffect::Overdrive);
                const int mode = juce::roundToInt(parameter(*chain[3], "mode")->getCurrentValue());
                expectEquals(mode, type == Kind::Bass ? (int) ChorusEffect::CE2 : (int) ChorusEffect::Tremolo);
                if (type == Kind::Guitar)
                    expectWithinAbsoluteError(parameter(*chain[3], "mix")->getCurrentValue(), 1.f, .001f);
            }
            expectEquals(Automation::shapeOf(*selector).stateNames.size(), 55);
            for (int i = 0; i < 55; ++i)
            {
                expect(recall(engine, 0, i));
                expectEquals(juce::roundToInt(selector->getCurrentValue()), i);
            }
            for (const auto& target : engine.getAutomationTargets(0))
                if (target.param == selector)
                    engine.setLane(0, 0, target.key);
            expect(engine.getLaneTarget(0, 0) == selector);
            Automation::writeBlocks(*selector, { { 0, 0 }, { 2, 5 } }, &project.getEdit().getUndoManager());
            if (type == Kind::Guitar)
            {
                auto* hall = dynamic_cast<ReverbEffect*>(chain[5]);
                if (!hall) { expect(false, "Expected hall reverb on guitar"); return; }
                expectEquals(juce::roundToInt(hall->space->getCurrentValue()), (int) ReverbEffect::Hall);
                expectWithinAbsoluteError(hall->mix->getCurve().getValueAt(te::TimePosition(), 0), .08f, .001f);
                expectWithinAbsoluteError(hall->mix->getCurve().getValueAt(te::TimePosition::fromSeconds(3), 1), 0.f, .001f);

                auto old = project.getEdit().getPluginCache().createNewPlugin(SpringReverb::xmlTypeName, {});
                old->state.setProperty("hachiPedalSlot", 5, nullptr);
                auto& list = engine.getAudioTrack(0)->pluginList;
                list.insertPlugin(old, list.indexOf(hall), nullptr);
                hall->deleteFromParent();
                upgradeGuitarReverb(engine, 0);
                auto* upgraded = dynamic_cast<ReverbEffect*>(pedals(engine, 0)[5]);
                if (!upgraded) { expect(false, "Expected legacy guitar spring to upgrade"); return; }
                expectEquals(upgraded->mix->getCurve().getNumPoints(), 3);
                expect(engine.getLaneTarget(0, 0) == selector);
                expect(engine.getInserts(0) == std::vector<te::Plugin*> { insert });
            }
            auto* drive = parameter(*chain[2], "drive");
            expectEquals(drive->getCurve().getNumPoints(), 3);
            expectWithinAbsoluteError(drive->getCurve().getValueAt(te::TimePosition::fromSeconds(3), 0),
                                      type == Kind::Bass ? 24.f : 36.f, .01f);
        }

        beginTest("Individual pedal lanes override the preset and use smart states");
        auto bass = pedals(engine, 0);
        auto* on = parameter(*bass[2], "pedalOn");
        auto* tone = parameter(*bass[2], "tone");
        auto* model = parameter(*bass[2], "model");
        if (!on || !tone || !model) { expect(false, "Drive controls missing"); return; }
        expect(Automation::shapeOf(*on).toggle);
        expect(Automation::shapeOf(*model).states);
        expect(!Automation::shapeOf(*tone).states);
        for (auto* pedal : bass)
            for (const auto& control : pedal->getControls())
                expect(engine.findAutomationTarget(0, AudioEngine::parameterKey(*control.param)) == control.param);
        engine.setLane(0, 1, AudioEngine::parameterKey(*on));
        engine.setLane(0, 2, AudioEngine::parameterKey(*tone));
        auto* undo = &project.getEdit().getUndoManager();
        Automation::writeBlocks(*on, { { 0, 0 }, { 1, 1 } }, undo);
        tone->getCurve().clear(undo);
        tone->getCurve().addPoint(te::TimePosition(), .37f, 0.f, undo);
        syncAutomation(*engine.getLaneTarget(0, 0), undo);
        expectEquals((int) Automation::blocks(*on).size(), 2);
        expectWithinAbsoluteError(tone->getCurve().getPointValue(0), .37f, .001f);
        on->updateStream();
        on->updateFromAutomationSources(te::TimePosition::fromSeconds(.5));
        expect(!bass[2]->pedalOn(), "VOLT is bypassed before the switch");
        on->updateFromAutomationSources(te::TimePosition::fromSeconds(1.5));
        expect(bass[2]->pedalOn(), "VOLT is active after the switch");

        beginTest("A bypassed bass limiter passes dry audio with its lookahead intact");
        {
            juce::ValueTree state(te::IDs::PLUGIN);
            state.setProperty(te::IDs::type, LimiterEffect::xmlTypeName, nullptr);
            state.setProperty("hachiPedalSlot", 5, nullptr);
            auto plugin = project.getEdit().getPluginCache().createNewPlugin(state);
            auto* limiter = dynamic_cast<LimiterEffect*>(plugin.get());
            if (!limiter) { expect(false, "Missing limiter"); return; }
            limiter->baseClassInitialise({ te::TimePosition(), EffectTests::kRate, 512 });
            EffectTests::set(limiter->gain, 12.f);
            EffectTests::set(parameter(*limiter, "pedalOn"), 0.f);
            juce::AudioBuffer<float> audio(2, 4096);
            audio.clear();
            audio.setSample(0, 0, .5f);
            EffectTests::render(*limiter, audio);
            const int latency = juce::roundToInt(limiter->getLatencySeconds() * EffectTests::kRate);
            expectWithinAbsoluteError(audio.getSample(0, latency), .5f, .0001f);
            limiter->baseClassDeinitialise();
        }

        beginTest("Preset automation survives reopening and clears with its lane");
        auto dir = juce::File::createTempFile("hachi-rig");
        expect(project.saveAs(dir, error), error);
        project.newProject();
        expect(project.load(dir, error), error);
        expect(kind(engine, 0) == Kind::Bass);
        auto* reloaded = engine.getLaneTarget(0, 0);
        expect(reloaded != nullptr);
        if (reloaded)
        {
            expectEquals((int) Automation::blocks(*reloaded).size(), 2);
            auto* drive = parameter(*pedals(engine, 0)[2], "drive");
            expectEquals(drive->getCurve().getNumPoints(), 3);
            engine.setLane(0, 0, {});
            expectEquals(drive->getCurve().getNumPoints(), 0);
            auto* restored = parameter(*pedals(engine, 0)[2], "pedalOn");
            expect(restored && engine.getLaneTarget(0, 1) == restored);
            if (restored)
            {
                expectWithinAbsoluteError(restored->getCurve().getValueAt(te::TimePosition(), 1), 0.f, .001f);
                expectWithinAbsoluteError(restored->getCurve().getValueAt(te::TimePosition::fromSeconds(2), 0), 1.f, .001f);
            }
            expect(engine.getLaneTarget(0, 3) == nullptr);
        }
        expect(gate(engine, 0) != nullptr, "The gate survives reopening");
        expect(configure(engine, 0, Kind::None));
        expect(engine.getLaneKey(0, 1).isEmpty() && engine.getLaneKey(0, 2).isEmpty());
        expectEquals((int) engine.getInserts(0).size(), 1);
        for (auto* plugin : engine.getAudioTrack(0)->pluginList)
            expect(!owns(*plugin), "Removing the board removes its gate");
        project.newProject();
        dir.deleteRecursively();
    }
};

static PedalboardTests pedalboardTests;

int main()
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);   // keep every line if a test crashes
    juce::SystemStats::setApplicationCrashHandler([](void*)
    {
        std::cerr << "CRASH\n" << juce::SystemStats::getStackBacktrace() << std::endl;
        std::_Exit(2);
    });
    juce::ScopedJuceInitialiser_GUI juceInit;   // Tracktion needs the message manager and GUI basics
    juce::UnitTestRunner runner;
    runner.setAssertOnFailure(false);
    if (const char* only = std::getenv("HACHI_ONLY"))
    {
        // HACHI_ONLY=Effects runs just the test classes whose names contain it.
        juce::Array<juce::UnitTest*> chosen;
        for (auto* test : juce::UnitTest::getTestsInCategory("hachi"))
            if (test->getName().containsIgnoreCase(only))
                chosen.add(test);
        runner.runTests(chosen);
    }
    else
        runner.runTestsInCategory(std::getenv("HACHI_BENCH") != nullptr ? "hachi-bench" : "hachi");

    int failures = 0;
    for (int i = 0; i < runner.getNumResults(); ++i)
        failures += runner.getResult(i)->failures;

    std::cout << (failures == 0 ? "ALL TESTS PASSED" : "TESTS FAILED: " + std::to_string(failures)) << std::endl;
    return failures == 0 ? 0 : 1;
}

class InstrumentFreezeTests : public juce::UnitTest
{
public:
    InstrumentFreezeTests() : juce::UnitTest("Instrument freeze", "hachi") {}
    void runTest() override
    {
        beginTest("Freeze leaves the instrument editable and a change to the part thaws it");
        const auto temp = juce::File::createTempFile("hachi-freeze");
        const juce::ScopeGuard cleanup { [&] { temp.deleteRecursively(); } };
        AudioEngine engine;
        Project project(engine);
        project.getEdit().setTempDirectory(temp);
        const int t = 3;
        engine.setTrackMidi(t, true);
        juce::String error;
        auto* synth = engine.setInstrument(t, AnalogSynth::xmlTypeName, error);
        auto* clip = project.createMidiClip(t, 0, engine.getSamplesPerBar());
        expect(synth != nullptr && clip != nullptr, error);
        if (!synth || !clip)
            return;
        clip->getSequence().addNote(60, te::BeatPosition(), te::BeatDuration::fromBeats(1), 100, 0, nullptr);
        engine.getTrack(t).armed = true;
        expect(!project.canFreezeInstrument(t));
        engine.getTrack(t).armed = false;
        juce::MessageManager::getInstance()->runDispatchLoopUntil(200);
        const auto result = project.freezeInstrument(t, true);
        expect(result.wasOk(), result.getErrorMessage());
        expect(project.isInstrumentFrozen(t) && synth->isFrozen());
        const auto file = te::TemporaryFileManager::getFreezeFileForTrack(*engine.getAudioTrack(t));
        auto& formats = engine.getTracktion().getAudioFileFormatManager().readFormatManager;
        std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file.createInputStream()));
        expect(reader != nullptr);
        if (reader)
        {
            juce::AudioBuffer<float> rendered(2, 16384);
            expect(reader->read(&rendered, 0, 16384, 0, true, true));
            expect(rendered.getMagnitude(0, 16384) > 0.001f, "The cached audio contains the note");
            reader.reset();
        }
        expect(engine.getInserts(t).empty());
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
        expect(project.isInstrumentFrozen(t));
        clip->getSequence().addNote(67, te::BeatPosition(), te::BeatDuration::fromBeats(1), 100, 0, nullptr);
        juce::MessageManager::getInstance()->runDispatchLoopUntil(100);
        expect(!project.isInstrumentFrozen(t) && !synth->isFrozen());
        expect(engine.getInstrument(t) == synth);

        beginTest("Arming a frozen instrument restores live MIDI and preserves its inserts");
        expect(project.freezeInstrument(t, true).wasOk());
        engine.getTrack(t).armed = true;
        engine.syncNow();
        expect(!project.isInstrumentFrozen(t) && !synth->isFrozen());
        expect(engine.getInserts(t).empty());
    }
};

static InstrumentFreezeTests instrumentFreezeTests;

class SilentProcessorTests : public juce::UnitTest
{
public:
    SilentProcessorTests() : juce::UnitTest("Silent processors", "hachi") {}
    void runTest() override
    {
        AudioEngine engine;
        Project project(engine);
        for (auto type : { AnalogSynth::xmlTypeName, SpringReverb::xmlTypeName, ReverbEffect::xmlTypeName })
        {
            beginTest(juce::String(type) + " wakes after silence and a sample rate change");
            auto plugin = project.getEdit().getPluginCache().createNewPlugin(type, {});
            const bool synth = dynamic_cast<AnalogSynth*>(plugin.get()) != nullptr;
            for (const double rate : { 48000., 96000., 44100. })
            {
                constexpr int frames = 127;
                plugin->baseClassInitialise({ te::TimePosition(), rate, frames });
                plugin->reset();
                juce::AudioBuffer<float> b(2, frames);
                const int wakeAt = (int) (1.2 * rate / frames);
                bool finite = true;
                float peak = 0.f;
                for (int block = 0; block < wakeAt + (int) (rate / frames); ++block)
                {
                    b.clear();
                    te::MidiMessageArray midi;
                    if (block == wakeAt)
                    {
                        if (synth)
                            midi.addMidiMessage(juce::MidiMessage::noteOn(1, 60, (juce::uint8) 100), 0.0, {});
                        else
                            b.setSample(0, 0, 0.5f);
                    }
                    const te::TimeRange range(te::TimePosition::fromSeconds(block * frames / rate),
                                              te::TimeDuration::fromSeconds(frames / rate));
                    te::PluginRenderContext fc(&b, 0, frames, &midi, 0., range, true, false, false, false);
                    plugin->applyToBuffer(fc);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < frames; ++i)
                        {
                            const auto x = b.getSample(ch, i);
                            finite &= std::isfinite(x);
                            if (block > wakeAt)
                                peak = std::max(peak, std::abs(x));
                        }
                }
                expect(finite && peak > 1.e-5f, "No audible response at " + juce::String(rate));
                plugin->baseClassDeinitialise();
            }
        }
    }
};

static SilentProcessorTests silentProcessorTests;

class AnalogSynthSweepTests : public juce::UnitTest
{
public:
    AnalogSynthSweepTests() : juce::UnitTest("Analog Synth sweep", "hachi") {}

    void runTest() override
    {
        beginTest("Resonant cutoff sweeps stay finite across sample rates and envelope models");
        AudioEngine engine;
        Project project(engine);
        auto plugin = project.getEdit().getPluginCache().createNewPlugin(AnalogSynth::xmlTypeName, {});
        auto& synth = dynamic_cast<AnalogSynth&>(*plugin);
        constexpr int frames = 64;
        juce::AudioBuffer<float> audio(2, frames);
        for (double rate : { 44100.0, 48000.0, 96000.0 })
        {
            plugin->baseClassInitialise({ te::TimePosition(), rate, frames });
            for (float model : { 0.f, 1.f })
            {
                synth.envModel->setParameter(model, juce::sendNotification);
                synth.envAmount->setParameter(0.f, juce::sendNotification);
                bool finite = true;
                float peak = 0.f;
                for (int block = 0; block < 400; ++block)
                {
                    synth.cutoff->setParameter(1.f - (float) std::abs(block - 200) / 200.f, juce::sendNotification);
                    synth.resonance->setParameter(block < 300 ? 1.f : 0.6f, juce::sendNotification);
                    te::MidiMessageArray midi;
                    if (block == 0 || block == 380)
                        for (int note : { 36, 48, 55, 60, 64, 72 })
                            midi.addMidiMessage(block == 0 ? juce::MidiMessage::noteOn(1, note, (juce::uint8) 110)
                                                           : juce::MidiMessage::noteOff(1, note), 0.0, {});
                    const te::TimeRange range(te::TimePosition::fromSeconds(block * frames / rate),
                                              te::TimeDuration::fromSeconds(frames / rate));
                    te::PluginRenderContext fc(&audio, 0, frames, &midi, 0.0, range, true, false, false, false);
                    audio.clear();
                    plugin->applyToBuffer(fc);
                    for (int ch = 0; ch < 2; ++ch)
                        for (int i = 0; i < frames; ++i)
                        {
                            const float value = audio.getSample(ch, i);
                            finite &= std::isfinite(value);
                            peak = std::max(peak, std::abs(value));
                        }
                }
                expect(finite && peak > 0.001f && peak < 32.f, "Peak " + juce::String(peak) + " at " + juce::String(rate));
            }
            plugin->baseClassDeinitialise();
        }
    }
};

static AnalogSynthSweepTests analogSynthSweepTests;

class SamplePublicationTests : public juce::UnitTest
{
public:
    SamplePublicationTests() : juce::UnitTest("Sample publication", "hachi") {}

    void runTest() override
    {
        beginTest("Readers retain complete samples across replacement and timer collection");
        SampleSlot slot;
        auto make = [](int id)
        {
            juce::AudioBuffer<float> data(1, 8);
            for (int i = 0; i < 8; ++i)
                data.setSample(0, i, (float) (id + i));
            return Sample::fromBuffer(std::move(data), 48000.0, {});
        };
        slot.set(make(1));
        auto held = slot.get();
        std::atomic<bool> stop { false }, valid { true };
        std::atomic<int> reads { 0 };
        std::thread reader([&]
        {
            while (!stop.load())
            {
                if (auto s = slot.get())
                {
                    if (!juce::exactlyEqual(s->read(0, 3.5), s->read(0, 0.0) + 3.5f))
                        valid = false;
                    ++reads;
                }
            }
        });
        for (int batch = 0; batch < 12; ++batch)
        {
            slot.set(held);
            for (int i = 2; i < 502; ++i)
                slot.set(make(i));
            juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
        }
        slot.set(nullptr);
        stop = true;
        reader.join();
        expect(reads.load() > 0 && valid.load());
        expect(slot.get() == nullptr);
        expectEquals(held->read(0, 7.0), 8.0f);
        expectEquals(held->read(0, 8.0), 0.0f);
        expectEquals(held->getReferenceCount(), 2); // held and one deferred reference
    }
};

static SamplePublicationTests samplePublicationTests;

class SpringReverbTests : public juce::UnitTest
{
public:
    SpringReverbTests() : juce::UnitTest("Spring Reverb", "hachi") {}

    static float rms(const std::vector<float>& v, int from, int to)
    {
        double sum = 0;
        for (int i = from; i < to; ++i)
            sum += (double) v[(size_t) i] * v[(size_t) i];
        return (float) std::sqrt(sum / juce::jmax(1, to - from));
    }

    void runTest() override
    {
        constexpr double rate = 48000.0;

        beginTest("An impulse rings for about the decay time, then dies away");
        {
            auto tank = SpringReverb::makeTank(rate);
            const int length = (int) (rate * 8.0);
            std::vector<float> l((size_t) length, 0.0f), r((size_t) length, 0.0f);
            l[0] = r[0] = 0.5f;
            SpringReverb::process(*tank, l.data(), r.data(), length, 0.5f, 0.5f, 0.33f, 0.0f);
            expect(std::all_of(l.begin(), l.end(), [](float v) { return std::isfinite(v); }));
            const int window = (int) (rate * 0.1);
            float loudest = 0.0f;
            for (int w = 0; w + window <= length; w += window)
                loudest = juce::jmax(loudest, rms(l, w, w + window));
            int quiet = length;
            for (int w = 0; w + window <= length; w += window)
                if (rms(l, w, w + window) < loudest * 0.001f) { quiet = w; break; }
            const double seconds = quiet / rate, expected = SpringReverb::decaySeconds(0.5f);
            logMessage("Decay 0.5 rings to -60 dB in " + juce::String(seconds, 2) + " s (set to " + juce::String(expected, 2) + " s)");
            expect(seconds > expected * 0.6 && seconds < expected * 1.5);
            expect(rms(l, (int) rate, (int) rate + window) > 0.0f && rms(r, (int) rate, (int) rate + window) > 0.0f, "still ringing at 1 s");
            expect(std::abs(rms(l, 0, (int) rate) - rms(r, 0, (int) rate)) > 0.0f, "two different tanks, for width");
        }

        beginTest("Each echo chirps: the bass arrives after the treble");
        {
            auto tank = SpringReverb::makeTank(rate);
            const int length = (int) (rate * 0.07);
            std::vector<float> l((size_t) length, 0.0f), r((size_t) length, 0.0f);
            l[0] = r[0] = 0.5f;
            SpringReverb::process(*tank, l.data(), r.data(), length, 0.5f, 1.0f, 0.33f, 0.0f);
            const auto peakTime = [&](double hz)
            {
                juce::IIRFilter band;
                band.setCoefficients(juce::IIRCoefficients::makeBandPass(rate, hz, 3.0));
                auto copy = l;
                band.processSamples(copy.data(), length);
                int at = 0;
                for (int i = 0; i < length; ++i)
                    if (std::abs(copy[(size_t) i]) > std::abs(copy[(size_t) at]))
                        at = i;
                return at / rate * 1000.0;
            };
            const double low = peakTime(300.0), high = peakTime(3000.0);
            logMessage("First echo: 3 kHz at " + juce::String(high, 1) + " ms, 300 Hz at " + juce::String(low, 1) + " ms");
            expect(low > high + 10.0);
        }

        beginTest("It holds together at full decay with a loud input, and is quiet afterwards");
        {
            auto tank = SpringReverb::makeTank(rate);
            juce::Random random(7);
            const int length = (int) (rate * 3.0);
            std::vector<float> l((size_t) length), r((size_t) length);
            for (int i = 0; i < length; ++i)
                l[(size_t) i] = r[(size_t) i] = random.nextFloat() * 2.0f - 1.0f;
            SpringReverb::process(*tank, l.data(), r.data(), length, 1.0f, 1.0f, 0.33f, 0.0f);
            float peak = 0.0f;
            for (auto v : l) peak = juce::jmax(peak, std::abs(v));
            expect(std::isfinite(peak) && peak < 8.0f, "peak " + juce::String(peak));
            std::vector<float> sl((size_t) (rate * 15.0), 0.0f), sr(sl.size(), 0.0f);
            SpringReverb::process(*tank, sl.data(), sr.data(), (int) sl.size(), 1.0f, 1.0f, 0.33f, 0.0f);
            expect(rms(sl, (int) sl.size() - (int) rate, (int) sl.size()) < 0.001f, "dies away");
        }

        beginTest("At the bus's usual setting the wet level is about the input's");
        {
            auto tank = SpringReverb::makeTank(rate);
            juce::Random random(3);
            const int length = (int) (rate * 4.0);
            std::vector<float> l((size_t) length), r((size_t) length), input((size_t) length);
            for (int i = 0; i < length; ++i)
                input[(size_t) i] = l[(size_t) i] = r[(size_t) i] = 0.2f * (random.nextFloat() * 2.0f - 1.0f);
            SpringReverb::process(*tank, l.data(), r.data(), length, 0.5f, 0.5f, 0.33f, 0.0f);
            const float ratio = rms(l, length - (int) rate, length) / rms(input, length - (int) rate, length);
            logMessage("Wet / input on noise: " + juce::String(juce::Decibels::gainToDecibels(ratio), 1) + " dB");
            expect(ratio > 0.4f && ratio < 2.5f);
        }

        beginTest("It's light enough for a bus");
        {
            auto tank = SpringReverb::makeTank(rate);
            const int block = 512, blocks = (int) (rate * 10.0) / block;
            std::vector<float> l((size_t) block, 0.1f), r((size_t) block, 0.1f);
            const auto start = juce::Time::getMillisecondCounterHiRes();
            for (int b = 0; b < blocks; ++b)
                SpringReverb::process(*tank, l.data(), r.data(), block, 0.5f, 0.5f, 0.33f, 0.0f);
            const double ms = juce::Time::getMillisecondCounterHiRes() - start;
            logMessage("10 s of stereo in " + juce::String(ms, 1) + " ms (" + juce::String(ms / 100.0, 2) + "% of one core)");
            expect(ms < 500.0);
        }

        beginTest("Songs with the old bus reverb get the spring, with its settings");
        {
            AudioEngine engine;
            Project project(engine);
            auto& edit = project.getEdit();
            auto* bus = engine.getAudioTrack(AudioEngine::kFirstStereoBus);
            auto& list = bus->pluginList;
            const int at = list.indexOf(list.getPluginsOfType<SpringReverb>().getFirst());
            list.getPluginsOfType<SpringReverb>().getFirst()->deleteFromParent();
            auto old = edit.getPluginCache().createNewPlugin(te::ReverbPlugin::xmlTypeName, {});
            list.insertPlugin(old, at, nullptr);
            if (auto* room = dynamic_cast<te::ReverbPlugin*>(old.get()))
            {
                room->setRoomSize(0.8f);
                room->setDamp(0.2f);
                room->setWet(0.5f);
                room->setDry(0.0f);
                room->setEnabled(false);
            }
            old = nullptr;   // the Edit owns it, and goes when the song is reopened
            auto folder = juce::File::createTempFile("hachi-spring");
            juce::String error;
            expect(project.saveAs(folder, error), error);
            expect(project.load(folder, error), error);
            auto& reloaded = engine.getAudioTrack(AudioEngine::kFirstStereoBus)->pluginList;
            expect(reloaded.getPluginsOfType<te::ReverbPlugin>().isEmpty());
            expectEquals(reloaded.getPluginsOfType<SpringReverb>().size(), 1);
            if (auto* spring = reloaded.getPluginsOfType<SpringReverb>().getFirst())
            {
                expectWithinAbsoluteError(spring->decay->getCurrentValue(), 0.8f, 0.01f);
                expectWithinAbsoluteError(spring->tone->getCurrentValue(), 0.8f, 0.01f);
                expectWithinAbsoluteError(spring->wet->getCurrentValue(), 0.5f, 0.01f);
                expectWithinAbsoluteError(spring->dry->getCurrentValue(), 0.0f, 0.001f);
            }
            expect(!engine.isBusReverbEnabled());
            expectWithinAbsoluteError(engine.getBusReverb().room.load(), 0.8f, 0.01f);
            expectWithinAbsoluteError(engine.getBusReverb().damping.load(), 0.2f, 0.01f);
            folder.deleteRecursively();
        }
    }
};

static SpringReverbTests springReverbTests;

class ChordDetectTests : public juce::UnitTest
{
public:
    ChordDetectTests() : juce::UnitTest("Chord detection", "hachi") {}

    static ChordDetect::Beat midiBeat(std::initializer_list<int> notes)
    {
        ChordDetect::Beat beat;
        int lowest = 128;
        for (int n : notes)
        {
            ChordDetect::addNote(beat, n, 1.0f);
            lowest = juce::jmin(lowest, n);
        }
        if (lowest < 128)
            ChordDetect::setBass(beat, lowest, 1.0f);
        return beat;
    }

    static juce::String named(const ChordDetect::Beat& beat) { return ChordDetect::symbolFor(ChordDetect::bestChord(beat)); }

    /** A chord as a piano-ish sound: each note with decaying harmonics. */
    static std::vector<float> play(const std::vector<int>& notes, double seconds, double rate)
    {
        std::vector<float> out((size_t) (seconds * rate), 0.0f);
        for (int n : notes)
        {
            const double hz = 440.0 * std::pow(2.0, (n - 69) / 12.0);
            for (int h = 1; h <= 6; ++h)
                for (size_t i = 0; i < out.size(); ++i)
                    out[i] += 0.05f / (float) h * (float) std::sin(juce::MathConstants<double>::twoPi * hz * h * (double) i / rate)
                            * (float) std::exp(-1.5 * (double) i / rate);
        }
        return out;
    }

    void runTest() override
    {
        using ChordDetect::Beat;

        beginTest("Audio to MIDI separates a triad, suppresses harmonics and preserves the source");
        {
            AudioEngine engine;
            Project project(engine);
            juce::TemporaryFile file(".wav");
            constexpr int sr = 48000;
            juce::AudioBuffer<float> signal(1, sr * 3);
            signal.clear();
            for (int i = 0; i < sr / 2; ++i)
            {
                const auto tone = [i](double hz) { return 0.2f * (float) std::sin(juce::MathConstants<double>::twoPi * i * hz / sr); };
                signal.setSample(0, i, tone(220) + 0.7f * tone(440) + 0.4f * tone(660));
                signal.setSample(0, sr + i, tone(261.63) + tone(329.63) + tone(392));
                signal.setSample(0, 2 * sr + i, tone(220) + 0.8f * tone(261.63) + tone(329.63)
                                              + 0.6f * tone(392) + 0.4f * tone(440));
            }
            std::unique_ptr<juce::OutputStream> stream = file.getFile().createOutputStream();
            auto writer = juce::WavAudioFormat().createWriterFor(stream, juce::AudioFormatWriterOptions()
                .withSampleRate(sr).withNumChannels(1).withBitsPerSample(24));
            expect(writer && writer->writeFromAudioSampleBuffer(signal, 0, sr * 3));
            writer.reset();
            juce::String error;
            if (!project.importAudio(file.getFile(), 0, 0, error))
            {
                expect(false, error);
                return;
            }
            const auto id = project.getArrangement().tracks[0].front().id;
            for (bool poly : { true, false })
            {
                auto* clip = project.transcribe(id, 1, poly, error);
                expect(clip != nullptr, error);
                if (!clip) continue;
                std::multiset<int> pitches;
                for (auto* n : clip->getSequence().getNotes())
                    pitches.insert(n->getNoteNumber());
                expect(pitches == (poly ? std::multiset<int>{57,57,60,60,64,64,67,67} : std::multiset<int>{57,57,60}));
                expect(project.transcribe(id, 1, poly, error) == nullptr);
                expect(project.undo());
                expect(project.getArrangement().findClip(id) != nullptr);
                expect(!engine.isTrackMidi(1));
            }
        }

        beginTest("Poly detects a sampled upright piano minor third");
        {
            juce::FlacAudioFormat flac;
            using namespace FactoryKeySamples;
            auto load = [&](const char* bytes, int size)
            {
                return std::unique_ptr<juce::AudioFormatReader>(flac.createReaderFor(
                    new juce::MemoryInputStream(bytes, (size_t) size, false), true));
            };
            auto c = load(upright_0_60_flac, upright_0_60_flacSize);
            auto eb = load(upright_1_63_flac, upright_1_63_flacSize);
            if (!c || !eb) { expect(false); return; }
            const int length = (int) (c->sampleRate * 0.6);
            juce::AudioBuffer<float> mix(1, length), other(1, length);
            for (auto* buffer : { &mix, &other })
            {
                auto& reader = buffer == &mix ? c : eb;
                reader->read(buffer, 0, length, 0, true, false);
                buffer->applyGain(0.4f / std::max(0.001f, buffer->getMagnitude(0, length)));
            }
            mix.addFrom(0, 0, other, 0, 0, length);
            juce::MemoryBlock data;
            std::unique_ptr<juce::OutputStream> out = std::make_unique<juce::MemoryOutputStream>(data, false);
            auto writer = flac.createWriterFor(out, juce::AudioFormatWriterOptions()
                .withSampleRate(c->sampleRate).withNumChannels(1).withBitsPerSample(16));
            expect(writer && writer->writeFromAudioSampleBuffer(mix, 0, length));
            writer.reset();
            auto reader = load((const char*) data.getData(), (int) data.getSize());
            if (!reader) { expect(false); return; }
            std::multiset<int> sustained;
            for (auto note : NoteDetect::analyse(*reader, 0, 0.6, true))
            {
                expect(note.end - note.start > 0.5);
                sustained.insert(note.pitch);
            }
            expect(sustained == std::multiset<int>{60, 63});
        }

        beginTest("Each kind of chord is named, and the lane can play every name");
        {
            const std::vector<std::pair<std::vector<int>, juce::String>> cases {
                { { 60, 64, 67 }, "C" }, { { 57, 60, 64 }, "Am" }, { { 62, 65, 68 }, "Ddim" }, { { 60, 64, 68 }, "Caug" },
                { { 62, 67, 69 }, "Dsus4" }, { { 55, 59, 62, 65 }, "G7" }, { { 53, 57, 60, 64 }, "Fmaj7" }, { { 50, 53, 57, 60 }, "Dm7" },
                { { 58, 62, 65 }, "Bb" }, { { 54, 57, 61 }, "F#m" }, { { 56, 60, 63 }, "Ab" }, { { 51, 55, 58 }, "Eb" },
            };
            for (auto& [notes, symbol] : cases)
            {
                Beat beat;
                for (int n : notes)
                    ChordDetect::addNote(beat, n, 1.0f);
                ChordDetect::setBass(beat, notes.front(), 1.0f);
                expectEquals(named(beat), symbol);
                auto played = ChordPreview::notesFor(symbol);
                std::set<int> want, got;
                for (int n : notes) want.insert(n % 12);
                for (int n : played) got.insert(n % 12);
                expect(want == got, symbol + " plays its own notes in the lane");
            }
            expectEquals(named(Beat {}), juce::String("N.C."), "silence");
            expect(ChordDetect::bestChord(midiBeat({ 60 })).isNone(), "one note alone isn't a chord");
            expectEquals(named(midiBeat({ 60, 64, 67, 69 })), juce::String("C"), "an added sixth is still C, or Am");
        }

        beginTest("Chords change on beats, last at least half a bar, and silence carries on");
        {
            std::vector<Beat> beats;
            const auto add = [&](int count, Beat beat) { for (int i = 0; i < count; ++i) beats.push_back(beat); };
            add(4, midiBeat({ 48, 64, 67, 72 }));
            add(1, midiBeat({ 50, 65, 69 }));     // one passing beat: too short to be a chord
            add(3, midiBeat({ 48, 64, 67, 72 }));
            add(4, midiBeat({ 45, 60, 64, 69 }));
            add(2, Beat {});                      // a gap: still Am
            add(2, midiBeat({ 41, 60, 65, 69 }));
            add(2, midiBeat({ 43, 59, 62, 65, 67 }));
            const auto segments = ChordDetect::segment(beats, 2);
            juce::StringArray got;
            for (auto& s : segments)
                got.add(juce::String(s.firstBeat) + ":" + ChordDetect::symbolFor(s.chord));
            expectEquals(got.joinIntoString(" "), juce::String("0:C 8:Am 14:F 16:G7"));
        }

        beginTest("Chords are heard in audio, one bar each at 120 bpm");
        {
            constexpr double rate = 48000.0, beat = 0.5;
            const std::vector<std::pair<std::vector<int>, juce::String>> progression {
                { { 48, 60, 64, 67 }, "C" }, { { 45, 57, 60, 64 }, "Am" }, { { 41, 57, 60, 65 }, "F" }, { { 43, 55, 59, 62, 65 }, "G7" },
            };
            std::vector<Beat> beats;
            for (auto& [notes, symbol] : progression)
            {
                const auto bar = play(notes, beat * 4, rate);
                const int perBeat = (int) (beat * rate);
                for (int b = 0; b < 4; ++b)
                    beats.push_back(ChordDetect::analyseAudio(bar.data() + b * perBeat, perBeat, rate));
            }
            juce::StringArray got;
            for (auto& s : ChordDetect::segment(beats, 2))
                got.add(juce::String(s.firstBeat) + ":" + ChordDetect::symbolFor(s.chord));
            expectEquals(got.joinIntoString(" "), juce::String("0:C 4:Am 8:F 12:G7"));
        }

        beginTest("Detect Chords writes the selected clips' chords to the lane, replacing those under them, undoably");
        {
            AudioEngine engine;
            Project project(engine);
            auto& tempo = project.getEdit().tempoSequence;
            const auto at = [&](double b) { return tempo.toTime(te::BeatPosition::fromBeats(b)); };
            std::set<juce::int64> ids;
            for (auto [first, symbol] : std::vector<std::pair<double, const char*>> { { 0.0, "Dm7" }, { 4.0, "G7" }, { 8.0, "Cmaj7" } })
                if (auto* clip = project.placeChord(0, { at(first), at(first + 4.0) }, symbol, true))
                    ids.insert((juce::int64) clip->itemID.getRawID());
            expectEquals((int) ids.size(), 3);
            project.setSongNote(Project::SongEntry::Chord, te::BeatPosition::fromBeats(2.0), "E");    // under the clips: replaced
            project.setSongNote(Project::SongEntry::Chord, te::BeatPosition::fromBeats(16.0), "A");   // after them: kept

            juce::String error;
            expectEquals(project.detectChords(ids, error), 3, error);
            juce::StringArray lane;
            for (auto& note : project.songNotes(Project::SongEntry::Chord))
                lane.add(juce::String(note.beat.inBeats()) + ":" + note.text);
            expectEquals(lane.joinIntoString(" "), juce::String("0:Dm7 4:G7 8:Cmaj7 16:A"));

            expect(project.undo());
            lane.clear();
            for (auto& note : project.songNotes(Project::SongEntry::Chord))
                lane.add(juce::String(note.beat.inBeats()) + ":" + note.text);
            expectEquals(lane.joinIntoString(" "), juce::String("2:E 16:A"), "one undo step brings back what was there");

            error.clear();
            expectEquals(project.detectChords({}, error), 0);
            expect(error.isNotEmpty(), "nothing to listen to says so");

            beginTest("A chord moves to another beat, replacing one already there, undoably");
            const auto chordLane = [&]
            {
                juce::StringArray l;
                for (auto& note : project.songNotes(Project::SongEntry::Chord))
                    l.add(juce::String(note.beat.inBeats()) + ":" + note.text);
                return l.joinIntoString(" ");
            };
            const auto chordAt = [&](double beat)
            {
                for (auto& note : project.songNotes(Project::SongEntry::Chord))
                    if (juce::exactlyEqual(note.beat.inBeats(), beat))
                        return note.entry;
                return juce::ValueTree();
            };
            project.moveChord(chordAt(2.0), te::BeatPosition::fromBeats(6.0));
            expectEquals(chordLane(), juce::String("6:E 16:A"));
            project.moveChord(chordAt(6.0), te::BeatPosition::fromBeats(16.0));
            expectEquals(chordLane(), juce::String("16:E"), "onto a chord: it takes its place");
            expect(project.undo());
            expectEquals(chordLane(), juce::String("6:E 16:A"), "one undo brings the other back");
            project.moveChord(chordAt(6.0), te::BeatPosition::fromBeats(-1.0));
            expectEquals(chordLane(), juce::String("6:E 16:A"), "not before the start");
        }
    }
};

static ChordDetectTests chordDetectTests;
