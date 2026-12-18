#include "PedalboardWindow.h"
#include "../Audio/Pedalboard.h"
#include "../Audio/Drive.h"
#include "Theme.h"
#include "AutomationMenus.h"

namespace
{
    using namespace Pedalboard;
    const juce::Colour cream { 0xfffff0ce }, ink { 0xff16151a };

    struct Face
    {
        const char* name;
        juce::uint32 paint;
        std::array<const char*, 4> controls;
        const char* type = nullptr;   // a choice shown under the name, so the pedal's voice can be swapped
    };

    const Face faces[] {
        { "QUACK",  0xff146854, { "sensitivity", "sweep", "resonance", "mix" } },
        { "SQUEEZE", 0xff953845, { "threshold", "ratio", "attack", "makeup" } },
        { "VOLT", 0xffae4b1b, { "drive", "tone", "mix", "level" }, "model" },
        { "TIDAL", 0xff235c95, { "rate", "depth", nullptr, "mix" }, "mode" },
        { "ORBIT", 0xff583d91, { "time", "feedback", "highCut", "mix" } },
        { "HALL", 0xff146874, { "preDelay", "decay", "lowCut", "mix" } },
        { "BRICK", 0xff765025, { "gain", "ceiling", "release", nullptr } }
    };
    const std::array<const char*, 2> gateControls { "threshold", "release" };
    // The gate strip sits between the title row and the pedals.
    constexpr int gateTop = 56, pedalTop = 130;

    template<class Base>
    struct LaneControl : Base
    {
        std::function<void()> showLanes;
        void mouseDown(const juce::MouseEvent& e) override
        {
            if (e.mods.isPopupMenu() && showLanes)
                showLanes();
            else
                Base::mouseDown(e);
        }
    };

    class Dial final : public LaneControl<juce::Slider>
    {
    public:
        Dial()
        {
            setSliderStyle(RotaryHorizontalVerticalDrag);
            setTextBoxStyle(NoTextBox, false, 0, 0);
            setScrollWheelEnabled(false);
        }

