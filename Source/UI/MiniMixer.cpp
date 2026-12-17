#include "MiniMixer.h"

MiniMixer::MiniMixer(AudioEngine& engine, Project& project)
{
    for (int t = 0; t < kNumTracks; ++t)
    {
        strips[(size_t) t] = std::make_unique<Strip>(engine, project, t);
        addAndMakeVisible(*strips[(size_t) t]);
    }
}

void MiniMixer::refresh()
{
    for (auto& s : strips)
        s->refresh();
}

void MiniMixer::paint(juce::Graphics& g)
{
    g.fillAll(Theme::bg);
    g.setColour(Theme::outline);
    g.drawHorizontalLine(0, 0.0f, (float) getWidth());
}

void MiniMixer::resized()
{
    auto r = getLocalBounds().withTrimmedTop(1);
    const int w = r.getWidth() / kNumTracks;
    for (auto& s : strips)
        s->setBounds(r.removeFromLeft(&s == &strips.back() ? r.getWidth() : w));
}

//==============================================================================
MiniMixer::Strip::Strip(AudioEngine& e, Project& pr, int track)
    : engine(e), project(pr), params(e.getTrack(track)), index(track)
{
    volume.setRange(-60.0, 6.0, 0.1);
    volume.setSkewFactorFromMidPoint(-12.0);
    volume.setDoubleClickReturnValue(true, 0.0);
    volume.setScrollWheelEnabled(false);
    volume.setPopupDisplayEnabled(true, true, nullptr);
    volume.textFromValueFunction = [](double db) { return db <= -59.9 ? juce::String("-inf dB") : juce::String(db, 1) + " dB"; };
    volume.setTooltip("Volume (double-click for 0 dB)");
    volume.onValueChange = [this] { params.volumeDb = (float) volume.getValue(); };
    volume.onDragEnd = [this] { project.markDirty(); };
    addAndMakeVisible(volume);

    const auto toggle = [this](juce::TextButton& b, juce::Colour on, std::atomic<bool>& value, const juce::String& tip)
    {
        b.setClickingTogglesState(true);
        b.setColour(juce::TextButton::buttonOnColourId, on);
        b.setColour(juce::TextButton::textColourOnId, juce::Colours::black);
        b.setTooltip(tip);
        b.onClick = [this, &b, &value] { value = b.getToggleState(); project.markDirty(); };
        addAndMakeVisible(b);
    };
    toggle(mute, Theme::mute, params.mute, "Mute");
    toggle(solo, Theme::solo, params.solo, "Solo");
    addAndMakeVisible(meter);
    refresh();
}

void MiniMixer::Strip::refresh()
{
    if (!volume.isMouseButtonDown())
        volume.setValue(params.volumeDb.load(), juce::dontSendNotification);
    mute.setToggleState(params.mute.load(), juce::dontSendNotification);
    solo.setToggleState(params.solo.load(), juce::dontSendNotification);
    if (shownMute != params.mute.load())
    {
        shownMute = params.mute.load();
        repaint();   // a muted track's name dims
    }
    const auto kind = TrackIcon::kindOf(engine, index);
    if (shownName != params.name || shownColour != params.colour || shownKind != kind)
    {
        shownKind = kind;
        shownName = params.name;
        shownColour = params.colour;
        const juce::Colour ink(shownColour);
        volume.setColour(juce::Slider::rotarySliderFillColourId, ink);
        meter.signalColour = ink;
        repaint();
    }
}

void MiniMixer::Strip::paint(juce::Graphics& g)
{
    auto r = getLocalBounds();
    g.setColour(Theme::panel);
    g.fillRect(r.withTrimmedRight(1));
    g.setColour(juce::Colour(shownColour));
    g.fillRect(r.removeFromLeft(3));
    g.setColour(Theme::bg);
    g.drawVerticalLine(getWidth() - 1, 0.0f, (float) getHeight());

    // The track's type icon, then its name in the room left of the controls.
    auto text = r.withTrimmedLeft(6).withRight(volume.getX() - 4).withTrimmedBottom(6);
    TrackIcon::draw(g, text.removeFromLeft(16).withSizeKeepingCentre(16, 16).toFloat(), shownKind, juce::Colour(shownColour));
    text.removeFromLeft(5);
    g.setFont(Theme::font(11.0f, true));
    g.setColour(shownMute ? Theme::textDim : Theme::text);
    g.drawText(shownName, text, juce::Justification::centredLeft, true);
}

void MiniMixer::Strip::resized()
{
    auto r = getLocalBounds().withTrimmedLeft(3).withTrimmedRight(5);
    meter.setBounds(r.removeFromBottom(5).withTrimmedLeft(6).withTrimmedBottom(2));
    r = r.reduced(0, 4);
    solo.setBounds(r.removeFromRight(18).withSizeKeepingCentre(18, 18));
    r.removeFromRight(2);
    mute.setBounds(r.removeFromRight(18).withSizeKeepingCentre(18, 18));
    r.removeFromRight(4);
    volume.setBounds(r.removeFromRight(30));
}
