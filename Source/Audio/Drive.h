#pragma once

#include "Effects.h"
#include <juce_dsp/juce_dsp.h>

/**
    Overdrive, distortion and fuzz with pre-clipping filtering, output EQ and optional
    cabinets. The clipping runs at 4x the sample rate to reduce aliasing.
*/
class DriveEffect : public EffectPlugin
{
public:
    explicit DriveEffect(te::PluginCreationInfo);
    ~DriveEffect() override;

    static const char* getPluginName() { return "Drive"; }
    static const char* xmlTypeName;
    juce::String getName() const override { return getPluginName(); }
    juce::String getPluginType() override { return xmlTypeName; }
    juce::String getSelectableDescription() override { return getPluginName(); }
    BusLayout getBusses() const override { return BusLayout::singleStereoInOut(); }
    int getNumOutputChannelsGivenInputs(int) override { return 2; }
    double getLatencySeconds() override { return latencySamples / sampleRate; }

    void initialise(const te::PluginInitialisationInfo&) override;
    void deinitialise() override {}
    void reset() override;
    void applyToBuffer(const te::PluginRenderContext&) override;
    bool isControlActive(const te::AutomatableParameter&) const override;
    std::vector<FileSlot> getFileSlots() override;
    void getFileReferences(std::vector<FileReference>&) override;
    void restorePluginStateFromValueTree(const juce::ValueTree&) override;
    void fileReferenceChanged(const juce::Identifier&) override { applyImpulseResponse(); }

    // Model and cabinet values are stored in projects and automation. Append new choices.
    enum Model { Overdrive, Distortion, Fuzz, Tube, GreenOverdrive, GoldOverdrive,
                 RatDistortion, OrangeDistortion, PiFuzz, GermaniumFuzz, NumModels };
    enum Cab { NoCab, OpenCombo, TwinCombo, ClosedStack, BassCab, ImpulseResponse, FirstFactoryCab };
    static juce::StringArray modelNames();
    static juce::StringArray cabNames();

    /** The clipping curve applied to the driven signal. */
    static float shape(Model, float x, float bias);

    /** Loads an impulse response WAV (copied into the project) and switches the cab to it. */
    bool loadImpulseResponse(const juce::File&, juce::String& error);
    juce::File getImpulseResponse() const { return getFileProperty(irProperty); }

    te::AutomatableParameter *model, *drive, *bias, *tone, *cab, *level, *mix;
    te::AutomatableParameter *tight, *bass, *mids, *treble;

private:
    void applyImpulseResponse();
    void submitPendingImpulse(double rate);
    void updateCab(int cabType);

    static inline const juce::Identifier irProperty { "impulseResponse" };

    std::unique_ptr<juce::dsp::Oversampling<float>> oversampling;
    juce::dsp::Convolution convolution { juce::dsp::Convolution::NonUniform { 256 } };
    juce::dsp::ConvolutionMessageQueue factoryCabQueue;
    std::vector<std::unique_ptr<juce::dsp::Convolution>> factoryCabs;
    juce::AudioBuffer<float> dry, work, lows;   // allocated in initialise, never on the audio thread
    int latencySamples = 0, maxBlock = 512, dryPos = 0;
    EffectSvf preHigh[2], toneLow[2][2], dcBlock[2];
    EffectSvf inputCut[2], clipLow[2], outputMid[2];
    juce::dsp::FirstOrderTPTFilter<float> toneBass, toneTreble, outputBass, outputTreble;
    Model modelNow = NumModels;
    static constexpr int kCabStages = 6;
    juce::dsp::IIR::Filter<float> cabFilters[2][kCabStages];
    int cabNow = -1;
    struct ImpulseRequest
    {
        juce::SpinLock lock;
        juce::AudioBuffer<float> pending;
        double rate = 48000.0;
        bool wire = true;
        std::atomic<unsigned> generation { 0 };
    };
    std::shared_ptr<ImpulseRequest> impulse = std::make_shared<ImpulseRequest>();
    juce::dsp::IIR::Coefficients<float>::Ptr cabinetCoefficients[BassCab][kCabStages];
    bool convolutionReady = false;
};
