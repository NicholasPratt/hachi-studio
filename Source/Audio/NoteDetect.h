#pragma once
#include <juce_audio_formats/juce_audio_formats.h>
#include <juce_dsp/juce_dsp.h>

namespace NoteDetect
{
struct Note
{
    int pitch, velocity;
    double start, end; // seconds relative to the trim
};

inline std::vector<Note> analyse(juce::AudioFormatReader& reader, juce::int64 offset,
                                 double duration, bool poly)
{
    const double rate = reader.sampleRate;
    if (rate < 8000 || rate > 384000 || reader.numChannels == 0)
        return {};
    const int hop = juce::roundToInt(rate * 0.015);
    const int width = hop * 6;
    const int size = juce::nextPowerOfTwo(width * 2);
    juce::dsp::FFT fft(juce::findHighestSetBit((unsigned) size));
    juce::dsp::WindowingFunction<float> window((size_t) width, juce::dsp::WindowingFunction<float>::hann);
    juce::AudioBuffer<float> buffer(std::min(2, (int) reader.numChannels), width);
    std::vector<float> storage(2 * (size_t) size);
    auto* bins = storage.data();
    std::vector<Note> notes;
    struct Voice { int frames = 0, missed = 0; double start = 0, end = 0; float peak = 0; };
    std::array<Voice, 128> voices {};
    const auto length = (juce::int64) std::llround(duration * rate);
    for (juce::int64 pos = 0; pos < length + 2 * hop; pos += hop)
    {
        std::array<float, 128> levels {};
        if (pos < length)
        {
            const auto first = std::max<juce::int64>(0, pos - width / 2);
            const int count = (int) (std::min(length, pos + width / 2) - first);
            if (!reader.read(&buffer, 0, count, offset + first, true, true))
                return {};
            int channel = 0;
            if (buffer.getNumChannels() > 1 && buffer.getRMSLevel(1, 0, count) > buffer.getRMSLevel(0, 0, count))
                channel = 1;
            std::fill(storage.begin(), storage.end(), 0.f);
            std::copy_n(buffer.getReadPointer(channel), count, bins + (first - pos + width / 2));
            window.multiplyWithWindowingTable(bins, (size_t) width);
            fft.performFrequencyOnlyForwardTransform(bins, true);

            const float peak = *std::max_element(bins + 1, bins + size / 2);
            // Reject diffuse noise and suppress integer multiples of stronger fundamentals.
            const float rms = buffer.getRMSLevel(channel, 0, count);
            std::vector<double> roots;
            if (rms > 0.001f && peak > (float) width * rms * 0.18f)
                for (int i = 2; i < size / 2 - 1 && i * rate / size < 2150; ++i)
                {
                    const float a = bins[i-1], b = bins[i], c = bins[i+1];
                    if (b < peak * 0.08f || b <= a || b < c)
                        continue;
                    const double hz = (i + 0.5 * (a-c) / (a-2*b+c)) * rate / size;
                    // A piano fundamental can decay faster than its second and third partials.
                    if (b < peak * 0.22f)
                    {
                        const auto partial = [&](int multiple)
                        {
                            const int bin = juce::roundToInt(hz * multiple * size / rate);
                            return bin < size / 2 && bins[bin] > peak * 0.18f;
                        };
                        if (!partial(2) || !partial(3))
                            continue;
                    }
                    if (hz < 60 || std::any_of(roots.begin(), roots.end(), [hz](double root)
                        { const double n = std::round(hz/root); return n >= 2 && std::abs(hz-root*n) < hz*0.018; }))
                        continue;
                    roots.push_back(hz);
                    const int pitch = juce::roundToInt(69 + 12 * std::log2(hz / 440));
                    levels[(size_t) pitch] = b / (float) width;
                    if (!poly || roots.size() == 4)
                        break;
                }
        }
        for (size_t p = 0; p < voices.size(); ++p)
        {
            auto& v = voices[p];
            if (levels[p] > 0)
            {
                if (v.frames++ == 0)
                    v.start = (double) pos / rate;
                v.end = std::min(duration, (double) (pos + hop) / rate);
                v.missed = 0;
                v.peak = std::max(v.peak, levels[p]);
            }
            else if (v.frames && (++v.missed >= 2 || !poly))
            {
                if (v.frames >= (poly ? 5 : 4))
                    notes.push_back({(int) p, juce::jlimit(1, 127, juce::roundToInt(127 + 32 * std::log10(2 * v.peak))), v.start, v.end});
                v = {};
            }
        }
    }
    return notes;
}
}
