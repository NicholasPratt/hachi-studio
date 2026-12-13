#include "MidiOut.h"

MidiOutSender::MidiOutSender()
{
    pending.reserve(kQueueSize);
    startTimer(1);
}

MidiOutSender::~MidiOutSender()
{
    stopTimer();
    for (int p = 0; p < kMaxPorts; ++p)
        allNotesOff(p);
}

int MidiOutSender::openPort(const juce::String& identifier)
{
    if (identifier.isEmpty())
        return -1;
    const std::scoped_lock lock(portLock);
    for (int p = 0; p < kMaxPorts; ++p)
        if (portIds[(size_t) p] == identifier && ports[(size_t) p] != nullptr)
            return p;
    for (int p = 0; p < kMaxPorts; ++p)
        if (ports[(size_t) p] == nullptr)
        {
            ports[(size_t) p] = juce::MidiOutput::openDevice(identifier);
            if (ports[(size_t) p] == nullptr)
                return -1;
            portIds[(size_t) p] = identifier;
            return p;
        }
    return -1;
}

void MidiOutSender::setPortDelayMs(int port, double ms)
{
    if (port >= 0 && port < kMaxPorts)
        portDelayMs[(size_t) port] = ms;
}

void MidiOutSender::send(int port, const juce::MidiMessage& m, double offsetSeconds)
{
    if (port < 0 || port >= kMaxPorts || m.getRawDataSize() > 3 || m.getRawDataSize() == 0)
        return;   // sysex isn't forwarded

    Event e;
    e.timeMs = juce::Time::getMillisecondCounterHiRes() + latencyMs.load() + portDelayMs[(size_t) port].load()
             + offsetSeconds * 1000.0;
    e.generation = generation[(size_t) port].load();
    e.port = port;
    e.size = m.getRawDataSize();
    std::memcpy(e.data, m.getRawData(), (size_t) e.size);

    if (!queue.try_push(e))
        queueAllNotesOff(port);
}

void MidiOutSender::allNotesOff(int port)
{
    if (port < 0 || port >= kMaxPorts)
        return;
    const std::scoped_lock lock(portLock);
    generation[(size_t) port].fetch_add(1);
    resetPortLocked(port);
}

void MidiOutSender::resetPortLocked(int port)
{
    appliedGeneration[(size_t) port] = generation[(size_t) port].load();
    if (auto& out = ports[(size_t) port])
        for (int ch = 1; ch <= 16; ++ch)
        {
            out->sendMessageNow(juce::MidiMessage::controllerEvent(ch, 64, 0));
            out->sendMessageNow(juce::MidiMessage::allNotesOff(ch));
        }
}

void MidiOutSender::queueAllNotesOff(int port)
{
    if (port >= 0 && port < kMaxPorts)
        generation[(size_t) port].fetch_add(1);
}

void MidiOutSender::hiResTimerCallback()
{
    Event event;
    for (int i = 0; i < kQueueSize && queue.try_pop(event); ++i)
        pending.push_back(event);

    const std::scoped_lock lock(portLock);
    for (int port = 0; port < kMaxPorts; ++port)
        if (appliedGeneration[(size_t) port] != generation[(size_t) port].load())
            resetPortLocked(port);

    std::erase_if(pending, [&](const Event& e)
    {
        return e.generation != appliedGeneration[(size_t) e.port];
    });
    if (pending.empty())
        return;

    // Send what's due, in time order; keep the rest for later.
    std::stable_sort(pending.begin(), pending.end(), [](const Event& a, const Event& b) { return a.timeMs < b.timeMs; });
    const double now = juce::Time::getMillisecondCounterHiRes();
    size_t sent = 0;
    for (; sent < pending.size() && pending[sent].timeMs <= now; ++sent)
        if (auto& out = ports[(size_t) pending[sent].port])
            out->sendMessageNow(juce::MidiMessage(pending[sent].data, pending[sent].size));
    pending.erase(pending.begin(), pending.begin() + (std::ptrdiff_t) sent);
}

//==============================================================================
const char* MidiOutPlugin::xmlTypeName = "hachiMidiOut";

MidiOutPlugin::MidiOutPlugin(te::PluginCreationInfo info) : te::Plugin(info)
{
    deviceName.referTo(state, "midiOutDevice", nullptr);
    replaceInstrument.referTo(state, "replaceInstrument", nullptr, false);
}

MidiOutPlugin::~MidiOutPlugin()
{
    notifyListenersOfDeletion();
}

juce::ValueTree MidiOutPlugin::create()
{
    juce::ValueTree v(te::IDs::PLUGIN);
    v.setProperty(te::IDs::type, xmlTypeName, nullptr);
    return v;
}

void MidiOutPlugin::connect(MidiOutSender& s, int newPort)
{
    const int old = port.exchange(newPort);
    sender = &s;
    replace = replaceInstrument.get();
    if (old != newPort)
    {
        connectionRevision.fetch_add(1, std::memory_order_relaxed);
        if (old >= 0)
            s.allNotesOff(old);
    }
}

