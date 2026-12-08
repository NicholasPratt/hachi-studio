#include "PitchCorrect.h"

namespace
{
    constexpr double kMinHz = 65.0, kMaxHz = 1050.0;   // a low bass to a high soprano
    constexpr double kDetectRate = 12000.0;            // pitch is found at about this rate
    constexpr int kWindow = 512;                       // samples at the detection rate: 43 ms
    constexpr int kHop = 64;                           // a new reading every 5 ms or so
    constexpr float kSilentMeanSquare = 1.0e-5f;       // -50 dBFS: too quiet to read

    const juce::StringArray& keyNames()
    {
        static const juce::StringArray names { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
        return names;
    }

    // A mono buffer feeds both sides.
    struct Channels
    {
        float* l = nullptr;
        float* r = nullptr;
        bool stereo = false;
        explicit Channels(const te::PluginRenderContext& fc)
        {
            auto& b = *fc.destBuffer;
            l = b.getWritePointer(0, fc.bufferStartSample);
            stereo = b.getNumChannels() > 1;
            r = stereo ? b.getWritePointer(1, fc.bufferStartSample) : l;
        }
    };

    juce::String noteName(int midi) { return keyNames()[midi % 12] + juce::String(midi / 12 - 1); }
}

struct PitchCorrectEffect::State
{
    // Detection: the voice summed to mono, low-passed, and kept at about 12 kHz.
    int decimation = 4, decimateCount = 0;
    float lowPass = 0, lowPassCoeff = 0.5f, decimateSum = 0;
    std::array<float, 2 * kWindow> window {};
    int windowFill = 0, sinceReading = 0, windowWrite = 0;
    double drift = 0.0;

    int target = -1;            // the note it's correcting to, or -1 between notes
    double correction = 0;      // semitones applied now
    double desired = 0;         // where it's heading
    double period = 0;          // of the voice, in samples, or 0 if it isn't pitched

    // Shifting: the voice is read back from a delay line a little faster or slower than it
    // was written. When the delay drifts too far from the centre it jumps back by whole
    // periods of the voice, crossfading, so the join lands on the same point of the wave.
    std::array<std::vector<float>, 2> line;
    int mask = 0, writePos = 0;
    double delay = 0, oldDelay = 0;
    double centre = 0, range = 0;
    int fadeLength = 1, fadeLeft = 0;

