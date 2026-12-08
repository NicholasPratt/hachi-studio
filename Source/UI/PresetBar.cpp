#include "PresetBar.h"
#include "Theme.h"

PresetBar::PresetBar(EffectPlugin& e) : effect(e)
{
    for (auto* b : { &previous, &next, &name, &saveButton })
    {
        b->setWantsKeyboardFocus(false);
        addAndMakeVisible(*b);
    }
    previous.setTooltip("Previous preset");
    next.setTooltip("Next preset");
    name.setTooltip("Presets: choose one, or save, rename or delete yours");
    saveButton.setTooltip("Save the settings as a preset");
    previous.onClick = [this] { step(-1); };
    next.onClick = [this] { step(1); };
    name.onClick = [this] { showMenu(); };
    saveButton.onClick = [this] { save(); };

    setSize(380, kHeight);
    refresh();
    startTimerHz(4);   // follows undo, knob moves and other windows
}

PresetBar::~PresetBar() = default;

void PresetBar::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    g.setColour(Theme::bg);
    g.drawHorizontalLine(getHeight() - 1, 0.0f, (float) getWidth());
}

void PresetBar::resized()
{
    auto r = getLocalBounds().reduced(6, 4);
    previous.setBounds(r.removeFromLeft(26));
    r.removeFromLeft(2);
    next.setBounds(r.removeFromLeft(26));
    r.removeFromLeft(8);
    saveButton.setBounds(r.removeFromRight(64));
    r.removeFromRight(8);
    name.setBounds(r);
}

void PresetBar::timerCallback() { refresh(); }

void PresetBar::refresh()
{
    const auto current = effect.getPresetName();
    const bool factory = effect.isFactoryPreset();
    if (current.isEmpty())
    {
        name.setButtonText("No preset");
        loadedName = {};
        loadedTree = {};
        return;
    }

    // Reload the preset when it's another one, or its file was saved again.
    std::optional<Presets::Info> info;
    if (!factory || current != loadedName || !loadedFactory || !loadedTree.isValid())
        info = Presets::find(effect, current, factory);
    const auto time = info && !info->factory ? info->file.getLastModificationTime() : juce::Time();
    if (current != loadedName || factory != loadedFactory || time != loadedTime || !loadedTree.isValid())
    {
        loadedName = current;
        loadedFactory = factory;
        loadedTime = time;
        loadedTree = info ? Presets::load(*info) : juce::ValueTree();
        loadedSounds = info ? Presets::soundsFolder(*info, loadedTree) : juce::File();
    }
    const bool changed = !loadedTree.isValid() || !effect.matchesPreset(loadedTree, loadedSounds);
    name.setButtonText(current + (changed ? " *" : ""));
}

void PresetBar::showMenu()
{
    const auto presets = Presets::list(effect);
    const auto current = Presets::current(effect);
    const bool yours = current && !current->factory;

    juce::PopupMenu menu;
    menu.addSectionHeader("Factory");
    int i = 0;
    bool anyYours = false;
    std::vector<std::pair<juce::String, juce::PopupMenu>> categories;
    for (; i < (int) presets.size() && presets[(size_t) i].factory; ++i)
    {
        const auto& preset = presets[(size_t) i];
        const auto category = preset.tree["category"].toString();
        auto* destination = &menu;
        if (category.isNotEmpty())
        {
            auto match = std::find_if(categories.begin(), categories.end(),
                                      [&](const auto& entry) { return entry.first == category; });
            if (match == categories.end())
            {
                categories.emplace_back(category, juce::PopupMenu());
                match = std::prev(categories.end());
            }
            destination = &match->second;
        }
        destination->addItem(i + 1, preset.name, true, current && *current == preset);
    }
    std::sort(categories.begin(), categories.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [category, submenu] : categories)
        menu.addSubMenu(category, submenu);
    menu.addSectionHeader("Yours");
    for (; i < (int) presets.size(); ++i)
    {
        anyYours = true;
        menu.addItem(i + 1, presets[(size_t) i].name, true, current && *current == presets[(size_t) i]);
    }
    if (!anyYours)
        menu.addItem(-100, "None yet: Save As... keeps the settings as a preset", false);

    enum { kSave = -1, kSaveAs = -2, kRename = -3, kDelete = -4, kReveal = -5 };
    menu.addSeparator();
    menu.addItem(kSave, yours ? "Save \"" + current->name + "\"" : juce::String("Save"), yours);
    menu.addItem(kSaveAs, "Save As...");
    menu.addItem(kRename, yours ? "Rename \"" + current->name + "\"..." : juce::String("Rename..."), yours);
    menu.addItem(kDelete, yours ? "Move \"" + current->name + "\" to the Trash" : juce::String("Delete"), yours);
    menu.addSeparator();
    menu.addItem(kReveal, "Show Presets Folder");

    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&name),
                       [safe = SafePointer<PresetBar>(this), presets](int result)
    {
        if (safe == nullptr || result == 0)
            return;
        switch (result)
        {
            case kSave:   safe->save(); return;
            case kSaveAs: safe->saveAs(); return;
            case kRename: safe->renameCurrent(); return;
            case kDelete: safe->removeCurrent(); return;
            case kReveal:
            {
                const auto folder = Presets::folderFor(safe->effect);
                folder.createDirectory();
                folder.revealToUser();
                return;
            }
            default: break;
        }
        if (juce::isPositiveAndBelow(result - 1, (int) presets.size()))
            safe->apply(presets[(size_t) (result - 1)]);
    });
}

