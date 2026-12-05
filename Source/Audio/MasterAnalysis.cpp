#include "MasterAnalysis.h"
#include <tracktion_graph/tracktion_graph.h>

namespace
{
    constexpr float kAbsoluteGate = -70.0f;

    float loudness(double meanSquare)
    {
        return meanSquare > 1.0e-10 ? (float) (-0.691 + 10.0 * std::log10(meanSquare)) : MasterAnalysis::kSilence;
    }

    double meanSquareOf(float lufs) { return std::pow(10.0, (lufs + 0.691) / 10.0); }

    /** Passes the Main output on unchanged and lets a Tap listen to it. */
    class TapNode final : public te::graph::Node
    {
    public:
        TapNode(std::shared_ptr<MasterAnalysis> a, std::unique_ptr<te::graph::Node> in)
            : analysis(std::move(a)), input(std::move(in)), tap(*analysis)
        {
            setOptimisations({ te::graph::ClearBuffers::no, te::graph::AllocateAudioBuffer::yes });
        }

        te::graph::NodeProperties getNodeProperties() override
        {
            auto props = input->getNodeProperties();
            if (props.nodeID != 0)
                te::hash_combine(props.nodeID, (size_t) 0x4d61696e4c554653ull);   // "MainLUFS"
            return props;
        }

        std::vector<te::graph::Node*> getDirectInputNodes() override { return { input.get() }; }
        bool isReadyToProcess() override { return input->hasProcessed(); }
        void prepareToPlay(const te::graph::PlaybackInitialisationInfo& info) override { tap.prepare(info.sampleRate); }

        void process(ProcessContext& pc) override
        {
            auto source = input->getProcessedOutput();
            auto& out = pc.buffers.audio;
            choc::buffer::copy(out, source.audio);
            if (input->numOutputNodes == 1)
                pc.buffers.midi.swapWith(source.midi);
            else
                pc.buffers.midi.copyFrom(source.midi);

            const auto channels = (int) out.getNumChannels();
            const auto frames = (int) out.getNumFrames();
            if (channels == 0 || frames == 0)
                return;
            float* left = out.getChannel(0).data.data;
            float* right = channels > 1 ? out.getChannel(1).data.data : left;
            tap.process(left, right, frames);   // what the mix is
            if (channels > 1)
                tap.monitor(left, right, frames);   // what you hear
        }

    private:
        std::shared_ptr<MasterAnalysis> analysis;   // outlives this graph
        std::unique_ptr<te::graph::Node> input;
        MasterAnalysis::Tap tap;
    };
}

MasterAnalysis::MasterAnalysis()
{
    scope.reserve(kScopePoints);
}

void MasterAnalysis::tapMainOutput(te::EditPlaybackContext& context, std::shared_ptr<MasterAnalysis> shared)
{
    auto& devices = context.edit.engine.getDeviceManager();
    context.setInsertOptionalLastStageNodeForDeviceCallback(
        [analysis = std::move(shared), &devices](te::OutputDevice& device, const te::CreateNodeParams&,
                                                   std::unique_ptr<te::graph::Node> node) -> std::unique_ptr<te::graph::Node>
        {
            if (node == nullptr || device.getDeviceID() != devices.getDefaultWaveOutDeviceID())
                return node;
            return std::make_unique<TapNode>(analysis, std::move(node));
        });
}

