#include "Presets.h"

namespace
{
    const juce::Identifier kPreset { "PRESET" }, kValue { "VALUE" }, kProperty { "PROPERTY" }, kFile { "FILE" },
                           kId { "id" }, kValueAttr { "value" }, kPath { "path" }, kName { "name" }, kType { "type" },
                           kFactory { "factory" }, kSounds { "sounds" }, kKeepSounds { "keepSounds" }, kVersion { "version" };

    juce::File& rootOverride()
    {
        static juce::File folder;
        return folder;
    }

    juce::ValueTree childWithId(const juce::ValueTree& preset, const juce::Identifier& type, const juce::String& id)
    {
        for (auto child : preset)
            if (child.hasType(type) && child[kId].toString() == id)
                return child;
        return {};
    }

    /** The file a FILE entry names, inside the preset's sounds folder only. */
    juce::File presetSound(const juce::ValueTree& entry, const juce::File& soundsFolder)
    {
        const auto path = entry[kPath].toString();
        if (path.isEmpty() || soundsFolder == juce::File())
            return {};
        const auto file = soundsFolder.getChildFile(path);
        return file.isAChildOf(soundsFolder) ? file : juce::File();
    }
}

//==============================================================================
// The effect's side: what a preset holds, and applying it.

juce::ValueTree EffectPlugin::createPreset(const juce::String& name, const juce::File& soundsFolder)
{
    juce::ValueTree preset(kPreset);
    preset.setProperty(kType, getPluginType(), nullptr);
    preset.setProperty(kName, name, nullptr);
    preset.setProperty(kVersion, 1, nullptr);
    for (auto& c : controls)
    {
        juce::ValueTree v(kValue);
        v.setProperty(kId, c.param->paramID, nullptr);
        v.setProperty(kValueAttr, c.value->get(), nullptr);
        preset.appendChild(v, nullptr);
    }
    for (auto& id : getPresetProperties())
        if (state.hasProperty(id))
        {
            juce::ValueTree p(kProperty);
            p.setProperty(kId, id.toString(), nullptr);
            p.setProperty(kValueAttr, state[id], nullptr);
            preset.appendChild(p, nullptr);
        }

    std::vector<FileReference> refs;
    getFileReferences(refs);
    for (auto& ref : refs)
    {
        const auto path = ref.state[ref.property].toString();
        const auto file = path.isEmpty() ? juce::File() : te::SourceFileReference::findFileFromString(edit, path);
        if (!file.existsAsFile() || soundsFolder == juce::File())
            continue;
        soundsFolder.createDirectory();
        const auto copy = soundsFolder.getChildFile(ref.property.toString() + " - " + file.getFileName());
        if (!file.copyFileTo(copy))
            continue;
        juce::ValueTree f(kFile);
        f.setProperty(kId, ref.property.toString(), nullptr);
        f.setProperty(kPath, copy.getFileName(), nullptr);
        preset.appendChild(f, nullptr);
    }
    return preset;
}

bool EffectPlugin::applyPreset(const juce::ValueTree& preset, const juce::File& soundsFolder, juce::String& error)
{
    if (!preset.hasType(kPreset) || preset[kType].toString() != getPluginType())
    {
        error = "That preset is for a different effect.";
        return false;
    }
    const auto name = preset[kName].toString();
    auto* undo = state.isAChildOf(edit.state) ? getUndoManager() : nullptr;
    if (undo != nullptr)
        undo->beginNewTransaction("Load preset " + name);

    for (auto& c : controls)
    {
        const auto entry = childWithId(preset, kValue, c.param->paramID);
        if (entry.isValid())
            c.value->setValue(c.param->getValueRange().clipValue((float) entry[kValueAttr]), undo);
        else
            c.value->setValue(c.value->getDefault(), undo);
        c.param->updateFromAttachedValue();
    }
    const bool keepSounds = preset[kKeepSounds];   // and the kit: the preset only shapes them
    for (auto& id : getPresetProperties())
    {
        const auto entry = childWithId(preset, kProperty, id.toString());
        if (entry.isValid())
            state.setProperty(id, entry[kValueAttr], undo);
        else if (!keepSounds)
            state.removeProperty(id, undo);
    }

    // Sounds: copied into the song (or, for a song not saved yet, a temporary folder) so
    // the song never depends on the preset folder. A copy already there is reused.
    const auto editFile = edit.editFileRetriever ? edit.editFileRetriever() : juce::File();
    const auto destination = editFile.existsAsFile() ? editFile.getParentDirectory().getChildFile("Audio")
                                                     : juce::File::getSpecialLocation(juce::File::tempDirectory).getChildFile("Hachi Studio Preset Sounds");
    juce::StringArray missing;
    std::vector<FileReference> refs;
    getFileReferences(refs);
    for (auto& ref : refs)
    {
        if (ref.state != state)
            continue;
        const auto entry = childWithId(preset, kFile, ref.property.toString());
        if (!entry.isValid())
        {
            if (!keepSounds)
                setFileProperty(ref.property, {});
            continue;
        }
        const auto source = presetSound(entry, soundsFolder);
        if (!source.existsAsFile())
        {
            missing.add(entry[kPath].toString());
            continue;
        }
        destination.createDirectory();
        auto target = destination.getChildFile(source.getFileName());
        if (!(target.existsAsFile() && target.getSize() == source.getSize()))
        {
            target = destination.getNonexistentChildFile(source.getFileNameWithoutExtension(), source.getFileExtension(), false);
            if (!source.copyFileTo(target))
            {
                missing.add(source.getFileName());
                continue;
            }
        }
        setFileProperty(ref.property, target);
    }

    state.setProperty(presetNameProperty, name, undo);
    state.setProperty(presetFactoryProperty, (bool) preset[kFactory], undo);
    if (undo != nullptr)
        undo->beginNewTransaction();
    if (!missing.isEmpty())
        error = "Some of the preset's sounds are missing: " + missing.joinIntoString(", ");
    return true;
}

