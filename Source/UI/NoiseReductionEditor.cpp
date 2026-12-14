#include "NoiseReductionEditor.h"
#include "Theme.h"

namespace
{
    constexpr float kLowHz = 20.0f, kHighHz = 20000.0f;
    constexpr float kTopDb = 0.0f, kFloorDb = -110.0f;
    constexpr int kStep = 2;   // pixels between the graph's points
}

//==============================================================================
class NoiseReductionEditor::Graph : public juce::Component
{
public:
    explicit Graph(NoiseReductionEffect& e) : effect(e) { setInterceptsMouseClicks(false, false); }

    void update()
    {
        const int points = getWidth() / kStep + 2;
        noise.resize((size_t) points);
        in.resize((size_t) points, kFloorDb);
        out.resize((size_t) points, kFloorDb);
        const double binHz = effect.rate() / NoiseReductionEffect::kFftSize;
        const float scale = NoiseReductionEffect::powerToFullScale();
        const auto toDb = [&](float power) { return juce::jmax(kFloorDb, 10.0f * std::log10(power * scale + 1.0e-14f)); };
        for (int i = 0; i < points; ++i)
        {
            // The loudest bin under this point (or, below a bin's width, the nearest).
            const double lo = hzForX((float) (i * kStep) - kStep * 0.5f), hi = hzForX((float) (i * kStep) + kStep * 0.5f);
            int from = juce::jlimit(1, NoiseReductionEffect::kBins - 1, (int) std::floor(lo / binHz));
            int to = juce::jlimit(from, NoiseReductionEffect::kBins - 1, (int) std::ceil(hi / binHz));
            float n = 0, x = 0, y = 0;
            for (int k = from; k <= to; ++k)
            {
                n = juce::jmax(n, effect.noisePower(k));
                const float p = effect.inputPower(k), g = effect.gainOf(k);
                x = juce::jmax(x, p);
                y = juce::jmax(y, p * g * g);
            }
            noise[(size_t) i] = toDb(n);
            fall(in[(size_t) i], toDb(x));
            fall(out[(size_t) i], toDb(y));
        }
        repaint();
    }

    void paint(juce::Graphics& g) override
    {
        g.setColour(Theme::bg);
        g.fillRoundedRectangle(getLocalBounds().toFloat(), 4.0f);
        g.saveState();
        g.reduceClipRegion(getLocalBounds());
        paintGrid(g);
        if (effect.hasProfile())
            paintLine(g, noise, Theme::record.withAlpha(0.28f), true);
        paintLine(g, in, Theme::textDim.withAlpha(0.45f), false);
        paintLine(g, out, Theme::accent.withAlpha(0.3f), true);
        if (effect.hasProfile())
            paintLine(g, noise, Theme::record.withAlpha(0.8f), false);
        g.restoreState();
    }

private:
    static void fall(float& v, float db) { v = db > v ? db : v + (db - v) * 0.2f; }   // jumps up, falls slowly

    float xForHz(double hz) const { return (float) (std::log(hz / kLowHz) / std::log(kHighHz / kLowHz)) * (float) getWidth(); }
    double hzForX(float x) const { return kLowHz * std::pow(kHighHz / kLowHz, juce::jlimit(0.0, 1.0, (double) x / juce::jmax(1, getWidth()))); }
    float yForDb(float db) const { return (kTopDb - db) / (kTopDb - kFloorDb) * (float) getHeight(); }

    void paintGrid(juce::Graphics& g)
    {
        g.setFont(Theme::font(9.0f));
        for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
        {
            const float x = xForHz(hz);
            g.setColour(Theme::gridBeat);
            g.drawVerticalLine(juce::roundToInt(x), 0.0f, (float) getHeight());
            g.setColour(Theme::textDim.withAlpha(0.7f));
            g.drawText(hz >= 1000.0 ? juce::String((int) (hz / 1000.0)) + "k" : juce::String((int) hz),
                       juce::Rectangle<float>(x + 3.0f, (float) getHeight() - 14.0f, 30.0f, 12.0f), juce::Justification::left, false);
        }
        for (int db = -20; db > (int) kFloorDb; db -= 20)
        {
            const float y = yForDb((float) db);
            g.setColour(Theme::gridBeat);
            g.drawHorizontalLine(juce::roundToInt(y), 0.0f, (float) getWidth());
            g.setColour(Theme::textDim.withAlpha(0.7f));
            g.drawText(juce::String(db), juce::Rectangle<float>((float) getWidth() - 32.0f, y - 12.0f, 28.0f, 11.0f),
                       juce::Justification::right, false);
        }
    }

