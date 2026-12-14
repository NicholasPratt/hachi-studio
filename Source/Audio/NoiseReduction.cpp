#include "NoiseReduction.h"

namespace
{
    constexpr float kSilentFramePower = 1.0e-10f;   // a frame this quiet is digital silence: not noise to learn

    float windowSum()
    {
        // The sqrt-Hann analysis window, summed: what a full-scale sine's bin reads.
        double sum = 0;
        for (int n = 0; n < NoiseReductionEffect::kFftSize; ++n)
            sum += std::sqrt(0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * n / NoiseReductionEffect::kFftSize));
        return (float) sum;
    }
}

const char* NoiseReductionEffect::xmlTypeName = "hachiNoiseReduction";

NoiseReductionEffect::NoiseReductionEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    reduction = addKnob("reduction", "Reduction", { 0.0f, 48.0f, 0.1f }, 18.0f,
                        [](float v) { return juce::String(juce::roundToInt(v)) + " dB"; }, "Noise");
    threshold = addKnob("threshold", "Threshold", { -6.0f, 18.0f, 0.1f }, 6.0f,
                        [](float v) { return signedText(v, 1, " dB"); }, "Noise");
    release   = addKnob("release", "Release", { 0.0f, 500.0f, 1.0f, 0.5f }, 80.0f,
                        [](float v) { return juce::String(juce::roundToInt(v)) + " ms"; }, "Noise");
    listen    = addToggle("listen", "Listen to Removed", false, "Noise");
    setLabel(listen, "Listen");
    for (auto& g : smoothedGain)
        g = 1.0f;
    loadProfile();
}

NoiseReductionEffect::~NoiseReductionEffect() { notifyListenersOfDeletion(); }

float NoiseReductionEffect::powerToFullScale()
{
    static const float scale = [] { const float s = windowSum(); return 4.0f / (s * s); }();
    return scale;
}

//==============================================================================
juce::String NoiseReductionEffect::encodeProfile(const std::vector<float>& bins)
{
    return juce::MemoryBlock(bins.data(), bins.size() * sizeof(float)).toBase64Encoding();
}

std::vector<float> NoiseReductionEffect::decodeProfile(const juce::String& text)
{
    juce::MemoryBlock block;
    if (text.isEmpty() || !block.fromBase64Encoding(text))
        return {};
    std::vector<float> bins(block.getSize() / sizeof(float));
    block.copyTo(bins.data(), 0, bins.size() * sizeof(float));
    for (auto& b : bins)
        if (!std::isfinite(b) || b < 0.0f)
            b = 0.0f;
    return bins;
}

void NoiseReductionEffect::loadProfile()
{
    const auto stored = decodeProfile(state[profileID].toString());
    if (stored.size() < 2)
    {
        profileLoaded = false;
        for (auto& p : profile)
            p.store(0.0f, std::memory_order_relaxed);
        return;
    }
    // Learnt at another sample rate: read it by frequency.
    const double learntRate = (double) state.getProperty(profileRateID, rate());
    const double ratio = rate() / (learntRate > 0 ? learntRate : rate());
    for (int k = 0; k < kBins; ++k)
    {
        const double at = juce::jlimit(0.0, (double) stored.size() - 1.0, k * ratio);
        const auto i = (size_t) at;
        const auto t = (float) (at - (double) i);
        const float v = i + 1 < stored.size() ? stored[i] + t * (stored[i + 1] - stored[i]) : stored[i];
        profile[(size_t) k].store(v, std::memory_order_relaxed);
    }
    profileLoaded = true;
}

void NoiseReductionEffect::valueTreePropertyChanged(juce::ValueTree& tree, const juce::Identifier& property)
{
    EffectPlugin::valueTreePropertyChanged(tree, property);
    if (tree == state && (property == profileID || property == profileRateID))
        loadProfile();
}

void NoiseReductionEffect::restorePluginStateFromValueTree(const juce::ValueTree& v)
{
    EffectPlugin::restorePluginStateFromValueTree(v);
    if (v == state)
        return;
    for (auto& id : { profileID, profileRateID, profileSecondsID })
    {
        if (v.hasProperty(id))
            state.setProperty(id, v[id], nullptr);
        else
            state.removeProperty(id, nullptr);
    }
    loadProfile();
}

