#include "ChorusEffect.h"

JUCE_BEGIN_IGNORE_WARNINGS_GCC_LIKE("-Wshadow", "-Wshadow-field-in-constructor", "-Wsign-conversion", "-Wconversion",
                                    "-Wfloat-conversion", "-Wimplicit-float-conversion", "-Wshorten-64-to-32",
                                    "-Wunused-parameter", "-Wfloat-equal", "-Wextra-semi", "-Wzero-as-null-pointer-constant",
                                    "-Wimplicit-int-conversion", "-Wcast-align", "-Wunused-variable", "-Wdeprecated",
                                    "-Wmissing-field-initializers", "-Wold-style-cast", "-Wunused-private-field")
#include "../../ThirdParty/kr106/BBDFilter.h"
#include "../../ThirdParty/kr106/KR106Chorus.h"
JUCE_END_IGNORE_WARNINGS_GCC_LIKE

namespace
{
    juce::String percentText(float v) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }
    double triangle(double phase) { return phase < 0.5 ? 4.0 * phase - 1.0 : 3.0 - 4.0 * phase; }   // -1..1

    float lfoValue(double phase, bool triangular)
    {
        const auto t = (float) triangle(phase);
        if (triangular)
            return t;
        // Smooth the triangle at both peaks for a sine-like sweep without per-sample trig.
        return 1.5f * t - 0.5f * t * t * t;
    }
}

/** One bucket-brigade line: band-limited going in and coming out, a little soft at the top. */
struct ChorusEffect::Bbd
{
    static constexpr double kMaxSeconds = 0.03;
    std::vector<float> line;
    int write = 0;
    BBDFilter pre, post;

    void init(double sampleRate)
    {
        line.assign((size_t) std::ceil(kMaxSeconds * sampleRate) + 4, 0.0f);
        write = 0;
        pre.Init((float) sampleRate);
        post.Init((float) sampleRate);
        clear();
    }

    void clear()
    {
        std::fill(line.begin(), line.end(), 0.0f);
        write = 0;
        pre.Reset();
        post.Reset();
    }

    float process(float input, double delaySamples)
    {
        const int size = (int) line.size();
        line[(size_t) write] = std::tanh(pre.Process(input));   // the BBD's input stage clips softly
        const double pos = write - juce::jlimit(2.0, (double) size - 3.0, delaySamples);
        const int base = (int) std::floor(pos);
        const float t = (float) (pos - base);
        const int i1 = base < 0 ? base + size : base;
        const int i0 = i1 == 0 ? size - 1 : i1 - 1;
        const int i2 = i1 + 1 == size ? 0 : i1 + 1;
        const int i3 = i2 + 1 == size ? 0 : i2 + 1;
        const float y0 = line[(size_t) i0], y1 = line[(size_t) i1], y2 = line[(size_t) i2], y3 = line[(size_t) i3];
        const float c1 = 0.5f * (y2 - y0), c2 = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3, c3 = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        if (++write >= size)
            write = 0;
        return post.Process(((c3 * t + c2) * t + c1) * t + y1);
    }
};

struct ChorusEffect::Juno
{
    kr106::Chorus chorus;
};

const char* ChorusEffect::xmlTypeName = "hachiChorus";

ChorusEffect::ChorusEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    mode  = addChoice("mode", "Mode", modeNames(), JunoI, "Effect");
    mix   = addKnob("mix", "Mix", { 0.0f, 1.0f, 0.01f }, 1.0f, percentText, "Effect");
    hiss  = addKnob("hiss", "Hiss", { 0.0f, 1.0f, 0.01f }, 0.25f, percentText, "Effect");
    rate  = addKnob("rate", "Rate", { 0.1f, 8.0f, 0.01f }, 0.8f,
                    [](float v) { return juce::String(v, v < 1.0f ? 2 : 1) + " Hz"; }, "LFO");
    depth = addKnob("depth", "Depth", { 0.0f, 1.0f, 0.01f }, 0.5f, percentText, "LFO");
    wave = addChoice("wave", "Wave", { "Sine", "Triangle" }, 0, "LFO");
    stereoPhase = addKnob("stereoPhase", "Stereo Phase", { 0.0f, 180.0f, 1.0f }, 90.0f,
                          [](float v) { return juce::String(juce::roundToInt(v)) + "°"; }, "LFO");
    manual = addKnob("manual", "Sweep Centre", { 0.0f, 1.0f, 0.01f }, 0.5f, percentText, "Sweep");
    feedback = addKnob("feedback", "Feedback", { -0.85f, 0.85f, 0.01f }, 0.25f, percentText, "Sweep");
    stages = addChoice("stages", "Phaser Stages", { "4", "8" }, 0, "Sweep");
    lineA = std::make_unique<Bbd>();
    lineB = std::make_unique<Bbd>();
    juno = std::make_unique<Juno>();
}