void PresetBar::step(int delta)
{
    const auto presets = Presets::list(effect);
    if (presets.empty())
        return;
    const auto current = Presets::current(effect);
    int index = -1;
    for (int i = 0; i < (int) presets.size(); ++i)
        if (current && *current == presets[(size_t) i])
            index = i;
    index = index < 0 ? (delta > 0 ? 0 : (int) presets.size() - 1)
                      : (index + delta + (int) presets.size()) % (int) presets.size();
    apply(presets[(size_t) index]);
}

void PresetBar::apply(const Presets::Info& info)
{
    juce::String error;
    const bool ok = Presets::apply(effect, info, error);
    refresh();
    if (!ok || error.isNotEmpty())
        showError(info.name, error);
}

void PresetBar::save()
{
    const auto current = Presets::current(effect);
    if (!current || current->factory)
        return saveAs();
    juce::String error;
    if (!Presets::save(effect, current->name, error))
        showError("Save Preset", error);
    refresh();
}

void PresetBar::askForName(const juce::String& title, const juce::String& message, const juce::String& initial,
                           std::function<void(juce::String)> done)
{
    dialog = std::make_unique<juce::AlertWindow>(title, message, juce::MessageBoxIconType::NoIcon);
    dialog->addTextEditor("name", initial, "Name:");
    dialog->addButton("OK", 1, juce::KeyPress(juce::KeyPress::returnKey));
    dialog->addButton("Cancel", 0, juce::KeyPress(juce::KeyPress::escapeKey));
    if (auto* editor = dialog->getTextEditor("name"))
        editor->selectAll();
    dialog->enterModalState(true, juce::ModalCallbackFunction::create([safe = SafePointer<PresetBar>(this), done](int result)
    {
        if (safe == nullptr || safe->dialog == nullptr)
            return;
        const auto text = safe->dialog->getTextEditorContents("name");
        safe->dialog.reset();
        if (result == 1)
            done(text);
    }), false);
}

void PresetBar::saveAs()
{
    const auto current = effect.getPresetName();
    askForName("Save Preset", "Save " + effect.getName() + "'s settings as a preset. Every song can use it.",
               current.isNotEmpty() && !effect.isFactoryPreset() ? current : juce::String(current.isNotEmpty() ? current + " (mine)" : ""),
               [safe = SafePointer<PresetBar>(this)](juce::String text)
    {
        if (safe == nullptr)
            return;
        const auto clean = Presets::cleanName(text);
        auto write = [safe, clean]
        {
            if (safe == nullptr)
                return;
            juce::String error;
            if (!Presets::save(safe->effect, clean, error))
                safe->showError("Save Preset", error);
            safe->refresh();
        };
        if (clean.isNotEmpty() && Presets::find(safe->effect, clean, false))
        {
            juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                             .withIconType(juce::MessageBoxIconType::QuestionIcon)
                                             .withTitle("Replace Preset")
                                             .withMessage("There's already a preset called " + clean + ". Replace it?")
                                             .withButton("Replace", 1)
                                             .withButton("Cancel", 0),
                                         [write](int result) { if (result == 1) write(); });
            return;
        }
        write();
    });
}

void PresetBar::renameCurrent()
{
    const auto current = Presets::current(effect);
    if (!current || current->factory)
        return;
    askForName("Rename Preset", "A new name for " + current->name + ":", current->name,
               [safe = SafePointer<PresetBar>(this), info = *current](juce::String text)
    {
        if (safe == nullptr)
            return;
        juce::String error;
        if (!Presets::rename(safe->effect, info, text, error))
            safe->showError("Rename Preset", error);
        safe->refresh();
    });
}

void PresetBar::removeCurrent()
{
    const auto current = Presets::current(effect);
    if (!current || current->factory)
        return;
    if (!Presets::remove(effect, *current))
        showError("Delete Preset", "Couldn't move " + current->name + " to the Trash.");
    refresh();
}

void PresetBar::showError(const juce::String& title, const juce::String& message)
{
    juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon, title, message);
}
