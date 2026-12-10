#include "MidiControl.h"
#include <unordered_set>

namespace
{
constexpr int pitchWheel = 121;

juce::String midiNumber(float value) { return juce::String(juce::roundToInt(value)); }

int controllerValue(int type, float value)
{
    return juce::roundToInt(type == pitchWheel ? value : value * (127.f / 16383.f));
}

juce::StringArray controllerNames()
{
    juce::StringArray names { "Off" };
    for (int cc = 0; cc < 120; ++cc)
    {
        const auto* name = juce::MidiMessage::getControllerName(cc);
        names.add("CC " + juce::String(cc) + (name != nullptr ? " - " + juce::String(name) : ""));
    }
    names.add("Pitch Wheel");
    return names;
}

int scaledNote(int note, int root, int scale)
{
    constexpr int major = 0b101010110101;
    constexpr int minor = 0b010110101101;
    if (scale == 0)
        return note;

    const int mask = scale == 1 ? major : minor;
    for (int distance = 0; distance < 12; ++distance)
    {
        const int lower = note - distance;
        if (lower >= 0 && (mask & (1 << ((lower - root + 12) % 12))))
            return lower;
        const int upper = note + distance;
        if (upper < 128 && (mask & (1 << ((upper - root + 12) % 12))))
            return upper;
    }
    return note;
}
}

const char* MidiControlEffect::xmlTypeName = "hachiMidiControl";

MidiControlEffect::MidiControlEffect(te::PluginCreationInfo info) : EffectPlugin(info)
{
    juce::StringArray channels { "All" };
    for (int ch = 1; ch <= 16; ++ch)
        channels.add(juce::String(ch));
    channel = addChoice("channel", "Channel", channels, 0, "Routing", 2);
    transpose = addKnob("transpose", "Transpose", { -48.f, 48.f, 1.f }, 0,
                        [](float v) { return signedText(v, 0, " st"); }, "Notes");
    scale = addChoice("scale", "Scale", { "Off", "Major", "Natural Minor" }, 0, "Notes", 2);
    root = addChoice("root", "Root", { "C", "C#", "D", "Eb", "E", "F", "F#", "G", "Ab", "A", "Bb", "B" }, 0, "Notes");

    bankEnabled = addToggle("bankEnabled", "Enable", false, "Bank and Program");
    msb = addKnob("bankMsb", "Bank MSB", { 0.f, 127.f, 1.f }, 0, midiNumber, "Bank and Program");
    lsb = addKnob("bankLsb", "Bank LSB", { 0.f, 127.f, 1.f }, 0, midiNumber, "Bank and Program");
    program = addKnob("program", "Program", { 0.f, 127.f, 1.f }, 0, midiNumber, "Bank and Program");

    ccEnabled = addToggle("ccEnabled", "Enable", false, "Controllers");
    const auto names = controllerNames();
    for (size_t i = 0; i < controllers.size(); ++i)
    {
        const auto number = juce::String(static_cast<int>(i + 1));
        const auto row = "Controller " + number;
        auto& controller = controllers[i];
        controller.type = addChoice("ccType" + number, row, names, 0, row, 3);
        controller.value = addKnob("ccValue" + number, row + " Value", { 0.f, 16383.f, 1.f }, 8192,
                                   [type = controller.type](float value)
                                   {
                                       const int selected = choiceOf(*type);
                                       return juce::String(controllerValue(selected, value) - (selected == pitchWheel ? 8192 : 0));
                                   }, row);
        controller.value->stringToValueFunction = [type = controller.type](const juce::String& text)
        {
            const float value = text.getFloatValue();
            return choiceOf(*type) == pitchWheel
                ? juce::jlimit(0.f, 16383.f, value + 8192.f)
                : juce::jlimit(0.f, 127.f, value) * (16383.f / 127.f);
        };
        setLabel(controller.type, "Message");
        setLabel(controller.value, "Value");
    }
}

MidiControlEffect::~MidiControlEffect() { notifyListenersOfDeletion(); }