ChorusEffect::~ChorusEffect() { notifyListenersOfDeletion(); }

bool ChorusEffect::isControlActive(const te::AutomatableParameter& p) const
{
    const int m = choiceOf(*mode);
    if (&p == rate || &p == depth) return m == CE2 || m >= Flanger;
    if (&p == hiss) return m >= JunoI && m <= JunoI_II;
    if (&p == wave) return m >= Flanger;
    if (&p == stereoPhase) return m >= Flanger && m != AutoPan;
    if (&p == feedback || &p == manual) return m == Flanger || m == Phaser;
    if (&p == stages) return m == Phaser;
    return true;
}

void ChorusEffect::initialise(const te::PluginInitialisationInfo& info)
{
    lineA->init(info.sampleRate);
    lineB->init(info.sampleRate);
    juno->chorus.Init((float) info.sampleRate);
    feedbackDamping = 1.0f - (float) std::exp(-juce::MathConstants<double>::twoPi * 3800.0 / info.sampleRate);
    reset();
}

void ChorusEffect::resetModulation()
{
    lineA->clear();
    lineB->clear();
    modulation = {};
}

void ChorusEffect::reset()
{
    resetModulation();
    juno->chorus.Clear();
    junoMode = previousMode = -1;
    lastWet = 0.0f;
    lfoPhase = 0;
}

void ChorusEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || fc.destBuffer->getNumChannels() == 0 || lineA->line.empty())
        return;
    // Keep running while the wet level is still fading out.
    if (restingAtZeroMix(pedalOn() ? juce::jmax(mix->getCurrentValue(), lastWet) : 0.f))
        return;
    juce::ScopedNoDenormals noDenormals;
    auto& b = *fc.destBuffer;
    const bool stereo = b.getNumChannels() > 1;
    float* l = b.getWritePointer(0, fc.bufferStartSample);
    float* r = b.getWritePointer(stereo ? 1 : 0, fc.bufferStartSample);

    const int m = choiceOf(*mode);
    const float wet = mix->getCurrentValue(), dry = 1.0f - wet;
    if (m != previousMode && (m >= Flanger || previousMode >= Flanger))
    {
        resetModulation();
        lastWet = 0.0f;
    }
    previousMode = m;
    if (m >= Flanger)
    {
        junoMode = -1;
        processModulation(m, l, r, stereo, fc.bufferNumSamples, wet);
        return;
    }
    const double msToSamples = sampleRate / 1000.0;

    if (m >= JunoI && m <= JunoI_II)
    {
        const int want = m - JunoI + 1;   // KR-106: 1 = I, 2 = II, 3 = I+II
        if (want != junoMode)
        {
            juno->chorus.SetMode(want);
            junoMode = want;
        }
        juno->chorus.mClockMul = hiss->getCurrentValue();
        juno->chorus.mAnalogMul = hiss->getCurrentValue();
        for (int i = 0; i < fc.bufferNumSamples; ++i)
        {
            const float in = 0.5f * (l[i] + r[i]);
            float outL = 0.0f, outR = 0.0f;
            juno->chorus.Process(in, outL, outR);
            // The Juno sums dry and wet at about +6 dB; bring it back to the input's level.
            outL *= 0.5f;
            outR *= 0.5f;
            const float dl = l[i], dr = r[i];
            l[i] = dry * dl + wet * outL;
            if (stereo)
                r[i] = dry * dr + wet * outR;
        }
        return;
    }

    junoMode = -1;
    double hz, centreMs, swingMs;
    if (m == CE2)
    {
        hz = rate->getCurrentValue();
        centreMs = 6.0;
        swingMs = 0.3 + 3.2 * depth->getCurrentValue();
    }
    else
    {
        const int button = m - Dimension1;   // 0..3: deeper, and the fourth faster
        hz = button == 3 ? 0.5 : 0.25;
        centreMs = 5.0;
        swingMs = 0.25 * (button + 1);
    }
    const double inc = hz / sampleRate;

    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        const double lfo = triangle(lfoPhase);
        lfoPhase += inc;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;
        const float in = 0.5f * (l[i] + r[i]);
        const float dl = l[i], dr = r[i];
        float outL, outR;
        if (m == CE2)
        {
            const float w = lineA->process(in, (centreMs + swingMs * lfo) * msToSamples);
            outL = outR = 0.5f * (in + w);   // the pedal mixes dry and wet equally
        }
        else
        {
            // Two lines swept in opposite directions, each side getting one minus some of the
            // other: in mono the sweeps cancel, in stereo they spread.
            const float a = lineA->process(in, (centreMs + swingMs * lfo) * msToSamples);
            const float c = lineB->process(in, (centreMs - swingMs * lfo) * msToSamples);
            outL = 0.6f * in + 0.5f * a - 0.25f * c;
            outR = 0.6f * in + 0.5f * c - 0.25f * a;
        }
        l[i] = dry * dl + wet * outL;
        if (stereo)
            r[i] = dry * dr + wet * outR;
    }
}


