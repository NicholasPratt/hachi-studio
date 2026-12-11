#include "SamplerEditors.h"
#include "DrumSequencer.h"
#include "PatternArranger.h"
#include "Theme.h"
#include "../Audio/AudioEngine.h"

namespace
{
    constexpr int kMargin = EffectEditor::kMargin;
    const juce::String audioWildcard = "*.wav;*.aif;*.aiff;*.flac;*.mp3;*.ogg";

    bool isAudioFile(const juce::String& path)
    {
        return juce::File(path).hasFileExtension("wav;aif;aiff;flac;mp3;ogg");
    }

    void warn(const juce::String& title, const juce::String& message)
    {
        juce::AlertWindow::showAsync(juce::MessageBoxOptions()
                                         .withIconType(juce::MessageBoxIconType::WarningIcon)
                                         .withTitle(title)
                                         .withMessage(message)
                                         .withButton("OK", 0),
                                     nullptr);
    }

    void drawWave(juce::Graphics& g, juce::Rectangle<float> r, const std::vector<float>& peaks, juce::Colour colour)
    {
        if (peaks.empty())
            return;
        const float mid = r.getCentreY(), half = r.getHeight() * 0.5f - 2.0f;
        const float w = r.getWidth() / (float) peaks.size();
        g.setColour(colour);
        for (size_t i = 0; i < peaks.size(); ++i)
        {
            const float h = juce::jmax(0.5f, peaks[i] * half);
            g.fillRect(r.getX() + (float) i * w, mid - h, juce::jmax(1.0f, w - 0.5f), 2.0f * h);
        }
    }
}

//==============================================================================
class DrumSamplerEditor::PadButton : public juce::Component, public juce::SettableTooltipClient, public juce::FileDragAndDropTarget
{
public:
    PadButton(DrumSamplerEditor& o, int p) : owner(o), pad(p)
    {
        setRepaintsOnMouseActivity(true);
        setTooltip("Click to play; drop a sound here, or right-click to load one");
    }

    void refresh()
    {
        const float activity = owner.sampler.getActivity(pad);
        if (activity > 0.01f || lastActivity > 0.01f || owner.sampler.getPadSample(pad) != shownSample)
            repaint();
        lastActivity = activity;
    }

    void paint(juce::Graphics& g) override
    {
        auto r = getLocalBounds().toFloat().reduced(1.0f);
        const float lit = owner.sampler.getActivity(pad);
        const bool chosen = owner.selected == pad;
        g.setColour(Theme::control.interpolatedWith(Theme::accent, 0.6f * lit).brighter(isMouseOver() ? 0.08f : 0.0f));
        g.fillRoundedRectangle(r, 6.0f);
        if (chosen || dragging)
        {
            g.setColour(Theme::accent);
            g.drawRoundedRectangle(r.reduced(1.0f), 6.0f, 2.0f);
        }
        auto sample = owner.sampler.getPadSample(pad);
        if (sample != shownSample)
        {
            shownSample = sample;
            peaks = sample != nullptr ? sample->peaks(40) : std::vector<float>();
        }
        auto text = r.reduced(8.0f, 5.0f);
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(10.5f, true));
        g.drawText(juce::String(pad + 1) + "  " + DrumSampler::noteNameForPad(pad),
                   text.removeFromTop(13.0f), juce::Justification::topLeft);
        if (sample != nullptr)
        {
            drawWave(g, text.removeFromBottom(16.0f), peaks, Theme::textDim.withAlpha(0.5f));
            g.setColour(Theme::text);
            g.setFont(Theme::font(11.5f));
            g.drawFittedText(sample->name, text.toNearestInt(), juce::Justification::centredLeft, 1);
        }
        else
        {
            g.setColour(Theme::textDim.withAlpha(0.5f));
            g.setFont(Theme::font(11.0f));
            g.drawText("Empty", text, juce::Justification::centredLeft);
        }
    }

    void mouseDown(const juce::MouseEvent& e) override
    {
        owner.select(pad);
        if (e.mods.isPopupMenu())
        {
            juce::PopupMenu menu;
            menu.addItem(1, "Load Sound...");
            menu.addItem(2, "Clear", owner.sampler.getPadSample(pad) != nullptr);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(this),
                               [safe = SafePointer<PadButton>(this)](int result)
            {
                if (safe == nullptr) return;
                if (result == 1) safe->choose();
                if (result == 2) safe->set({});
            });
            return;
        }
        // Harder towards the top of the pad, like a velocity-sensitive pad
        const int velocity = juce::jlimit(30, 127, juce::roundToInt(127.0f - 70.0f * (float) e.y / (float) getHeight()));
        owner.sampler.audition(pad, velocity);
    }

    bool isInterestedInFileDrag(const juce::StringArray& files) override { return files.size() >= 1 && isAudioFile(files[0]); }
    void fileDragEnter(const juce::StringArray&, int, int) override { dragging = true; repaint(); }
    void fileDragExit(const juce::StringArray&) override { dragging = false; repaint(); }
    void filesDropped(const juce::StringArray& files, int, int) override
    {
        dragging = false;
        // Several files fill this pad and the ones after it.
        int p = pad;
        for (auto& f : files)
            if (isAudioFile(f) && p < DrumSampler::kPads)
                owner.load(p++, juce::File(f));
        owner.select(pad);
    }

