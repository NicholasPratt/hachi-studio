#include "LoudnessPanel.h"

namespace
{
    constexpr int kHeader = 24, kRow = 16;
    constexpr float kBarFloor = -36.0f, kBarTop = 0.0f;   // LUFS across the loudness bar
    constexpr float kStreamingTarget = -14.0f;

    float barProportion(float lufs) { return juce::jlimit(0.0f, 1.0f, (lufs - kBarFloor) / (kBarTop - kBarFloor)); }
}

LoudnessPanel::LoudnessPanel(MasterAnalysis& a) : analysis(a)
{
    setTooltip("Main output loudness. Integrated and Peak start again when you press Play; click here to start them again now.");
}

juce::String LoudnessPanel::format(float db)
{
    return db <= -70.0f ? juce::String(juce::CharPointer_UTF8("\xe2\x80\x93")) : juce::String(db, 1);
}

void LoudnessPanel::tick()
{
    const auto c = analysis.getCorrelation();
    correlationActive = c.has_value();
    if (c)
        shownCorrelation += 0.3f * (*c - shownCorrelation);
    repaint();
}

void LoudnessPanel::mouseDown(const juce::MouseEvent& e)
{
    if (readoutArea().contains(e.getPosition()))
    {
        analysis.reset();
        repaint();
    }
}

juce::Rectangle<int> LoudnessPanel::readoutArea() const
{
    return getLocalBounds().reduced(6, 0).withTrimmedTop(kHeader).withHeight(kRow * 2 + 26 + kRow + 4);
}

void LoudnessPanel::paint(juce::Graphics& g)
{
    g.setColour(Theme::panelLight);
    g.fillRect(getLocalBounds().reduced(1, 0));
    g.setColour(Theme::accent);
    g.fillRect(2, 0, getWidth() - 4, 3);
    g.setColour(Theme::text);
    g.setFont(Theme::heading(12.0f));
    g.drawText("LOUDNESS", getLocalBounds().withHeight(22).withTrimmedTop(4), juce::Justification::centred, false);

    auto r = getLocalBounds().reduced(6, 0).withTrimmedBottom(6);
    const auto readouts = readoutArea();
    paintReadouts(g, readouts);
    r.setTop(readouts.getBottom() + 2);
    paintLoudnessBar(g, r.removeFromTop(12).toFloat());
    r.removeFromTop(8);

    auto correlation = r.removeFromBottom(24);
    r.removeFromBottom(6);
    const int side = juce::jmin(r.getWidth(), r.getHeight());
    if (side > 24)
        paintScope(g, r.withSizeKeepingCentre(side, side).toFloat());
    paintCorrelation(g, correlation.toFloat());
}

void LoudnessPanel::paintReadouts(juce::Graphics& g, juce::Rectangle<int> r) const
{
    const auto row = [&](juce::Rectangle<int> line, const juce::String& label, const juce::String& value, float size, juce::Colour colour)
    {
        g.setFont(Theme::font(10.0f, true));
        g.setColour(Theme::textDim);
        g.drawText(label, line.removeFromLeft(34), juce::Justification::centredLeft, false);
        g.setFont(Theme::font(size, true));
        g.setColour(colour);
        g.drawText(value, line, juce::Justification::centredRight, false);
    };

    const float peak = analysis.getPeakDb();
    row(r.removeFromTop(kRow), "MOM", format(analysis.getMomentary()), 12.0f, Theme::text);
    row(r.removeFromTop(kRow), "SHORT", format(analysis.getShortTerm()), 12.0f, Theme::text);
    auto integrated = r.removeFromTop(26);
    row(integrated.removeFromTop(20), "INT", format(analysis.getIntegrated()), 18.0f, Theme::text);
    g.setFont(Theme::font(9.0f));
    g.setColour(Theme::textDim);
    g.drawText("LUFS", integrated, juce::Justification::centredRight, false);
    row(r.removeFromTop(kRow), "PEAK", peak <= -70.0f ? format(peak) : juce::String(peak, 1) + " dB", 11.0f,
        peak >= -0.1f ? Theme::record : Theme::text);
}

