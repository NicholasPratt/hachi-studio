#include "PluginWindows.h"
#include "Appliance.h"
#include "Busy.h"
#include "EffectEditor.h"
#include "SamplerEditors.h"
#include "PresetBar.h"
#include "../Audio/Effects.h"
#include "../Audio/PluginModulation.h"
#include "Theme.h"

namespace
{
    AudioEngine* midiEngine = nullptr;

    class ModulationPanel final : public juce::Component
    {
    public:
        ModulationPanel(te::Plugin& plugin, std::function<bool(const juce::String&, int, bool, float, int, float)> apply,
                        std::function<void()> remove)
        {
            const auto current = PluginModulation::find(plugin);
            for (auto* parameter : plugin.getAutomatableParameters())
            {
                parameterIds.add(parameter->paramID);
                target.addItem(parameter->getParameterName(), parameterIds.size());
                if (parameter == current.parameter)
                    target.setSelectedId(parameterIds.size(), juce::dontSendNotification);
            }
            target.setTextWhenNothingSelected("Choose a parameter");
            wave.addItemList(te::LFOModifier::getWaveNames(), 1);
            wave.setSelectedId(current.source != nullptr ? juce::roundToInt(current.source->wave.get()) + 1 : 1,
                               juce::dontSendNotification);
            polarity.addItem("Unipolar", 1);
            polarity.addItem("Bipolar", 2);
            polarity.setSelectedId(current.source == nullptr || current.source->bipolar.get() >= 0.5f ? 2 : 1,
                                   juce::dontSendNotification);

            auto rateTypes = te::ModifierCommon::getRateTypeChoices();
            rateTypes.set(0, "Free (Hz)");
            sync.addItemList(rateTypes, 1);
            sync.setSelectedId(current.source != nullptr ? juce::roundToInt(current.source->rateType.get()) + 1 : 1,
                               juce::dontSendNotification);
            sync.setTooltip("Choose a beat or bar division to sync the LFO to the song");
            sync.onChange = [this] { rate.setEnabled(sync.getSelectedId() == 1); };
            rate.setEnabled(sync.getSelectedId() == 1);

            rate.setRange(0.01, 50.0, 0.01);
            rate.setSkewFactorFromMidPoint(1.0);
            rate.setTextValueSuffix(" Hz");
            rate.setValue(current.source != nullptr ? current.source->rate.get() : 1.f, juce::dontSendNotification);
            intensity.setRange(0, 100, 0.1);
            intensity.setTextValueSuffix(" %");
            intensity.setValue(current.connection != nullptr ? 100.f * current.connection->value.get() : 25.f,
                               juce::dontSendNotification);
            for (auto* slider : { &rate, &intensity })
            {
                slider->setSliderStyle(juce::Slider::LinearHorizontal);
                slider->setTextBoxStyle(juce::Slider::TextBoxRight, false, 72, 24);
                slider->setScrollWheelEnabled(false);
            }

            const juce::StringArray captions { "Parameter", "Waveform", "Polarity", "Rate Sync", "Rate", "Intensity" };
            for (int i = 0; i < captions.size(); ++i)
            {
                labels[(size_t) i].setText(captions[i], juce::dontSendNotification);
                addAndMakeVisible(labels[(size_t) i]);
            }
            for (auto* control : fields())
                addAndMakeVisible(*control);
            addAndMakeVisible(applyButton);
            addAndMakeVisible(removeButton);
            removeButton.setEnabled(current.source != nullptr);
            applyButton.setEnabled(target.getSelectedId() != 0);
            target.onChange = [this] { applyButton.setEnabled(target.getSelectedId() != 0); };
            applyButton.onClick = [this, apply = std::move(apply)]
            {
                if (target.getSelectedId() > 0
                    && apply(parameterIds[target.getSelectedId() - 1], wave.getSelectedId() - 1,
                             polarity.getSelectedId() == 2, (float) rate.getValue(), sync.getSelectedId() - 1,
                             (float) (intensity.getValue() / 100.0)))
                    dismiss();
            };
            removeButton.onClick = [this, remove = std::move(remove)]
            {
                remove();
                dismiss();
            };
            setSize(370, 240);
        }