    float read(int ch, double d) const
    {
        // 4-point Hermite interpolation.
        const double pos = writePos - d;
        const auto i = (int) std::floor(pos);
        const auto t = (float) (pos - i);
        const auto& b = line[(size_t) ch];
        const float y0 = b[(size_t) ((i - 1) & mask)], y1 = b[(size_t) (i & mask)],
                    y2 = b[(size_t) ((i + 1) & mask)], y3 = b[(size_t) ((i + 2) & mask)];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        return ((c3 * t + c2) * t + c1) * t + y1;
    }
};

const char* PitchCorrectEffect::xmlTypeName = "hachiPitchCorrect";

const juce::StringArray& PitchCorrectEffect::scaleNames()
{
    static const juce::StringArray names { "Chromatic", "Major", "Minor", "Harmonic Minor",
                                           "Major Pentatonic", "Minor Pentatonic", "Blues" };
    return names;
}

std::array<bool, 12> PitchCorrectEffect::scaleNotes(int keyIndex, int scaleIndex)
{
    static const std::vector<std::vector<int>> steps {
        { 0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 },
        { 0, 2, 4, 5, 7, 9, 11 },
        { 0, 2, 3, 5, 7, 8, 10 },
        { 0, 2, 3, 5, 7, 8, 11 },
        { 0, 2, 4, 7, 9 },
        { 0, 3, 5, 7, 10 },
        { 0, 3, 5, 6, 7, 10 },
    };
    std::array<bool, 12> notes {};
    for (int step : steps[(size_t) juce::jlimit(0, (int) steps.size() - 1, scaleIndex)])
        notes[(size_t) ((keyIndex + step) % 12)] = true;
    return notes;
}

int PitchCorrectEffect::nearestNote(double midi, const std::array<bool, 12>& notes, int current)
{
    int best = -1;
    double bestDistance = 1.0e9;
    const int centre = (int) std::round(midi);
    for (int n = centre - 6; n <= centre + 6; ++n)
        if (n >= 0 && notes[(size_t) (n % 12)] && std::abs(midi - n) < bestDistance)
        {
            best = n;
            bestDistance = std::abs(midi - n);
        }
    // Stay on the current note until the voice is 0.15 semitones past the halfway point, so a
    // note sung between two doesn't flicker from one to the other.
    if (current >= 0 && best != current && notes[(size_t) (current % 12)] && std::abs(midi - current) < bestDistance + 0.3)
        return current;
    return best;
}

double PitchCorrectEffect::detectPitch(const float* samples, int count, double rate, double minHz, double maxHz)
{
    // YIN's cumulative mean normalised difference, as in the tuner.
    const int minLag = juce::jmax(2, (int) std::floor(rate / maxHz));
    const int maxLag = (int) std::ceil(rate / minHz);
    if (count < maxLag * 2 || maxLag <= minLag)
        return 0;
    const int length = count - maxLag;
    double cumulative = 0, previousDifference = 1, previousSquared = 0, earlierSquared = 0;
    for (int lag = 1; lag <= maxLag; ++lag)
    {
        double squared = 0;
        for (int i = 0; i < length; ++i)
        {
            const double delta = samples[i] - samples[i + lag];
            squared += delta * delta;
        }
        cumulative += squared;
        const double normalised = cumulative > 0 ? squared * lag / cumulative : 1;
        if (lag > minLag && previousDifference < 0.15 && normalised >= previousDifference)
        {
            const double curve = earlierSquared + squared - 2 * previousSquared;
            const double offset = curve > 0 ? juce::jlimit(-1.0, 1.0, 0.5 * (earlierSquared - squared) / curve) : 0;
            return rate / (lag - 1 + offset);
        }
        previousDifference = normalised;
        earlierSquared = previousSquared;
        previousSquared = squared;
    }
    return 0;
}

//==============================================================================
PitchCorrectEffect::PitchCorrectEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    key          = addChoice("key", "Key", keyNames(), 0, "Scale");
    scale        = addChoice("scale", "Scale", scaleNames(), 0, "Scale", 2);
    speed        = addKnob("speed", "Speed", { 0.0f, 400.0f, 1.0f, 0.5f }, 40.0f,
                           [](float v) { return v < 0.5f ? juce::String("Instant") : juce::String(juce::roundToInt(v)) + " ms"; }, "Correction");
    amount       = addKnob("amount", "Amount", { 0.0f, 1.0f, 0.01f }, 1.0f,
                           [](float v) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }, "Correction");
}

PitchCorrectEffect::~PitchCorrectEffect() { notifyListenersOfDeletion(); }

double PitchCorrectEffect::getLatencySeconds() { return latencySamples / sampleRate; }

void PitchCorrectEffect::initialise(const te::PluginInitialisationInfo& info)
{
    if (st == nullptr)
        st = std::make_unique<State>();
    auto& s = *st;
    // 25 ms behind, give or take 12 ms as the delay drifts between jumps.
    s.centre = info.sampleRate * 0.025;
    s.range = info.sampleRate * 0.012;
    latencySamples = juce::roundToInt(s.centre);
    int size = 1;
    while (size < (int) (info.sampleRate * 0.1))
        size *= 2;
    for (auto& b : s.line)
        b.assign((size_t) size, 0.0f);
    s.mask = size - 1;
    s.decimation = juce::jmax(1, juce::roundToInt(info.sampleRate / kDetectRate));
    s.lowPassCoeff = (float) (1.0 - std::exp(-juce::MathConstants<double>::twoPi * 3000.0 / info.sampleRate));
    reset();
}

void PitchCorrectEffect::deinitialise() {}

void PitchCorrectEffect::reset()
{
    shownNote = -1;
    shownCorrection = 0.0f;
    if (st == nullptr)
        return;
    auto& s = *st;
    for (auto& b : s.line)
        std::fill(b.begin(), b.end(), 0.0f);
    s.writePos = 0;
    s.delay = s.oldDelay = s.centre;
    s.fadeLeft = 0;
    s.period = 0;
    s.lowPass = s.decimateSum = 0;
    s.decimateCount = s.windowFill = s.sinceReading = s.windowWrite = 0;
    s.drift = 0.0;
    s.window.fill(0.0f);
    s.target = -1;
    s.correction = s.desired = 0;
}

EffectPlugin::Display PitchCorrectEffect::getDisplay() const
{
    const int note = shownNote.load(std::memory_order_relaxed);
    Display d { note >= 0 ? noteName(note) : juce::String(juce::CharPointer_UTF8("\xe2\x80\x93")),
                juce::jlimit(-1.0f, 1.0f, shownCorrection.load(std::memory_order_relaxed)), true };
    d.low = "-1 st";
    d.high = "+1 st";
    return d;
}

void PitchCorrectEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || st == nullptr)
        return;
    juce::ScopedNoDenormals noDenormals;
    auto& s = *st;

    const auto notes = scaleNotes(choiceOf(*key), choiceOf(*scale));
    const double strength = amount->getCurrentValue();
    const double detectRate = sampleRate / s.decimation;
    const double hopSeconds = kHop / detectRate;
    const double speedMs = speed->getCurrentValue();
    // Speed is roughly the time to get most of the way to the note.
    const double follow = speedMs < 0.5 ? 1.0 : 1.0 - std::exp(-hopSeconds * 1000.0 / (speedMs / 3.0));
    const double release = 1.0 - std::exp(-hopSeconds / 0.05);   // back to no correction between notes

    Channels io(fc);
    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        const float inL = io.l[i], inR = io.r[i];

        // Listen, and read the pitch every hop.
        const float mono = 0.5f * (inL + inR);
        s.lowPass += s.lowPassCoeff * (mono - s.lowPass);
        s.decimateSum += s.lowPass;
        if (++s.decimateCount >= s.decimation)
        {
            const float sample = s.decimateSum / (float) s.decimation;
            s.decimateCount = 0;
            s.decimateSum = 0;
            s.window[s.windowWrite] = s.window[s.windowWrite + kWindow] = sample;
            s.windowWrite = (s.windowWrite + 1) % kWindow;
            s.windowFill = juce::jmin(kWindow, s.windowFill + 1);
            if (++s.sinceReading >= kHop && s.windowFill == kWindow)
            {
                s.sinceReading = 0;
                float meanSquare = 0;
                const float* window = s.window.data() + s.windowWrite;
                for (int j = 0; j < kWindow; ++j)
                    meanSquare += window[j] * window[j];
                meanSquare /= (float) kWindow;
                const double hz = meanSquare > kSilentMeanSquare ? detectPitch(window, kWindow, detectRate, kMinHz, kMaxHz) : 0.0;
                if (hz > 0)
                {
                    const double midi = 69.0 + 12.0 * std::log2(hz / 440.0);
                    s.target = nearestNote(midi, notes, s.target);
                    s.desired = s.target >= 0 ? (s.target - midi) * strength : 0.0;
                    s.correction += follow * (s.desired - s.correction);
                    s.period = sampleRate / hz;
                }
                else
                {
                    s.target = -1;
                    s.desired = 0;
                    s.correction += release * (0.0 - s.correction);
                    s.period = 0;
                }
                s.drift = 1.0 - std::exp2(s.correction / 12.0);
            }
        }

        // Shift.
        s.line[0][(size_t) s.writePos] = inL;
        s.line[1][(size_t) s.writePos] = inR;
        s.delay += s.drift;
        if (s.fadeLeft > 0)
            s.oldDelay += s.drift;
        else if (s.delay < s.centre - s.range || s.delay > s.centre + s.range)
        {
            // Jump back towards the centre by whole periods (or 10 ms of something unpitched).
            const double step = s.period > 0 ? s.period : sampleRate * 0.01;
            double jumps = std::round((s.centre - s.delay) / step);
            if (std::abs(jumps) < 1.0)
                jumps = s.centre > s.delay ? 1.0 : -1.0;
            s.oldDelay = s.delay;
            s.delay += jumps * step;
            s.fadeLength = juce::jlimit((int) (sampleRate * 0.003), (int) (sampleRate * 0.012), (int) step);
            s.fadeLeft = s.fadeLength;
        }

        float outL = s.read(0, s.delay), outR = s.read(1, s.delay);
        if (s.fadeLeft > 0)
        {
            const auto in = (float) (0.5 - 0.5 * std::cos(juce::MathConstants<double>::pi * (1.0 - (double) s.fadeLeft / s.fadeLength)));
            outL = in * outL + (1.0f - in) * s.read(0, s.oldDelay);
            outR = in * outR + (1.0f - in) * s.read(1, s.oldDelay);
            --s.fadeLeft;
        }
        s.writePos = (s.writePos + 1) & s.mask;

        io.l[i] = outL;
        if (io.stereo)
            io.r[i] = outR;
    }

    shownNote.store(s.target, std::memory_order_relaxed);
    shownCorrection.store((float) s.correction, std::memory_order_relaxed);
}
