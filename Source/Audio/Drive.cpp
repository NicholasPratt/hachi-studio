#include "Drive.h"
#include <NaveCabinetIRs.h>

namespace
{
    juce::String dbText(float v) { return juce::String(v, 1) + " dB"; }
    juce::String percentText(float v) { return juce::String(juce::roundToInt(v * 100.0f)) + "%"; }

    struct DriveVoice
    {
        const char* name;
        double inputHz;
        float cleanLows;
        double darkHz, brightHz; // Tilt stacks use these as the low-pass and high-pass corners.
        double clippingLowPassHz = 0.0;
        bool tiltStack = false;
    };

    constexpr DriveVoice voices[] {
        { "Overdrive",    700, 0.50f, 1200, 12000 },
        { "Distortion",   150, 0.00f, 1200, 12000 },
        { "Fuzz",          20, 0.00f, 1200, 12000 },
        { "Tube",          20, 0.00f, 1200, 12000 },
        { "Green OD",     720, 0.35f,  500,  5500 },
        { "Gold OD",       55, 0.00f, 1100, 11000 },
        { "Rat Dist",     135, 0.00f,  450,  9500, 5500 },
        { "Orange Dist",  230, 0.00f,  250,  1050, 4400, true },
        { "Pi Fuzz",       75, 0.00f,  420,  1600, 1400, true },
        { "Germanium Fuzz", 35, 0.00f, 800,  6500 },
    };
    static_assert(std::size(voices) == DriveEffect::NumModels);

    using Coefs = juce::dsp::IIR::Coefficients<float>;

    struct FactoryCab
    {
        const char* name;
        const char* wav;
        int size;
    };

    const FactoryCab factoryCabData[] {
        { "Nave 1x12 Combo",        NaveCabinetIRs::modelled_1x12_combo_cone_wav,   NaveCabinetIRs::modelled_1x12_combo_cone_wavSize },
        { "Nave 2x12 Alnico",       NaveCabinetIRs::modelled_2x12_alnico_cone_wav,  NaveCabinetIRs::modelled_2x12_alnico_cone_wavSize },
        { "Nave 4x12 Ceramic Cone", NaveCabinetIRs::modelled_4x12_ceramic_cone_wav, NaveCabinetIRs::modelled_4x12_ceramic_cone_wavSize },
        { "Nave 4x12 Ceramic Edge", NaveCabinetIRs::modelled_4x12_ceramic_edge_wav, NaveCabinetIRs::modelled_4x12_ceramic_edge_wavSize },
        { "Nave 4x12 Room 1m",      NaveCabinetIRs::modelled_4x12_ceramic_room_wav, NaveCabinetIRs::modelled_4x12_ceramic_room_wavSize },
        { "Nave 1x15 Vintage Bass", NaveCabinetIRs::modelled_1x15_vintage_wav,      NaveCabinetIRs::modelled_1x15_vintage_wavSize },
        { "Nave 4x10 Horn Bass",    NaveCabinetIRs::modelled_4x10_horn_wav,         NaveCabinetIRs::modelled_4x10_horn_wavSize },
        { "Nave 8x10 Cone Bass",    NaveCabinetIRs::modelled_8x10_cone_wav,         NaveCabinetIRs::modelled_8x10_cone_wavSize },
        { "Nave 8x10 Edge Bass",    NaveCabinetIRs::modelled_8x10_edge_wav,         NaveCabinetIRs::modelled_8x10_edge_wavSize },
    };

    /** One cabinet: a few filters that give its low thump, scoop, presence and top roll-off. */
    struct CabStage { enum Kind { HighPass, LowPass, Peak } kind; float hz, q, db; };