    void paintLine(juce::Graphics& g, const std::vector<float>& db, juce::Colour colour, bool filled)
    {
        if (db.empty())
            return;
        juce::Path p;
        for (size_t i = 0; i < db.size(); ++i)
        {
            const float x = (float) ((int) i * kStep), y = yForDb(db[i]);
            if (i == 0) p.startNewSubPath(x, y);
            else        p.lineTo(x, y);
        }
        g.setColour(colour);
        if (!filled)
        {
            g.strokePath(p, juce::PathStrokeType(1.2f));
            return;
        }
        p.lineTo((float) getWidth(), (float) getHeight());
        p.lineTo(0.0f, (float) getHeight());
        p.closeSubPath();
        g.fillPath(p);
    }

    NoiseReductionEffect& effect;
    std::vector<float> noise, in, out;
};

//==============================================================================
NoiseReductionEditor::NoiseReductionEditor(NoiseReductionEffect& e)
    : effect(e), graph(std::make_unique<Graph>(e)), controls(e)
{
    effect.displayActive = true;
    addAndMakeVisible(*graph);

    learnButton.setClickingTogglesState(false);
    learnButton.setColour(juce::TextButton::buttonOnColourId, Theme::record);
    learnButton.setTooltip("Play a bit with only the noise in it (no voice or instrument) while this is on, then click it again");
    learnButton.setWantsKeyboardFocus(false);
    learnButton.onClick = [this] { toggleLearning(); };
    addAndMakeVisible(learnButton);

    clearButton.setTooltip("Forget the noise profile: everything passes through");
    clearButton.setWantsKeyboardFocus(false);
    clearButton.onClick = [this] { problem = {}; effect.clearProfile(); updateStatus(); };
    addAndMakeVisible(clearButton);

    status.setFont(Theme::font(12.0f));
    status.setColour(juce::Label::textColourId, Theme::textDim);
    status.setJustificationType(juce::Justification::centredLeft);
    addAndMakeVisible(status);

    addAndMakeVisible(controls);
    const int width = juce::jmax(kWidth, controls.naturalWidth());
    setSize(width + 2 * kMargin, kMargin + kGraphHeight + 10 + kButtons + 6 + controls.heightForWidth(width) + kMargin);
    updateStatus();
    startTimerHz(30);
}

NoiseReductionEditor::~NoiseReductionEditor()
{
    stopTimer();
    if (effect.isLearning())   // closing the window keeps what it heard
        effect.stopLearning();
    effect.displayActive = false;
}

void NoiseReductionEditor::toggleLearning()
{
    if (!effect.isLearning())
    {
        problem = {};
        effect.startLearning();
    }
    else if (!effect.stopLearning())
    {
        problem = "It heard only silence: play the quiet bit while Learn is on.";
    }
    updateStatus();
}

void NoiseReductionEditor::updateStatus()
{
    const bool learning = effect.isLearning();
    learnButton.setToggleState(learning, juce::dontSendNotification);
    learnButton.setButtonText(learning ? "Stop Learning" : "Learn");
    clearButton.setEnabled(effect.hasProfile() && !learning);

    juce::String text;
    if (learning)
        text = "Listening for the noise: " + juce::String(effect.getSecondsLearnt(), 1) + " s heard. Play only the noise.";
    else if (problem.isNotEmpty())
        text = problem;
    else if (effect.hasProfile())
        text = "Noise profile learnt from " + juce::String(effect.getProfileSeconds(), 1) + " s.";
    else
        text = "No noise profile yet: click Learn and play a quiet bit.";
    if (status.getText() != text)
        status.setText(text, juce::dontSendNotification);
}

void NoiseReductionEditor::timerCallback()
{
    updateStatus();
    graph->update();
}

void NoiseReductionEditor::resized()
{
    auto r = getLocalBounds().reduced(kMargin);
    graph->setBounds(r.removeFromTop(kGraphHeight));
    r.removeFromTop(10);
    auto row = r.removeFromTop(kButtons);
    learnButton.setBounds(row.removeFromLeft(120));
    row.removeFromLeft(6);
    clearButton.setBounds(row.removeFromLeft(70));
    row.removeFromLeft(12);
    status.setBounds(row);
    r.removeFromTop(6);
    controls.setBounds(r);
}

void NoiseReductionEditor::paint(juce::Graphics& g) { g.fillAll(Theme::panel); }