//==============================================================================
void NoiseReductionEffect::startLearning()
{
    learnFrames.store(0, std::memory_order_relaxed);
    learnRestart.store(true, std::memory_order_relaxed);
    learning.store(true, std::memory_order_relaxed);
}

double NoiseReductionEffect::getSecondsLearnt() const
{
    return learnFrames.load(std::memory_order_relaxed) * (double) kHop / rate();
}

bool NoiseReductionEffect::stopLearning()
{
    const double seconds = getSecondsLearnt();
    learning.store(false, std::memory_order_relaxed);
    const int frames = learnFrames.load(std::memory_order_relaxed);
    if (frames < 1 || learnRestart.load(std::memory_order_relaxed))
        return false;
    std::vector<float> bins((size_t) kBins);
    for (int k = 0; k < kBins; ++k)
        bins[(size_t) k] = learnSum[(size_t) k].load(std::memory_order_relaxed) / (float) frames;

    auto& undo = edit.getUndoManager();
    undo.beginNewTransaction("Learn Noise Profile");
    state.setProperty(profileRateID, rate(), &undo);
    state.setProperty(profileSecondsID, seconds, &undo);
    state.setProperty(profileID, encodeProfile(bins), &undo);
    undo.beginNewTransaction();
    return true;
}

void NoiseReductionEffect::clearProfile()
{
    learning.store(false, std::memory_order_relaxed);
    auto& undo = edit.getUndoManager();
    undo.beginNewTransaction("Clear Noise Profile");
    state.removeProperty(profileRateID, &undo);
    state.removeProperty(profileSecondsID, &undo);
    state.removeProperty(profileID, &undo);
    undo.beginNewTransaction();
}

//==============================================================================
void NoiseReductionEffect::initialise(const te::PluginInitialisationInfo&)
{
    if (fft == nullptr)
        fft = std::make_unique<juce::dsp::FFT>(kFftOrder);
    for (int n = 0; n < kFftSize; ++n)
        window[(size_t) n] = (float) std::sqrt(0.5 - 0.5 * std::cos(juce::MathConstants<double>::twoPi * n / kFftSize));
    loadProfile();
    reset();
}

void NoiseReductionEffect::reset()
{
    for (int ch = 0; ch < 2; ++ch)
    {
        input[(size_t) ch].fill(0.0f);
        overlap[(size_t) ch].fill(0.0f);
        ready[(size_t) ch].fill(0.0f);
    }
    smoothedGain.fill(1.0f);
    hopPosition = 0;
    reductionNow = 0.0f;
}

EffectPlugin::Display NoiseReductionEffect::getDisplay() const
{
    return { "Reduction", juce::jlimit(0.0f, 1.0f, reductionNow.load(std::memory_order_relaxed) / 24.0f) };
}

void NoiseReductionEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || fft == nullptr)
        return;
    juce::ScopedNoDenormals noDenormals;
    auto& b = *fc.destBuffer;
    float* io[2] { b.getWritePointer(0, fc.bufferStartSample),
                   b.getNumChannels() > 1 ? b.getWritePointer(1, fc.bufferStartSample) : nullptr };

    for (int i = 0; i < fc.bufferNumSamples; ++i)
    {
        // A mono buffer goes through the left side; the right side then hears the same.
        const float l = io[0][i], r = io[1] != nullptr ? io[1][i] : l;
        input[0][(size_t) (kFftSize - kHop + hopPosition)] = l;
        input[1][(size_t) (kFftSize - kHop + hopPosition)] = r;
        io[0][i] = ready[0][(size_t) hopPosition];
        if (io[1] != nullptr)
            io[1][i] = ready[1][(size_t) hopPosition];
        if (++hopPosition == kHop)
        {
            processFrame();
            hopPosition = 0;
        }
    }
}

