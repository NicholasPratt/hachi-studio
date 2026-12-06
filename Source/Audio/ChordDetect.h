#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <array>
#include <vector>

/**
    Finds the chords in music, a beat at a time.

    Each beat is summed into a chroma: how much of each of the 12 pitch classes sounds, from
    a spectrum for audio or from the notes for MIDI, plus a bass chroma from the lowest
    sounds. Every chord the lane can play (major, minor, diminished, augmented and sus4
    triads, and 7, maj7 and m7) is scored against it, a little in favour of chords whose
    root is in the bass. Then the beats are split into chords: a chord changes only on a
    beat, lasts at least minBeats, and repeats are merged. Beats with no clear harmony
    (silence, drums) carry on the chord before them.
*/
namespace ChordDetect
{
    using Chroma = std::array<float, 12>;   // C, C#, D ... B

    struct Beat
    {
        Chroma notes {};   // everything
        Chroma bass {};    // the lowest sounds
        void add(const Beat&);   // each source counts the same, however loud
        bool isSilent() const;
    };

    struct Chord
    {
        int root = -1;        // pitch class, -1 for none
        int quality = 0;      // index into qualityNames()
        float score = 0;
        bool isNone() const { return root < 0; }
        bool operator==(const Chord& o) const { return root == o.root && (root < 0 || quality == o.quality); }
    };

    /** The suffixes, in the lane's spelling: "", "m", "dim", "aug", "sus4", "7", "maj7", "m7". */
    const juce::StringArray& qualityNames();
    /** "C", "F#m", "Bbmaj7"... spelt as pop charts usually are. */
    juce::String symbolFor(const Chord&);

    /** The best chord for a beat, or none if nothing is clearly a chord. */
    Chord bestChord(const Beat&);

    /** Where each chord starts (an index into beats) and what it is, in order. */
    struct Segment { int firstBeat = 0; Chord chord; };
    std::vector<Segment> segment(const std::vector<Beat>&, int minBeats);

    /** Audio: the chroma of mono samples at sampleRate. */
    Beat analyseAudio(const float* samples, int numSamples, double sampleRate);

    /** MIDI: adds a note sounding for `weight` (its share of the beat, times its loudness). */
    void addNote(Beat&, int noteNumber, float weight);
    /** MIDI: marks the lowest note of a beat as its bass. */
    void setBass(Beat&, int noteNumber, float weight);
}
