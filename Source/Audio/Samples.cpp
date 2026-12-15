#include "Samples.h"
#include <unordered_map>

namespace
{
    // Protect the gap between loading a published pointer and retaining it.
    // Sequential consistency orders entry, publication and the timer check
    // across both atomics. Readers starting after that check see the new slot.
    std::atomic<unsigned> acquiringSamples { 0 };
    static_assert(std::atomic<unsigned>::is_always_lock_free && std::atomic<Sample*>::is_always_lock_free);

    /** Replaced samples wait here until no voice holds them, then go, on the message thread. */
    class Graveyard : private juce::Timer, private juce::DeletedAtShutdown
    {
    public:
        static Graveyard& get()
        {
            static Graveyard* instance = new Graveyard();
            return *instance;
        }
        void bury(Sample::Ptr s)
        {
            if (s == nullptr)
                return;
            // A restored sample can be retired again before the next sweep.
            // Keep just one reference or neither entry can ever be collected.
            dead.try_emplace(s.get(), std::move(s));
            if (!isTimerRunning())
                startTimer(500);
        }

    private:
        void timerCallback() override
        {
            if (acquiringSamples.load() != 0)
                return;
            std::erase_if(dead, [](const auto& entry) { return entry.second->getReferenceCount() == 1; });
            if (dead.empty())
                stopTimer();
        }
        std::unordered_map<Sample*, Sample::Ptr> dead;
    };

    Sample::Ptr readSample(std::unique_ptr<juce::AudioFormatReader> reader, const juce::String& name,
                           const juce::String& label, juce::String& error, double maxSeconds)
    {
        if (reader == nullptr)
        {
            error = label + " isn't an audio file Hachi Studio can read.";
            return nullptr;
        }
        if (reader->lengthInSamples > (juce::int64) (reader->sampleRate * maxSeconds))
        {
            error = label + " is longer than " + juce::String(juce::roundToInt(maxSeconds)) + " seconds.";
            return nullptr;
        }
        juce::AudioBuffer<float> audio(juce::jlimit(1, 2, (int) reader->numChannels), (int) reader->lengthInSamples);
        reader->read(&audio, 0, audio.getNumSamples(), 0, true, audio.getNumChannels() > 1);
        return Sample::fromBuffer(std::move(audio), reader->sampleRate, name);
    }
}

Sample::Ptr Sample::load(const juce::File& file, juce::String& error, double maxSeconds)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return readSample(std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(file)),
                      file.getFileNameWithoutExtension(), file.getFileName(), error, maxSeconds);
}

Sample::Ptr Sample::load(std::unique_ptr<juce::InputStream> stream, const juce::String& name,
                         juce::String& error, double maxSeconds)
{
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    return readSample(std::unique_ptr<juce::AudioFormatReader>(formats.createReaderFor(std::move(stream))),
                      name, name, error, maxSeconds);
}

Sample::Ptr Sample::fromBuffer(juce::AudioBuffer<float>&& b, double rate, const juce::String& name)
{
    Ptr s = new Sample();
    s->audio = std::move(b);
    s->rate = rate;
    s->name = name;
    return s;
}

std::vector<float> Sample::peaks(int count) const
{
    std::vector<float> p((size_t) juce::jmax(0, count), 0.0f);
    const int n = audio.getNumSamples();
    if (n == 0 || count <= 0)
        return p;
    for (int i = 0; i < count; ++i)
    {
        const int from = (int) ((juce::int64) n * i / count), to = juce::jmax(from + 1, (int) ((juce::int64) n * (i + 1) / count));
        for (int ch = 0; ch < audio.getNumChannels(); ++ch)
            p[(size_t) i] = juce::jmax(p[(size_t) i], audio.getMagnitude(ch, from, juce::jmin(to, n) - from));
    }
    return p;
}

Sample::Ptr SampleSlot::get() const noexcept
{
    ++acquiringSamples;
    Sample::Ptr retained = published.load();
    --acquiringSamples;
    return retained;
}

void SampleSlot::set(Sample::Ptr next)
{
    if (current == next)
        return;
    published.store(next.get());
    Graveyard::get().bury(std::move(current));
    current = std::move(next);
}

//==============================================================================
InputRecorder::InputRecorder(te::DeviceManager& d) : devices(d)
{
    devices.addAudioInputObserver(this);
}

InputRecorder::~InputRecorder()
{
    devices.removeAudioInputObserver(this);
}

void InputRecorder::start(int firstChannel, int numChannels, double maxSeconds)
{
    {
        const juce::ScopedLock lock(devices.deviceManager.getAudioCallbackLock());
        recording = false;
    }
    captureRate = deviceRate.load();
    first = juce::jmax(0, firstChannel);
    count = juce::jlimit(1, 2, numChannels);
    taken.setSize(count, juce::jmax(1, (int) (maxSeconds * captureRate)));
    taken.clear();
    takenLength = 0;
    rateChanged = false;
    recording = true;
    startTimerHz(30);
}

double InputRecorder::getSeconds() const
{
    return takenLength.load() / captureRate;
}

Sample::Ptr InputRecorder::stop(const juce::String& name)
{
    {
        const juce::ScopedLock lock(devices.deviceManager.getAudioCallbackLock());
        recording = false;
    }
    stopTimer();
    level = 0.0f;

    // Trim the silence before the first sound (-50 dB), keeping 5 ms ahead of it.
    int start = 0;
    const float threshold = juce::Decibels::decibelsToGain(-50.0f);
    while (start < takenLength)
    {
        bool loud = false;
        for (int ch = 0; ch < taken.getNumChannels(); ++ch)
            loud = loud || std::abs(taken.getSample(ch, start)) > threshold;
        if (loud)
            break;
        ++start;
    }
    start = juce::jmax(0, start - (int) (0.005 * captureRate));
    const int length = takenLength - start;
    if (length <= 0)
        return nullptr;
    juce::AudioBuffer<float> out(taken.getNumChannels(), length);
    for (int ch = 0; ch < out.getNumChannels(); ++ch)
        out.copyFrom(ch, 0, taken, ch, start, length);
    taken.setSize(1, 1);
    takenLength = 0;
    return Sample::fromBuffer(std::move(out), captureRate, name);
}

void InputRecorder::onAudioInput(const float* const* input, int numInputs, int frames, double sampleRate)
{
    deviceRate = sampleRate;
    if (!recording.load())
        return;
    if (sampleRate != captureRate)
    {
        rateChanged = true;
        return;
    }
    if (rateChanged.load())
        return;

    const int position = takenLength.load(std::memory_order_relaxed);
    const int length = juce::jmin(frames, taken.getNumSamples() - position);
    if (length <= 0)
        return;
    float peak = 0.0f;
    for (int ch = 0; ch < count; ++ch)
    {
        const int source = first + ch;
        if (const float* in = source < numInputs ? input[source] : nullptr)
        {
            taken.copyFrom(ch, position, in, length);
            peak = juce::jmax(peak, juce::FloatVectorOperations::findMaximum(in, length),
                              -juce::FloatVectorOperations::findMinimum(in, length));
        }
    }
    takenLength.store(position + length, std::memory_order_release);
    level = juce::jmax(peak, level.load() * 0.9f);
}

void InputRecorder::timerCallback()
{
    if ((takenLength.load() >= taken.getNumSamples() || rateChanged.load()) && recording.load())
    {
        stopTimer();
        if (onLimitReached)
            onLimitReached();
    }
}
