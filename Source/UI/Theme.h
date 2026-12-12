#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace Theme
{
    inline const juce::Colour bg         { 0xff000000 };
    inline const juce::Colour panel      { 0xff050505 };
    inline const juce::Colour panelLight { 0xff131313 };
    inline const juce::Colour control    { 0xff202020 };
    inline const juce::Colour outline    { 0xff505050 };
    inline const juce::Colour laneA      { 0xff080808 };
    inline const juce::Colour laneB      { 0xff101010 };
    inline const juce::Colour gridBeat   { 0xff242424 };
    inline const juce::Colour gridBar    { 0xff393939 };
    inline const juce::Colour text       { 0xfff1ece1 };
    inline const juce::Colour textDim    { 0xffb6b2aa };
    inline const juce::Colour accent     { 0xff4f9dff };
    inline const juce::Colour record     { 0xffe5484d };
    inline const juce::Colour mute       { 0xfff2b84b };
    inline const juce::Colour solo       { 0xff4fd1e0 };
    inline const juce::Colour monitor    { 0xff34c79a };
    inline const juce::Colour playhead   { 0xfff5f7fa };

    /** A MIDI channel's colour (1..16), as the external arranger and track lanes show it. */
    inline juce::Colour midiChannel(int channel)
    {
        return accent.withRotatedHue(static_cast<float>(channel - 1) / 16.0f);
    }

    inline juce::Font heading(float size)
    {
        return juce::Font(juce::FontOptions(size, juce::Font::bold | juce::Font::italic));
    }

    inline juce::Font font(float size, bool bold = false)
    {
        return juce::Font(juce::FontOptions(size, bold ? juce::Font::bold : juce::Font::plain));
    }
}

class DawLookAndFeel : public juce::LookAndFeel_V4
{
public:
    DawLookAndFeel();

    void drawButtonBackground(juce::Graphics&, juce::Button&, const juce::Colour& background,
                              bool highlighted, bool down) override;
    juce::Font getTextButtonFont(juce::TextButton&, int buttonHeight) override;

    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos,
                          float startAngle, float endAngle, juce::Slider&) override;
    void drawLinearSlider(juce::Graphics&, int x, int y, int w, int h, float pos, float minPos, float maxPos,
                          juce::Slider::SliderStyle, juce::Slider&) override;

    void drawComboBox(juce::Graphics&, int w, int h, bool down, int bx, int by, int bw, int bh, juce::ComboBox&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override { return Theme::font(12.0f); }
    juce::Font getPopupMenuFont() override { return Theme::font(13.0f); }
    void positionComboBoxText(juce::ComboBox&, juce::Label&) override;
};
