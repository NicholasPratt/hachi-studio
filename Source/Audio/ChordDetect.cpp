#include "ChordDetect.h"
#include <juce_dsp/juce_dsp.h>
#include <cmath>
#include <numeric>
#include <optional>

namespace ChordDetect
{
namespace
{
    struct Quality { const char* name; std::vector<int> steps; float prior; };

    const std::vector<Quality>& qualities()
    {
        // The prior keeps a plain triad unless the extra or altered note is clearly there.
        static const std::vector<Quality> q {
            { "",     { 0, 4, 7 },     1.0f },
            { "m",    { 0, 3, 7 },     1.0f },
            { "dim",  { 0, 3, 6 },     0.93f },
            { "aug",  { 0, 4, 8 },     0.90f },
            { "sus4", { 0, 5, 7 },     0.93f },
            { "7",    { 0, 4, 7, 10 }, 0.96f },
            { "maj7", { 0, 4, 7, 11 }, 0.95f },
            { "m7",   { 0, 3, 7, 10 }, 0.96f },
        };
        return q;
    }

    constexpr float kClearEnough = 0.62f;   // below this a beat has no clear chord
    constexpr float kChangePenalty = 0.25f; // what a change of chord costs, against a beat's fit
    constexpr float kBassBonus = 0.12f;     // for a chord whose root is the lowest sound

    float length(const Chroma& c)
    {
        return std::sqrt(std::inner_product(c.begin(), c.end(), c.begin(), 0.0f));
    }

    void addScaled(Chroma& to, const Chroma& from, float scale)
    {
        for (size_t i = 0; i < 12; ++i)
            to[i] += from[i] * scale;
    }

    float fit(const Beat& beat, int root, const Quality& q)
    {
        const float norm = length(beat.notes);
        if (norm <= 0.0f)
            return 0.0f;
        // A chord needs at least two of its notes clearly there: one note alone is a melody.
        const float peak = *std::max_element(beat.notes.begin(), beat.notes.end());
        float sum = 0.0f;
        int present = 0;
        for (int step : q.steps)
        {
            const float v = beat.notes[(size_t) ((root + step) % 12)];
            sum += v;
            present += v >= 0.15f * peak ? 1 : 0;
        }
        if (present < 2)
            return 0.0f;
        float score = sum / (norm * std::sqrt((float) q.steps.size())) * q.prior;
        const float bassPeak = *std::max_element(beat.bass.begin(), beat.bass.end());
        if (bassPeak > 0.0f)
            score += kBassBonus * beat.bass[(size_t) root] / bassPeak;
        return score;
    }