juce::Result MidiControlEffect::parsePatchList(const juce::String& json, PatchList& output)
{
    juce::var parsed;
    if (auto result = juce::JSON::parse(json, parsed); result.failed())
        return result;

    const auto version = parsed.getProperty("version", {});
    const auto instrument = parsed.getProperty("instrument", {});
    const auto entries = parsed.getProperty("patches", {});
    const auto* patches = entries.getArray();
    if (!version.isInt() || (int) version != 1)
        return juce::Result::fail("Expected patch list version 1.");
    if (!instrument.isString() || instrument.toString().trim().isEmpty())
        return juce::Result::fail("The instrument name is missing.");
    if (patches == nullptr || patches->isEmpty())
        return juce::Result::fail("The file must contain at least one patch.");

    const auto parseByte = [](const juce::var& patch, const juce::Identifier& key)
    {
        const auto value = patch.getProperty(key, {});
        if (!value.isInt())
            return -1;
        const int byte = (int) value;
        return juce::isPositiveAndBelow(byte, 128) ? byte : -1;
    };

    PatchList list;
    list.instrument = instrument.toString().trim();
    list.patches.reserve((size_t) patches->size());
    std::unordered_set<int> addresses;
    for (int i = 0; i < patches->size(); ++i)
    {
        const auto& entry = patches->getReference(i);
        const auto name = entry.getProperty("name", {});
        const auto group = entry.getProperty("group", {});
        const PatchAddress address { parseByte(entry, "msb"), parseByte(entry, "lsb"), parseByte(entry, "program") };
        const auto location = "Patch " + juce::String(i + 1) + ": ";
        if (!name.isString() || name.toString().trim().isEmpty())
            return juce::Result::fail(location + "expected a patch name.");
        if (!group.isVoid() && !group.isString())
            return juce::Result::fail(location + "group must be text.");
        if (address.msb < 0 || address.lsb < 0 || address.program < 0)
            return juce::Result::fail(location + "MSB, LSB and program must be integers from 0 to 127.");
        const int key = (address.msb << 14) | (address.lsb << 7) | address.program;
        if (!addresses.insert(key).second)
            return juce::Result::fail(location + "duplicate MSB, LSB and program combination.");
        list.patches.push_back({ address, name.toString().trim(), group.toString().trim() });
    }
    output = std::move(list);
    return juce::Result::ok();
}

juce::String MidiControlEffect::getPatchListText() const
{
    return state.getProperty(patchListProperty).toString();
}

void MidiControlEffect::setPatchListText(const juce::String& text)
{
    if (text.isEmpty())
        state.removeProperty(patchListProperty, getUndoManager());
    else
        state.setProperty(patchListProperty, text, getUndoManager());
}

juce::Result MidiControlEffect::readPatchListFile(const juce::File& file, juce::String& text)
{
    auto stream = file.createInputStream();
    if (stream == nullptr)
        return juce::Result::fail("Could not open the file.");
    if (stream->getTotalLength() > 2 * 1024 * 1024)
        return juce::Result::fail("Patch lists must be 2 MiB or smaller.");
    const auto candidate = stream->readEntireStreamAsString();
    PatchList list;
    const auto result = parsePatchList(candidate, list);
    if (result.wasOk())
        text = candidate;
    return result;
}

juce::Result MidiControlEffect::loadPatchList(const juce::File& file)
{
    juce::String text;
    if (auto result = readPatchListFile(file, text); result.failed())
        return result;

    edit.getUndoManager().beginNewTransaction("Load MIDI patch list");
    setPatchListText(text);
    edit.getUndoManager().beginNewTransaction();
    return juce::Result::ok();
}

void MidiControlEffect::clearPatchList()
{
    edit.getUndoManager().beginNewTransaction("Clear MIDI patch list");
    setPatchListText({});
    edit.getUndoManager().beginNewTransaction();
}

std::vector<juce::Identifier> MidiControlEffect::getPresetProperties() const
{
    return { patchListProperty };
}

void MidiControlEffect::restorePluginStateFromValueTree(const juce::ValueTree& value)
{
    EffectPlugin::restorePluginStateFromValueTree(value);
    if (value != state)
        setPatchListText(value.getProperty(patchListProperty).toString());
}

MidiControlEffect::PatchAddress MidiControlEffect::getPatchAddress() const
{
    return { choiceOf(*msb), choiceOf(*lsb), choiceOf(*program) };
}

void MidiControlEffect::selectPatch(PatchAddress address)
{
    edit.getUndoManager().beginNewTransaction("Select MIDI patch");
    patchRevision.fetch_add(1);
    const auto set = [](te::AutomatableParameter& param, int value)
    {
        param.setParameter((float) value, juce::sendNotification);
    };
    set(*msb, address.msb);
    set(*lsb, address.lsb);
    set(*program, address.program);
    set(*bankEnabled, 1);
    patchRevision.fetch_add(1);
    edit.getUndoManager().beginNewTransaction();
}