bool EffectPlugin::matchesPreset(const juce::ValueTree& preset, const juce::File& soundsFolder)
{
    if (!preset.hasType(kPreset) || preset[kType].toString() != getPluginType())
        return false;
    for (auto& c : controls)
    {
        const auto entry = childWithId(preset, kValue, c.param->paramID);
        const float expected = entry.isValid() ? c.param->getValueRange().clipValue((float) entry[kValueAttr]) : c.value->getDefault();
        if (std::abs(c.value->get() - expected) > 1.0e-4f * juce::jmax(1.0f, c.param->getValueRange().getLength()))
            return false;
    }
    for (auto& id : getPresetProperties())
    {
        const auto entry = childWithId(preset, kProperty, id.toString());
        if (entry.isValid() ? state[id].toString() != entry[kValueAttr].toString()
                            : !(bool) preset[kKeepSounds] && state[id].toString().isNotEmpty())
            return false;
    }
    std::vector<FileReference> refs;
    getFileReferences(refs);
    for (auto& ref : refs)
    {
        if (ref.state != state)
            continue;
        const auto entry = childWithId(preset, kFile, ref.property.toString());
        const auto path = state[ref.property].toString();
        if (!entry.isValid())
        {
            if (!(bool) preset[kKeepSounds] && path.isNotEmpty())
                return false;
            continue;
        }
        const auto file = path.isEmpty() ? juce::File() : te::SourceFileReference::findFileFromString(edit, path);
        const auto source = presetSound(entry, soundsFolder);
        if (!file.existsAsFile() || (source.existsAsFile() && file.getSize() != source.getSize()))
            return false;
    }
    return true;
}

void EffectPlugin::setPresetName(const juce::String& name, bool factory)
{
    state.setProperty(presetNameProperty, name, nullptr);
    state.setProperty(presetFactoryProperty, factory, nullptr);
}

//==============================================================================
// The store

juce::File Presets::getRootFolder()
{
    if (rootOverride() != juce::File())
        return rootOverride();
    return juce::File::getSpecialLocation(juce::File::userMusicDirectory).getChildFile("Hachi Studio").getChildFile("Presets");
}

void Presets::setRootFolder(const juce::File& folder) { rootOverride() = folder; }

juce::File Presets::folderFor(const EffectPlugin& effect)
{
    return getRootFolder().getChildFile(cleanName(effect.getPresetFolderName()));
}

juce::String Presets::cleanName(const juce::String& name)
{
    auto clean = juce::File::createLegalFileName(name.trim()).trim();
    while (clean.startsWithChar('.'))
        clean = clean.substring(1).trim();
    return clean.substring(0, 80);
}

std::vector<Presets::Info> Presets::list(EffectPlugin& effect)
{
    std::vector<Info> out;
    for (auto& tree : factoryPresets(effect))
        out.push_back({ tree[kName].toString(), true, {}, tree });

    std::vector<Info> yours;
    for (auto& file : folderFor(effect).findChildFiles(juce::File::findFiles, false, juce::String("*") + fileExtension))
        yours.push_back({ file.getFileNameWithoutExtension(), false, file, {} });
    std::sort(yours.begin(), yours.end(), [](const Info& a, const Info& b) { return a.name.compareNatural(b.name) < 0; });
    out.insert(out.end(), yours.begin(), yours.end());
    return out;
}

std::optional<Presets::Info> Presets::find(EffectPlugin& effect, const juce::String& name, bool factory)
{
    if (name.isEmpty())
        return {};
    if (!factory)
    {
        const auto file = folderFor(effect).getChildFile(name + fileExtension);
        return file.existsAsFile() ? std::optional<Info>(Info { name, false, file, {} }) : std::nullopt;
    }
    for (auto& tree : factoryPresets(effect))
        if (tree[kName].toString() == name)
            return Info { name, true, {}, tree };
    return {};
}

std::optional<Presets::Info> Presets::current(EffectPlugin& effect)
{
    return find(effect, effect.getPresetName(), effect.isFactoryPreset());
}