        void paint(juce::Graphics& g) override { g.fillAll(Theme::panel); }

        void resized() override
        {
            auto area = getLocalBounds().reduced(12);
            const auto controls = fields();
            for (size_t i = 0; i < controls.size(); ++i)
            {
                auto row = area.removeFromTop(30).withHeight(24);
                labels[i].setBounds(row.removeFromLeft(84));
                controls[i]->setBounds(row);
            }
            auto buttons = area.removeFromBottom(26);
            applyButton.setBounds(buttons.removeFromRight(80));
            removeButton.setBounds(buttons.removeFromLeft(80));
        }

    private:
        std::array<juce::Component*, 6> fields() { return { &target, &wave, &polarity, &sync, &rate, &intensity }; }

        void dismiss()
        {
            if (auto* box = findParentComponentOfClass<juce::CallOutBox>())
                box->dismiss();
        }

        juce::StringArray parameterIds;
        std::array<juce::Label, 6> labels;
        juce::ComboBox target, wave, polarity, sync;
        juce::Slider rate, intensity;
        juce::TextButton applyButton { "Apply" }, removeButton { "Remove" };
    };

    /**
        The strip above a plugin's editor for MIDI assign. With Learn on, touch a control in
        the plugin, then move a knob or fader on a MIDI controller: that controller now moves
        the control. Learn stays on for the next one until it's switched off. The MIDI button
        lists this plugin's assignments, to remove them.
    */
    class MidiLearnBar : public juce::Component, private juce::Timer
    {
    public:
        static constexpr int kHeight = 30, kMinWidth = 462;

        MidiLearnBar(te::Plugin& p, AudioEngine& e) : plugin(p), engine(e)
        {
            learn.setClickingTogglesState(true);
            learn.setColour(juce::TextButton::buttonOnColourId, Theme::record);
            learn.setColour(juce::TextButton::textColourOnId, juce::Colours::white);
            learn.setTooltip("Touch a control in the plugin, then move a knob or fader on your MIDI controller");
            learn.onClick = [this] { setLearning(learn.getToggleState()); };
            addAndMakeVisible(learn);

            modulate.setTooltip("Modulate a plug-in parameter with an LFO");
            modulate.onClick = [this] { showModulation(); };
            modulate.setEnabled(PluginModulation::getModifierList(plugin) != nullptr
                                && !plugin.getAutomatableParameters().isEmpty());
            addAndMakeVisible(modulate);

            assigned.setTooltip("This plugin's MIDI assignments");
            assigned.onClick = [this] { showAssignments(); };
            addAndMakeVisible(assigned);

            writeMode.addItem("Latch", 1);
            writeMode.addItem("Touch", 2);
            writeMode.setSelectedId(1, juce::dontSendNotification);
            writeMode.setTooltip("Automation write mode for the next MIDI assignment");
            addChildComponent(writeMode);

            status.setColour(juce::Label::textColourId, Theme::textDim);
            status.setFont(Theme::font(12.0f));
            addAndMakeVisible(status);
            for (auto* c : { (juce::Component*) &learn, (juce::Component*) &modulate, (juce::Component*) &assigned })
                c->setWantsKeyboardFocus(false);

            showAssigned();
            setSize(400, kHeight);
            startTimerHz(4);   // keeps the count right after undo
        }