private:
    void choose()
    {
        chooser = std::make_unique<juce::FileChooser>("Load a sound onto pad " + juce::String(pad + 1),
                                                      owner.sampler.getPadFile(pad), audioWildcard);
        chooser->launchAsync(juce::FileBrowserComponent::openMode | juce::FileBrowserComponent::canSelectFiles,
                             [safe = SafePointer<PadButton>(this)](const juce::FileChooser& fc)
        {
            if (safe != nullptr && fc.getResult() != juce::File())
                safe->set(fc.getResult());
        });
    }
    void set(const juce::File& f) { owner.load(pad, f); }

    DrumSamplerEditor& owner;
    const int pad;
    bool dragging = false;
    float lastActivity = 0.0f;
    std::unique_ptr<juce::FileChooser> chooser;
    Sample::Ptr shownSample;
    std::vector<float> peaks;
};

DrumSamplerEditor::DrumSamplerEditor(DrumSampler& s, AudioEngine* engine, Project* project)
    : sampler(s), kitControls(s, [](const juce::String& row) { return row == "Kit"; })
{
    kitChooser.setTooltip("Load a factory kit or clear all pad sounds. Kit changes can be undone.");
    kitChooser.onClick = [this] { showKitMenu(); };
    addAndMakeVisible(kitChooser);
    for (int i = 0; i < DrumSampler::kPads; ++i)
        addAndMakeVisible(padButtons.add(new PadButton(*this, i)));
    addAndMakeVisible(kitControls);
    hint.setText("Drop sounds on the pads. MIDI notes " + DrumSampler::noteNameForPad(0) + " to "
                 + DrumSampler::noteNameForPad(DrumSampler::kPads - 1) + " play them.", juce::dontSendNotification);
    hint.setFont(Theme::font(11.0f));
    hint.setColour(juce::Label::textColourId, Theme::textDim);
    addAndMakeVisible(hint);
    if (engine != nullptr && project != nullptr)
    {
        patterns = std::make_unique<DrumSequencer>(*engine, *project, sampler);
        patterns->setComponentID("drum-patterns");
        addChildComponent(*patterns);
        const auto findTrack = [engine, &sampler = sampler]
        {
            for (int track = 0; track < kNumTracks; ++track)
                if (engine->isTrackMidi(track) && engine->getInstrument(track) == &sampler)
                    return track;
            return -1;
        };
        static_assert(PatternArranger::kSlots == DrumPattern::kSlots);
        arranger = std::make_unique<PatternArranger>(PatternArranger::Callbacks {
            [project] { return project->getDrumArrangement(); },
            [project](const auto& slots) { project->setDrumArrangement(slots); },
            [project](int slot)
            {
                const auto pattern = project->getDrumPattern(slot);
                return PatternArranger::Slot { "P" + juce::String(slot + 1) + (pattern.hasHits() ? "" : " empty"),
                                               pattern.lengthBeats(), pattern.hasHits() };
            },
            [engine, findTrack]
            {
                const int track = findTrack();
                return track >= 0 ? "To " + engine->getTrack(track).name + " at the Arrange playhead"
                                  : juce::String("Drum track unavailable");
            },
            [engine, findTrack] { return findTrack() >= 0 && engine->getState() != AudioEngine::State::Recording; },
            [project, findTrack]
            {
                auto& edit = project->getEdit();
                return project->exportDrumArrangement(findTrack(), edit.tempoSequence.toBeats(edit.getTransport().getPosition()));
            }
        });
        arranger->setComponentID("drum-arranger");
        addChildComponent(*arranger);
        for (auto* tab : { &padsTab, &patternsTab, &arrangerTab })
        {
            tab->setColour(juce::TextButton::buttonOnColourId, Theme::accent);
            tab->setColour(juce::TextButton::textColourOnId, Theme::bg);
            addAndMakeVisible(*tab);
        }
        padsTab.setToggleState(true, juce::dontSendNotification);
        padsTab.onClick = [this] { showPatterns(false); };
        patternsTab.onClick = [this] { showPatterns(true); };
        arrangerTab.onClick = [this] { showTab(Tab::arranger); };
        stopPreview.setTooltip("Stop the pattern preview.");
        stopPreview.onClick = [this]
        {
            patterns->stopPreview();
            stopPreview.setVisible(false);
        };
        addChildComponent(stopPreview);
    }
    select(0);
    timerCallback();
    startTimerHz(30);
}