    std::vector<CabStage> cabStages(int cab)
    {
        using K = CabStage::Kind;
        switch (cab)
        {
            case DriveEffect::OpenCombo:   // open back 1x12: loose lows, bright
                return { { K::HighPass, 75, 0.7f, 0 }, { K::Peak, 120, 1.0f, 3 }, { K::Peak, 500, 0.9f, -3 },
                         { K::Peak, 2200, 1.5f, 4 }, { K::LowPass, 5500, 0.7f, 0 }, { K::LowPass, 5500, 0.7f, 0 } };
            case DriveEffect::TwinCombo:   // 2x12: fuller, smoother top
                return { { K::HighPass, 70, 0.8f, 0 }, { K::Peak, 110, 1.0f, 2 }, { K::Peak, 1800, 1.2f, 3 },
                         { K::Peak, 3500, 2.0f, -2 }, { K::LowPass, 5000, 0.7f, 0 }, { K::LowPass, 5000, 0.7f, 0 } };
            case DriveEffect::ClosedStack: // closed back 4x12: tight thump, scooped, presence peak
                return { { K::HighPass, 85, 1.1f, 0 }, { K::Peak, 100, 1.0f, 4 }, { K::Peak, 400, 0.8f, -4 },
                         { K::Peak, 2500, 1.2f, 5 }, { K::LowPass, 4500, 0.7f, 0 }, { K::LowPass, 4500, 0.7f, 0 } };
            case DriveEffect::BassCab:     // 1x15: deep, dark
                return { { K::HighPass, 40, 0.7f, 0 }, { K::Peak, 80, 1.0f, 3 }, { K::Peak, 800, 0.9f, -3 },
                         { K::Peak, 1600, 1.5f, 2 }, { K::LowPass, 3000, 0.7f, 0 }, { K::LowPass, 3000, 0.7f, 0 } };
            default:
                return {};
        }
    }
}

const char* DriveEffect::xmlTypeName = "hachiDrive";

juce::StringArray DriveEffect::modelNames()
{
    juce::StringArray names;
    for (const auto& voice : voices)
        names.add(voice.name);
    return names;
}

juce::StringArray DriveEffect::cabNames()
{
    juce::StringArray names { "Off", "1x12 Open", "2x12", "4x12", "1x15 Bass", "IR File" };
    names.addArray(CabinetSim::factoryNames());
    return names;
}

DriveEffect::DriveEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    model = addChoice("model", "Model", modelNames(), Overdrive, "Drive", 2);
    drive = addKnob("drive", "Drive", { 0.0f, 48.0f, 0.1f }, 18.0f, dbText, "Drive");
    bias  = addKnob("bias", "Bias", { -1.0f, 1.0f, 0.01f }, 0.2f, [](float v) { return juce::String(v, 2); }, "Drive");
    tone  = addKnob("tone", "Tone", { 0.0f, 1.0f, 0.01f }, 0.5f, percentText, "Drive");
    tight = addKnob("tight", "Tight", { 0.0f, 800.0f, 1.0f, 0.5f }, 0.0f,
                    [](float hz) { return hz == 0.0f ? juce::String("Off") : juce::String(juce::roundToInt(hz)) + " Hz"; }, "Drive");
    bass   = addKnob("bass", "Bass", { -12.0f, 12.0f, 0.1f }, 0.0f, dbText, "EQ");
    mids   = addKnob("mids", "Mid", { -12.0f, 12.0f, 0.1f }, 0.0f, dbText, "EQ");
    treble = addKnob("treble", "Treble", { -12.0f, 12.0f, 0.1f }, 0.0f, dbText, "EQ");
    cab   = addChoice("cab", "Cabinet", cabNames(), ClosedStack, "Cabinet", 2);
    level = addKnob("level", "Level", { -36.0f, 12.0f, 0.1f }, -12.0f, dbText, "Output");
    mix   = addKnob("mix", "Mix", { 0.0f, 1.0f, 0.01f }, 1.0f, percentText, "Output");
    applyImpulseResponse();
}

DriveEffect::~DriveEffect() { notifyListenersOfDeletion(); }

bool DriveEffect::isControlActive(const te::AutomatableParameter& p) const
{
    const int m = choiceOf(*model);
    return &p != bias || m == Fuzz || m == Tube || m == GermaniumFuzz;
}