juce::ValueTree Presets::load(const Info& info)
{
    if (info.factory)
        return info.tree;
    if (auto xml = juce::parseXML(info.file))
    {
        auto tree = juce::ValueTree::fromXml(*xml);
        if (tree.hasType(kPreset))
        {
            tree.setProperty(kName, info.name, nullptr);   // the file's name wins, if it was renamed in Finder
            return tree;
        }
    }
    return {};
}

juce::File Presets::soundsFolder(const Info& info, const juce::ValueTree& tree)
{
    const auto folder = tree[kSounds].toString();
    if (info.factory || folder.isEmpty())
        return {};
    const auto dir = info.file.getParentDirectory();
    const auto sounds = dir.getChildFile(folder);
    return sounds.isAChildOf(dir) ? sounds : juce::File();
}

bool Presets::apply(EffectPlugin& effect, const Info& info, juce::String& error)
{
    const auto tree = load(info);
    if (!tree.isValid())
    {
        error = "Couldn't read the preset " + info.name + ".";
        return false;
    }
    return effect.applyPreset(tree, soundsFolder(info, tree), error);
}

std::optional<Presets::Info> Presets::save(EffectPlugin& effect, const juce::String& requestedName, juce::String& error)
{
    const auto name = cleanName(requestedName);
    if (name.isEmpty())
    {
        error = "Give the preset a name.";
        return {};
    }
    const auto folder = folderFor(effect);
    if (!folder.createDirectory())
    {
        error = "Couldn't make the presets folder " + folder.getFullPathName() + ".";
        return {};
    }

    // Sounds go to a new folder first: the old one may hold the very files being saved.
    const auto staging = folder.getChildFile(".saving " + name);
    staging.deleteRecursively();
    auto tree = effect.createPreset(name, staging);
    const auto sounds = folder.getChildFile(name + " Sounds");
    sounds.deleteRecursively();
    if (staging.isDirectory())
    {
        if (!staging.moveFileTo(sounds))
        {
            staging.deleteRecursively();
            error = "Couldn't save the preset's sounds in " + folder.getFullPathName() + ".";
            return {};
        }
        tree.setProperty(kSounds, sounds.getFileName(), nullptr);
    }

    const auto file = folder.getChildFile(name + fileExtension);
    auto xml = tree.createXml();
    if (xml == nullptr || !xml->writeTo(file))
    {
        error = "Couldn't write " + file.getFullPathName() + ".";
        return {};
    }
    effect.setPresetName(name, false);
    return Info { name, false, file, {} };
}

std::optional<Presets::Info> Presets::rename(EffectPlugin& effect, const Info& info, const juce::String& requestedName, juce::String& error)
{
    const auto name = cleanName(requestedName);
    if (info.factory)
    {
        error = "Factory presets can't be renamed. Save a copy with Save As.";
        return {};
    }
    if (name.isEmpty())
    {
        error = "Give the preset a name.";
        return {};
    }
    if (name == info.name)
        return info;
    const auto folder = info.file.getParentDirectory();
    const auto file = folder.getChildFile(name + fileExtension);
    const bool caseOnly = name.equalsIgnoreCase(info.name);   // the same file on a Mac's disk
    if (file.exists() && !caseOnly)
    {
        error = "There's already a preset called " + name + ".";
        return {};
    }

    auto tree = load(info);
    if (!tree.isValid())
    {
        error = "Couldn't read the preset " + info.name + ".";
        return {};
    }
    if (const auto oldSounds = soundsFolder(info, tree); oldSounds.isDirectory())
    {
        const auto newSounds = folder.getChildFile(name + " Sounds");
        if (newSounds.exists() && !newSounds.getFileName().equalsIgnoreCase(oldSounds.getFileName()))
        {
            error = "There's already a folder called " + newSounds.getFileName() + ".";
            return {};
        }
        if (!oldSounds.moveFileTo(newSounds))
        {
            error = "Couldn't rename the preset's sounds folder.";
            return {};
        }
        tree.setProperty(kSounds, newSounds.getFileName(), nullptr);
    }
    tree.setProperty(kName, name, nullptr);
    auto xml = tree.createXml();
    if (!info.file.moveFileTo(file) || xml == nullptr || !xml->writeTo(file))
    {
        error = "Couldn't write " + file.getFullPathName() + ".";
        return {};
    }

    if (!effect.isFactoryPreset() && effect.getPresetName() == info.name)
        effect.setPresetName(name, false);
    return Info { name, false, file, {} };
}

bool Presets::remove(EffectPlugin& effect, const Info& info)
{
    if (info.factory)
        return false;
    const auto tree = load(info);
    // To the Trash where there is one; a Linux system without a desktop has none.
    if (const auto sounds = soundsFolder(info, tree); sounds.isDirectory())
        if (!sounds.moveToTrash())
            sounds.deleteRecursively();
    const bool removed = info.file.moveToTrash() || info.file.deleteFile();
    if (removed && !effect.isFactoryPreset() && effect.getPresetName() == info.name)
        effect.setPresetName({}, false);
    return removed;
}