DrumSamplerEditor::~DrumSamplerEditor() { stopTimer(); }

void DrumSamplerEditor::showPatterns(bool visible)
{
    showTab(visible ? Tab::patterns : Tab::pads);
}

void DrumSamplerEditor::showTab(Tab tab)
{
    if (patterns == nullptr || activeTab == tab)
        return;

    activeTab = tab;
    const bool padsVisible = tab == Tab::pads;
    padsTab.setToggleState(padsVisible, juce::dontSendNotification);
    patternsTab.setToggleState(tab == Tab::patterns, juce::dontSendNotification);
    arrangerTab.setToggleState(tab == Tab::arranger, juce::dontSendNotification);
    for (auto* pad : padButtons)
        pad->setVisible(padsVisible);
    for (auto* component : { static_cast<juce::Component*>(&kitChooser), static_cast<juce::Component*>(&hint),
                             static_cast<juce::Component*>(&kitControls), static_cast<juce::Component*>(padControls.get()) })
        component->setVisible(padsVisible);
    patterns->setVisible(tab == Tab::patterns);
    arranger->setVisible(tab == Tab::arranger);
    if (tab == Tab::patterns)
        patterns->refresh();
    if (tab == Tab::arranger)
        arranger->refresh();
    stopPreview.setVisible(tab != Tab::patterns && patterns->isPreviewing());
    layout();
}

void DrumSamplerEditor::showKitMenu()
{
    using Kit = DrumSampler::FactoryKit;
    juce::PopupMenu menu;
    for (auto kit : { Kit::acoustic, Kit::electronic, Kit::empty })
        menu.addItem(static_cast<int>(kit) + 1, DrumSampler::kitName(kit), true, sampler.getFactoryKit() == kit);
    menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&kitChooser),
                       [safe = SafePointer<DrumSamplerEditor>(this)](int result)
    {
        if (safe != nullptr && result > 0)
        {
            safe->sampler.loadFactoryKit(static_cast<Kit>(result - 1));
            safe->timerCallback();
        }
    });
}

void DrumSamplerEditor::load(int pad, const juce::File& file)
{
    juce::String error;
    if (!sampler.loadPad(pad, file, error))
        warn("Couldn't load " + file.getFileName(), error);
    padButtons[pad]->repaint();
}