void NoiseReductionEffect::processFrame()
{
    // Into the spectrum.
    float total = 0.0f;
    for (size_t ch = 0; ch < 2; ++ch)
    {
        auto& s = spectrum[ch];
        for (size_t n = 0; n < (size_t) kFftSize; ++n)
            s[n] = input[ch][n] * window[n];
        std::fill(s.begin() + kFftSize, s.end(), 0.0f);
        fft->performRealOnlyForwardTransform(s.data(), true);
        std::copy(input[ch].begin() + kHop, input[ch].end(), input[ch].begin());
    }
    for (size_t k = 0; k < (size_t) kBins; ++k)
    {
        const auto& l = spectrum[0];
        const auto& r = spectrum[1];
        power[k] = 0.5f * (l[2 * k] * l[2 * k] + l[2 * k + 1] * l[2 * k + 1] + r[2 * k] * r[2 * k] + r[2 * k + 1] * r[2 * k + 1]);
        total += power[k];
    }

    // Learning: the average power of every frame that isn't silent.
    const bool isLearning = learning.load(std::memory_order_relaxed);
    if (isLearning)
    {
        if (learnRestart.exchange(false, std::memory_order_relaxed))
        {
            for (auto& v : learnSum)
                v.store(0.0f, std::memory_order_relaxed);
            learnFrames.store(0, std::memory_order_relaxed);
        }
        if (total > kSilentFramePower)
        {
            for (size_t k = 0; k < (size_t) kBins; ++k)
                learnSum[k].store(learnSum[k].load(std::memory_order_relaxed) + power[k], std::memory_order_relaxed);
            learnFrames.fetch_add(1, std::memory_order_relaxed);
        }
    }

    // The gains: power spectral subtraction, with the noise scaled up by Threshold, never
    // turned down further than Reduction, and let back up no faster than Release.
    const bool active = profileLoaded.load(std::memory_order_relaxed) && !isLearning;
    const float floorGain = juce::Decibels::decibelsToGain(-reduction->getCurrentValue());
    const float overSubtract = std::pow(10.0f, threshold->getCurrentValue() / 10.0f);
    const float releaseMs = release->getCurrentValue();
    const float fall = releaseMs <= 0.0f ? 0.0f : (float) std::exp(-(kHop / rate()) / (releaseMs / 1000.0));
    const bool listening = isOn(*listen);
    const bool showing = displayActive.load(std::memory_order_relaxed);
    float kept = 0.0f;
    for (size_t k = 0; k < (size_t) kBins; ++k)
    {
        float g = 1.0f;
        if (active)
        {
            // Judged on a bin and its neighbours, which steadies the noise's own flicker.
            const float around = 0.25f * (power[k > 0 ? k - 1 : k + 1] + 2.0f * power[k]
                                          + power[k + 1 < (size_t) kBins ? k + 1 : k - 1]);
            const float noise = overSubtract * profile[k].load(std::memory_order_relaxed);
            g = around > 0.0f ? std::sqrt(juce::jmax(0.0f, 1.0f - noise / around)) : 0.0f;
            g = juce::jmax(floorGain, g);
        }
        auto& sg = smoothedGain[k];
        sg = g >= sg ? g : g + fall * (sg - g);
        kept += power[k] * sg * sg;
        const float applied = listening ? 1.0f - sg : sg;
        for (auto& s : spectrum)
        {
            s[2 * k] *= applied;
            s[2 * k + 1] *= applied;
        }
        if (showing)
        {
            shownInput[k].store(power[k], std::memory_order_relaxed);
            shownGain[k].store(sg, std::memory_order_relaxed);
        }
    }
    reductionNow.store(total > kSilentFramePower && kept > 0.0f ? -10.0f * std::log10(kept / total) : 0.0f,
                       std::memory_order_relaxed);

    // Back to samples, overlapped and added. The sqrt-Hann windows, in and out, sum to 2 at
    // a quarter-frame hop.
    for (size_t ch = 0; ch < 2; ++ch)
    {
        auto& s = spectrum[ch];
        fft->performRealOnlyInverseTransform(s.data());
        auto& o = overlap[ch];
        for (size_t n = 0; n < (size_t) kFftSize; ++n)
            o[n] += 0.5f * s[n] * window[n];
        std::copy(o.begin(), o.begin() + kHop, ready[ch].begin());
        std::copy(o.begin() + kHop, o.end(), o.begin());
        std::fill(o.end() - kHop, o.end(), 0.0f);
    }
}
