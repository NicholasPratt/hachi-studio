#include "ExportAnalysis.h"

std::optional<ExportAnalysis> ExportAnalysis::read(const juce::File& file)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    const std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr || reader->lengthInSamples <= 0 || reader->sampleRate <= 0.0
        || reader->numChannels == 0 || reader->numChannels > 2)
        return std::nullopt;

    constexpr int blockSize = 16384;
    ExportAnalysis analysis;
    analysis.reset((int) reader->numChannels, reader->sampleRate, reader->lengthInSamples);

    // Signed PCM reaches +1 minus one quantisation step on its positive rail.
    if (file.hasFileExtension("wav") && !reader->usesFloatingPointData && reader->bitsPerSample > 0)
        analysis.fullScale = 1.0f - std::ldexp(1.0f, 1 - (int) reader->bitsPerSample);

    juce::AudioBuffer<float> buffer((int) reader->numChannels, blockSize);
    for (juce::int64 position = 0; position < analysis.length;)
    {
        const int count = (int) juce::jmin<juce::int64>(blockSize, analysis.length - position);
        if (!reader->read(&buffer, 0, count, position, true, analysis.channels.size() == 2)
            || !analysis.addBlock(position, buffer, 0, count))
            return std::nullopt;
        position += count;
    }
    return analysis;
}

void ExportAnalysis::reset(int numChannels, double rate, juce::int64 totalSamples)
{
    *this = {};
    if (numChannels <= 0 || rate <= 0.0 || totalSamples <= 0)
        return;
    sampleRate = rate;
    length = totalSamples;
    constexpr int maxColumns = 960;
    samplesPerColumn = 1 + (length - 1) / maxColumns;
    const auto columns = (size_t) (1 + (length - 1) / samplesPerColumn);
    channels.resize((size_t) numChannels);
    for (auto& channel : channels)
        channel.waveform.resize(columns);
}

bool ExportAnalysis::addBlock(juce::int64 position, const juce::AudioBuffer<float>& buffer, int offset, int count)
{
    if (position != samplesRead || channels.empty() || channels.size() > (size_t) buffer.getNumChannels())
        return false;
    count = (int) juce::jmin<juce::int64>(count, length - position);
    bool finite = true;
    for (int done = 0; done < count;)
    {
        const auto sample = position + done;
        const auto column = (size_t) (sample / samplesPerColumn);
        const auto inColumn = sample % samplesPerColumn;
        const int span = (int) juce::jmin<juce::int64>(count - done, samplesPerColumn - inColumn);
        for (size_t ch = 0; ch < channels.size(); ++ch)
        {
            auto& channel = channels[ch];
            const auto* data = buffer.getReadPointer((int) ch, offset + done);
            auto& range = channel.waveform[column];
            const float first = std::isfinite(data[0]) ? data[0] : 0.0f;
            float low = inColumn == 0 ? first : range.getStart();
            float high = inColumn == 0 ? first : range.getEnd();
            for (int i = 0; i < span; ++i)
            {
                float value = data[i];
                if (!std::isfinite(value))
                {
                    finite = false;
                    value = 0.0f;
                }
                low = juce::jmin(low, value);
                high = juce::jmax(high, value);
                if (std::abs(value) > std::abs(channel.peak))
                {
                    channel.peak = value;
                    channel.peakSample = sample + i;
                }
            }
            range = { low, high };
        }
        done += span;
    }
    samplesRead += count;
    return finite;
}

void ExportRenderPreview::beginFile()
{
    const juce::ScopedLock lock(mutex);
    analysis = {};
    encoding = false;
    invalidAudio = false;
}

void ExportRenderPreview::reset(int numChannels, double sampleRate, juce::int64 totalSamples)
{
    const juce::ScopedLock lock(mutex);
    analysis.reset(numChannels, sampleRate, totalSamples);
}

void ExportRenderPreview::addBlock(juce::int64 position, const juce::AudioBuffer<float>& buffer, int offset, int count)
{
    const juce::ScopedLock lock(mutex);
    if (!analysis.addBlock(position, buffer, offset, count))
        invalidAudio = true;
}

ExportAnalysis ExportRenderPreview::snapshot() const
{
    const juce::ScopedLock lock(mutex);
    return analysis;
}