void MidiOutPlugin::setParts(const std::array<Part, 16>* settings)
{
    for (size_t i = 0; i < parts.size(); ++i)
    {
        uint64_t packed = 0, extras = 0;
        if (settings != nullptr)
        {
            const auto& part = (*settings)[i];
            for (size_t c = 0; c < extraControls.size(); ++c)
                if (const int amount = part.extras[c]; amount >= 0)
                    extras |= (uint64_t) (juce::jmin(amount, 127) + 1) << (8 * c);
            packed = (uint64_t) part.msb | ((uint64_t) part.lsb << 7) | ((uint64_t) part.program << 14)
                   | ((uint64_t) part.volume << 21) | ((uint64_t) part.pan << 28) | ((uint64_t) part.expression << 35)
                   | ((uint64_t) part.sendPatch << 42) | ((uint64_t) part.muted << 43) | (uint64_t { 1 } << 44);
        }
        extraParts[i].store(extras, std::memory_order_relaxed);
        parts[i].store(packed, std::memory_order_relaxed);
    }
}

void MidiOutPlugin::releasePart(int channel)
{
    auto* output = sender.load();
    const int currentPort = port.load();
    if (output != nullptr && currentPort >= 0)
    {
        output->send(currentPort, juce::MidiMessage::controllerEvent(channel, 64, 0), 0.0);
        output->send(currentPort, juce::MidiMessage::allNotesOff(channel), 0.0);
    }
}

void MidiOutPlugin::initialise(const te::PluginInitialisationInfo&)
{
    wasPlaying = false;
    sentParts.fill(0);
    sentExtras.fill(0);
}

void MidiOutPlugin::deinitialise()
{
    if (auto* s = sender.load())
        s->queueAllNotesOff(port.load());
}

void MidiOutPlugin::applyToBuffer(const te::PluginRenderContext& fc)
{
    if (fc.bufferForMidiMessages == nullptr)
        return;
    auto& midi = *fc.bufferForMidiMessages;
    const bool hardwareOnly = replace.load() || parts[0].load(std::memory_order_relaxed) != 0;
    auto* s = sender.load();
    const int p = port.load();
    if (!fc.isRendering)
        for (const auto& m : midi)
            if (const int channel = m.getChannel(); channel > 0 && m.isNoteOn())
                if (const auto packed = parts[(size_t) channel - 1].load(std::memory_order_relaxed);
                    packed != 0 && ((packed >> 43) & 1u) == 0)
                    if (auto& level = activity[(size_t) channel - 1]; m.getFloatVelocity() > level.load(std::memory_order_relaxed))
                        level.store(m.getFloatVelocity(), std::memory_order_relaxed);
    if (fc.isRendering || s == nullptr || p < 0)
    {
        if (hardwareOnly)
            midi.clear();
        return;
    }
    if (midi.isAllNotesOff || (wasPlaying && !fc.isPlaying))
        s->queueAllNotesOff(p);
    const auto revision = connectionRevision.load(std::memory_order_relaxed);
    const bool resend = revision != sentRevision || (fc.isPlaying && !wasPlaying);
    wasPlaying = fc.isPlaying;
    sentRevision = revision;

    double mutedSeconds = 0;
    const auto& transport = edit.getTransport();
    const auto countInEnd = transport.getPlaybackCountInEndSeconds();
    if (std::isfinite(countInEnd))
        if (auto* context = transport.getCurrentPlaybackContext(); context != nullptr
            && context->getUnloopedPosition().inSeconds() < countInEnd)
            mutedSeconds = countInEnd - fc.editTime.getStart().inSeconds();

    const auto value = [](uint64_t packed, int bit) { return (int) ((packed >> bit) & 127u); };
    const auto flag = [](uint64_t packed, int bit) { return ((packed >> bit) & 1u) != 0; };
    for (size_t i = 0; i < parts.size(); ++i)
    {
        const auto current = parts[i].load(std::memory_order_relaxed);
        const auto previous = sentParts[i];
        const auto extras = extraParts[i].load(std::memory_order_relaxed);
        const auto previousExtras = sentExtras[i];
        sentParts[i] = current;
        sentExtras[i] = extras;
        if (current == 0 || (!resend && current == previous && extras == previousExtras))
            continue;
        const int channel = (int) i + 1;
        const auto cc = [&](int number, int amount)
        {
            s->send(p, juce::MidiMessage::controllerEvent(channel, number, amount), 0.0);
        };
        const bool first = resend || previous == 0;
        if (flag(current, 43) && (!flag(previous, 43) || resend))
        {
            cc(64, 0);
            s->send(p, juce::MidiMessage::allNotesOff(channel), 0.0);
        }
        constexpr uint64_t patchMask = (uint64_t { 1 } << 21) - 1;
        if (flag(current, 42) && (first || !flag(previous, 42) || ((current ^ previous) & patchMask) != 0))
        {
            cc(0, value(current, 0));
            cc(32, value(current, 7));
            s->send(p, juce::MidiMessage::programChange(channel, value(current, 14)), 0.0);
        }
        if (first || value(current, 21) != value(previous, 21)) cc(7, value(current, 21));
        if (first || value(current, 28) != value(previous, 28)) cc(10, value(current, 28));
        if (first || value(current, 35) != value(previous, 35)) cc(11, value(current, 35));
        for (size_t c = 0; c < extraControls.size(); ++c)
        {
            const auto shift = 8 * c;
            const int amount = (int) ((extras >> shift) & 255u);
            if (amount > 0 && (first || amount != (int) ((previousExtras >> shift) & 255u)))
                cc(extraControls[c].cc, amount - 1);
        }
    }

    for (auto& m : midi)
    {
        const int channel = m.getChannel();
        if ((channel == 0 || !flag(sentParts[(size_t) channel - 1], 43))
            && (mutedSeconds <= 0 || m.getTimeStamp() >= mutedSeconds))
            s->send(p, m, m.getTimeStamp());
    }

    if (hardwareOnly)
        midi.clear();
}
