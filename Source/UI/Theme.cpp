#include "Theme.h"

DawLookAndFeel::DawLookAndFeel()
{
    setColourScheme({ Theme::panel, Theme::bg, Theme::panelLight, Theme::outline, Theme::text,
                      Theme::accent, juce::Colours::white, Theme::panelLight, Theme::text });

    setColour(juce::ResizableWindow::backgroundColourId, Theme::bg);
    setColour(juce::TextButton::buttonColourId, Theme::control);
    setColour(juce::TextButton::buttonOnColourId, Theme::accent);
    setColour(juce::TextButton::textColourOffId, Theme::text);
    setColour(juce::TextButton::textColourOnId, juce::Colours::white);
    setColour(juce::ComboBox::backgroundColourId, Theme::control);
    setColour(juce::ComboBox::outlineColourId, juce::Colours::transparentBlack);
    setColour(juce::ComboBox::textColourId, Theme::text);
    setColour(juce::ComboBox::arrowColourId, Theme::textDim);
    setColour(juce::PopupMenu::backgroundColourId, Theme::panelLight);
    setColour(juce::PopupMenu::highlightedBackgroundColourId, Theme::accent);
    setColour(juce::PopupMenu::textColourId, Theme::text);
    setColour(juce::Label::textColourId, Theme::text);
    setColour(juce::Label::textWhenEditingColourId, Theme::text);
    setColour(juce::Label::backgroundWhenEditingColourId, Theme::bg);
    setColour(juce::Label::outlineWhenEditingColourId, Theme::accent);
    setColour(juce::TextEditor::backgroundColourId, Theme::bg);
    setColour(juce::TextEditor::textColourId, Theme::text);
    setColour(juce::TextEditor::highlightColourId, Theme::accent.withAlpha(0.4f));
    setColour(juce::TextEditor::outlineColourId, Theme::outline);
    setColour(juce::TextEditor::focusedOutlineColourId, Theme::accent);
    setColour(juce::Slider::rotarySliderFillColourId, Theme::accent);
    setColour(juce::Slider::rotarySliderOutlineColourId, Theme::control);
    setColour(juce::Slider::thumbColourId, Theme::text);
    setColour(juce::Slider::trackColourId, Theme::accent);
    setColour(juce::Slider::backgroundColourId, Theme::control);
    setColour(juce::Slider::textBoxTextColourId, Theme::text);
    setColour(juce::Slider::textBoxOutlineColourId, juce::Colours::transparentBlack);
    setColour(juce::Slider::textBoxBackgroundColourId, juce::Colours::transparentBlack);
    setColour(juce::ScrollBar::thumbColourId, Theme::outline);
    setColour(juce::AlertWindow::backgroundColourId, Theme::panel);
    setColour(juce::AlertWindow::textColourId, Theme::text);
    setColour(juce::DocumentWindow::backgroundColourId, Theme::bg);
}

void DawLookAndFeel::drawButtonBackground(juce::Graphics& g, juce::Button& button, const juce::Colour& background,
                                          bool highlighted, bool down)
{
    auto bounds = button.getLocalBounds().toFloat().reduced(0.5f);
    auto colour = background;
    if (!button.isEnabled())
        colour = colour.withMultipliedAlpha(0.4f);
    else if (down)
        colour = colour.brighter(0.15f);
    else if (highlighted)
        colour = colour.brighter(0.08f);

    g.setColour(colour);
    g.fillRoundedRectangle(bounds, 2.0f);
    g.setColour(button.hasKeyboardFocus(false) ? Theme::text : Theme::outline);
    g.drawRoundedRectangle(bounds, 2.0f, 1.0f);
}

juce::Font DawLookAndFeel::getTextButtonFont(juce::TextButton&, int buttonHeight)
{
    return Theme::font(juce::jmin(13.0f, (float) buttonHeight * 0.55f), true);
}

void DawLookAndFeel::drawRotarySlider(juce::Graphics& g, int x, int y, int w, int h, float pos,
                                      float startAngle, float endAngle, juce::Slider& slider)
{
    auto bounds = juce::Rectangle<int>(x, y, w, h).toFloat().reduced(2.0f);
    const float radius = juce::jmin(bounds.getWidth(), bounds.getHeight()) / 2.0f;
    const auto centre = bounds.getCentre();
    const float lineW = juce::jmax(2.0f, radius * 0.2f);
    const float arcR = radius - lineW * 0.5f;

    if (arcR <= 0.0f) return;
    const auto ink = slider.findColour(juce::Slider::rotarySliderFillColourId)
                           .withMultipliedAlpha(slider.isEnabled() ? 1.0f : 0.4f);
    const bool bipolar = slider.getMinimum() < 0 && slider.getMaximum() > 0;
    const float origin = bipolar ? (float) slider.valueToProportionOfLength(0) : 0.0f;
    const float sweep = endAngle - startAngle;
    const float to = startAngle + pos * sweep;
    const int count = juce::jlimit(7, 24, juce::roundToInt(arcR * 0.9f));
    for (int i = 0; i < count; ++i)
    {
        const float mid = ((float) i + 0.5f) / (float) count;
        const float halfSegment = 0.38f / (float) count;
        juce::Path segment;
        segment.addCentredArc(centre.x, centre.y, arcR, arcR, 0.0f,
                              startAngle + sweep * (mid - halfSegment),
                              startAngle + sweep * (mid + halfSegment), true);
        g.setColour(mid >= std::min(origin, pos) && mid <= std::max(origin, pos)
                        ? ink : Theme::control.interpolatedWith(ink, 0.23f));
        g.strokePath(segment, juce::PathStrokeType(lineW));
    }
    g.setColour(Theme::control);
    g.fillEllipse(bounds.withSizeKeepingCentre(arcR * 1.55f, arcR * 1.55f));
    const auto tip = centre.getPointOnCircumference(arcR * 0.65f, to);
    g.setColour(ink);
    g.drawLine({ centre.getPointOnCircumference(arcR * 0.15f, to), tip }, 1.8f);
}

