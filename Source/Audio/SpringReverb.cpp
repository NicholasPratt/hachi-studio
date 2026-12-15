#include "SpringReverb.h"

const char* SpringReverb::xmlTypeName = "hachiSpringReverb";

namespace
{
    juce::String percent(float v) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }

    /** One-pole high-pass, to keep the bass out of the springs. */
    struct HighPass
    {
        float a = 0.99f, x1 = 0, y1 = 0;
        void set(double hz, double rate) { a = (float) std::exp(-juce::MathConstants<double>::twoPi * hz / rate); }
        float process(float x)
        {
            const float y = a * (y1 + x - x1);
            x1 = x;
            y1 = y;
            return y;
        }
    };

    /** A two-pole low-pass (Butterworth), transposed direct form II. */
    struct LowPass
    {
        float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
        void set(double hz, double rate)
        {
            const double k = std::tan(juce::MathConstants<double>::pi * juce::jmin(hz, rate * 0.45) / rate);
            const double q = juce::MathConstants<double>::sqrt2 * 0.5;
            const double norm = 1.0 / (1.0 + k / q + k * k);
            b0 = (float) (k * k * norm);
            b1 = 2.0f * b0;
            b2 = b0;
            a1 = (float) (2.0 * (k * k - 1.0) * norm);
            a2 = (float) ((1.0 - k / q + k * k) * norm);
        }
        float process(float x)
        {
            const float y = b0 * x + z1;
            z1 = b1 * x - a1 * y + z2;
            z2 = b2 * x - a2 * y;
            return y;
        }
    };
}

//==============================================================================
/** One spring: dispersion, damping and a swaying delay, in a feedback loop. */
struct Spring
{
    static constexpr int kAllpasses = 64, kRing = 16;
    static constexpr float kDispersion = -0.6f;   // low frequencies take longer: the falling chirp

    void prepare(double rate, double delayMs, double lfoHz, double lfoPhase)
    {
        sampleRate = rate;
        // Stretched allpasses disperse everything below rate / (2K): about 4.5 kHz.
        stretch = juce::jlimit(1, kRing - 1, juce::roundToInt(rate / (2.0 * 4500.0)));
        delaySamples = delayMs * 0.001 * rate;
        wobbleDepth = 0.00012 * rate;   // +-0.12 ms
        line.assign((size_t) juce::nextPowerOfTwo((int) (delaySamples + wobbleDepth * 2.0 + 8.0)), 0.0f);
        mask = (int) line.size() - 1;
        lfoIncrement = lfoHz / rate;
        phase = lfoPhase;
        dcBlock.set(20.0, rate);
        clear();
    }

    void clear()
    {
        std::fill(line.begin(), line.end(), 0.0f);
        feedback = 0.0f;
        damping.z1 = damping.z2 = 0.0f;
        dcBlock.x1 = dcBlock.y1 = 0.0f;
    }

    /** The time once round the loop for the bass, which rings longest. */
    double loopSeconds() const
    {
        const double a = kDispersion;
        return (delaySamples + kAllpasses * stretch * (1.0 - a) / (1.0 + a)) / sampleRate;
    }

    float processDispersed(float v, float gain)
    {
        v = dcBlock.process(damping.process(v));
        line[(size_t) write] = v;
        write = (write + 1) & mask;

        // The spring sways: two slow sines, out of step with each other.
        phase += lfoIncrement;
        if (phase >= 1.0)
            phase -= 1.0;
        const double sway = 0.65 * std::sin(juce::MathConstants<double>::twoPi * phase)
                          + 0.35 * std::sin(juce::MathConstants<double>::twoPi * phase * 2.618 + 1.3);
        const double back = delaySamples + wobbleDepth * sway;
        const int whole = (int) back;
        const float frac = (float) (back - whole);
        const float a = line[(size_t) ((write - 1 - whole) & mask)];
        const float b = line[(size_t) ((write - 2 - whole) & mask)];
        const float out = a + (b - a) * frac;
        feedback = out * gain;
        return out;
    }

    int stretch = 5;
    std::vector<float> line;
    int write = 0, mask = 0;
    double sampleRate = 48000.0, delaySamples = 1000.0, wobbleDepth = 6.0, phase = 0.0, lfoIncrement = 0.0;
    LowPass damping;
    HighPass dcBlock;
    float feedback = 0.0f;
};

struct SpringReverb::Tank
{
    double sampleRate = 48000.0;
    std::array<Spring, 4> springs;   // left: 0 and 1, right: 2 and 3
    std::array<HighPass, 2> inputLowCut;
    std::array<HighPass, 2> outputLowCut;
    bool sleeping = true;
    int quietFrames = 0;
    float lastTone = -1.0f, lastDecay = -1.0f;
    std::array<float, 4> gains {};

    // All four springs have the same stretch. Keep their values side by side
    // so the compiler can use four-wide arithmetic even on SSE2 and NEON.
    // Stage i's output is already stage i+1's input, including in history.
    using Frame = std::array<float, 4>;
    alignas(16) std::array<std::array<Frame, Spring::kAllpasses + 1>, Spring::kRing> history {};
    int pos = 0;

    Frame disperse(float input)
    {
        const auto& past = history[(size_t) ((pos - springs[0].stretch) & (Spring::kRing - 1))];
        auto& now = history[(size_t) pos];
        pos = (pos + 1) & (Spring::kRing - 1);
        Frame v;
        for (size_t j = 0; j < v.size(); ++j)
            v[j] = input + springs[j].feedback;
        now[0] = v;
        for (size_t i = 0; i < Spring::kAllpasses; ++i)
        {
            for (size_t j = 0; j < v.size(); ++j)
                v[j] = Spring::kDispersion * v[j] + past[i][j] - Spring::kDispersion * past[i + 1][j];
            now[i + 1] = v;
        }
        return v;
    }