        ~MidiLearnBar() override { setLearning(false); }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::panel);
            g.setColour(Theme::bg);
            g.drawHorizontalLine(getHeight() - 1, 0.0f, (float) getWidth());
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(6, 4);
            learn.setBounds(r.removeFromLeft(92));
            modulate.setBounds(r.removeFromLeft(82).withTrimmedLeft(4));
            assigned.setBounds(r.removeFromRight(76));
            if (learning)
                writeMode.setBounds(r.removeFromLeft(76).withTrimmedLeft(4));
            r.removeFromLeft(8);
            status.setBounds(r);
        }

    private:
        static inline juce::Component::SafePointer<MidiLearnBar> activeLearner;

        void setLearning(bool on)
        {
            if (on)
            {
                if (activeLearner != nullptr && activeLearner != this)
                    activeLearner->setLearning(false);   // one window learns at a time
                activeLearner = this;
                learning = true;
                touched = nullptr;
                snapshot();
                learnStarted = juce::Time::getMillisecondCounterHiRes();
                engine.onMidiLearn = [this](int channel, int controller) { controllerMoved(channel, controller); };
                status.setText("Touch a control in " + plugin.getName() + "...", juce::dontSendNotification);
                startTimerHz(20);
            }
            else if (learning)
            {
                learning = false;
                if (activeLearner == this)
                {
                    engine.onMidiLearn = nullptr;
                    activeLearner = nullptr;
                }
                status.setText({}, juce::dontSendNotification);
                startTimerHz(4);
            }
            writeMode.setVisible(learning);
            resized();
            learn.setToggleState(learning, juce::dontSendNotification);
            learn.setButtonText(learning ? "Learning..." : "MIDI Learn");
        }

        void snapshot()
        {
            values.clear();
            for (auto* p : plugin.getAutomatableParameters())
                values[p] = p->valueRange.convertTo0to1(p->getCurrentExplicitValue());
        }

        void timerCallback() override
        {
            showAssigned();
            if (!learning)
                return;

            // The control the user touched is the one whose value moved. Some plugins move
            // parameters by themselves (meters, LFOs): anything that moves in the first moments
            // of learning is ignored.
            const bool settling = juce::Time::getMillisecondCounterHiRes() - learnStarted < 400.0;
            for (auto* p : plugin.getAutomatableParameters())
            {
                const float v = p->valueRange.convertTo0to1(p->getCurrentExplicitValue());
                auto it = values.find(p);
                if (it == values.end() || std::abs(it->second - v) < 1.0e-4f)
                    continue;
                it->second = v;
                if (settling)
                    restless.insert(p);
                else if (restless.count(p) == 0 && touched != p)
                {
                    touched = p;
                    status.setText(p->getParameterName() + ": now move a knob or fader on your MIDI controller",
                                   juce::dontSendNotification);
                }
            }
        }

        void controllerMoved(int channel, int controller)
        {
            if (touched == nullptr)
            {
                status.setText("Touch a control in " + plugin.getName() + " first, then move the MIDI control",
                               juce::dontSendNotification);
                return;
            }
            engine.assignMidi(AudioEngine::parameterKey(*touched), channel, controller,
                              writeMode.getSelectedId() == 2 ? AudioEngine::MidiWriteMode::Touch
                                                            : AudioEngine::MidiWriteMode::Latch);
            status.setText(touched->getParameterName() + " follows CC " + juce::String(controller)
                               + " on channel " + juce::String(channel) + ". Touch another control, or stop learning.",
                           juce::dontSendNotification);
            touched = nullptr;
            snapshot();
            showAssigned();
        }

        /** This plugin's assignments, with their parameters. */
        std::vector<std::pair<AudioEngine::MidiAssignment, te::AutomatableParameter*>> mine() const
        {
            std::vector<std::pair<AudioEngine::MidiAssignment, te::AutomatableParameter*>> out;
            const auto params = plugin.getAutomatableParameters();
            for (auto& a : engine.getMidiAssignments())
                for (auto* p : params)
                    if (AudioEngine::parameterKey(*p) == a.key)
                        out.push_back({ a, p });
            return out;
        }

        void showAssigned()
        {
            const auto count = (int) mine().size();
            const auto text = count == 0 ? juce::String("MIDI") : "MIDI (" + juce::String(count) + ")";
            if (assigned.getButtonText() != text)
                assigned.setButtonText(text);
        }

        void showModulation()
        {
            auto content = std::make_unique<ModulationPanel>(plugin,
                [safe = SafePointer<MidiLearnBar>(this)](const juce::String& id, int wave, bool bipolar, float rate, int rateType, float intensity)
                {
                    if (safe != nullptr)
                        for (auto* parameter : safe->plugin.getAutomatableParameters())
                            if (parameter->paramID == id)
                                return PluginModulation::apply(safe->plugin, *parameter, wave, bipolar, rate, rateType, intensity);
                    return false;
                },
                [safe = SafePointer<MidiLearnBar>(this)]
                {
                    if (safe == nullptr)
                        return;
                    auto& undo = safe->plugin.edit.getUndoManager();
                    undo.beginNewTransaction("Remove plug-in modulation");
                    PluginModulation::remove(safe->plugin);
                    undo.beginNewTransaction();
                });
            juce::CallOutBox::launchAsynchronously(std::move(content), modulate.getScreenBounds(), nullptr);
        }

        void showAssignments()
        {
            const auto list = mine();
            juce::PopupMenu menu;
            if (list.empty())
                menu.addItem(-1, "Nothing assigned yet: click MIDI Learn", false);
            else
                menu.addSectionHeader("Click one to remove it");
            for (size_t i = 0; i < list.size(); ++i)
                menu.addItem((int) i + 1, list[i].second->getParameterName() + "   CC " + juce::String(list[i].first.controller)
                                              + ", ch " + juce::String(list[i].first.channel));
            if (list.size() > 1)
            {
                menu.addSeparator();
                menu.addItem(1000, "Remove All");
            }

            std::vector<juce::String> keys;
            for (auto& [a, p] : list)
                keys.push_back(a.key);
            menu.showMenuAsync(juce::PopupMenu::Options().withTargetComponent(&assigned),
                               [safe = SafePointer<MidiLearnBar>(this), keys](int result)
            {
                if (safe == nullptr || result <= 0)
                    return;
                if (result == 1000)
                    for (auto& k : keys)
                        safe->engine.removeMidiAssignment(k);
                else if (result - 1 < (int) keys.size())
                    safe->engine.removeMidiAssignment(keys[(size_t) (result - 1)]);
                safe->showAssigned();
            });
        }

        te::Plugin& plugin;
        AudioEngine& engine;
        juce::TextButton learn { "MIDI Learn" }, modulate { "Modulate" }, assigned { "MIDI" };
        juce::Label status;
        juce::ComboBox writeMode;
        bool learning = false;
        double learnStarted = 0;
        std::map<te::AutomatableParameter*, float> values;
        std::set<te::AutomatableParameter*> restless;
        te::AutomatableParameter* touched = nullptr;
    };

    /** Exposes parameters for plugins without a working native editor. */
    class ParameterEditor final : public te::Plugin::EditorComponent
    {
    public:
        explicit ParameterEditor(juce::AudioProcessor& processor) : editor(processor)
        {
            addAndMakeVisible(editor);
            setSize(editor.getWidth(), editor.getHeight());
        }

        bool allowWindowResizing() override { return true; }
        juce::ComponentBoundsConstrainer* getBoundsConstrainer() override { return editor.getConstrainer(); }
        void resized() override { editor.setBounds(getLocalBounds()); }

    private:
        juce::GenericAudioProcessorEditor editor;
    };

    /** The window's content: the MIDI Learn strip above the plugin's editor. Follows the
        editor's size, so plugins that resize themselves still fit. Hachi Studio's own editors are
        drawn larger or smaller to fit the window, at a size remembered for each effect. */
    class WindowContent : public juce::Component
    {
    public:
        WindowContent(te::Plugin& p, std::unique_ptr<te::Plugin::EditorComponent> e) : plugin(p), editor(std::move(e))
        {
            if (auto* effect = dynamic_cast<EffectPlugin*>(&plugin))
            {
                scalable = true;
                scale = savedScale = settings().getDoubleValue(scaleKey(), 1.0);
                presets = std::make_unique<PresetBar>(*effect);
                addAndMakeVisible(*presets);
            }
            if (midiEngine != nullptr)
            {
                bar = std::make_unique<MidiLearnBar>(plugin, *midiEngine);
                addAndMakeVisible(*bar);
            }
            addAndMakeVisible(*editor);
            scale = limitScale(scale);
            fit();
        }

        ~WindowContent() override
        {
            if (scalable && userScaled && std::abs(scale - savedScale) > 0.005)
                settings().setValue(scaleKey(), scale);
        }

        bool isScalable() const { return scalable; }

        /** The size nearest this one that keeps the editor's shape, following whichever of the
            width and height is being dragged. */
        juce::Point<int> scaledSize(juce::Point<int> wanted)
        {
            const double fromWidth = wanted.x / (double) editor->getWidth();
            const double fromHeight = (wanted.y - barHeight()) / (double) editor->getHeight();
            userScaled = true;
            return sizeAt(limitScale(std::abs(fromWidth - scale) > std::abs(fromHeight - scale) ? fromWidth : fromHeight));
        }

        te::Plugin::EditorComponent& getEditor() { return *editor; }

        void resized() override
        {
            auto r = getLocalBounds();
            if (presets != nullptr)
                presets->setBounds(r.removeFromTop(PresetBar::kHeight));
            if (bar != nullptr)
                bar->setBounds(r.removeFromTop(MidiLearnBar::kHeight));
            if (scalable)
            {
                if (!fitting)
                {
                    const juce::ScopedValueSetter<bool> guard(fitting, true);
                    scale = juce::jmax(0.1, juce::jmin(r.getWidth() / (double) editor->getWidth(),
                                                       r.getHeight() / (double) editor->getHeight()));
                    placeEditor();
                }
            }
            else if (!fitting)
                editor->setBounds(editor->allowWindowResizing() ? r : r.withSize(editor->getWidth(), editor->getHeight()));
        }

        void childBoundsChanged(juce::Component* child) override
        {
            if (child == editor.get() && !(scalable && fitting))
                fit();
        }

    private:
        void fit()
        {
            const juce::ScopedValueSetter<bool> guard(fitting, true);
            if (scalable)
                placeEditor();
            else
                editor->setTopLeftPosition(0, barHeight());
            const auto size = sizeAt(scale);
            setSize(size.x, size.y);
        }

        void placeEditor()
        {
            editor->setTopLeftPosition(0, 0);
            editor->setTransform(juce::AffineTransform::scale((float) scale).translated(0.0f, (float) barHeight()));
        }

        int barHeight() const
        {
            return (bar != nullptr ? MidiLearnBar::kHeight : 0) + (presets != nullptr ? PresetBar::kHeight : 0);
        }

        juce::Point<int> sizeAt(double s) const
        {
            return { juce::jmax(bar != nullptr ? MidiLearnBar::kMinWidth : 8, juce::roundToInt(editor->getWidth() * s)),
                     juce::roundToInt(editor->getHeight() * s) + barHeight() };
        }

        /** Between readable and the screen's size. */
        double limitScale(double s) const
        {
            double most = 3.0;
            if (const auto* display = juce::Desktop::getInstance().getDisplays().getDisplayForRect(getScreenBounds()))
            {
                const auto area = display->userBounds.toNearestInt();
                most = juce::jmin(most, area.getWidth() / (double) editor->getWidth(),
                                  (area.getHeight() - barHeight() - 30) / (double) editor->getHeight());
            }
            return juce::jlimit(0.6, juce::jmax(0.6, most), s);
        }

        juce::PropertiesFile& settings() const { return plugin.engine.getPropertyStorage().getPropertiesFile(); }
        juce::String scaleKey() const { return "windowScale_" + plugin.getPluginType(); }

        std::unique_ptr<PresetBar> presets;
        std::unique_ptr<MidiLearnBar> bar;
        te::Plugin& plugin;
        std::unique_ptr<te::Plugin::EditorComponent> editor;
        bool fitting = false, scalable = false, userScaled = false;
        double scale = 1.0, savedScale = 1.0;
    };

    /** Keeps the shape of Hachi Studio's own editors while their window is resized. */
    struct ScaledWindowConstrainer final : juce::ComponentBoundsConstrainer
    {
        std::function<WindowContent*()> content;
        std::function<juce::BorderSize<int>()> frame;

        void checkBounds(juce::Rectangle<int>& bounds, const juce::Rectangle<int>& old, const juce::Rectangle<int>& limits,
                         bool top, bool left, bool bottom, bool right) override
        {
            if (auto* c = content(); c != nullptr && c->isScalable()
                && (bounds.getWidth() != old.getWidth() || bounds.getHeight() != old.getHeight()))
            {
                const auto border = frame();
                const auto inner = border.subtractedFrom(bounds);
                const auto size = c->scaledSize({ inner.getWidth(), inner.getHeight() });
                bounds.setSize(size.x + border.getLeftAndRight(), size.y + border.getTopAndBottom());
                if (left)
                    bounds.setX(old.getRight() - bounds.getWidth());
                if (top)
                    bounds.setY(old.getBottom() - bounds.getHeight());
                return;
            }
            ComponentBoundsConstrainer::checkBounds(bounds, old, limits, top, left, bottom, right);
        }
    };

    class PluginWindow final : public juce::DocumentWindow, private juce::Timer
    {
    public:
        explicit PluginWindow(te::Plugin& p)
            : DocumentWindow(windowTitle(p), Theme::panel, DocumentWindow::closeButton), plugin(p)
        {
            setUsingNativeTitleBar(true);
            constrainer.content = [this] { return dynamic_cast<WindowContent*>(getContentComponent()); };
            constrainer.frame = [this]
            {
                if (auto* peer = getPeer())
                    if (const auto size = peer->getFrameSizeIfPresent())
                        return juce::BorderSize<int>(*size);
                return juce::BorderSize<int>();
            };
            constrainer.setMinimumOnscreenAmounts(80, 80, 80, 80);
            setConstrainer(&constrainer);
            // Floats above the main window until closed: but only while Hachi Studio is the active app
            // and no dialog is up, so it never covers other apps or an alert. Popup menus (drop-down
            // lists) and call-outs are modal too, but aren't dialogs: dropping the window for one would
            // let the full-screen main window cover it. In appliance mode there are no other apps, and
            // Linux's idea of the active app flickers as focus moves between our own windows.
            floating.tick = [this]
            {
                auto* modal = juce::Component::getCurrentlyModalComponent();
                const bool dialogUp = dynamic_cast<juce::TopLevelWindow*>(modal) != nullptr;
                const bool shouldFloat = (Appliance::isOn() || juce::Process::isForegroundProcess()) && !dialogUp;
                if (shouldFloat != isAlwaysOnTop())
                    setAlwaysOnTop(shouldFloat);
            };
            floating.tick();
            floating.startTimer(250);
            setStatus("Opening plugin editor…");
            setTopLeftPosition(plugin.windowState->choosePositionForPluginWindow());
            ensureOnScreen();
            trackBounds = true;

            // Give the desktop window a peer before asking the plugin to build its view.
            startTimer(50);
        }

        ~PluginWindow() override
        {
            floating.stopTimer();
            stopTimer();
            trackBounds = false;
            plugin.edit.flushPluginStateIfNeeded(plugin);
            clearContentComponent();
            removeFromDesktop();   // while the constrainer its peer uses still exists
        }

        void recreateEditorAsync()
        {
            // Release the editor now, before Tracktion can replace the processor.
            setStatus("Reopening plugin editor…");
            startTimer(50);
        }

        void showDrumPatterns()
        {
            if (auto* content = dynamic_cast<WindowContent*>(getContentComponent()))
                if (auto* drums = dynamic_cast<DrumSamplerEditor*>(&content->getEditor()))
                {
                    drums->showPatterns(true);
                    ensureOnScreen();
                    return;
                }
            showPatternsWhenReady = true;
        }

    private:
        static juce::String windowTitle(te::Plugin& p)
        {
            if (auto* track = p.getOwnerTrack())
                return p.getName() + " - " + track->getName();
            return p.getName() + " - Master";
        }

        void timerCallback() override
        {
            if (!isShowing() || isCurrentlyBlockedByAnotherModalComponent())
                return;

            auto* external = dynamic_cast<te::ExternalPlugin*>(&plugin);
            if (external != nullptr && external->isInitialisingAsync())
                return;

            stopTimer();
            auto* processor = external != nullptr ? external->getAudioPluginInstance() : nullptr;
            if (external != nullptr && processor == nullptr)
            {
                setStatus(external->getLoadError());
                return;
            }

            JUCE_AUTORELEASEPOOL
            {
                std::unique_ptr<te::Plugin::EditorComponent> editor;
                {
                    struct Blocker : juce::Component { void inputAttemptWhenModal() override {} };
                    Blocker blocker;
                    blocker.enterModalState(false);
                    editor = plugin.createEditor();
                }
                if (editor == nullptr && processor != nullptr && !processor->getParameters().isEmpty())
                    editor = std::make_unique<ParameterEditor>(*processor);
                if (std::exchange(showPatternsWhenReady, false))
                    if (auto* drums = dynamic_cast<DrumSamplerEditor*>(editor.get()))
                        drums->showPatterns(true);

                if (editor == nullptr)
                {
                    setStatus("This plugin did not provide an editor or any adjustable parameters.");
                    return;
                }

                const bool editorResizes = editor->allowWindowResizing();
                auto* content = new WindowContent(plugin, std::move(editor));
                setContentOwned(content, true);
                setResizable(editorResizes || content->isScalable(), false);
                ensureOnScreen();
            }
        }

        void setStatus(const juce::String& message)
        {
            auto status = std::make_unique<juce::Label>();
            status->setFont(Theme::font(14.0f));
            status->setColour(juce::Label::textColourId, Theme::text);
            status->setJustificationType(juce::Justification::centred);
            status->setText(message, juce::dontSendNotification);
            status->setSize(420, 92);
            setContentOwned(status.release(), true);
            setResizable(false, false);
            ensureOnScreen();
        }

        void ensureOnScreen()
        {
            const auto bounds = getBounds();
            const auto title = bounds.withHeight(28);
            const auto& displays = juce::Desktop::getInstance().getDisplays();
            for (const auto& area : displays.getRectangleList(true))
                if (auto visible = title.getIntersection(area); visible.getWidth() >= 80 && visible.getHeight() >= 20)
                    return;

            const auto* display = displays.getDisplayForRect(bounds);
            if (display == nullptr)
                display = displays.getPrimaryDisplay();
            if (display != nullptr)
            {
                const auto area = display->userBounds.toNearestInt();
                setTopLeftPosition(area.getX() + juce::jmax(0, (area.getWidth() - getWidth()) / 2),
                                   area.getY() + juce::jmax(0, (area.getHeight() - getHeight()) / 2));
            }
        }

        void broughtToFront() override
        {
            juce::DocumentWindow::broughtToFront();
            ensureOnScreen();
        }

        void moved() override
        {
            if (trackBounds)
            {
                plugin.windowState->lastWindowBounds = getBounds();
                plugin.edit.pluginChanged(plugin);
            }
        }

        void closeButtonPressed() override { plugin.windowState->closeWindowExplicitly(); }
        float getDesktopScaleFactor() const override { return 1.0f; }

        te::Plugin& plugin;
        ScaledWindowConstrainer constrainer;
        bool trackBounds = false;
        bool showPatternsWhenReady = false;
        struct Floating : juce::Timer
        {
            std::function<void()> tick;
            void timerCallback() override { tick(); }
        } floating;
    };
}

