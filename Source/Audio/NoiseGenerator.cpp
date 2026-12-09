#include "NoiseGenerator.h"

NoiseGenerator::NoiseGenerator(te::PluginCreationInfo info) : EffectPlugin(info)
{
    flavour = addChoice("flavour", "Flavour", { "White", "Pink", "Brown", "Blue", "Digi" }, White, "Noise");
    level = addKnob("level", "Level", { -60.f, 0.f, 0.1f }, -24.f,
                    [](float v) { return juce::String(v, 1) + " dB"; }, "Noise");
    midiGate = addToggle("midiGate", "MIDI Gate", true, "Noise");
}

void NoiseGenerator::initialise(const te::PluginInitialisationInfo& info)
{
    rate = info.sampleRate;
    constexpr std::array<float, 3> frequencies { 27.f, 270.f, 2700.f };
    for (size_t i = 0; i < frequencies.size(); ++i)
        pinkCoefficients[i] = (float) (1.0 - std::exp(-juce::MathConstants<double>::twoPi * frequencies[i] / rate));
    brownCoefficient = (float) (1.0 - std::exp(-juce::MathConstants<double>::twoPi * 22.0 / rate));
    amplitude.reset(rate, 0.004);
    reset();
}

void NoiseGenerator::reset()
{
    clearNotes();
    noteOrder = 0;
    phase = 0.0;
    changePitch(69);
    for (size_t i = 0; i < channels.size(); ++i)
    {
        auto& channel = channels[i];
        channel = {};
        channel.random = i == 0 ? 0x5123fb31u : 0x708f31adu;
        float average = 0.f;
        for (auto& sample : channel.digi)
        {
            sample = (float) juce::roundToInt(7.f * white(channel)) / 7.f;
            average += sample;
        }
        average /= (float) channel.digi.size();
        for (auto& sample : channel.digi)
            sample = (sample - average) * 0.75f;
    }
    gateOpen.store(false, std::memory_order_relaxed);
    amplitude.setCurrentAndTargetValue(0.f);
}

float NoiseGenerator::white(Channel& channel)
{
    auto& state = channel.random;
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return (float) (state >> 8) * (2.f / 16777216.f) - 1.f;
}

float NoiseGenerator::tick(Channel& channel, Flavour type)
{
    if (type == Digi)
        return channel.digi[(size_t) (phase * channel.digi.size())];

    const float sample = white(channel);
    switch (type)
    {
        case Pink:
        {
            for (size_t i = 0; i < channel.pink.size(); ++i)
                channel.pink[i] += pinkCoefficients[i] * (sample - channel.pink[i]);
            return 1.45f * channel.pink[0] + 0.67f * channel.pink[1] + 0.30f * channel.pink[2] + 0.11f * sample;
        }
        case Brown:
            channel.brown += brownCoefficient * (sample - channel.brown);
            return juce::jlimit(-1.f, 1.f, channel.brown * 8.f);
        case Blue:
        {
            const float bright = 0.5f * (sample - channel.previous);
            channel.previous = sample;
            return bright;
        }
        case White:
        case Digi:
            return sample;
    }
    return sample;
}

void NoiseGenerator::clearNotes()
{
    held.fill(0);
    currentKey = -1;
}

void NoiseGenerator::changePitch(int note)
{
    increment = juce::jmin(0.49, juce::MidiMessage::getMidiNoteInHertz(note) / rate);
}

void NoiseGenerator::handleMidi(const juce::MidiMessage& message)
{
    const int channel = message.getChannel() - 1;
    if (channel < 0)
        return;

    if (message.isNoteOn())
    {
        const int note = message.getNoteNumber();
        currentKey = channel * 128 + note;
        held[(size_t) currentKey] = ++noteOrder;
        changePitch(note);
        return;
    }

    if (message.isNoteOff())
        held[(size_t) (channel * 128 + message.getNoteNumber())] = 0;
    else if (message.isAllNotesOff() || message.isAllSoundOff())
        std::fill_n(held.begin() + channel * 128, 128, uint64_t { 0 });
    else
        return;

    if (currentKey < 0 || held[(size_t) currentKey] != 0)
        return;
    const auto recent = std::max_element(held.begin(), held.end());
    currentKey = *recent == 0 ? -1 : (int) (recent - held.begin());
    if (currentKey >= 0)
        changePitch(currentKey % 128);
}

void NoiseGenerator::applyToBuffer(const te::PluginRenderContext& fc)
{
    applyPanic(fc);
    if (fc.destBuffer == nullptr || fc.bufferNumSamples <= 0 || fc.destBuffer->getNumChannels() == 0)
        return;

    juce::ScopedNoDenormals noDenormals;
    auto* midi = fc.bufferForMidiMessages;
    if (midi != nullptr && midi->isAllNotesOff)
        clearNotes();
    if (midi != nullptr && midi->size() > 1)
        midi->sortByTimestamp();

    const auto type = (Flavour) choiceOf(*flavour);
    const bool gated = isOn(*midiGate);
    const float gain = juce::Decibels::decibelsToGain(level->getCurrentValue());
    const int outputs = juce::jmin(2, fc.destBuffer->getNumChannels());
    fc.destBuffer->clear(fc.bufferStartSample, fc.bufferNumSamples);
    std::array<float*, 2> out {};
    for (int ch = 0; ch < outputs; ++ch)
        out[(size_t) ch] = fc.destBuffer->getWritePointer(ch, fc.bufferStartSample);

    const int events = midi != nullptr ? midi->size() : 0;
    int next = 0, position = 0;
    while (position < fc.bufferNumSamples)
    {
        int end = fc.bufferNumSamples;
        while (next < events)
        {
            const auto& message = (*midi)[next];
            const int frame = juce::jlimit(0, fc.bufferNumSamples - 1,
                (int) std::floor((message.getTimeStamp() + fc.midiBufferOffset) * rate));
            if (frame > position)
            {
                end = frame;
                break;
            }
            handleMidi(message);
            ++next;
        }

        amplitude.setTargetValue(!gated || currentKey >= 0 ? gain : 0.f);
        if (amplitude.getTargetValue() != 0.f || amplitude.isSmoothing())
            for (int i = position; i < end; ++i)
            {
                const float amount = amplitude.getNextValue();
                for (int ch = 0; ch < outputs; ++ch)
                    out[(size_t) ch][i] = tick(channels[(size_t) ch], type) * amount;
                if (type == Digi)
                {
                    phase += increment;
                    if (phase >= 1.0)
                        phase -= 1.0;
                }
            }
        position = end;
    }
    gateOpen.store(currentKey >= 0, std::memory_order_relaxed);
}

EffectPlugin::Display NoiseGenerator::getDisplay() const
{
    return isOn(*midiGate) ? Display { "MIDI Gate", gateOpen.load(std::memory_order_relaxed) ? 1.f : 0.f }
                           : Display {};
}