    void prepare(double rate)
    {
        sampleRate = rate;
        const std::array<double, 4> delayMs { 19.0, 27.0, 22.0, 31.0 };
        const std::array<double, 4> lfoHz { 0.53, 0.71, 0.61, 0.83 };
        for (size_t i = 0; i < springs.size(); ++i)
            springs[i].prepare(rate, delayMs[i], lfoHz[i], 0.25 * (double) i);
        for (auto& f : inputLowCut) f.set(180.0, rate);
        for (auto& f : outputLowCut) f.set(90.0, rate);
        lastTone = -1.0f;
    }

    void clear()
    {
        sleeping = true;
        quietFrames = 0;
        history = {};
        for (auto& s : springs) s.clear();
        for (auto& f : inputLowCut) f.x1 = f.y1 = 0.0f;
        for (auto& f : outputLowCut) f.x1 = f.y1 = 0.0f;
    }
};

void SpringReverb::TankDeleter::operator()(Tank* t) const { delete t; }

SpringReverb::TankPtr SpringReverb::makeTank(double rate)
{
    TankPtr t(new Tank());
    t->prepare(rate);
    return t;
}

void SpringReverb::process(Tank& t, float* left, float* right, int numSamples, float decayAmount, float toneAmount, float wetAmount, float dryAmount)
{
    if (!juce::exactlyEqual(toneAmount, t.lastTone))
    {
        // Brighter is a higher low-pass in each spring's loop: 1.8 kHz to 6 kHz.
        const double hz = 1800.0 * std::pow(6000.0 / 1800.0, (double) toneAmount);
        for (auto& s : t.springs) s.damping.set(hz, t.sampleRate);
        t.lastTone = toneAmount;
    }
    if (!juce::exactlyEqual(decayAmount, t.lastDecay))
    {
        const double seconds = decaySeconds(decayAmount);
        for (size_t i = 0; i < t.gains.size(); ++i)
            t.gains[i] = (float) std::pow(10.0, -3.0 * t.springs[i].loopSeconds() / seconds);
        t.lastDecay = decayAmount;
    }

    // Wet at 1/3, as on Bus 1, gives a tail about as loud as what goes in.
    const float wetGain = wetAmount * 3.0f * 2.4f;
    for (int n = 0; n < numSamples; ++n)
    {
        const float l = left[n], r = right != nullptr ? right[n] : l;
        // Into the tank: the bass kept out, then driven a little, as a transducer is.
        float in = t.inputLowCut[1].process(t.inputLowCut[0].process(0.5f * (l + r)));
        in = std::tanh(1.5f * in) / 1.5f;

        auto out = t.disperse(in);
        for (size_t i = 0; i < out.size(); ++i)
            out[i] = t.springs[i].processDispersed(out[i], t.gains[i]);
        const float springL = 0.5f * (out[0] + out[1]);
        const float springR = 0.5f * (out[2] + out[3]);
        left[n] = dryAmount * l + wetGain * t.outputLowCut[0].process(springL);
        if (right != nullptr)
            right[n] = dryAmount * r + wetGain * t.outputLowCut[1].process(springR);
    }
}

//==============================================================================
SpringReverb::SpringReverb(te::PluginCreationInfo info) : EffectPlugin(info)
{
    decay = addKnob("decay", "Decay", { 0.0f, 1.0f, 0.01f }, 0.5f,
                    [](float v) { return juce::String(decaySeconds(v), 1) + " s"; }, "Spring");
    tone  = addKnob("tone", "Tone", { 0.0f, 1.0f, 0.01f }, 0.5f, percent, "Spring");
    wet   = addKnob("wet", "Wet", { 0.0f, 1.0f, 0.01f }, 0.33f, percent, "Mix");
    dry   = addKnob("dry", "Dry", { 0.0f, 1.0f, 0.01f }, 1.0f, percent, "Mix");
}

SpringReverb::~SpringReverb() { notifyListenersOfDeletion(); }

void SpringReverb::initialise(const te::PluginInitialisationInfo& info)
{
    if (tank == nullptr || !juce::exactlyEqual(tank->sampleRate, info.sampleRate))
        tank = makeTank(info.sampleRate);
    else
        tank->clear();
}

void SpringReverb::reset()
{
    if (tank != nullptr)
        tank->clear();
}

void SpringReverb::applyToBuffer(const te::PluginRenderContext& fc)
{
    auto* buffer = fc.destBuffer;
    if (buffer == nullptr || fc.bufferNumSamples == 0 || tank == nullptr || buffer->getNumChannels() == 0)
        return;
    juce::ScopedNoDenormals noDenormals;
    const bool silent = buffer->getMagnitude(fc.bufferStartSample, fc.bufferNumSamples) <= 0.0f;
    if (silent && tank->sleeping)
        return;
    tank->sleeping = false;
    float* left = buffer->getWritePointer(0, fc.bufferStartSample);
    float* right = buffer->getNumChannels() > 1 ? buffer->getWritePointer(1, fc.bufferStartSample) : nullptr;
    process(*tank, left, right, fc.bufferNumSamples, decay->getCurrentValue(), tone->getCurrentValue(),
            wet->getCurrentValue(), dry->getCurrentValue());
    if (silent && buffer->getMagnitude(fc.bufferStartSample, fc.bufferNumSamples) < 1.0e-7f)
    {
        tank->quietFrames += fc.bufferNumSamples;
        tank->sleeping = tank->quietFrames >= tank->sampleRate * 12.0;
    }
    else
        tank->quietFrames = 0;
}