float DriveEffect::shape(Model m, float x, float b)
{
    switch (m)
    {
        case Overdrive:   // soft and symmetric, like a pair of diodes in a feedback loop
            return std::tanh(x);
        case Distortion:  // harder: diodes to ground, flat-topped
        {
            const float y = x / std::pow(1.0f + std::pow(std::abs(x), 2.5f), 0.4f);
            return juce::jlimit(-1.0f, 1.0f, y);
        }
        case Fuzz:        // a starved transistor: lopsided, square, with a bias that sputters
        {
            const float offset = b * 0.6f;
            const float y = std::tanh(2.0f * (x + offset)) - std::tanh(2.0f * offset);
            return juce::jlimit(-1.0f, 1.0f, y > 0.0f ? y : y * (1.0f - 0.5f * std::abs(b)));
        }
        case Tube:        // a triode: rounds the top more than the bottom, so even harmonics
        {
            const float v = x + b * 0.3f;
            const float y = v >= 0.0f ? std::tanh(v) : (std::exp(v) - 1.0f) * 0.9f;
            const float zero = b * 0.3f >= 0.0f ? std::tanh(b * 0.3f) : (std::exp(b * 0.3f) - 1.0f) * 0.9f;
            return y - zero;
        }
        case GreenOverdrive:
            return 0.78f * std::tanh(x / 0.78f) + 0.16f * x / (1.0f + std::abs(x));
        case GoldOverdrive:
            return 0.75f * std::atan(x * 1.6f);
        case RatDistortion:
            return juce::jlimit(-0.82f, 0.82f, x);
        case OrangeDistortion:
            return juce::jlimit(-0.68f, 0.68f, x * (1.0f + 0.2f * std::tanh(x)));
        case PiFuzz:
            return std::tanh(x);
        case GermaniumFuzz:
        {
            const float rail = x < 0.0f ? 0.65f - 0.22f * b : 0.95f + 0.28f * b;
            const float driven = x * (x < 0.0f ? 2.4f : 1.35f);
            return juce::jlimit(-rail, rail, driven / (1.0f + 0.45f * std::abs(driven)));
        }
        case NumModels:
            break;
    }
    return x;
}

void DriveEffect::initialise(const te::PluginInitialisationInfo& info)
{
    maxBlock = juce::jmax(512, info.blockSizeSamples);
    oversampling = std::make_unique<juce::dsp::Oversampling<float>>(2, 2, juce::dsp::Oversampling<float>::filterHalfBandPolyphaseIIR, true);
    oversampling->initProcessing((size_t) maxBlock);
    latencySamples = juce::roundToInt(oversampling->getLatencyInSamples());
    dry.setSize(2, latencySamples + maxBlock + 1);
    work.setSize(2, maxBlock);
    lows.setSize(2, maxBlock);
    const juce::dsp::ProcessSpec spec { info.sampleRate, (juce::uint32) maxBlock, 2 };
    toneBass.setType(juce::dsp::FirstOrderTPTFilterType::lowpass);
    toneTreble.setType(juce::dsp::FirstOrderTPTFilterType::highpass);
    toneBass.prepare(spec);
    toneTreble.prepare(spec);
    outputBass.setType(juce::dsp::FirstOrderTPTFilterType::lowpass);
    outputTreble.setType(juce::dsp::FirstOrderTPTFilterType::highpass);
    outputBass.prepare(spec);
    outputTreble.prepare(spec);
    outputBass.setCutoffFrequency((float) juce::jmin(180.0, info.sampleRate * 0.49));
    outputTreble.setCutoffFrequency((float) juce::jmin(3200.0, info.sampleRate * 0.49));
    submitPendingImpulse(info.sampleRate);
    convolution.prepare(spec);
    cabinet.prepare(info.sampleRate, maxBlock);
    convolutionReady = true;
    reset();
}

void DriveEffect::reset()
{
    if (oversampling != nullptr)
        oversampling->reset();
    convolution.reset();
    cabinet.reset();
    dry.clear();
    toneBass.reset();
    toneTreble.reset();
    outputBass.reset();
    outputTreble.reset();
    modelNow = NumModels;
    for (int ch = 0; ch < 2; ++ch)
    {
        preHigh[ch].reset();
        dcBlock[ch].reset();
        toneLow[ch][0].reset();
        toneLow[ch][1].reset();
        inputCut[ch].reset();
        clipLow[ch].reset();
        outputMid[ch].reset();
    }
}

void DriveEffect::submitPendingImpulse(double rate)
{
    const juce::SpinLock::ScopedTryLockType lock(impulse->lock);
    if (!lock.isLocked() || impulse->pending.getNumSamples() == 0)
        return;

    const bool stereoImpulse = impulse->pending.getNumChannels() > 1;
    convolution.loadImpulseResponse(std::move(impulse->pending), impulse->wire ? rate : impulse->rate,
        stereoImpulse ? juce::dsp::Convolution::Stereo::yes : juce::dsp::Convolution::Stereo::no,
        impulse->wire ? juce::dsp::Convolution::Trim::no : juce::dsp::Convolution::Trim::yes,
        impulse->wire ? juce::dsp::Convolution::Normalise::no : juce::dsp::Convolution::Normalise::yes);
}

void DriveEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0 || oversampling == nullptr)
        return;
    juce::ScopedNoDenormals noDenormals;
    auto& b = *fc.destBuffer;
    const bool stereo = b.getNumChannels() > 1;

    const auto m = static_cast<Model>(juce::jlimit(0, (int) NumModels - 1, choiceOf(*model)));
    const auto& voice = voices[m];
    const float driveDb = drive->getCurrentValue();
    const float gain = juce::Decibels::decibelsToGain(driveDb);
    const float bi = bias->getCurrentValue();
    const float out = juce::Decibels::decibelsToGain(level->getCurrentValue());
    const float wet = pedalOn() ? mix->getCurrentValue() : 0.f, dryGain = 1.0f - wet;
    const int cabType = juce::jlimit((int) NoCab, (int) ImpulseResponse + CabinetSim::numFactoryCabs(), choiceOf(*cab));
    if (cabType == ImpulseResponse)
        submitPendingImpulse(sampleRate);
    juce::dsp::Convolution* ir = convolutionReady && convolution.getCurrentIRSize() > 0 ? &convolution : nullptr;
    if (m != modelNow)
    {
        modelNow = m;
        toneBass.reset();
        toneTreble.reset();
        for (auto& filter : clipLow)
            filter.reset();
    }

    const float tonePosition = tone->getCurrentValue();
    const double toneHz = voice.darkHz * std::pow(voice.brightHz / voice.darkHz, (double) tonePosition);
    if (voice.tiltStack)
    {
        toneBass.setCutoffFrequency((float) juce::jmin(voice.darkHz, sampleRate * 0.49));
        toneTreble.setCutoffFrequency((float) juce::jmin(voice.brightHz, sampleRate * 0.49));
    }
    const float tightHz = tight->getCurrentValue();
    const float bassGain = juce::Decibels::decibelsToGain(bass->getCurrentValue()) - 1.0f;
    const float midGain = juce::Decibels::decibelsToGain(mids->getCurrentValue()) - 1.0f;
    const float trebleGain = juce::Decibels::decibelsToGain(treble->getCurrentValue()) - 1.0f;
    const float goldClean = juce::jmap(driveDb, 0.0f, 48.0f, 0.75f, 0.1f);
    for (int ch = 0; ch < 2; ++ch)
    {
        inputCut[ch].set(sampleRate, tightHz, 0.707);
        preHigh[ch].set(sampleRate, voice.inputHz, 0.5);
        if (voice.clippingLowPassHz > 0.0)
            clipLow[ch].set(sampleRate * (double) oversampling->getOversamplingFactor(), voice.clippingLowPassHz, 0.707);
        dcBlock[ch].set(sampleRate, 10.0, 0.5);
        toneLow[ch][0].set(sampleRate, toneHz, 0.707);
        toneLow[ch][1].set(sampleRate, toneHz, 0.707);
        outputMid[ch].set(sampleRate, 850.0, 0.85);
    }

    const int dryLength = dry.getNumSamples();
    for (int start = 0; start < fc.bufferNumSamples; start += maxBlock)
    {
        const int n = juce::jmin(maxBlock, fc.bufferNumSamples - start);
        float* io[2] = { b.getWritePointer(0, fc.bufferStartSample + start),
                         b.getWritePointer(stereo ? 1 : 0, fc.bufferStartSample + start) };

        for (int ch = 0; ch < 2; ++ch)
            work.copyFrom(ch, 0, io[ch], n);

        // Split off the clean lows for the overdrives that preserve them.
        for (int ch = 0; ch < 2; ++ch)
            for (int i = 0; i < n; ++i)
            {
                const float input = work.getSample(ch, i);
                const float cut = inputCut[ch].process(input, EffectSvf::HighPass);
                const float x = tightHz > 0.0f ? cut : input;
                const float high = preHigh[ch].process(x, EffectSvf::HighPass);
                lows.setSample(ch, i, (x - high) * voice.cleanLows);
                work.setSample(ch, i, high);
            }

        auto block = juce::dsp::AudioBlock<float>(work).getSubBlock(0, (size_t) n);
        auto up = oversampling->processSamplesUp(block);
        for (size_t ch = 0; ch < up.getNumChannels(); ++ch)
        {
            float* d = up.getChannelPointer(ch);
            for (size_t i = 0; i < up.getNumSamples(); ++i)
            {
                const float input = d[i];
                float driven = input * gain;
                if (m == PiFuzz)
                    driven = 2.4f * clipLow[ch].process(std::tanh(0.65f * driven), EffectSvf::LowPass);
                else if (voice.clippingLowPassHz > 0.0)
                    driven = clipLow[ch].process(driven, EffectSvf::LowPass);

                const float clipped = shape(m, driven, bi);
                d[i] = m == GoldOverdrive ? goldClean * input + (1.0f - goldClean) * clipped : clipped;
            }
        }
        oversampling->processSamplesDown(block);

        for (int ch = 0; ch < 2; ++ch)
        {
            float* d = work.getWritePointer(ch);
            for (int i = 0; i < n; ++i)
            {
                float y = d[i] + lows.getSample(ch, i);
                y = dcBlock[ch].process(y, EffectSvf::HighPass);
                if (voice.tiltStack)
                {
                    const float dark = toneBass.processSample(ch, y);
                    const float bright = toneTreble.processSample(ch, y);
                    y = (1.0f - tonePosition) * dark + tonePosition * bright;
                }
                else
                {
                    y = toneLow[ch][0].process(y, EffectSvf::LowPass);
                    if (m <= Tube)
                        y = toneLow[ch][1].process(y, EffectSvf::LowPass);
                }

                // Each band adds a filtered copy and passes through at 0 dB.
                y += bassGain * outputBass.processSample(ch, y);
                y += midGain * outputMid[ch].process(y, EffectSvf::BandPass);
                d[i] = y + trebleGain * outputTreble.processSample(ch, y);
            }
        }

        cabinet.process(cabType, block, ir);

        // Mix with the input, delayed by the oversampling's latency.
        for (int ch = 0; ch < (stereo ? 2 : 1); ++ch)
        {
            float* line = dry.getWritePointer(ch);
            for (int i = 0; i < n; ++i)
            {
                const int pos = (dryPos + i) % dryLength;
                const int readPos = (pos - latencySamples + dryLength) % dryLength;
                line[pos] = io[ch][i];
                io[ch][i] = dryGain * line[readPos] + wet * out * work.getSample(ch, i);
            }
        }
        dryPos = (dryPos + n) % dryLength;
    }
}