void DrumSamplerEditor::select(int pad)
{
    selected = pad;
    const auto row = DrumSampler::rowFor(pad);
    padControls = std::make_unique<EffectControls>(sampler, [row](const juce::String& r) { return r == row; });
    addAndMakeVisible(*padControls);
    for (auto* b : padButtons)
        b->repaint();
    layout();
}

void DrumSamplerEditor::layout()
{
    if (activeTab != Tab::pads)
    {
        const bool patternTab = activeTab == Tab::patterns;
        setSize(patternTab ? 1130 : 820, kMargin + 34 + (patternTab ? DrumSequencer::kHeight : PatternArranger::kHeight));
        return;
    }
    const int width = juce::jmax(padControls->naturalWidth(), kitControls.naturalWidth(),
                                (7 + DrumSampler::kSendCount) * EffectControls::kCellWidth);
    const int height = kMargin + 34 + 4 * kPadHeight + 3 * kGridGap + 8 + 18 + 8 + padControls->heightForWidth(width)
                       + kitControls.heightForWidth(width) + kMargin;
    if (getWidth() != width + 2 * kMargin || getHeight() != height)
        setSize(width + 2 * kMargin, height);
    else
        resized();
}

void DrumSamplerEditor::resized()
{
    auto r = getLocalBounds().reduced(kMargin, 0);
    r.removeFromTop(kMargin);
    auto toolbar = r.removeFromTop(26);
    if (patterns != nullptr)
    {
        arrangerTab.setBounds(toolbar.removeFromRight(96));
        toolbar.removeFromRight(4);
        patternsTab.setBounds(toolbar.removeFromRight(96));
        toolbar.removeFromRight(4);
        padsTab.setBounds(toolbar.removeFromRight(72));
    }
    kitChooser.setBounds(toolbar.removeFromLeft(160));
    toolbar.removeFromLeft(8);
    stopPreview.setBounds(toolbar.removeFromLeft(104));
    r.removeFromTop(8);
    if (activeTab != Tab::pads)
    {
        (activeTab == Tab::patterns ? static_cast<juce::Component&>(*patterns)
                                    : static_cast<juce::Component&>(*arranger)).setBounds(r);
        return;
    }
    auto grid = r.removeFromTop(4 * kPadHeight + 3 * kGridGap);
    const int padWidth = (grid.getWidth() - 3 * kGridGap) / 4;
    for (int i = 0; i < DrumSampler::kPads; ++i)
    {
        // Pad 1 bottom left, like a drum machine
        const int col = i % 4, rowFromBottom = i / 4;
        padButtons[i]->setBounds(grid.getX() + col * (padWidth + kGridGap),
                                 grid.getBottom() - (rowFromBottom + 1) * kPadHeight - rowFromBottom * kGridGap,
                                 padWidth, kPadHeight);
    }
    r.removeFromTop(8);
    hint.setBounds(r.removeFromTop(18));
    r.removeFromTop(8);
    if (padControls != nullptr)
        padControls->setBounds(r.removeFromTop(padControls->heightForWidth(r.getWidth())));
    kitControls.setBounds(r.removeFromTop(kitControls.heightForWidth(r.getWidth())));
}

void DrumSamplerEditor::paint(juce::Graphics& g) { g.fillAll(Theme::panel); }

void DrumSamplerEditor::timerCallback()
{
    const auto kit = sampler.getFactoryKit();
    kitChooser.setButtonText(kit == DrumSampler::FactoryKit::empty ? juce::String("Load Kit...")
                                                                  : "Kit: " + juce::String(DrumSampler::kitName(kit)));
    stopPreview.setVisible(activeTab != Tab::patterns && patterns != nullptr && patterns->isPreviewing());
    if (activeTab == Tab::arranger)
        arranger->refresh();
    for (auto* pad : padButtons)
        pad->refresh();
}