//==============================================================================
void MasterAnalysis::Tap::prepare(double sampleRate)
{
    // BS.1770's K-weighting, worked out for this sample rate (the published coefficients are
    // for 48 kHz): a high shelf for the head, then a high-pass that ignores the deep bass.
    const double pi = juce::MathConstants<double>::pi;
    {
        const double f0 = 1681.974450955533, gainDb = 3.999843853973347, q = 0.7071752369554196;
        const double k = std::tan(pi * f0 / sampleRate);
        const double vh = std::pow(10.0, gainDb / 20.0), vb = std::pow(vh, 0.4996667741545416);
        const double a0 = 1.0 + k / q + k * k;
        for (auto& f : shelf)
            f = { (vh + vb * k / q + k * k) / a0, 2.0 * (k * k - vh) / a0, (vh - vb * k / q + k * k) / a0,
                  2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
    }
    {
        const double f0 = 38.13547087602444, q = 0.5003270373238773;
        const double k = std::tan(pi * f0 / sampleRate);
        const double a0 = 1.0 + k / q + k * k;
        for (auto& f : highPass)
            f = { 1.0, -2.0, 1.0, 2.0 * (k * k - 1.0) / a0, (1.0 - k / q + k * k) / a0 };
    }
    blockLength = juce::jmax(1, juce::roundToInt(sampleRate * 0.1));
    scopeStep = juce::jmax(1, juce::roundToInt(sampleRate / 12000.0));
    monoStep = (float) (1.0 / juce::jmax(1.0, sampleRate * 0.01));   // 10 ms between stereo and mono
    mono = analysis.isMonoAudition() ? 1.0f : 0.0f;
    filled = scopeCount = 0;
    weightedL = weightedR = ll = rr = lr = 0;
    peak = 0;
}

void MasterAnalysis::Tap::process(const float* left, const float* right, int numSamples)
{
    for (int i = 0; i < numSamples; ++i)
    {
        const double l = left[i], r = right[i];
        const double kl = highPass[0].process(shelf[0].process(l));
        const double kr = highPass[1].process(shelf[1].process(r));
        weightedL += kl * kl;
        weightedR += kr * kr;
        ll += l * l;
        rr += r * r;
        lr += l * r;
        peak = juce::jmax(peak, std::abs(left[i]), std::abs(right[i]));

        if (++scopeCount >= scopeStep)
        {
            scopeCount = 0;
            analysis.pushScope(left[i], right[i]);
        }
        if (++filled >= blockLength)
        {
            const double n = filled;
            analysis.push({ (weightedL + weightedR) / n, ll / n, rr / n, lr / n, peak });
            filled = 0;
            weightedL = weightedR = ll = rr = lr = 0;
            peak = 0;
        }
    }
}

void MasterAnalysis::Tap::monitor(float* left, float* right, int numSamples)
{
    const float target = analysis.isMonoAudition() ? 1.0f : 0.0f;
    if (juce::exactlyEqual(mono, 0.0f) && juce::exactlyEqual(target, 0.0f))
        return;
    for (int i = 0; i < numSamples; ++i)
    {
        if (!juce::exactlyEqual(mono, target))
            mono = target > mono ? juce::jmin(target, mono + monoStep) : juce::jmax(target, mono - monoStep);
        const float l = left[i], r = right[i], sum = 0.5f * (l + r);
        left[i] = l + mono * (sum - l);
        right[i] = r + mono * (sum - r);
    }
}

void MasterAnalysis::push(const Block& block)
{
    const auto slot = blockFifo.write(1);
    if (slot.blockSize1 > 0)
        blockData[(size_t) slot.startIndex1] = block;
}

void MasterAnalysis::pushScope(float left, float right)
{
    const auto slot = scopeFifo.write(1);
    if (slot.blockSize1 > 0)
        scopeData[(size_t) slot.startIndex1] = { left, right };
}

//==============================================================================
void MasterAnalysis::update(bool integrate)
{
    blockFifo.read(blockFifo.getNumReady()).forEach([&](int i) { addBlock(blockData[(size_t) i], integrate); });

    // Keep the newest points for the scope.
    const int ready = scopeFifo.getNumReady();
    const int skip = juce::jmax(0, ready - (int) kScopePoints);
    scopeFifo.read(skip);   // dropped
    const int incoming = ready - skip;
    const auto overflow = scope.size() + (size_t) incoming > kScopePoints ? scope.size() + (size_t) incoming - kScopePoints : 0;
    scope.erase(scope.begin(), scope.begin() + (std::ptrdiff_t) juce::jmin(overflow, scope.size()));
    scopeFifo.read(incoming).forEach([&](int i) { scope.push_back(scopeData[(size_t) i]); });
}

void MasterAnalysis::addBlock(const Block& block, bool integrate)
{
    history[(size_t) historyNext] = block;
    historyNext = (historyNext + 1) % kHistory;
    historyCount = juce::jmin(historyCount + 1, kHistory);

    const auto meanOfLast = [&](int count, auto member)
    {
        double sum = 0;
        for (int i = 1; i <= count; ++i)
            sum += history[(size_t) ((historyNext - i + kHistory) % kHistory)].*member;
        return sum / count;
    };

    // Until there's 400 ms (or 3 s) of signal, average what there is.
    const float m = loudness(meanOfLast(juce::jmin(4, historyCount), &Block::weighted));
    momentary = m;
    shortTerm = loudness(meanOfLast(historyCount, &Block::weighted));
    peakDb = juce::jmax(peakDb, block.peak > 0.0f ? juce::Decibels::gainToDecibels(block.peak, kSilence) : kSilence);

    const double sll = meanOfLast(juce::jmin(3, historyCount), &Block::ll);
    const double srr = meanOfLast(juce::jmin(3, historyCount), &Block::rr);
    const double slr = meanOfLast(juce::jmin(3, historyCount), &Block::lr);
    if (sll > 1.0e-8 && srr > 1.0e-8)
        correlation = (float) juce::jlimit(-1.0, 1.0, slr / std::sqrt(sll * srr));
    else if (sll > 1.0e-8 || srr > 1.0e-8)
        correlation = 0.0f;   // one side only
    else
        correlation.reset();

    // Gating blocks are 400 ms long and overlap by 75%: one ends with every 100 ms block.
    if (integrate && historyCount >= 4 && m > kAbsoluteGate)
    {
        const int bin = juce::jlimit(0, kBins - 1, (int) ((m - kAbsoluteGate) * 10.0f));
        ++gated[(size_t) bin];
        integrated = computeIntegrated();
    }
}

float MasterAnalysis::computeIntegrated() const
{
    const auto binLoudness = [](int bin) { return kAbsoluteGate + ((float) bin + 0.5f) * 0.1f; };
    const auto meanAbove = [&](int firstBin)
    {
        double sum = 0;
        long count = 0;
        for (int b = juce::jmax(0, firstBin); b < kBins; ++b)
        {
            sum += gated[(size_t) b] * meanSquareOf(binLoudness(b));
            count += gated[(size_t) b];
        }
        return count > 0 ? sum / (double) count : 0.0;
    };

    const double ungated = meanAbove(0);
    if (ungated <= 0)
        return kSilence;
    const float relativeGate = loudness(ungated) - 10.0f;
    return loudness(meanAbove((int) std::ceil((relativeGate - kAbsoluteGate) * 10.0f - 0.5f)));
}

void MasterAnalysis::reset()
{
    gated.fill(0);
    integrated = kSilence;
    peakDb = kSilence;
}