bool DriveEffect::loadImpulseResponse(const juce::File& file, juce::String& error)
{
    if (file == juce::File())
    {
        edit.getUndoManager().beginNewTransaction("Clear impulse response");
        const juce::ScopedValueSetter<bool> loading(ignoreFileChanges, true);
        setFileProperty(irProperty, {});
        applyImpulseResponse();
        return true;
    }
    juce::AudioFormatManager formats;
    formats.registerBasicFormats();
    std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
    if (reader == nullptr)
    {
        error = "It isn't an audio file Hachi Studio can read.";
        return false;
    }
    if (reader->lengthInSamples > (juce::int64) (reader->sampleRate * 10.0))
    {
        error = "Impulse responses can be up to 10 seconds long.";
        return false;
    }
    edit.getUndoManager().beginNewTransaction("Load impulse response " + file.getFileName());
    const juce::ScopedValueSetter<bool> loading(ignoreFileChanges, true);
    setFileProperty(irProperty, adoptFile(file));
    cab->setParameter((float) ImpulseResponse, juce::sendNotification);
    applyImpulseResponse();
    return true;
}

void DriveEffect::applyImpulseResponse()
{
    const auto generation = ++impulse->generation;
    auto decode = [request = impulse, file = getImpulseResponse(), generation]
    {
        juce::AudioBuffer<float> audio(1, 1);
        audio.setSample(0, 0, 1.0f);
        double rate = 48000.0;
        bool isWire = true;
        if (file.existsAsFile())
        {
            juce::AudioFormatManager formats;
            formats.registerBasicFormats();
            std::unique_ptr<juce::AudioFormatReader> reader(formats.createReaderFor(file));
            if (reader != nullptr && reader->lengthInSamples > 0
                && reader->lengthInSamples <= reader->sampleRate * 10.0)
            {
                juce::AudioBuffer<float> decoded(juce::jlimit(1, 2, (int) reader->numChannels),
                                                 (int) reader->lengthInSamples);
                if (reader->read(&decoded, 0, decoded.getNumSamples(), 0, true, decoded.getNumChannels() > 1))
                {
                    rate = reader->sampleRate;
                    isWire = false;
                    audio = std::move(decoded);
                }
            }
        }
        const juce::SpinLock::ScopedLockType lock(request->lock);
        if (request->generation.load() == generation)
        {
            request->pending = std::move(audio);
            request->rate = rate;
            request->wire = isWire;
        }
    };

    if (edit.getTransport().isPlaying())
    {
        static juce::ThreadPool decoder(1);
        decoder.addJob(std::move(decode));
    }
    else
    {
        decode();
    }
}