//==============================================================================
KeySamplerEditor::KeySamplerEditor(KeySampler& s, AudioEngine* e) : sampler(s), engine(e), controls(s)
{
    record.setColour(juce::TextButton::buttonOnColourId, Theme::record);
    record.setClickingTogglesState(false);
    record.onClick = [this] { toggleRecording(); };
    record.setTooltip("Record the input into the Sampler; click again to stop");
    detect.onClick = [this]
    {
        if (!sampler.detectRoot())
            warn("No clear note", "Couldn't hear one steady pitch in the sound. Set Root by ear instead.");
    };
    detect.setTooltip("Listen to the sound and set Root to its note");
    input.setTooltip("The input to record from");
    status.setFont(Theme::font(11.0f));
    status.setColour(juce::Label::textColourId, Theme::textDim);
    for (auto* c : std::initializer_list<juce::Component*> { &input, &record, &detect, &status, &keyboard, &controls })
        addAndMakeVisible(c);
    keyboard.setAvailableRange(24, 96);
    keyboard.setLowestVisibleKey(24);
    keyboard.setOctaveForMiddleC(4);   // middle C is C4, as Root shows it
    keyboard.setKeyWidth(14.0f);
    keyboard.setWantsKeyboardFocus(false);
    keyState.addListener(this);
    refreshInputs();
    record.setEnabled(engine != nullptr && !inputs.empty());

    const int width = juce::jmax(controls.naturalWidth(), 560);
    setSize(width + 2 * kMargin, kMargin + kWaveHeight + 8 + kToolbar + 8 + kKeys + 12 + controls.heightForWidth(width) + kMargin);
    startTimerHz(30);
}

KeySamplerEditor::~KeySamplerEditor()
{
    stopTimer();
    keyState.removeListener(this);
    if (recorder != nullptr && recorder->isRecording())
        recorder->stop({});
}

void KeySamplerEditor::refreshInputs()
{
    input.clear(juce::dontSendNotification);
    inputs.clear();
    if (engine == nullptr)
        return;
    for (auto& in : engine->getInputs())
    {
        inputs.push_back({ in.channel, in.numChannels });
        input.addItem(in.label.isNotEmpty() && in.label != in.name ? in.name + " (" + in.label + ")" : in.name, (int) inputs.size());
    }
    if (!inputs.empty())
        input.setSelectedItemIndex(0, juce::dontSendNotification);
}

juce::Rectangle<int> KeySamplerEditor::waveBounds() const
{
    return getLocalBounds().reduced(kMargin).removeFromTop(kWaveHeight);
}

void KeySamplerEditor::resized()
{
    auto r = getLocalBounds().reduced(kMargin);
    r.removeFromTop(kWaveHeight + 8);
    auto bar = r.removeFromTop(kToolbar);
    input.setBounds(bar.removeFromLeft(200));
    bar.removeFromLeft(8);
    record.setBounds(bar.removeFromLeft(90));
    bar.removeFromLeft(8);
    detect.setBounds(bar.removeFromRight(100));
    status.setBounds(bar.reduced(6, 0));
    r.removeFromTop(8);
    keyboard.setBounds(r.removeFromTop(kKeys));
    keyboard.setKeyWidth((float) keyboard.getWidth() / 43.0f);   // C1 to C7: 43 white keys, edge to edge
    r.removeFromTop(12);
    controls.setBounds(r);
}

