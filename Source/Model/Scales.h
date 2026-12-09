#pragma once

#include <array>
#include <cstdint>
#include <initializer_list>

/** Musical scales for the piano roll's key and scale display. A scale is the set of the twelve
    pitch classes it uses, counted up from its root. */
namespace Scales
{
    struct Scale
    {
        const char* name;
        std::uint16_t steps;   // bit n: the note n semitones above the root is in the scale
    };

    constexpr std::uint16_t mask(std::initializer_list<int> semitones)
    {
        std::uint16_t m = 0;
        for (const int s : semitones)
            m = static_cast<std::uint16_t>(m | (1u << s));
        return m;
    }

    inline constexpr std::array<Scale, 12> all {{
        { "Major",            mask({ 0, 2, 4, 5, 7, 9, 11 }) },
        { "Minor",            mask({ 0, 2, 3, 5, 7, 8, 10 }) },
        { "Harmonic Minor",   mask({ 0, 2, 3, 5, 7, 8, 11 }) },
        { "Melodic Minor",    mask({ 0, 2, 3, 5, 7, 9, 11 }) },
        { "Major Pentatonic", mask({ 0, 2, 4, 7, 9 }) },
        { "Minor Pentatonic", mask({ 0, 3, 5, 7, 10 }) },
        { "Blues",            mask({ 0, 3, 5, 6, 7, 10 }) },
        { "Dorian",           mask({ 0, 2, 3, 5, 7, 9, 10 }) },
        { "Phrygian",         mask({ 0, 1, 3, 5, 7, 8, 10 }) },
        { "Lydian",           mask({ 0, 2, 4, 6, 7, 9, 11 }) },
        { "Mixolydian",       mask({ 0, 2, 4, 5, 7, 9, 10 }) },
        { "Locrian",          mask({ 0, 1, 3, 5, 6, 8, 10 }) },
    }};

    inline constexpr std::array<const char*, 12> rootNames { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };

    /** A key: a root (0 = C ... 11 = B) and one of `all`, or no scale (scale < 0). */
    struct Key
    {
        int root = 0;
        int scale = -1;

        bool isSet() const { return scale >= 0 && scale < static_cast<int>(all.size()); }

        /** Whether this MIDI note is in the scale. Every note is, with no scale set. */
        bool contains(int note) const
        {
            if (!isSet())
                return true;
            const int degree = ((note - root) % 12 + 12) % 12;
            return (all[static_cast<size_t>(scale)].steps >> degree) & 1u;
        }

        bool isRoot(int note) const { return isSet() && ((note - root) % 12 + 12) % 12 == 0; }

        /** The nearest note in the scale above (direction > 0) or below this one, or -1 past the
            ends of MIDI's range. With no scale, the next semitone. */
        int step(int note, int direction) const
        {
            const int by = direction > 0 ? 1 : -1;
            for (int n = note + by; n >= 0 && n <= 127; n += by)
                if (contains(n))
                    return n;
            return -1;
        }

        bool operator==(const Key&) const = default;
    };
}