std::vector<EffectPlugin::FileSlot> DriveEffect::getFileSlots()
{
    FileSlot ir;
    ir.name = "Impulse Response";
    ir.row = "Cabinet";
    ir.wildcard = "*.wav;*.aif;*.aiff;*.flac";
    ir.get = [this] { return getImpulseResponse(); };
    ir.set = [this](const juce::File& f, juce::String& error) { return loadImpulseResponse(f, error); };
    return { ir };
}

void DriveEffect::getFileReferences(std::vector<FileReference>& refs)
{
    refs.push_back({ state, irProperty });
}

void DriveEffect::restorePluginStateFromValueTree(const juce::ValueTree& v)
{
    EffectPlugin::restorePluginStateFromValueTree(v);
    state.setProperty(irProperty, v[irProperty], nullptr);
    applyImpulseResponse();
}

//==============================================================================
CabinetSim::CabinetSim() = default;
CabinetSim::~CabinetSim() = default;

juce::StringArray CabinetSim::factoryNames()
{
    juce::StringArray names;
    for (const auto& factoryCab : factoryCabData)
        names.add(factoryCab.name);
    return names;
}

int CabinetSim::numFactoryCabs() { return (int) std::size(factoryCabData); }

void CabinetSim::prepare(double sampleRate, int maxBlock)
{
    const juce::dsp::ProcessSpec spec { sampleRate, (juce::uint32) maxBlock, 2 };
    // Prepare every factory response up front so cabinet automation can switch immediately.
    factory.clear();
    factory.reserve(std::size(factoryCabData));
    for (const auto& factoryCab : factoryCabData)
    {
        auto engine = std::make_unique<juce::dsp::Convolution>(juce::dsp::Convolution::NonUniform { 256 }, factoryQueue);
        engine->loadImpulseResponse(factoryCab.wav, (size_t) factoryCab.size,
                                    juce::dsp::Convolution::Stereo::no, juce::dsp::Convolution::Trim::no,
                                    0, juce::dsp::Convolution::Normalise::no);
        engine->prepare(spec);
        factory.push_back(std::move(engine));
    }
    for (int type = DriveEffect::OpenCombo; type <= DriveEffect::BassCab; ++type)
    {
        const auto stages = cabStages(type);
        for (int i = 0; i < kStages; ++i)
        {
            Coefs::Ptr c;
            if (i < (int) stages.size())
            {
                const auto& st = stages[(size_t) i];
                c = st.kind == CabStage::HighPass ? Coefs::makeHighPass(sampleRate, st.hz, st.q)
                  : st.kind == CabStage::LowPass  ? Coefs::makeLowPass(sampleRate, st.hz, st.q)
                                                  : Coefs::makePeakFilter(sampleRate, st.hz, st.q, juce::Decibels::decibelsToGain(st.db));
            }
            else
            {
                c = new Coefs(1.0f, 0.0f, 1.0f, 0.0f);   // a wire
            }
            coefficients[type - 1][i] = std::move(c);
        }
    }
    for (auto& channel : filters)
        for (auto& filter : channel)
        {
            filter.coefficients = coefficients[0][0];
            filter.prepare(spec);
        }
    now = -1;
    prepared = true;
}