void KeySamplerEditor::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    const auto wave = waveBounds().toFloat();
    g.setColour(Theme::laneA);
    g.fillRoundedRectangle(wave, 6.0f);
    const bool recording = recorder != nullptr && recorder->isRecording();
    auto sample = sampler.getSample();
    if (recording)
    {
        g.setColour(Theme::record);
        g.setFont(Theme::font(14.0f, true));
        g.drawText("Recording  " + juce::String(recorder->getSeconds(), 1) + " s", wave, juce::Justification::centred);
        const float level = juce::jlimit(0.0f, 1.0f, recorder->getLevel());
        g.fillRoundedRectangle(wave.reduced(10.0f).removeFromBottom(6.0f).withWidth((wave.getWidth() - 20.0f) * level), 3.0f);
    }
    else if (sample != nullptr)
    {
        const auto inner = wave.reduced(6.0f, 8.0f);
        drawWave(g, inner, peaks, Theme::accent.withAlpha(0.8f));
        auto marker = [&](float fraction, juce::Colour c, const juce::String& label)
        {
            const float x = inner.getX() + fraction * inner.getWidth();
            g.setColour(c);
            g.fillRect(x - 0.75f, inner.getY(), 1.5f, inner.getHeight());
            g.setFont(Theme::font(10.0f, true));
            g.drawText(label, juce::Rectangle<float>(x + 3.0f, inner.getY(), 60.0f, 12.0f), juce::Justification::topLeft);
        };
        marker(sampler.start->getCurrentValue(), Theme::text, "Start");
        if (sampler.loop->getCurrentValue() >= 0.5f)
            marker(sampler.loopStart->getCurrentValue(), Theme::mute, "Loop");
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(11.0f));
        g.drawText(sample->name + "   " + juce::String(sample->lengthSeconds(), 2) + " s",
                   wave.reduced(10.0f, 6.0f), juce::Justification::bottomRight);
    }
    else
    {
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(13.0f));
        g.drawText("Drop a sound here, load one below, or record one from an input",
                   wave, juce::Justification::centred);
    }
    if (dragging)
    {
        g.setColour(Theme::accent);
        g.drawRoundedRectangle(wave.reduced(1.0f), 6.0f, 2.0f);
    }
}

bool KeySamplerEditor::isInterestedInFileDrag(const juce::StringArray& files)
{
    return files.size() == 1 && isAudioFile(files[0]);
}

void KeySamplerEditor::filesDropped(const juce::StringArray& files, int, int)
{
    dragging = false;
    juce::String error;
    if (!sampler.loadFile(juce::File(files[0]), error))
        warn("Couldn't load " + juce::File(files[0]).getFileName(), error);
    repaint();
}

void KeySamplerEditor::toggleRecording()
{
    if (recorder != nullptr && recorder->isRecording())
    {
        finishRecording();
        return;
    }
    if (engine == nullptr || inputs.empty())
        return;
    const auto& in = inputs[(size_t) juce::jmax(0, input.getSelectedItemIndex())];
    recorder = std::make_unique<InputRecorder>(engine->getTracktion().getDeviceManager());
    recorder->onLimitReached = [this] { finishRecording(); };
    recorder->start(in.channel, in.numChannels);
    record.setButtonText("Stop");
    record.setToggleState(true, juce::dontSendNotification);
    input.setEnabled(false);
}

void KeySamplerEditor::finishRecording()
{
    auto sample = recorder->stop("Recording");
    record.setButtonText("Record");
    record.setToggleState(false, juce::dontSendNotification);
    input.setEnabled(true);
    juce::String error;
    if (!sampler.useRecording(sample, error))
        warn("Nothing recorded", error);
    repaint();
}

void KeySamplerEditor::timerCallback()
{
    auto sample = sampler.getSample();
    if (sample != shown)
    {
        shown = sample;
        peaks = sample != nullptr ? sample->peaks(juce::jmax(1, waveBounds().getWidth() - 12) / 2) : std::vector<float>();
        repaint(waveBounds());
    }
    else if ((recorder != nullptr && recorder->isRecording()) || sample != nullptr)
    {
        repaint(waveBounds());   // the level, or the markers following their knobs
    }
    if (recorder != nullptr && recorder->isRecording())
        status.setText({}, juce::dontSendNotification);
    else
        status.setText(sample != nullptr ? "Root " + juce::MidiMessage::getMidiNoteName(juce::roundToInt(sampler.root->getCurrentValue()), true, true, 4)
                                         : juce::String(), juce::dontSendNotification);
}

//==============================================================================
std::unique_ptr<te::Plugin::EditorComponent> createSamplerEditor(EffectPlugin& e, AudioEngine* engine, Project* project)
{
    if (auto* drums = dynamic_cast<DrumSampler*>(&e))
        return std::make_unique<DrumSamplerEditor>(*drums, engine, project);
    if (auto* keys = dynamic_cast<KeySampler*>(&e))
        return std::make_unique<KeySamplerEditor>(*keys, engine);
    return nullptr;
}
