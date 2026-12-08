#include "ExportReview.h"
#include "Busy.h"
#include "TimelineView.h"

namespace
{
    constexpr int margin = 16, axisWidth = 30, graphHeader = 23;

    juce::String peakText(float level)
    {
        if (level == 0.0f)
            return "-inf dBFS";
        return juce::String(20.0 * std::log10((double) level), 2) + " dBFS";
    }

    void paintWaveforms(juce::Graphics&, juce::Rectangle<int>, const ExportAnalysis&);

    class RenderPanel final : public juce::Component, private juce::Timer
    {
    public:
        RenderPanel(const juce::String& name, ExportRenderPreview& source) : filename(name), preview(source)
        {
            stop.onClick = [this]
            {
                preview.cancel();
                stop.setEnabled(false);
                repaint();
            };
            addAndMakeVisible(stop);
            setSize(720, 408);
            startTimerHz(24);
        }

        void resized() override
        {
            auto r = getLocalBounds().reduced(margin);
            stop.setBounds(r.removeFromBottom(30).removeFromRight(118));
        }

        void paint(juce::Graphics& g) override
        {
            g.fillAll(Theme::panel);
            g.setColour(Theme::outline);
            g.drawRect(getLocalBounds());
            auto r = getLocalBounds().reduced(margin);
            g.setColour(Theme::text);
            g.setFont(Theme::heading(17.0f));
            g.drawText(filename, r.removeFromTop(28), juce::Justification::centredLeft, true);
            g.setFont(Theme::font(12.0f));
            g.setColour(Theme::textDim);
            auto status = r.removeFromTop(26);
            juce::String phase = "Preparing render...";
            if (preview.isCancelled())
                phase = "Stopping...";
            else if (preview.isEncoding())
                phase = "Encoding MP3...";
            else if (audio.length > 0)
                phase = "Rendering audio  " + juce::String((int) (100.0 * (double) audio.samplesRead / (double) audio.length)) + "%";
            g.drawText(phase, status, juce::Justification::centredLeft);
            r.removeFromBottom(42);
            paintWaveforms(g, r, audio);
        }

    private:
        void timerCallback() override
        {
            audio = preview.snapshot();
            repaint();
        }

        const juce::String filename;
        ExportRenderPreview& preview;
        ExportAnalysis audio;
        juce::TextButton stop { "Stop Export" };
    };
}

void ExportReview::runRender(const juce::String& filename, ExportRenderPreview& preview, const std::function<void()>& work)
{
    RenderPanel panel(filename, preview);
    Busy::runWithPanel(panel, work);
}

ExportReview::ExportReview(std::vector<File> exports) : files(std::move(exports))
{
    jassert(!files.empty());
    if (files.size() > 1)
    {
        for (size_t i = 0; i < files.size(); ++i)
            fileList.addItem(files[i].path.getFileName(), (int) i + 1);
        fileList.setTitle("Exported file");
        fileList.setSelectedId(1, juce::dontSendNotification);
        fileList.onChange = [this] { repaint(); };
        addAndMakeVisible(fileList);
    }

    reveal.onClick = [this] { selected().path.revealToUser(); };
    done.addShortcut(juce::KeyPress(juce::KeyPress::returnKey));
    done.onClick = [this]
    {
        if (auto* window = findParentComponentOfClass<juce::DialogWindow>())
            window->exitModalState(0);
    };
    addAndMakeVisible(reveal);
    addAndMakeVisible(done);
    setSize(720, 408);
}

const ExportReview::File& ExportReview::selected() const
{
    return files[(size_t) juce::jmax(0, fileList.getSelectedItemIndex())];
}

void ExportReview::paint(juce::Graphics& g)
{
    g.fillAll(Theme::panel);
    auto r = getLocalBounds().reduced(margin);
    const auto& file = selected();
    auto name = r.removeFromTop(28);
    if (files.size() == 1)
    {
        g.setFont(Theme::heading(17.0f));
        g.setColour(Theme::text);
        g.drawText(file.path.getFileName(), name, juce::Justification::centredLeft, true);
    }

    if (!file.analysis)
    {
        g.setColour(Theme::textDim);
        g.setFont(Theme::font(13.0f));
        g.drawText("File saved. Waveform and peaks unavailable.", r.removeFromTop(32), juce::Justification::centredLeft);
        return;
    }

    const auto& audio = *file.analysis;
    const auto metadata = file.path.getFileExtension().substring(1).toUpperCase()
                        + "   |   " + juce::String(audio.sampleRate / 1000.0, 1) + " kHz"
                        + "   |   " + (audio.channels.size() == 1 ? "Mono" : "Stereo")
                        + "   |   " + formatTime(audio.length, audio.sampleRate);
    g.setFont(Theme::font(12.0f));
    g.setColour(Theme::textDim);
    auto info = r.removeFromTop(26);
    g.drawText(metadata, info, juce::Justification::centredLeft);
    if (std::any_of(audio.channels.begin(), audio.channels.end(), [&](const auto& channel)
                    { return std::abs(channel.peak) >= audio.fullScale; }))
    {
        g.setColour(Theme::record);
        g.drawText("Full-scale samples in red", info, juce::Justification::centredRight);
    }

    r.removeFromBottom(42);
    paintWaveforms(g, r, audio);
}