float ChorusEffect::ModChannel::phaseShift(float input, float coefficient, int count)
{
    for (int i = 0; i < count; ++i)
    {
        auto& state = allPass[(size_t) i];
        const float out = coefficient * input + state;
        state = input - coefficient * out;
        input = out;
    }
    return input;
}

void ChorusEffect::processModulation(int modeIndex, float* left, float* right, bool stereo, int samples, float wet)
{
    const auto depthAmount = depth->getCurrentValue();
    const auto phaseOffset = stereoPhase->getCurrentValue() / 360.0;
    const auto regen = feedback->getCurrentValue();
    const auto centre = manual->getCurrentValue();
    const auto shapeIsTriangle = choiceOf(*wave) == 1;
    const auto phaseStages = choiceOf(*stages) == 0 ? 4 : 8;
    const auto step = rate->getCurrentValue() / sampleRate;
    const auto msToSamples = sampleRate / 1000.0;
    const float wetStep = (float) (200.0 / sampleRate); // A 5 ms fade after switching or changing Mix.

    // Sweep between all-pass coefficients. The one-pole feedback filter gives the phaser
    // the darker repeat of an analog circuit as resonance increases.
    const auto phaseCoefficient = [this](float hz)
    {
        const auto g = (float) std::tan(juce::MathConstants<double>::pi * std::min((double) hz / sampleRate, 0.45));
        return (g - 1.0f) / (g + 1.0f);
    };
    const float phaseCentre = 240.0f + 2000.0f * centre;
    const float low = modeIndex == Phaser ? phaseCoefficient(phaseCentre * (1.0f - 0.85f * depthAmount)) : 0.0f;
    const float high = modeIndex == Phaser ? phaseCoefficient(phaseCentre * (1.0f + 2.4f * depthAmount)) : 0.0f;
    const double flangeCentre = 1.1 + 6.0 * centre;

    for (int i = 0; i < samples; ++i)
    {
        auto rightPhase = lfoPhase + phaseOffset;
        if (rightPhase >= 1.0)
            rightPhase -= 1.0;
        const float lfoL = lfoValue(lfoPhase, shapeIsTriangle);
        const float lfoR = lfoValue(rightPhase, shapeIsTriangle);
        lfoPhase += step;
        if (lfoPhase >= 1.0)
            lfoPhase -= 1.0;
        lastWet += juce::jlimit(-wetStep, wetStep, wet - lastWet);

        if (modeIndex == AutoPan)
        {
            if (stereo)
            {
                const float pan = lfoL * depthAmount * lastWet;
                left[i] *= std::sqrt(1.0f - pan);
                right[i] *= std::sqrt(1.0f + pan);
            }
            continue;
        }

        auto process = [&](float input, float lfo, Bbd& line, ModChannel& channel)
        {
            float effected;
            switch (modeIndex)
            {
                case Flanger:
                {
                    const auto ms = flangeCentre + 0.88 * flangeCentre * depthAmount * lfo;
                    const float delayed = line.process(input + regen * channel.feedback, ms * msToSamples);
                    channel.feedback = delayed;
                    effected = 0.5f * (input + delayed);
                    break;
                }
                case Phaser:
                {
                    const float shifted = channel.phaseShift(input + regen * channel.damping,
                                                              std::lerp(low, high, 0.5f * (lfo + 1.0f)), phaseStages);
                    channel.damping += feedbackDamping * (shifted - channel.damping);
                    // Use the BBD output filter for the wet path's analog bandwidth.
                    effected = 0.5f * (input + line.post.Process(shifted));
                    break;
                }
                case Vibrato:
                    effected = line.process(input, (5.0 + 3.8 * depthAmount * lfo) * msToSamples);
                    break;
                default: // Tremolo
                    effected = input * (1.0f - 0.5f * depthAmount * (1.0f - lfo));
                    break;
            }
            return std::lerp(input, effected, lastWet);
        };

        left[i] = process(left[i], lfoL, *lineA, modulation[0]);
        if (stereo)
            right[i] = process(right[i], lfoR, *lineB, modulation[1]);
    }
}