    Beat sum(const std::vector<Beat>& beats, int from, int to)
    {
        Beat total;
        for (int i = from; i < to; ++i)
            total.add(beats[(size_t) i]);
        return total;
    }
}

void Beat::add(const Beat& other)
{
    if (const float n = length(other.notes); n > 0.0f)
        addScaled(notes, other.notes, 1.0f / n);
    if (const float peak = *std::max_element(other.bass.begin(), other.bass.end()); peak > 0.0f)
        addScaled(bass, other.bass, 1.0f / peak);
}

bool Beat::isSilent() const
{
    return std::accumulate(notes.begin(), notes.end(), 0.0f) <= 1.0e-6f;
}

const juce::StringArray& qualityNames()
{
    static const juce::StringArray names = []
    {
        juce::StringArray n;
        for (auto& q : qualities())
            n.add(q.name);
        return n;
    }();
    return names;
}

juce::String symbolFor(const Chord& c)
{
    if (c.isNone())
        return "N.C.";
    static const char* roots[] { "C", "Db", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" };
    return juce::String(roots[c.root]) + qualityNames()[c.quality];
}

Chord bestChord(const Beat& beat)
{
    Chord best;
    if (beat.isSilent())
        return best;
    const auto& q = qualities();
    for (int root = 0; root < 12; ++root)
        for (size_t i = 0; i < q.size(); ++i)
            if (const float s = fit(beat, root, q[i]); s > best.score)
                best = { root, (int) i, s };
    if (best.score < kClearEnough)
        return { -1, 0, best.score };
    return best;
}

std::vector<Segment> segment(const std::vector<Beat>& beats, int minBeats)
{
    const int n = (int) beats.size();
    if (n == 0)
        return {};
    const auto& q = qualities();
    const int chords = 12 * (int) q.size(), states = chords + 1;   // the last is "no chord"
    const auto chordOf = [&](int s) { return s == chords ? Chord {} : Chord { s / (int) q.size(), s % (int) q.size(), 0.0f }; };

    // The likeliest path through the beats: each beat's fit, less a penalty for each change.
    // A silent beat fits everything equally, so it carries on what came before.
    std::vector<float> score((size_t) states, 0.0f), next((size_t) states);
    std::vector<std::vector<int>> from((size_t) n, std::vector<int>((size_t) states, 0));
    std::vector<float> fits((size_t) states);
    for (int b = 0; b < n; ++b)
    {
        const auto& beat = beats[(size_t) b];
        const bool silent = beat.isSilent();
        for (int s = 0; s < chords; ++s)
            fits[(size_t) s] = silent ? 0.0f : fit(beat, s / (int) q.size(), q[(size_t) (s % (int) q.size())]);
        fits[(size_t) chords] = silent ? 0.0f : kClearEnough;

        const int bestBefore = (int) std::distance(score.begin(), std::max_element(score.begin(), score.end()));
        for (int s = 0; s < states; ++s)
        {
            // Through silence a change costs a little more, so it waits for the next chord.
            const float stay = score[(size_t) s], change = score[(size_t) bestBefore] - kChangePenalty - (silent ? 0.01f : 0.0f);
            const bool keep = b == 0 || stay >= change;
            next[(size_t) s] = (keep ? stay : change) + fits[(size_t) s];
            from[(size_t) b][(size_t) s] = keep ? s : bestBefore;
        }
        std::swap(score, next);
    }
    std::vector<int> path((size_t) n);
    path[(size_t) n - 1] = (int) std::distance(score.begin(), std::max_element(score.begin(), score.end()));
    for (int b = n - 1; b > 0; --b)
        path[(size_t) b - 1] = from[(size_t) b][(size_t) path[(size_t) b]];

    struct Span { int first, end; Chord chord; };
    std::vector<Span> spans;
    for (int b = 0; b < n; ++b)
        if (spans.empty() || path[(size_t) b] != path[(size_t) b - 1])
            spans.push_back({ b, b + 1, chordOf(path[(size_t) b]) });
        else
            spans.back().end = b + 1;

    // Name each from all of its beats together, which is steadier than any one beat.
    const auto name = [&](Span& s)
    {
        const auto beat = sum(beats, s.first, s.end);
        if (beat.isSilent())
            return;
        const auto chord = bestChord(beat);
        if (!chord.isNone() || s.chord.isNone())
            s.chord = chord;
    };
    for (auto& s : spans)
        name(s);

    // Too short: join the neighbour it fits best with.
    while (spans.size() > 1)
    {
        size_t shortest = 0;
        for (size_t i = 1; i < spans.size(); ++i)
            if (spans[i].end - spans[i].first < spans[shortest].end - spans[shortest].first)
                shortest = i;
        if (spans[shortest].end - spans[shortest].first >= minBeats)
            break;
        const auto merged = [&](size_t a, size_t b)
        {
            Span s { spans[a].first, spans[b].end, spans[a].chord };
            name(s);
            return s;
        };
        std::optional<Span> before, after;
        if (shortest > 0) before = merged(shortest - 1, shortest);
        if (shortest + 1 < spans.size()) after = merged(shortest, shortest + 1);
        const bool useBefore = before && (!after || before->chord.score >= after->chord.score);
        if (useBefore)
        {
            spans[shortest - 1] = *before;
            spans.erase(spans.begin() + (std::ptrdiff_t) shortest);
        }
        else
        {
            spans[shortest] = *after;
            spans.erase(spans.begin() + (std::ptrdiff_t) shortest + 1);
        }
    }

    std::vector<Segment> out;
    for (auto& s : spans)
        if (out.empty() || !(out.back().chord == s.chord))
            out.push_back({ s.first, s.chord });
    return out;
}

Beat analyseAudio(const float* samples, int numSamples, double sampleRate)
{
    Beat beat;
    if (numSamples <= 0 || sampleRate <= 0)
        return beat;
    double energy = 0;
    for (int i = 0; i < numSamples; ++i)
        energy += (double) samples[i] * samples[i];
    if (std::sqrt(energy / numSamples) < 0.001)   // -60 dB: nothing playing
        return beat;

    // Frames about a third of a second long: fine enough to tell the bass notes apart.
    const int order = sampleRate > 64000.0 ? 15 : 14, size = 1 << order;
    juce::dsp::FFT fft(order);
    juce::dsp::WindowingFunction<float> window((size_t) size, juce::dsp::WindowingFunction<float>::hann, false);
    std::vector<float> data((size_t) size * 2);

    const int hop = size / 4;
    const int frames = juce::jmax(1, 1 + (numSamples - size) / hop);
    const int firstStart = numSamples >= size ? 0 : (numSamples - size) / 2;   // a short beat sits in the middle
    for (int f = 0; f < frames; ++f)
    {
        std::fill(data.begin(), data.end(), 0.0f);
        const int start = firstStart + f * hop;
        for (int i = 0; i < size; ++i)
            if (const int at = start + i; at >= 0 && at < numSamples)
                data[(size_t) i] = samples[at];
        window.multiplyWithWindowingTable(data.data(), (size_t) size);
        fft.performFrequencyOnlyForwardTransform(data.data(), true);

        const double binHz = sampleRate / size;
        for (int k = 2; k < size / 2 - 1; ++k)
        {
            const double hz = k * binHz;
            if (hz > 2500.0)
                break;
            const float mag = data[(size_t) k];
            if (hz < 40.0 || mag <= data[(size_t) k - 1] || mag < data[(size_t) k + 1])
                continue;   // only the peaks: the notes, not what leaks round them
            const double pitch = 69.0 + 12.0 * std::log2(hz / 440.0);
            const double nearest = std::round(pitch);
            if (std::abs(pitch - nearest) > 0.35)
                continue;
            const auto pc = (size_t) (((int) nearest % 12 + 12) % 12);
            if (hz >= 60.0)
                beat.notes[pc] += std::sqrt(mag);
            if (hz <= 250.0)
                beat.bass[pc] += mag;
        }
    }
    return beat;
}

void addNote(Beat& beat, int noteNumber, float weight)
{
    beat.notes[(size_t) (noteNumber % 12)] += weight;
}

void setBass(Beat& beat, int noteNumber, float weight)
{
    beat.bass[(size_t) (noteNumber % 12)] += weight;
}
}