bool MidiControlEffect::isControlActive(const te::AutomatableParameter& parameter) const
{
    if (&parameter == root)
        return choiceOf(*scale) != 0;
    if (&parameter == msb || &parameter == lsb || &parameter == program)
        return isOn(*bankEnabled);
    for (const auto& controller : controllers)
    {
        if (&parameter == controller.type)
            return isOn(*ccEnabled);
        if (&parameter == controller.value)
            return isOn(*ccEnabled) && choiceOf(*controller.type) != 0;
    }
    return true;
}

void MidiControlEffect::initialise(const te::PluginInitialisationInfo&)
{
    prefix.reserve(256);
    reset();
}

void MidiControlEffect::reset()
{
    held = {};
    lastChannel = -1;
    wasPlaying = false;
}

void MidiControlEffect::applyToBuffer(const te::PluginRenderContext& context)
{
    if (context.bufferForMidiMessages == nullptr)
        return;

    auto& midi = *context.bufferForMidiMessages;
    const int selectedChannel = choiceOf(*channel);
    const int first = selectedChannel == 0 ? 1 : selectedChannel;
    const int last = selectedChannel == 0 ? 16 : selectedChannel;
    const bool resend = lastChannel != selectedChannel || (context.isPlaying && !wasPlaying);
    lastChannel = selectedChannel;
    wasPlaying = context.isPlaying;

    prefix.clear();
    const auto emit = [&](juce::MidiMessage message) { prefix.addMidiMessage(std::move(message), 0); };
    if (applyPanic(context))
    {
        for (int ch = 1; ch <= 16; ++ch)
        {
            emit(juce::MidiMessage::controllerEvent(ch, 64, 0));
            emit(juce::MidiMessage::allNotesOff(ch));
        }
    }
    if (midi.isAllNotesOff)
        held = {};

    const auto revision = patchRevision.load();
    const bool sendBank = isOn(*bankEnabled);
    const auto [bankMsb, bankLsb, patch] = getPatchAddress();
    if ((revision & 1u) != 0 || revision != patchRevision.load())
    {
        lastProgram = -1;
    }
    else if (sendBank)
    {
        if (resend || bankMsb != lastMsb || bankLsb != lastLsb || patch != lastProgram)
            for (int ch = first; ch <= last; ++ch)
            {
                emit(juce::MidiMessage::controllerEvent(ch, 0, bankMsb));
                emit(juce::MidiMessage::controllerEvent(ch, 32, bankLsb));
                emit(juce::MidiMessage::programChange(ch, patch));
            }
        lastMsb = bankMsb;
        lastLsb = bankLsb;
        lastProgram = patch;
    }
    else
    {
        lastProgram = -1;
    }

    for (auto& controller : controllers)
    {
        const int type = isOn(*ccEnabled) ? choiceOf(*controller.type) : 0;
        const int value = controllerValue(type, controller.value->getCurrentValue());
        if (type != 0 && (resend || type != controller.lastType || value != controller.lastValue))
            for (int ch = first; ch <= last; ++ch)
                emit(type == pitchWheel ? juce::MidiMessage::pitchWheel(ch, value)
                                        : juce::MidiMessage::controllerEvent(ch, type - 1, value));
        controller.lastType = type;
        controller.lastValue = value;
    }

    const int shift = choiceOf(*transpose), scaleType = choiceOf(*scale), scaleRoot = choiceOf(*root);
    for (auto& message : midi)
    {
        const int ch = message.getChannel();
        if (ch == 0)
            continue;
        auto& notes = held[static_cast<size_t>(ch - 1)];
        if (message.isAllNotesOff() || message.isAllSoundOff())
            notes = {};
        if (!(message.isNoteOnOrOff() || message.isAftertouch()))
            continue;

        const int input = message.getNoteNumber();
        auto& note = notes[static_cast<size_t>(input)];
        // Keep the pitch selected at note-on even if settings change while the key is held.
        if (message.isNoteOn())
        {
            if (note.count == 0)
                note.output = (selectedChannel == 0 || selectedChannel == ch)
                    ? scaledNote(juce::jlimit(0, 127, input + shift), scaleRoot, scaleType)
                    : input;
            ++note.count;
        }

        if (note.count > 0)
        {
            message.setNoteNumber(note.output);
            if (message.isNoteOff())
                --note.count;
        }
    }

    if (prefix.isNotEmpty())
    {
        prefix.mergeFromAndClear(midi);
        midi.swapWith(prefix);
    }
}