void LoudnessPanel::paintLoudnessBar(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(Theme::bg);
    g.fillRect(r);
    auto bar = r.reduced(1.0f);
    const float momentary = analysis.getMomentary(), shortTerm = analysis.getShortTerm();
    if (momentary > kBarFloor)
    {
        g.setColour(momentary > kStreamingTarget + 3.0f ? Theme::mute : Theme::accent);
        g.fillRect(bar.withWidth(bar.getWidth() * barProportion(momentary)));
    }
    if (shortTerm > kBarFloor)
    {
        g.setColour(Theme::text);
        g.fillRect(juce::Rectangle<float>(bar.getX() + bar.getWidth() * barProportion(shortTerm) - 1.0f, bar.getY(), 2.0f, bar.getHeight()));
    }
    // The usual streaming level.
    g.setColour(Theme::textDim);
    const float target = bar.getX() + bar.getWidth() * barProportion(kStreamingTarget);
    g.drawVerticalLine(juce::roundToInt(target), r.getY() - 2.0f, r.getY());
    g.drawVerticalLine(juce::roundToInt(target), r.getBottom(), r.getBottom() + 2.0f);
}

void LoudnessPanel::paintScope(juce::Graphics& g, juce::Rectangle<float> r) const
{
    g.setColour(Theme::bg);
    g.fillRect(r);
    const auto centre = r.getCentre();
    const float half = r.getWidth() / 2.0f;

    // Guides: mono straight up, left and right on the diagonals.
    g.setColour(Theme::control);
    g.drawLine(centre.x, r.getY(), centre.x, r.getBottom());
    g.drawLine(r.getX(), centre.y, r.getRight(), centre.y);
    g.drawLine(r.getX(), r.getY(), r.getRight(), r.getBottom(), 0.5f);
    g.drawLine(r.getRight(), r.getY(), r.getX(), r.getBottom(), 0.5f);
    g.setFont(Theme::font(9.0f));
    g.setColour(Theme::textDim);
    g.drawText("L", r.withSize(12.0f, 12.0f).translated(2.0f, 1.0f), juce::Justification::centredLeft, false);
    g.drawText("R", r.withLeft(r.getRight() - 14.0f).withHeight(12.0f).translated(0.0f, 1.0f), juce::Justification::centredRight, false);

    const auto& points = analysis.getScope();
    if (points.empty())
        return;
    // Scale to the loudest recent point, so quiet material still shows its shape.
    float loudest = 0.0f;
    for (const auto& p : points)
        loudest = juce::jmax(loudest, std::abs(p.left), std::abs(p.right));
    if (loudest < 1.0e-4f)
        return;
    const float scale = half * 0.48f / juce::jmax(loudest, 0.1f);

    g.setColour(Theme::accent.withAlpha(0.55f));
    for (const auto& p : points)
    {
        const float x = centre.x + (p.right - p.left) * scale;
        const float y = centre.y - (p.left + p.right) * scale;
        if (r.contains(x, y))
            g.fillRect(x - 0.75f, y - 0.75f, 1.5f, 1.5f);
    }
}

void LoudnessPanel::paintCorrelation(juce::Graphics& g, juce::Rectangle<float> r) const
{
    auto bar = r.removeFromTop(10.0f);
    g.setColour(Theme::bg);
    g.fillRect(bar);
    g.setColour(Theme::control);
    g.drawVerticalLine(juce::roundToInt(bar.getCentreX()), bar.getY(), bar.getBottom());
    if (correlationActive)
    {
        const float x = bar.getX() + (shownCorrelation + 1.0f) * 0.5f * bar.getWidth();
        const float from = juce::jmin(x, bar.getCentreX()), to = juce::jmax(x, bar.getCentreX());
        g.setColour(shownCorrelation < 0.0f ? Theme::record : Theme::monitor);
        g.fillRect(juce::Rectangle<float>(from, bar.getY() + 2.0f, juce::jmax(2.0f, to - from), bar.getHeight() - 4.0f));
    }
    g.setFont(Theme::font(9.0f));
    g.setColour(Theme::textDim);
    g.drawText("-1", r, juce::Justification::centredLeft, false);
    g.drawText("PHASE", r, juce::Justification::centred, false);
    g.drawText("+1", r, juce::Justification::centredRight, false);
}