        void paint(juce::Graphics& g) override
        {
            const auto centre = getLocalBounds().toFloat().getCentre();
            const auto circle = getLocalBounds().toFloat().reduced(6);
            for (int tick = 0; tick <= 10; ++tick)
            {
                const float angle = -2.45f + .49f * (float) tick;
                g.setColour(cream.withAlpha(.72f));
                g.drawLine({ centre.getPointOnCircumference(19, angle), centre.getPointOnCircumference(21, angle) }, 1.f);
            }
            g.setColour(ink.withAlpha(.58f));
            g.fillEllipse(circle.translated(0, 3));
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff605d59), circle.getTopLeft(), ink, circle.getBottomLeft(), false));
            g.fillEllipse(circle);
            g.setColour(ink);
            g.fillEllipse(circle.reduced(3));
            g.setColour(cream);
            const float angle = -2.45f + 4.9f * (float) valueToProportionOfLength(getValue());
            g.drawLine({ centre.getPointOnCircumference(5, angle), centre.getPointOnCircumference(16, angle) }, 2.6f);
        }
    };

    class Board final : public juce::Component, private juce::Timer
    {
    public:
        Board(AudioEngine& e, Project& p, int t)
            : engine(e), project(p), track(t), type(kind(e, t)), identity(e.getAudioTrack(t)->state)
        {
            const auto names = presets(type);
            juce::String previous;
            for (int i = 0; i < names.size(); ++i)
            {
                const auto genre = names[i].upToFirstOccurrenceOf(" / ", false, false);
                if (genre != previous)
                    patches.addSectionHeading(genre);
                previous = genre;
                patches.addItem(names[i].fromFirstOccurrenceOf(" / ", false, false), i + 1);
            }
            patches.onChange = [this]
            {
                if (valid() && recall(engine, track, patches.getSelectedId() - 1))
                    project.markDirty();
                refresh();
            };
            patches.setTooltip("Load the full rig. With preset automation, change the sound from the playhead.");
            addAndMakeVisible(patches);
            patches.showLanes = [this] { showLanes(get(0), "boardPreset"); };
            for (auto* button : { &previousPreset, &nextPreset })
            {
                const int step = button == &nextPreset ? 1 : -1;
                button->setTooltip(step > 0 ? "Next preset" : "Previous preset");
                button->setTitle(button->getTooltip());
                button->onClick = [this, step]
                {
                    const int n = patches.getNumItems();
                    if (n > 0)
                        patches.setSelectedItemIndex((patches.getSelectedItemIndex() + n + step) % n, juce::sendNotificationSync);
                };
                addAndMakeVisible(*button);
            }
            for (int i = 0; i < count; ++i)
            {
                const auto& face = faceFor(i);
                auto& pedal = switches[(size_t) i];
                pedal.setTitle(juce::String(face.name) + " bypass");
                pedal.setTooltip("Switch this pedal on or off");
                pedal.setAlpha(0.f);
                pedal.showLanes = [this, i] { showLanes(get(i), "pedalOn"); };
                pedal.onClick = [this, i]
                {
                    if (auto* effect = get(i))
                    {
                        project.getEdit().getUndoManager().beginNewTransaction("Switch pedal");
                        toggle(*effect);
                        project.markDirty();
                        refresh();
                    }
                };
                addAndMakeVisible(pedal);
                if (face.type != nullptr)
                    if (auto* effect = get(i))
                        if (auto* choice = parameter(*effect, face.type))
                        {
                            auto& box = types[(size_t) i];
                            juce::StringArray names;
                            for (const auto& control : effect->getControls())
                                if (control.param == choice)
                                    names = control.choices;
                            for (int k = 0; k < names.size(); ++k)
                                box.addItem(names[k], k + 1);
                            box.setTitle(juce::String(face.name) + " " + choice->getParameterName());
                            box.setTooltip("Swap the pedal's " + choice->getParameterName().toLowerCase());
                            box.setJustificationType(juce::Justification::centred);
                            box.showLanes = [this, i] { showLanes(get(i), faceFor(i).type); };
                            box.onChange = [this, i, &box]
                            {
                                if (auto* target = get(i))
                                    if (auto* param = parameter(*target, faceFor(i).type); param && box.getSelectedId() > 0)
                                    {
                                        project.getEdit().getUndoManager().beginNewTransaction("Change pedal type");
                                        param->setParameter((float) (box.getSelectedId() - 1), juce::sendNotification);
                                        project.markDirty();
                                    }
                                refresh();
                            };
                            addAndMakeVisible(box);
                        }
                for (int j = 0; j < 4; ++j)
                {
                    if (!face.controls[(size_t) j]) continue;
                    auto& dial = knobs[(size_t) (i * 4 + j)];
                    auto resolve = [this, i, j]() -> te::AutomatableParameter*
                    {
                        if (auto* effect = get(i))
                            return parameter(*effect, faceFor(i).controls[(size_t) j]);
                        return nullptr;
                    };
                    connect(dial, resolve, "Turn pedal knob");
                }
            }
            gateSwitch.setTitle("Noise gate on");
            gateSwitch.setTooltip("Switch the noise gate on or off");
            gateSwitch.setAlpha(0.f);
            gateSwitch.showLanes = [this] { showLanes(noiseGate(), "pedalOn"); };
            gateSwitch.onClick = [this]
            {
                if (auto* effect = noiseGate())
                {
                    project.getEdit().getUndoManager().beginNewTransaction("Switch noise gate");
                    toggle(*effect);
                    project.markDirty();
                    refresh();
                }
            };
            addAndMakeVisible(gateSwitch);
            const auto cabNames = CabinetEffect::choiceNames();
            for (int i = 0; i < cabNames.size(); ++i)
                cabs.addItem(cabNames[i], i + 1);
            cabs.setTitle("Cabinet");
            cabs.setTooltip("The speaker cabinet at the end of the chain, after the reverb");
            cabs.showLanes = [this] { showLanes(speakerCabinet(), "cab"); };
            cabs.onChange = [this]
            {
                if (auto* effect = speakerCabinet())
                    if (auto* param = parameter(*effect, "cab"); param && cabs.getSelectedId() > 0)
                    {
                        project.getEdit().getUndoManager().beginNewTransaction("Change cabinet");
                        param->setParameter((float) (cabs.getSelectedId() - 1), juce::sendNotification);
                        project.markDirty();
                    }
                refresh();
            };
            addAndMakeVisible(cabs);
            eqSwitch.setClickingTogglesState(false);
            eqSwitch.setTooltip("The preset's mix EQ, after the cabinet: how an engineer would finish this sound");
            eqSwitch.showLanes = [this] { showLanes(board(), "pedalOn"); };
            eqSwitch.onClick = [this]
            {
                if (auto* eq = board()) 
                {
                    project.getEdit().getUndoManager().beginNewTransaction("Switch mix EQ");
                    toggle(*eq);
                    project.markDirty();
                    refresh();
                }
            };
            addAndMakeVisible(eqSwitch);
            eqEdit.setButtonText("Edit EQ");
            eqEdit.setTooltip("Open the mix EQ to adjust its bands");
            eqEdit.onClick = [this] { if (auto* eq = board()) eq->showWindowExplicitly(); };
            addAndMakeVisible(eqEdit);
            connect(eqOutput, [this]() -> te::AutomatableParameter*
            {
                if (auto* eq = board())
                    return parameter(*eq, "output");
                return nullptr;
            }, "Turn EQ output");
            eqOutput.setTooltip("The mix EQ's output level: double-click for 0 dB");
            eqOutput.setDoubleClickReturnValue(true, 0.0);
            for (size_t j = 0; j < gateKnobs.size(); ++j)
                connect(gateKnobs[j], [this, j]() -> te::AutomatableParameter*
                {
                    if (auto* effect = noiseGate())
                        return parameter(*effect, gateControls[j]);
                    return nullptr;
                }, "Turn gate knob");
            setSize(962, pedalTop + 355);
            refresh();
            startTimerHz(15);
        }

        void resized() override
        {
            previousPreset.setBounds(250, 15, 30, 30);
            patches.setBounds(285, 15, 250, 30);
            nextPreset.setBounds(540, 15, 30, 30);
            eqSwitch.setBounds(582, 15, 104, 30);
            eqEdit.setBounds(692, 15, 76, 30);
            eqOutput.setBounds(eqOutputX, 8, 44, 44);
            gateSwitch.setBounds(gateArea().getX() + 150, gateTop + 8, 76, 44);
            cabs.setBounds(gateArea().getRight() - 196, gateTop + 15, 180, 30);
            for (size_t j = 0; j < gateKnobs.size(); ++j)
                gateKnobs[j].setBounds(gateDialX((int) j), gateTop + 8, 44, 44);
            for (int i = 0; i < count; ++i)
            {
                const int x = 13 + i * 157;
                switches[(size_t) i].setBounds(x + 44, pedalTop + 283, 60, 53);
                types[(size_t) i].setBounds(x + 12, pedalTop + 238, 124, 20);
                for (int j = 0; j < 4; ++j)
                    knobs[(size_t) (4 * i + j)].setBounds(x + 17 + (j % 2) * 70, pedalTop + 22 + (j / 2) * 78, 44, 44);
            }
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(juce::Colour(0xff16171b));
            g.setColour(cream);
            g.setFont(Theme::font(20, true));
            g.drawText(type == Kind::Bass ? "BASS GUITAR" : "GUITAR", 20, 10, 180, 38, juce::Justification::centredLeft);
            g.setFont(Theme::font(13, true));
            g.drawText("PRESET", 160, 15, 80, 30, juce::Justification::centredRight);
            if (automated)
            {
                g.setFont(Theme::font(11, true));
                g.drawFittedText("Preset automation", 886, 12, 64, 36, juce::Justification::centredRight, 2);
            }
            if (!valid()) return;
            if (auto* eq = board(); eq != nullptr && eqOutput.isVisible())
                if (auto* param = parameter(*eq, "output"))
                {
                    g.setColour(cream.withAlpha(eq->pedalOn() ? 1.f : .5f));
                    g.setFont(Theme::font(11, true));
                    g.drawText("OUTPUT", eqOutputX + 48, 14, 60, 15, juce::Justification::centredLeft);
                    g.setFont(Theme::font(11));
                    g.drawText(param->getCurrentValueAsString(), eqOutputX + 48, 30, 60, 15, juce::Justification::centredLeft);
                }
            if (auto* effect = noiseGate())
                drawGate(g, *effect);
            const auto chain = pedals(engine, track);
            for (int i = 0; i < count; ++i)
            {
                if (!chain[(size_t) i]) continue;
                juce::Graphics::ScopedSaveState saved(g);
                g.setOrigin(13 + i * 157, pedalTop);
                drawPedal(g, i, *chain[(size_t) i]);
            }
        }

    private:
        const Face& faceFor(int i) const { return faces[i == 5 && type == Kind::Bass ? 6 : i]; }
        bool valid() const
        {
            auto* lane = engine.getAudioTrack(track);
            return lane && lane->state == identity && kind(engine, track) == type;
        }

        EffectPlugin* get(int i) const { return valid() ? pedals(engine, track)[(size_t) i] : nullptr; }
        EffectPlugin* noiseGate() const { return valid() ? gate(engine, track) : nullptr; }
        EffectPlugin* speakerCabinet() const { return valid() ? cabinet(engine, track) : nullptr; }
        EffectPlugin* board() const { return valid() ? mixEq(engine, track) : nullptr; }
        juce::Rectangle<int> gateArea() const { return { 13, gateTop, 936, 60 }; }
        int gateDialX(int j) const { return gateArea().getX() + 250 + j * 150; }

        void showLanes(EffectPlugin* stage, const char* id)
        {
            if (auto* param = stage ? parameter(*stage, id) : nullptr)
                AutomationMenus::showForControl(engine, project, *param);
        }

        static bool canToggle(EffectPlugin* stage)
        {
            auto* on = stage ? parameter(*stage, "pedalOn") : nullptr;
            return on && !on->hasAutomationPoints();
        }

        static void toggle(EffectPlugin& stage)
        {
            if (canToggle(&stage))
                parameter(stage, "pedalOn")->setParameter(stage.pedalOn() ? 0.f : 1.f, juce::sendNotification);
        }

        void connect(Dial& dial, std::function<te::AutomatableParameter*()> resolve, const char* gesture)
        {
            auto* param = resolve();
            if (!param) return;
            const auto& range = param->valueRange;
            juce::NormalisableRange<double> dialRange { range.start, range.end, range.interval, range.skew };
            if (param->paramID == "mix")
            {
                // (9^position - 1) / 8 gives 0% at minimum, 25% at noon and 100% at maximum.
                dialRange = juce::NormalisableRange<double> {
                    range.start, range.end,
                    [](double lo, double hi, double pos) { return lo + (hi - lo) * std::expm1(pos * std::log(9.0)) / 8.0; },
                    [](double lo, double hi, double value) { return std::log1p(8.0 * (value - lo) / (hi - lo)) / std::log(9.0); }
                };
                dialRange.interval = range.interval;
            }
            dial.setNormalisableRange(dialRange);
            dial.setTitle(param->getParameterName());
            dial.setTooltip(param->getParameterName());
            dial.showLanes = [this, resolve]
            {
                if (auto* control = resolve())
                    AutomationMenus::showForControl(engine, project, *control);
            };
            dial.onDragStart = [this, resolve, gesture]
            {
                if (auto* control = resolve())
                {
                    project.getEdit().getUndoManager().beginNewTransaction(gesture);
                    control->parameterChangeGestureBegin();
                }
            };
            dial.onDragEnd = [resolve] { if (auto* control = resolve()) control->parameterChangeGestureEnd(); };
            dial.onValueChange = [this, &dial, resolve]
            {
                if (auto* control = resolve())
                {
                    control->setParameter((float) dial.getValue(), juce::sendNotification);
                    project.markDirty();
                    repaint();
                }
            };
            addAndMakeVisible(dial);
        }

        static void sync(Dial& dial, te::AutomatableParameter& param)
        {
            dial.setEnabled(!param.hasAutomationPoints());
            if (!dial.isMouseButtonDown())
                dial.setValue(param.getCurrentValue(), juce::dontSendNotification);
        }

        void timerCallback() override
        {
            if (!valid())
            {
                if (auto* window = findParentComponentOfClass<juce::DocumentWindow>())
                    window->setVisible(false);
                stopTimer();
                return;
            }
            refresh();
        }

        void refresh()
        {
            if (!valid()) return;
            const auto chain = pedals(engine, track);
            if (!chain[0]) return;
            auto* selector = parameter(*chain[0], "boardPreset");
            if (!selector) return;
            automated = selector->hasAutomationPoints();
            patches.setSelectedId(juce::roundToInt(selector->getCurrentValue()) + 1, juce::dontSendNotification);
            for (int i = 0; i < count; ++i)
            {
                auto* pedal = chain[(size_t) i];
                if (!pedal) continue;
                switches[(size_t) i].setEnabled(canToggle(pedal));
                for (int j = 0; j < 4; ++j)
                {
                    auto& dial = knobs[(size_t) (4 * i + j)];
                    if (!dial.isVisible()) continue;
                    if (auto* param = parameter(*pedal, faceFor(i).controls[(size_t) j]))
                        sync(dial, *param);
                }
                if (auto& box = types[(size_t) i]; box.isVisible())
                    if (auto* param = parameter(*pedal, faceFor(i).type))
                    {
                        box.setEnabled(!param->hasAutomationPoints());
                        box.setSelectedId(juce::roundToInt(param->getCurrentValue()) + 1, juce::dontSendNotification);
                    }
            }
            if (auto* effect = noiseGate())
                for (size_t j = 0; j < gateKnobs.size(); ++j)
                    if (gateKnobs[j].isVisible())
                        if (auto* param = parameter(*effect, gateControls[j]))
                            sync(gateKnobs[j], *param);
            if (auto* eq = board())
            {
                eqSwitch.setButtonText(eq->pedalOn() ? "Mix EQ: On" : "Mix EQ: Off");
                eqSwitch.setToggleState(eq->pedalOn(), juce::dontSendNotification);
            }
            if (auto* eq = board())
                if (auto* param = parameter(*eq, "output"))
                    sync(eqOutput, *param);
            eqSwitch.setEnabled(canToggle(board()));
            gateSwitch.setEnabled(canToggle(noiseGate()));
            eqEdit.setEnabled(board() != nullptr);
            auto* cabChoice = speakerCabinet() ? parameter(*speakerCabinet(), "cab") : nullptr;
            cabs.setEnabled(cabChoice && !cabChoice->hasAutomationPoints());
            if (cabChoice)
                cabs.setSelectedId(juce::roundToInt(cabChoice->getCurrentValue()) + 1, juce::dontSendNotification);
            repaint();
        }

        static void drawLamp(juce::Graphics& g, juce::Point<float> centre, bool lit, juce::Colour colour)
        {
            g.setColour(ink);
            g.fillEllipse(juce::Rectangle<float>(14, 14).withCentre(centre));
            if (lit)
            {
                g.setGradientFill(juce::ColourGradient(colour, centre, colour.withAlpha(0.f), centre.translated(0, 18), true));
                g.fillEllipse(juce::Rectangle<float>(36, 36).withCentre(centre));
            }
            g.setColour(lit ? juce::Colour(0xffffe594) : juce::Colour(0xff582726));
            g.fillEllipse(juce::Rectangle<float>(8, 8).withCentre(centre));
        }

        void drawGate(juce::Graphics& g, EffectPlugin& effect)
        {
            const auto area = gateArea().toFloat();
            g.setColour(juce::Colours::black);
            g.fillRoundedRectangle(area.translated(1, 4), 8);
            g.setGradientFill(juce::ColourGradient(juce::Colour(0xff3a3b40), area.getTopLeft(),
                                                   juce::Colour(0xff222327), area.getBottomLeft(), false));
            g.fillRoundedRectangle(area, 8);
            g.setColour(cream.withAlpha(.3f));
            g.drawRoundedRectangle(area.reduced(1.5f), 7, 1);
            const auto x = area.getX();
            const float mid = area.getCentreY();

            g.setColour(cream);
            g.setFont(Theme::font(17, true).italicised());
            g.drawText("NOISE GATE", (int) x + 20, gateTop, 130, 60, juce::Justification::centredLeft);

            // The power switch: the lamp shows on/off, the button over it toggles.
            const bool on = effect.pedalOn();
            drawLamp(g, { x + 168, mid }, on, juce::Colour(0xffff6c39));
            g.setColour(cream.withAlpha(on ? 1.f : .6f));
            g.setFont(Theme::font(11, true));
            g.drawText(on ? "ON" : "OFF", (int) x + 182, gateTop, 40, 60, juce::Justification::centredLeft);

            for (size_t j = 0; j < gateKnobs.size(); ++j)
                if (auto* param = parameter(effect, gateControls[j]))
                {
                    const int left = gateDialX((int) j) + 50;
                    g.setColour(cream);
                    g.setFont(Theme::font(12, true));
                    g.drawText(param->getParameterName().toUpperCase(), left, gateTop + 12, 95, 16, juce::Justification::centredLeft);
                    g.setFont(Theme::font(11));
                    g.drawText(param->getCurrentValueAsString(), left, gateTop + 30, 95, 16, juce::Justification::centredLeft);
                }

            // Green while the gate lets the guitar through.
            const bool open = on && effect.getDisplay().value > .5f;
            const float lampX = (float) gateDialX(1) + 165;
            drawLamp(g, { lampX, mid }, open, juce::Colour(0xff6cff8a));
            g.setColour(cream.withAlpha(open ? 1.f : .6f));
            g.setFont(Theme::font(11, true));
            g.drawText("OPEN", (int) lampX + 14, gateTop, 60, 60, juce::Justification::centredLeft);

            // The cabinet ends the chain; its selector shares this row.
            g.setColour(cream.withAlpha(.3f));
            g.drawVerticalLine((int) area.getRight() - 290, area.getY() + 10, area.getBottom() - 10);
            g.setColour(cream);
            g.setFont(Theme::font(12, true));
            g.drawText("CABINET", (int) area.getRight() - 276, gateTop, 76, 60, juce::Justification::centredLeft);
        }

        void drawPedal(juce::Graphics& g, int i, EffectPlugin& effect)
        {
            const auto& face = faceFor(i);
            const juce::Colour colour(face.paint);
            const juce::Rectangle<float> body(0, 0, 148, 340);
            g.setColour(juce::Colours::black);
            g.fillRoundedRectangle(body.translated(1, 5), 10);
            g.setGradientFill(juce::ColourGradient(colour.brighter(.24f), 0, 0, colour.darker(.42f), 140, 335, false));
            g.fillRoundedRectangle(body, 10);
            g.setColour(cream.withAlpha(.36f));
            g.drawRoundedRectangle(body.reduced(2), 8, 1);
            for (int x : { 10, 138 })
                for (int y : { 10, 330 })
                {
                    g.setColour(ink);
                    g.fillEllipse((float) x - 3, (float) y - 3, 6, 6);
                    g.setColour(juce::Colours::silver);
                    g.drawLine((float) x - 2, (float) y + 1, (float) x + 2, (float) y - 1);
                }
            g.setColour(cream);
            for (int j = 0; j < 4; ++j)
            {
                const auto& dial = knobs[(size_t) (i * 4 + j)];
                if (!dial.isVisible()) continue;
                if (auto* param = parameter(effect, face.controls[(size_t) j]))
                {
                    const int x = 4 + (j % 2) * 70, y = (j / 2) * 78;
                    g.setFont(Theme::font(11, true));
                    g.drawFittedText(param->getParameterName(), x, y + 5, 70, 16, juce::Justification::centred, 1);
                    g.setFont(Theme::font(10));
                    g.drawFittedText(param->getCurrentValueAsString(), x, y + 65, 70, 14, juce::Justification::centred, 1);
                }
            }
            // Screen-printed waveforms, one motif per enclosure.
            for (int line = 0; line < 6; ++line)
            {
                juce::Path wave;
                for (int x = 12; x <= 136; ++x)
                {
                    const float u = (float) (x - 12) / 124.f;
                    const float phase = u * juce::MathConstants<float>::twoPi;
                    const float y = 180.f + 4.f * (float) line + 10.f * std::sin(phase * (.5f + (float) i)
                                      + .27f * (float) line) * std::sin(phase * .5f);
                    if (x == 12) wave.startNewSubPath((float) x, y);
                    else wave.lineTo((float) x, y);
                }
                g.strokePath(wave, juce::PathStrokeType(1.35f));
            }
            g.setFont(Theme::font(22, true).italicised());
            g.drawText(face.name, 4, 214, 140, 27, juce::Justification::centred);
            if (face.type == nullptr)   // otherwise the type selector sits here
            {
                g.setFont(Theme::font(11, true));
                g.drawText(effect.getName().toUpperCase(), 2, 240, 144, 17, juce::Justification::centred);
            }
            const bool lit = effect.pedalOn();
            const juce::Colour led(0xffff6c39);
            g.setColour(ink);
            g.fillEllipse(67.f, 262.f, 14.f, 14.f);
            if (lit)
            {
                g.setGradientFill(juce::ColourGradient(led, 74, 269, led.withAlpha(0.f), 74, 287, true));
                g.fillEllipse(56.f, 251.f, 36.f, 36.f);
            }
            g.setColour(lit ? juce::Colour(0xffffe594) : juce::Colour(0xff582726));
            g.fillEllipse(70.f, 265.f, 8.f, 8.f);
            g.setColour(ink.withAlpha(.8f));
            g.fillEllipse(51.f, 289.f, 46.f, 46.f);
            for (float size : { 44.f, 36.f, 29.f })
            {
                const auto top = size == 36 ? ink : juce::Colours::white;
                g.setGradientFill(juce::ColourGradient(top, 74, 286, juce::Colours::darkgrey, 74, 330, false));
                g.fillEllipse(74.f - size / 2, 308.f - size / 2, size, size);
            }
        }

        AudioEngine& engine;
        Project& project;
        int track;
        Kind type;
        juce::ValueTree identity;
        bool automated = false;
        juce::TextButton previousPreset { "-" }, nextPreset { "+" };
        LaneControl<juce::ComboBox> patches;
        std::array<Dial, count * 4> knobs;
        std::array<LaneControl<juce::TextButton>, count> switches;
        std::array<LaneControl<juce::ComboBox>, count> types;
        std::array<Dial, 2> gateKnobs;
        LaneControl<juce::TextButton> gateSwitch, eqSwitch;
        LaneControl<juce::ComboBox> cabs;
        juce::TextButton eqEdit;
        Dial eqOutput;   // the mix EQ's output level, beside its buttons
        static constexpr int eqOutputX = 778;
    };

    class BoardWindow final : public juce::DocumentWindow
    {
    public:
        BoardWindow(AudioEngine& engine, Project& project, int track)
            : DocumentWindow(engine.getTrack(track).name + " • Pedalboard", Theme::panel, closeButton)
        {
            setUsingNativeTitleBar(true);
            setContentOwned(new Board(engine, project, track), true);
            centreAroundComponent(nullptr, getWidth(), getHeight());
            setVisible(true);
        }

        void closeButtonPressed() override { setVisible(false); }
    };
}

std::unique_ptr<juce::DocumentWindow> makePedalboardWindow(AudioEngine& engine, Project& project, int track)
{
    return std::make_unique<BoardWindow>(engine, project, track);
}
