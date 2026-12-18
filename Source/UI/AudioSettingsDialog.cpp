#include "AudioSettingsDialog.h"
#include "Theme.h"
#include "../Audio/MonitorBuffer.h"

AudioSettingsDialog::AudioSettingsDialog(AudioEngine& e) : engine(e)
{
    selector = std::make_unique<juce::AudioDeviceSelectorComponent>(
        engine.getDeviceManager(),
        0, 256,    // input channels
        2, 256,    // output channels
        false, false,
        false,     // list channels one by one: pairs are chosen below
        false);
    addAndMakeVisible(*selector);

    pairsTitle.setText("Stereo input pairs", juce::dontSendNotification);
    pairsTitle.setFont(Theme::font(13.0f, true));
    pairsTitle.setColour(juce::Label::textColourId, Theme::text);
    addAndMakeVisible(pairsTitle);
    performance.setFont(Theme::font(12.0f));
    performance.setColour(juce::Label::textColourId, Theme::text);
    addAndMakeVisible(performance);

    monitorBuffer.addItem("Monitor buffer: manual", 1);
    for (int size : { 32, 64, 128 })
        monitorBuffer.addItem("Monitor buffer: " + juce::String(size) + " samples", size);
    auto& prefs = engine.getTracktion().getPropertyStorage().getPropertiesFile();
    prefs.getFile().getSiblingFile("Loopback.txt").readLines(loopbackResults);
    monitorBuffer.setSelectedId(juce::jmax(1, prefs.getIntValue(MonitorBuffer::setting, MonitorBuffer::defaultSize)), juce::dontSendNotification);
    monitorBuffer.setTooltip("Temporarily lower the buffer for monitored audio inputs while stopped. "
                             "Try 64 or 128 if audio crackles. Manual keeps the device setting.");
    monitorBuffer.onChange = [this]
    {
        const int id = monitorBuffer.getSelectedId();
        engine.getTracktion().getPropertyStorage().getPropertiesFile().setValue(MonitorBuffer::setting, id == 1 ? 0 : id);
    };
    addAndMakeVisible(monitorBuffer);
    latency.setFont(Theme::font(12.0f));
    latency.setColour(juce::Label::textColourId, Theme::text);
    latency.setTooltip("Loopback is a saved measurement for this device, rate and buffer. Otherwise Device I/O is the driver estimate. Graph is the mix processing delay. "
                       "Lookahead, pitch and noise reduction effects can add delay.");
    addAndMakeVisible(latency);

    closeButton.onClick = [this]
    {
        if (auto* window = findParentComponentOfClass<juce::DialogWindow>())
            window->exitModalState(0);
    };
    addAndMakeVisible(closeButton);

    engine.addChangeListener(this);
    rebuildPairs();
    timerCallback();
    startTimerHz(2);
}

AudioSettingsDialog::~AudioSettingsDialog()
{
    engine.removeChangeListener(this);
}

void AudioSettingsDialog::changeListenerCallback(juce::ChangeBroadcaster*)
{
    rebuildPairs();
}

void AudioSettingsDialog::timerCallback()
{
    auto* device = engine.getDeviceManager().getCurrentAudioDevice();
    if (device == nullptr || device->getCurrentSampleRate() <= 0.0)
    {
        latency.setText({}, juce::dontSendNotification);
        performance.setText({}, juce::dontSendNotification);
        return;
    }

    auto* context = engine.getEdit() ? engine.getEdit()->getCurrentPlaybackContext() : nullptr;
    const auto ms = 1000.0 / device->getCurrentSampleRate();
    const auto measured = MonitorBuffer::loopbackMs(loopbackResults, engine.getDeviceManager().getAudioDeviceSetup());
    const auto io = measured > 0 ? "Loopback " + juce::String(measured, 2)
                                : "Device I/O " + juce::String(ms * (device->getInputLatencyInSamples() + device->getOutputLatencyInSamples()), 1);
    latency.setText(io + " ms  ·  Graph " + (context ? juce::String(ms * context->getLatencySamples(), 1) + " ms" : "unavailable"),
                    juce::dontSendNotification);

    const auto stats = engine.getTracktion().getDeviceManager().getCPUStatistics();
    const auto deadline = 1000.0 * device->getCurrentBufferSizeSamples() / device->getCurrentSampleRate();
    const int xruns = device->getXRunCount();
    const auto text = "Callback max " + juce::String(1000.0 * stats.maximumSeconds, 2) + " ms / "
                    + juce::String(deadline, 2) + " ms  ·  Driver xruns "
                    + (xruns >= 0 ? juce::String(xruns) : juce::String("unavailable"));
    performance.setText(text, juce::dontSendNotification);
}

void AudioSettingsDialog::rebuildPairs()
{
    pairs.clear();
    for (auto& in : engine.getInputs())
    {
        const int left = in.channel - in.channel % 2;
        if (left != in.channel || !engine.canPairInputs(left))
            continue;
        auto* toggle = pairs.add(new juce::ToggleButton("In " + juce::String(left + 1) + "/" + juce::String(left + 2)));
        toggle->setToggleState(engine.isInputPaired(left), juce::dontSendNotification);
        toggle->setTooltip("Record inputs " + juce::String(left + 1) + " and " + juce::String(left + 2) + " together as one stereo input");
        toggle->onClick = [this, left, toggle]
        {
            // Rebuilding the inputs calls rebuildPairs (deleting this button), so do it afterwards.
            const bool stereo = toggle->getToggleState();
            juce::MessageManager::callAsync([safe = SafePointer<AudioSettingsDialog>(this), left, stereo]
            {
                if (safe != nullptr)
                    safe->engine.setInputPaired(left, stereo);
            });
        };
        addAndMakeVisible(toggle);
    }

    const int rows = juce::jmax(1, (pairs.size() + kPairColumns - 1) / kPairColumns);
    setSize(560, 10 + kSelectorHeight + 10 + 24 + rows * kPairRowHeight + 20 + 34 + 30 + 10);
    resized();
}

void AudioSettingsDialog::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    if (pairs.isEmpty())
    {
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(12.0f));
        g.drawText("Turn on two or more input channels above to pair them.",
                   pairsTitle.getBounds().translated(0, 24).withWidth(getWidth() - 20), juce::Justification::centredLeft);
    }
}

void AudioSettingsDialog::resized()
{
    auto r = getLocalBounds().reduced(10);
    auto footer = r.removeFromBottom(30);
    closeButton.setBounds(footer.removeFromRight(80));
    performance.setBounds(footer);
    auto monitoring = r.removeFromBottom(34).reduced(0, 4);
    monitorBuffer.setBounds(monitoring.removeFromLeft(230));
    latency.setBounds(monitoring);
    r.removeFromBottom(20);

    selector->setBounds(r.removeFromTop(kSelectorHeight));
    r.removeFromTop(10);
    pairsTitle.setBounds(r.removeFromTop(24));

    const int w = r.getWidth() / kPairColumns;
    for (int i = 0; i < pairs.size(); ++i)
        pairs[i]->setBounds(r.getX() + (i % kPairColumns) * w, r.getY() + (i / kPairColumns) * kPairRowHeight, w, kPairRowHeight);
}