void CabinetSim::reset()
{
    if (!prepared)
        return;
    if (now >= DriveEffect::FirstFactoryCab)
        factory[(size_t) (now - DriveEffect::FirstFactoryCab)]->reset();
    for (auto& channel : filters)
        for (auto& f : channel)
            f.reset();
}

void CabinetSim::select(int type)
{
    if (type == now)
        return;
    now = type;
    if (type >= DriveEffect::FirstFactoryCab)
    {
        factory[(size_t) (type - DriveEffect::FirstFactoryCab)]->reset();
        return;
    }
    if (type == DriveEffect::NoCab || type == DriveEffect::ImpulseResponse)
        return;
    for (int ch = 0; ch < 2; ++ch)
        for (int i = 0; i < kStages; ++i)
        {
            filters[ch][i].coefficients = coefficients[type - 1][i];
            filters[ch][i].reset();
        }
}

void CabinetSim::process(int type, juce::dsp::AudioBlock<float> block, juce::dsp::Convolution* userImpulse)
{
    if (!prepared)
        return;
    type = juce::jlimit((int) DriveEffect::NoCab, (int) DriveEffect::FirstFactoryCab + numFactoryCabs() - 1, type);
    select(type);
    juce::dsp::Convolution* ir = type >= DriveEffect::FirstFactoryCab ? factory[(size_t) (type - DriveEffect::FirstFactoryCab)].get()
                               : type == DriveEffect::ImpulseResponse ? userImpulse : nullptr;
    if (ir != nullptr)
    {
        ir->process(juce::dsp::ProcessContextReplacing<float>(block));
        return;
    }
    if (type <= DriveEffect::NoCab || type >= DriveEffect::ImpulseResponse)
        return;
    for (size_t ch = 0; ch < std::min((size_t) 2, block.getNumChannels()); ++ch)
    {
        float* d = block.getChannelPointer(ch);
        for (size_t i = 0; i < block.getNumSamples(); ++i)
        {
            float y = d[i];
            for (auto& f : filters[ch])
                y = f.processSample(y);
            d[i] = y;
        }
    }
}

//==============================================================================
const char* CabinetEffect::xmlTypeName = "hachiCabinet";

juce::StringArray CabinetEffect::choiceNames()
{
    juce::StringArray names { "Off", "1x12 Open", "2x12", "4x12", "1x15 Bass" };
    names.addArray(CabinetSim::factoryNames());
    return names;
}

int CabinetEffect::choiceFor(int driveCab)
{
    if (driveCab >= DriveEffect::NoCab && driveCab <= DriveEffect::BassCab)
        return driveCab;
    if (driveCab >= DriveEffect::FirstFactoryCab && driveCab < DriveEffect::FirstFactoryCab + CabinetSim::numFactoryCabs())
        return driveCab - 1;
    return -1;
}

int CabinetEffect::driveCabFor(int choice) { return choice <= DriveEffect::BassCab ? choice : choice + 1; }

CabinetEffect::CabinetEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    cab   = addChoice("cab", "Cabinet", choiceNames(), DriveEffect::ClosedStack, "Cabinet", 2);
    level = addKnob("level", "Level", { -24.0f, 12.0f, 0.1f }, 0.0f, dbText, "Cabinet");
}

CabinetEffect::~CabinetEffect() { notifyListenersOfDeletion(); }

void CabinetEffect::initialise(const te::PluginInitialisationInfo& info)
{
    cabinet.prepare(info.sampleRate, juce::jmax(512, info.blockSizeSamples));
    reset();
}

void CabinetEffect::reset() { cabinet.reset(); }

void CabinetEffect::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (restingAtZeroMix(pedalOn() ? 1.f : 0.f)) return;
    if (fc.destBuffer == nullptr || fc.bufferNumSamples == 0)
        return;
    const int type = driveCabFor(choiceOf(*cab));
    if (type == DriveEffect::NoCab)
        return;   // Off costs nothing
    juce::ScopedNoDenormals noDenormals;
    auto& b = *fc.destBuffer;
    auto block = juce::dsp::AudioBlock<float>(b).getSubBlock((size_t) fc.bufferStartSample, (size_t) fc.bufferNumSamples)
                     .getSubsetChannelBlock(0, (size_t) juce::jmin(2, b.getNumChannels()));
    cabinet.process(type, block, nullptr);
    block.multiplyBy(juce::Decibels::decibelsToGain(level->getCurrentValue()));
}