namespace
{
void paintChannel(juce::Graphics&, juce::Rectangle<int>, const ExportAnalysis&, size_t channel);

void paintWaveforms(juce::Graphics& g, juce::Rectangle<int> r, const ExportAnalysis& audio)
{
    if (audio.channels.empty())
        return;
    auto timeAxis = r.removeFromBottom(21).withTrimmedLeft(axisWidth);
    const auto laneHeight = r.getHeight() / (int) audio.channels.size();
    for (size_t ch = 0; ch < audio.channels.size(); ++ch)
        paintChannel(g, r.removeFromTop(laneHeight), audio, ch);

    g.setFont(Theme::font(10.0f));
    g.setColour(Theme::textDim);
    for (int tick = 0; tick <= 4; ++tick)
    {
        const int x = timeAxis.getX() + timeAxis.getWidth() * tick / 4;
        const auto text = formatTime(audio.length * tick / 4, audio.sampleRate);
        const auto label = tick == 0 ? timeAxis.withWidth(66)
                         : tick == 4 ? timeAxis.withTrimmedLeft(timeAxis.getWidth() - 66)
                                     : timeAxis.withWidth(66).withX(x - 33);
        const auto align = tick == 0 ? juce::Justification::centredLeft
                         : tick == 4 ? juce::Justification::centredRight : juce::Justification::centred;
        g.drawText(text, label, align);
    }
}

void paintChannel(juce::Graphics& g, juce::Rectangle<int> r, const ExportAnalysis& audio, size_t ch)
{
    const auto& channel = audio.channels[ch];
    const float magnitude = std::abs(channel.peak);
    const bool fullScale = magnitude >= audio.fullScale;
    auto header = r.removeFromTop(graphHeader).withTrimmedLeft(axisWidth);
    const auto* name = audio.channels.size() == 1 ? "Mono" : ch == 0 ? "Left" : "Right";
    g.setFont(Theme::font(12.0f, true));
    g.setColour(Theme::text);
    g.drawText(name, header, juce::Justification::centredLeft);
    g.setColour(fullScale ? Theme::record : Theme::text);
    const auto peak = audio.samplesRead == 0 ? juce::String("Waiting for audio...")
                    : "Sample peak   " + peakText(magnitude)
                      + (magnitude == 0.0f ? juce::String() : "   at " + formatTime(channel.peakSample, audio.sampleRate));
    g.drawText(peak, header, juce::Justification::centredRight);

    const auto plot = r.withTrimmedLeft(axisWidth).withTrimmedBottom(5);
    if (plot.isEmpty())
        return;
    g.setColour(Theme::bg);
    g.fillRect(plot);
    g.setColour(Theme::gridBar);
    g.drawRect(plot);
    g.drawHorizontalLine(plot.getCentreY(), (float) plot.getX(), (float) plot.getRight());
    for (int tick = 1; tick < 4; ++tick)
        g.drawVerticalLine(plot.getX() + plot.getWidth() * tick / 4, (float) plot.getY(), (float) plot.getBottom());

    g.setFont(Theme::font(10.0f));
    g.setColour(Theme::textDim);
    auto axis = r.withWidth(axisWidth - 7).withTrimmedBottom(5);
    g.drawText("+1", axis.withHeight(12), juce::Justification::centredRight);
    g.drawText("0", axis.withSizeKeepingCentre(axis.getWidth(), 12), juce::Justification::centredRight);
    g.drawText("-1", axis.withTrimmedTop(axis.getHeight() - 12), juce::Justification::centredRight);

    const auto xFor = [&](juce::int64 sample)
    {
        return (float) plot.getX() + (float) ((double) sample / (double) audio.length * plot.getWidth());
    };
    const auto yFor = [&](float sample)
    {
        return (float) plot.getCentreY() - juce::jlimit(-1.0f, 1.0f, sample) * ((float) plot.getHeight() / 2.0f - 1.0f);
    };

    juce::Graphics::ScopedSaveState state(g);
    g.reduceClipRegion(plot);
    const auto bins = audio.samplesRead == 0 ? 0 : (size_t) (1 + (audio.samplesRead - 1) / audio.samplesPerColumn);
    const auto drawnWidth = juce::jmax(1.0f, std::ceil(xFor(audio.samplesRead) - xFor(0)));
    const auto bars = juce::jmin(bins, (size_t) drawnWidth);
    for (size_t bar = 0; bar < bars; ++bar)
    {
        const auto first = bar * bins / bars, last = (bar + 1) * bins / bars;
        auto range = channel.waveform[first];
        for (size_t bin = first + 1; bin < last; ++bin)
            range = range.getUnionWith(channel.waveform[bin]);
        const auto start = (juce::int64) first * audio.samplesPerColumn;
        const auto end = last == bins ? audio.samplesRead : (juce::int64) last * audio.samplesPerColumn;
        const float x = xFor(start), top = yFor(range.getEnd());
        const bool atFullScale = range.getStart() <= -audio.fullScale || range.getEnd() >= audio.fullScale;
        g.setColour(atFullScale ? Theme::record : Theme::accent);
        g.fillRect(x, top, juce::jmax(1.0f, xFor(end) - x), juce::jmax(1.0f, yFor(range.getStart()) - top));
    }

    if (magnitude > 0.0f)
    {
        const float x = xFor(channel.peakSample), y = yFor(channel.peak);
        const auto colour = fullScale ? Theme::record : Theme::text;
        g.setColour(colour.withAlpha(0.55f));
        g.drawLine(x, (float) plot.getY(), x, (float) plot.getBottom());
        g.setColour(colour);
        g.fillEllipse(x - 2.5f, y - 2.5f, 5.0f, 5.0f);
    }
}
}

void ExportReview::resized()
{
    auto r = getLocalBounds().reduced(margin);
    fileList.setBounds(r.removeFromTop(28));
    auto buttons = r.removeFromBottom(30);
    done.setBounds(buttons.removeFromRight(84));
    buttons.removeFromRight(8);
    reveal.setBounds(buttons.removeFromRight(112));
}
