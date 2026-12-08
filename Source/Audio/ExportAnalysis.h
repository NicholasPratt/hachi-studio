#pragma once

#include <juce_audio_formats/juce_audio_formats.h>
#include <atomic>
#include <optional>
#include <vector>

/** Sample peaks and a min/max waveform of a mono or stereo export. */
struct ExportAnalysis
{
    struct Channel
    {
        std::vector<juce::Range<float>> waveform;
        float peak = 0.0f; // Signed so the waveform can mark the sample itself.
        juce::int64 peakSample = 0;
    };

    static std::optional<ExportAnalysis> read(const juce::File&);
    void reset(int numChannels, double rate, juce::int64 totalSamples);
    bool addBlock(juce::int64 position, const juce::AudioBuffer<float>&, int offset, int count);

    std::vector<Channel> channels;
    double sampleRate = 0.0;
    juce::int64 length = 0, samplesPerColumn = 0, samplesRead = 0;
    float fullScale = 1.0f;
};

/** Transfers a bounded render preview from Tracktion's export thread to the UI. */
class ExportRenderPreview final : public juce::AudioFormatWriter::ThreadedWriter::IncomingDataReceiver
{
public:
    void beginFile();
    void reset(int numChannels, double sampleRate, juce::int64 totalSamples) override;
    void addBlock(juce::int64 position, const juce::AudioBuffer<float>&, int offset, int count) override;
    ExportAnalysis snapshot() const;
    void cancel() { cancelled = true; }
    bool isCancelled() const { return cancelled; }
    void startEncoding() { encoding = true; }
    bool isEncoding() const { return encoding; }
    bool hasInvalidAudio() const { return invalidAudio; }

private:
    mutable juce::CriticalSection mutex;
    ExportAnalysis analysis;
    std::atomic<bool> cancelled { false }, encoding { false }, invalidAudio { false };
};
