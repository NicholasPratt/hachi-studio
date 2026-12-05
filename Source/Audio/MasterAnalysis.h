#pragma once

#include <tracktion_engine/tracktion_engine.h>
#include <array>
#include <atomic>
#include <memory>
#include <optional>
#include <vector>

namespace te = tracktion;

/**
    Loudness and stereo analysis of what the Main output plays, and mono audition.

    A Tap, on the audio thread, K-weights the signal (ITU-R BS.1770) and hands on one summary
    for each 100 ms, plus a thinned-out stream of sample pairs for the vectorscope. update(),
    on the message thread, turns them into momentary (400 ms), short-term (3 s) and gated
    integrated loudness in LUFS, the highest sample peak, and the stereo correlation.

    Mono audition sums what you hear to mono after it has been measured. It is for listening
    only: bounces and exports don't go through the tap.
*/
class MasterAnalysis
{
public:
    MasterAnalysis();

    /** The audio-thread half. Each playback graph has its own, so a graph that is being
        replaced never shares filter state with the new one. */
    class Tap
    {
    public:
        explicit Tap(MasterAnalysis& owner) : analysis(owner) {}
        void prepare(double sampleRate);
        /** right may be the same as left for a mono signal. */
        void process(const float* left, const float* right, int numSamples);
        /** Mono audition: fades between stereo and (L + R) / 2 on both sides, in place. */
        void monitor(float* left, float* right, int numSamples);

    private:
        struct Biquad
        {
            double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
            double process(double x)
            {
                const double y = b0 * x + z1;
                z1 = b1 * x - a1 * y + z2;
                z2 = b2 * x - a2 * y;
                return y;
            }
        };
        MasterAnalysis& analysis;
        std::array<Biquad, 2> shelf, highPass;   // per channel
        int blockLength = 4800, filled = 0, scopeStep = 4, scopeCount = 0;
        double weightedL = 0, weightedR = 0, ll = 0, rr = 0, lr = 0;
        float peak = 0;
        float mono = 0, monoStep = 0.002f;   // 0 stereo .. 1 mono, and how far it moves each sample
    };

    /** Collects what the taps have measured. Call it regularly from the message thread.
        Integrated loudness only counts while integrate is true (the song is playing). */
    void update(bool integrate);
    /** Starts the integrated loudness and the peak again. */
    void reset();

    void setMonoAudition(bool on) { monoAudition = on; }
    bool isMonoAudition() const { return monoAudition; }

    static constexpr float kSilence = -100.0f;   // the loudness of nothing, in LUFS
    float getMomentary() const { return momentary; }
    float getShortTerm() const { return shortTerm; }
    /** Gated integrated loudness, or kSilence until something has been measured. */
    float getIntegrated() const { return integrated; }
    /** The highest sample peak since reset(), in dBFS. */
    float getPeakDb() const { return peakDb; }
    /** -1 (out of phase) .. +1 (mono); nothing while it is silent. */
    std::optional<float> getCorrelation() const { return correlation; }

    struct Point { float left, right; };
    /** The latest sample pairs, oldest first. */
    const std::vector<Point>& getScope() const { return scope; }

    /** Puts a tap on the default output of the context's playback graph, after everything
        else, the next time the graph is built. */
    static void tapMainOutput(te::EditPlaybackContext&, std::shared_ptr<MasterAnalysis>);

private:
    struct Block { double weighted = 0, ll = 0, rr = 0, lr = 0; float peak = 0; };

    void push(const Block&);
    void pushScope(float left, float right);
    void addBlock(const Block&, bool integrate);
    float computeIntegrated() const;

    std::atomic<bool> monoAudition { false };

    // Audio thread -> message thread.
    juce::AbstractFifo blockFifo { 128 };
    std::array<Block, 128> blockData;
    juce::AbstractFifo scopeFifo { 8192 };
    std::array<Point, 8192> scopeData;

    // Message thread.
    static constexpr int kHistory = 30;   // 3 s of 100 ms blocks
    std::array<Block, kHistory> history {};
    int historyCount = 0, historyNext = 0;
    // 400 ms gating blocks above -70 LUFS, by loudness in 0.1 LU steps from -70.
    static constexpr int kBins = 800;
    std::array<int, kBins> gated {};
    float momentary = kSilence, shortTerm = kSilence, integrated = kSilence, peakDb = kSilence;
    std::optional<float> correlation;
    std::vector<Point> scope;
    static constexpr size_t kScopePoints = 1200;
};