void DawLookAndFeel::drawLinearSlider(juce::Graphics& g, int x, int y, int w, int h, float pos, float, float,
                                      juce::Slider::SliderStyle style, juce::Slider& slider)
{
    auto bounds = juce::Rectangle<int>(x, y, w, h).toFloat();
    if (slider.isBar())
    {
        // Value boxes like the tempo field: just a background behind the text.
        g.setColour(Theme::control);
        g.fillRoundedRectangle(slider.getLocalBounds().toFloat(), 4.0f);
        return;
    }
    const bool vertical = style == juce::Slider::LinearVertical;
    const auto fill = slider.findColour(juce::Slider::trackColourId);

    if (vertical)
    {
        const float trackW = 4.0f;
        auto track = juce::Rectangle<float>(bounds.getCentreX() - trackW / 2, bounds.getY(), trackW, bounds.getHeight());
        g.setColour(slider.findColour(juce::Slider::backgroundColourId));
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(Theme::outline);
        g.drawRoundedRectangle(track, 2.0f, 1.0f);
        auto cap = juce::Rectangle<float>(juce::jmin(22.0f, bounds.getWidth()), 14.0f)
                       .withCentre({bounds.getCentreX(), pos});
        g.setColour(Theme::control);
        g.fillRoundedRectangle(cap, 2.0f);
        g.setColour(Theme::textDim);
        g.drawRoundedRectangle(cap, 2.0f, 0.8f);
        for (int rib = -1; rib <= 1; ++rib)
        {
            g.setColour(rib == 0 ? fill : Theme::outline);
            const float ribY = pos + (float) rib * 4.0f;
            g.drawLine(cap.getX() + 2, ribY, cap.getRight() - 2, ribY, 1.0f);
        }
    }
    else
    {
        const float trackH = 4.0f;
        auto track = juce::Rectangle<float>(bounds.getX(), bounds.getCentreY() - trackH / 2, bounds.getWidth(), trackH);
        g.setColour(slider.findColour(juce::Slider::backgroundColourId));
        g.fillRoundedRectangle(track, 2.0f);
        g.setColour(fill.withAlpha(0.8f));
        if (slider.getProperties()["bipolar"])
        {
            // Fills from the centre out, like a pan control, with a mark at the centre.
            const float centre = bounds.getX() + (float) slider.valueToProportionOfLength(0.0) * bounds.getWidth();
            g.fillRoundedRectangle(track.withLeft(juce::jmin(centre, pos)).withRight(juce::jmax(centre, pos)), 2.0f);
            g.setColour(Theme::textDim);
            g.drawVerticalLine(juce::roundToInt(centre), track.getY() - 3.0f, track.getBottom() + 3.0f);
        }
        else
        {
            g.fillRoundedRectangle(track.withRight(pos), 2.0f);
        }
        auto cap = juce::Rectangle<float>(9.0f, juce::jmin(14.0f, bounds.getHeight())).withCentre({pos, bounds.getCentreY()});
        g.setColour(Theme::control);
        g.fillRoundedRectangle(cap, 2.0f);
        g.setColour(Theme::textDim);
        g.drawRoundedRectangle(cap, 2.0f, 1.0f);
        g.drawVerticalLine(juce::roundToInt(pos), cap.getY() + 2, cap.getBottom() - 2);
    }
}

void DawLookAndFeel::drawComboBox(juce::Graphics& g, int w, int h, bool, int, int, int, int, juce::ComboBox& box)
{
    auto bounds = juce::Rectangle<int>(0, 0, w, h).toFloat().reduced(0.5f);
    g.setColour(box.findColour(juce::ComboBox::backgroundColourId));
    g.fillRoundedRectangle(bounds, 2.0f);
    g.setColour(Theme::outline);
    g.drawRoundedRectangle(bounds, 2.0f, 1.0f);

    juce::Path arrow;
    const float ax = (float) w - 12.0f, ay = (float) h * 0.5f;
    arrow.startNewSubPath(ax - 3.5f, ay - 2.0f);
    arrow.lineTo(ax, ay + 2.0f);
    arrow.lineTo(ax + 3.5f, ay - 2.0f);
    g.setColour(box.findColour(juce::ComboBox::arrowColourId));
    g.strokePath(arrow, juce::PathStrokeType(1.5f));
}

void DawLookAndFeel::positionComboBoxText(juce::ComboBox& box, juce::Label& label)
{
    label.setBounds(4, 0, box.getWidth() - 20, box.getHeight());
    label.setFont(getComboBoxFont(box));
}