std::unique_ptr<juce::Component> PluginWindowBehaviour::createPluginWindow(te::PluginWindowState& state)
{
    auto* ws = dynamic_cast<te::Plugin::WindowState*>(&state);
    if (ws == nullptr)
        return {};

    return std::make_unique<PluginWindow>(ws->plugin);
}

void PluginWindowBehaviour::recreatePluginWindowContentAsync(te::Plugin& plugin)
{
    if (auto* window = dynamic_cast<PluginWindow*>(plugin.windowState->pluginWindow.get()))
        return window->recreateEditorAsync();
    UIBehaviour::recreatePluginWindowContentAsync(plugin);
}

//==============================================================================
void showPluginManager(AudioEngine& audio)
{
    auto& engine = audio.getTracktion();
    auto& manager = engine.getPluginManager();

    auto* list = new juce::PluginListComponent(manager.pluginFormatManager,
                                               manager.knownPluginList,
                                               engine.getTemporaryFileManager().getTempFile("PluginScanDeadMansPedal"),
                                               std::addressof(engine.getPropertyStorage().getPropertiesFile()),
                                               true);
    // Hachi Studio's own effects and instruments aren't scanned plugins, so the list doesn't show
    // them: say what they are and where to find them, above it.
    struct WithBuiltIns : juce::Component
    {
        explicit WithBuiltIns(juce::Component* l) : list(l)
        {
            juce::StringArray effects, instruments, midi;
            for (auto& t : EffectPlugin::getTypes())
                (t.kind == EffectPlugin::Kind::Instrument ? instruments : t.kind == EffectPlugin::Kind::MidiEffect ? midi : effects).add(t.name);
            note.setText("Hachi Studio's own (always available, no scan needed)\n"
                         "Effects, in the + menu of any insert slot: " + effects.joinIntoString(", ") + "\n"
                         "Instruments, in a MIDI track's instrument menu: " + instruments.joinIntoString(", ") + "\n"
                         "MIDI effects, in the + menu of a MIDI track: " + midi.joinIntoString(", "),
                         juce::dontSendNotification);
            note.setFont(Theme::font(12.0f));
            note.setColour(juce::Label::textColourId, Theme::text);
            note.setJustificationType(juce::Justification::topLeft);
            addAndMakeVisible(note);
            addAndMakeVisible(*list);
            setSize(760, 600);
        }
        void resized() override
        {
            auto r = getLocalBounds();
            note.setBounds(r.removeFromTop(80).reduced(12, 8));
            list->setBounds(r);
        }
        juce::Label note;
        std::unique_ptr<juce::Component> list;
    };

    juce::DialogWindow::LaunchOptions options;
    options.content.setOwned(new WithBuiltIns(list));
    options.dialogTitle = "Plugins";
    options.dialogBackgroundColour = Theme::panel;
    options.escapeKeyTriggersCloseButton = true;
    options.useNativeTitleBar = true;
    options.resizable = true;
    options.useBottomRightCornerResizer = true;
    options.launchAsync();
}

bool showsThirdPartyPlugins(AudioEngine& audio)
{
    return audio.getTracktion().getPropertyStorage().getPropertiesFile().getBoolValue("showThirdPartyPlugins", true);
}

void setShowsThirdPartyPlugins(AudioEngine& audio, bool show)
{
    auto& props = audio.getTracktion().getPropertyStorage().getPropertiesFile();
    props.setValue("showThirdPartyPlugins", show);
    props.saveIfNeeded();
}

void PluginWindowBehaviour::runTaskWithProgressBar(te::ThreadPoolJobWithProgress& task)
{
    Busy::run(task.getJobName(),
              [&task] { while (task.runJob() == juce::ThreadPoolJob::jobNeedsRunningAgain) {} },
              [&task] { return task.getCurrentTaskProgress(); });
}

void PluginWindowBehaviour::setEngine(AudioEngine* e, Project* project)
{
    midiEngine = e;
    EffectEditor::install(e, project);   // Hachi Studio's own effects open in the same windows
}

void PluginWindowBehaviour::showDrumPatterns(DrumSampler& sampler)
{
    sampler.showWindowExplicitly();
    if (auto* window = dynamic_cast<PluginWindow*>(sampler.windowState->pluginWindow.get()))
        window->showDrumPatterns();
}
