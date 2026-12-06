#include "StripEq.h"
#include "../Audio/EqDeEsser.h"
#include <complex>

namespace
{
    constexpr float kSpectrumTop = -6.0f, kSpectrumFloor = -78.0f;

    juce::String hzText(double hz)
    {
        return hz >= 1000.0 ? juce::String(hz / 1000.0, hz >= 10000.0 ? 1 : 2) + " kHz" : juce::String(juce::roundToInt(hz)) + " Hz";
    }

    double magnitudeDb(const juce::IIRCoefficients& c, double hz, double sampleRate)
    {
        const auto& k = c.coefficients;   // b0 b1 b2 a1 a2, a0 = 1
        const double w = juce::MathConstants<double>::twoPi * hz / sampleRate;
        const std::complex<double> z1 = std::polar(1.0, -w), z2 = z1 * z1;
        const auto h = ((double) k[0] + (double) k[1] * z1 + (double) k[2] * z2) / (1.0 + (double) k[3] * z1 + (double) k[4] * z2);
        return juce::Decibels::gainToDecibels(std::abs(h), -120.0);
    }

    bool lowCutOn(const TrackParams& p) { return p.lowCut.load() > StripEq::kLowCutOff + 0.5f; }
    bool highCutOn(const TrackParams& p) { return p.highCut.load() < StripEq::kHighCutOff - 1.0f; }
}

StripEq::Response::Response(const TrackParams& p, double sampleRate) : rate(sampleRate)
{
    const double top = sampleRate * 0.5 * 0.95;
    if (lowCutOn(p))
        filters.push_back(juce::IIRCoefficients::makeHighPass(sampleRate, juce::jmin((double) p.lowCut.load(), top)));
    if (std::abs(p.midGainDb.load()) > 0.01f)
        filters.push_back(juce::IIRCoefficients::makePeakFilter(sampleRate, juce::jmin((double) p.midFreq.load(), top),
                                                                p.midQ.load(), juce::Decibels::decibelsToGain(p.midGainDb.load())));
    if (highCutOn(p))
        filters.push_back(juce::IIRCoefficients::makeLowPass(sampleRate, juce::jmin((double) p.highCut.load(), top)));
}

double StripEq::Response::db(double hz) const
{
    hz = juce::jmin(hz, rate * 0.5 * 0.999);
    double total = 0.0;
    for (const auto& f : filters)
        total += magnitudeDb(f, hz, rate);
    return total;
}

StripEq::StripEq(AudioEngine& e, Project& p, int trackIndex, bool isLarge)
    : engine(e), project(p), params(e.getTrack(trackIndex)), index(trackIndex), large(isLarge)
{
    setRepaintsOnMouseActivity(false);
    if (!large)
        setTooltip("Drag the handles: the low cut, the bell (wheel for width) and the high cut. Click elsewhere for a larger view.");
}

//==============================================================================
juce::Rectangle<float> StripEq::plot() const
{
    return large ? getLocalBounds().toFloat().reduced(8.0f, 8.0f) : getLocalBounds().toFloat().reduced(1.0f);
}

float StripEq::xForHz(double hz) const
{
    const auto r = plot();
    return r.getX() + (float) (std::log(hz / kMinHz) / std::log(kMaxHz / kMinHz)) * r.getWidth();
}

double StripEq::hzForX(float x) const
{
    const auto r = plot();
    return kMinHz * std::pow(kMaxHz / kMinHz, juce::jlimit(0.0, 1.0, (double) (x - r.getX()) / juce::jmax(1.0f, r.getWidth())));
}

float StripEq::yForDb(double db) const
{
    const auto r = plot();
    const double range = kMaxGainDb + 3.0;
    return r.getY() + (float) (0.5 - db / (2.0 * range)) * r.getHeight();
}

double StripEq::dbForY(float y) const
{
    const auto r = plot();
    const double range = kMaxGainDb + 3.0;
    return (0.5 - (double) (y - r.getY()) / juce::jmax(1.0f, r.getHeight())) * 2.0 * range;
}

juce::Point<float> StripEq::handlePosition(int handle) const
{
    const auto r = plot();
    const float inset = large ? 7.0f : 4.5f;
    const float zero = yForDb(0.0);
    switch (handle)
    {
        case lowCut:  return { juce::jmax(r.getX() + inset, xForHz(params.lowCut.load())), zero };
        case highCut: return { juce::jmin(r.getRight() - inset, xForHz(params.highCut.load())), zero };
        case band:    return { xForHz(params.midFreq.load()), yForDb(params.midGainDb.load()) };
        default:      return {};
    }
}

int StripEq::hit(juce::Point<float> p) const
{
    const float reach = large ? 12.0f : 8.0f;
    int best = none;
    float nearest = reach;
    for (int h : { band, lowCut, highCut })   // the bell wins a tie
    {
        const float d = handlePosition(h).getDistanceFrom(p);
        if (d < nearest)
            nearest = d, best = h;
    }
    return best;
}

//==============================================================================
void StripEq::tick()
{
    auto* tap = engine.getTrackSpectrum(index);
    const int count = large ? 64 : juce::jlimit(8, 32, getWidth() / 4);
    bars.resize((size_t) count, kSpectrumFloor);
    if (tap != nullptr)
    {
        std::fill(data.begin(), data.end(), 0.0f);
        tap->read(data.data(), kFftSize);
        window.multiplyWithWindowingTable(data.data(), (size_t) kFftSize);
        fft.performFrequencyOnlyForwardTransform(data.data(), true);

        const double binHz = engine.getSampleRate() / kFftSize;
        const float scale = 4.0f / kFftSize;   // a full-scale sine reads 0 dB through the Hann window
        for (int i = 0; i < count; ++i)
        {
            const double lo = kMinHz * std::pow(kMaxHz / kMinHz, (double) i / count);
            const double hi = kMinHz * std::pow(kMaxHz / kMinHz, (double) (i + 1) / count);
            const int from = juce::jlimit(1, kFftSize / 2 - 1, (int) std::floor(lo / binHz));
            const int to = juce::jlimit(from, kFftSize / 2 - 1, (int) std::ceil(hi / binHz));
            float mag = 0.0f;
            for (int k = from; k <= to; ++k)
                mag = juce::jmax(mag, data[(size_t) k]);
            const float db = juce::jmax(kSpectrumFloor, juce::Decibels::gainToDecibels(mag * scale, kSpectrumFloor));
            auto& v = bars[(size_t) i];
            v = db > v ? db : v + (db - v) * 0.2f;   // jumps up, falls slowly
        }
    }
    repaint();
}

//==============================================================================
void StripEq::paintGrid(juce::Graphics& g, juce::Rectangle<float> r)
{
    g.setFont(Theme::font(9.0f));
    for (double hz : { 50.0, 100.0, 200.0, 500.0, 1000.0, 2000.0, 5000.0, 10000.0 })
    {
        const float x = xForHz(hz);
        const bool major = hz == 100.0 || hz == 1000.0 || hz == 10000.0;
        if (!large && !major)
            continue;
        g.setColour(Theme::gridBeat);
        g.drawVerticalLine(juce::roundToInt(x), r.getY(), r.getBottom());
        if (large)
        {
            g.setColour(Theme::textDim.withAlpha(0.7f));
            const auto label = hz >= 1000.0 ? juce::String((int) (hz / 1000.0)) + "k" : juce::String((int) hz);
            g.drawText(label, juce::Rectangle<float>(x + 3.0f, r.getBottom() - 13.0f, 30.0f, 12.0f), juce::Justification::left, false);
        }
    }
    for (int db = -12; db <= 12; db += large ? 6 : 12)
    {
        const float y = yForDb(db);
        g.setColour(db == 0 ? Theme::gridBar : Theme::gridBeat);
        g.drawHorizontalLine(juce::roundToInt(y), r.getX(), r.getRight());
        if (large && db != 0)
        {
            g.setColour(Theme::textDim.withAlpha(0.7f));
            g.drawText((db > 0 ? "+" : "") + juce::String(db), juce::Rectangle<float>(r.getRight() - 28.0f, y - 12.0f, 24.0f, 11.0f),
                       juce::Justification::right, false);
        }
    }
}

void StripEq::paint(juce::Graphics& g)
{
    const auto ink = juce::Colour(params.colour);
    const auto r = plot();
    g.setColour(Theme::bg);
    g.fillRoundedRectangle(getLocalBounds().toFloat(), 3.0f);
    g.saveState();
    g.reduceClipRegion(r.toNearestInt());

    paintGrid(g, r);

    // The spectrum, as blocks
    if (!bars.empty())
    {
        const float w = r.getWidth() / (float) bars.size();
        g.setColour(ink.withAlpha(0.22f));
        for (size_t i = 0; i < bars.size(); ++i)
        {
            const float level = (bars[i] - kSpectrumFloor) / (kSpectrumTop - kSpectrumFloor);
            if (level <= 0.0f)
                continue;
            const float h = juce::jmin(1.0f, level) * r.getHeight();
            g.fillRect(juce::Rectangle<float>(r.getX() + (float) i * w, r.getBottom() - h, w - 1.0f, h));
        }
    }

    // The curve
    const double rate = engine.getSampleRate() > 0 ? engine.getSampleRate() : 48000.0;
    juce::Path curve;
    const float step = large ? 2.0f : 1.0f;
    const Response response(params, rate);
    for (float x = r.getX(); x <= r.getRight() + step; x += step)
    {
        const float y = juce::jlimit(r.getY() - 4.0f, r.getBottom() + 4.0f, yForDb(response.db(hzForX(x))));
        if (x <= r.getX()) curve.startNewSubPath(x, y);
        else               curve.lineTo(x, y);
    }
    auto fill = curve;
    fill.lineTo(r.getRight() + step, yForDb(0.0));
    fill.lineTo(r.getX(), yForDb(0.0));
    fill.closeSubPath();
    g.setColour(ink.withAlpha(0.15f));
    g.fillPath(fill);
    g.setColour(ink.brighter(0.3f));
    g.strokePath(curve, juce::PathStrokeType(large ? 2.0f : 1.5f));

    // The handles
    const float radius = large ? 7.0f : 4.5f;
    for (int h : { lowCut, highCut, band })
    {
        const bool on = h == lowCut ? lowCutOn(params) : h == highCut ? highCutOn(params) : std::abs(params.midGainDb.load()) > 0.01f;
        const bool active = h == hovered || h == dragging;
        const auto box = juce::Rectangle<float>(radius * 2.0f, radius * 2.0f).withCentre(handlePosition(h)).expanded(active ? 1.0f : 0.0f);
        g.setColour(on ? ink : Theme::panel);
        g.fillEllipse(box);
        g.setColour(active ? Theme::text : on ? ink.darker(0.4f) : ink.withAlpha(0.7f));
        g.drawEllipse(box, active ? 1.5f : 1.0f);
        if (large)
        {
            g.setColour(on ? Theme::bg : ink);
            g.setFont(Theme::font(8.5f, true));
            g.drawText(h == lowCut ? "L" : h == highCut ? "H" : "B", box, juce::Justification::centred, false);
        }
    }

    // What's being dragged or hovered over
    const int shown = dragging != none ? dragging : large ? hovered : none;
    if (shown != none)
    {
        g.setColour(Theme::text);
        g.setFont(Theme::font(large ? 11.0f : 9.0f, true));
        g.drawText(describe(shown), r.reduced(large ? 6.0f : 2.0f, large ? 4.0f : 1.0f).removeFromTop(large ? 14.0f : 11.0f),
                   large ? juce::Justification::left : juce::Justification::centred, false);
    }
    g.restoreState();
}

juce::String StripEq::describe(int handle) const
{
    switch (handle)
    {
        case lowCut:  return lowCutOn(params) ? (large ? "Low cut  " : "") + hzText(params.lowCut.load()) : juce::String(large ? "Low cut  off" : "Off");
        case highCut: return highCutOn(params) ? (large ? "High cut  " : "") + hzText(params.highCut.load()) : juce::String(large ? "High cut  off" : "Off");
        case band:
        {
            const float gain = params.midGainDb.load();
            juce::String text;
            if (large) text << "Bell  ";
            text << hzText(params.midFreq.load()) << "  " << (gain > 0.0f ? "+" : "") << juce::String(gain, 1) << " dB";
            if (large) text << "  Q " << juce::String(params.midQ.load(), 2);
            return text;
        }
        default: return {};
    }
}

//==============================================================================
void StripEq::moveHandle(int handle, juce::Point<float> p)
{
    const double hz = hzForX(p.x);
    switch (handle)
    {
        case lowCut:
            params.lowCut = hz < kLowCutOff * 1.12 ? kLowCutOff : (float) juce::jlimit((double) kLowCutOff, (double) kLowCutMax, hz);
            break;
        case highCut:
            params.highCut = hz > kHighCutOff / 1.12 ? kHighCutOff : (float) juce::jlimit((double) kHighCutMin, (double) kHighCutOff, hz);
            break;
        case band:
        {
            params.midFreq = (float) juce::jlimit((double) kBandMinHz, (double) kBandMaxHz, hz);
            double db = juce::jlimit(-(double) kMaxGainDb, (double) kMaxGainDb, dbForY(p.y));
            if (std::abs(db) < 0.25)
                db = 0.0;   // easy to put back flat
            params.midGainDb = (float) (std::round(db * 10.0) / 10.0);
            break;
        }
        default:
            break;
    }
}

void StripEq::mouseMove(const juce::MouseEvent& e)
{
    const int h = hit(e.position);
    if (h != hovered)
    {
        hovered = h;
        setMouseCursor(h == none ? (large ? juce::MouseCursor::NormalCursor : juce::MouseCursor::PointingHandCursor)
                                 : h == band ? juce::MouseCursor::DraggingHandCursor : juce::MouseCursor::LeftRightResizeCursor);
        repaint();
    }
}

void StripEq::mouseExit(const juce::MouseEvent&)
{
    hovered = none;
    repaint();
}

void StripEq::mouseDown(const juce::MouseEvent& e)
{
    dragging = hit(e.position);
    moved = false;
    if (dragging != none)
        grabOffset = handlePosition(dragging) - e.position;
}

void StripEq::mouseDrag(const juce::MouseEvent& e)
{
    if (dragging == none)
        return;
    if (!moved && e.getDistanceFromDragStart() < 2)
        return;
    moved = true;
    moveHandle(dragging, e.position + grabOffset);
    repaint();
}

void StripEq::mouseUp(const juce::MouseEvent& e)
{
    if (dragging != none)
    {
        if (moved)
            project.markDirty();
        dragging = none;
        repaint();
        return;
    }
    if (!large && onOpen != nullptr && e.mouseWasClicked() && e.getNumberOfClicks() == 1)
        onOpen();
}

void StripEq::mouseDoubleClick(const juce::MouseEvent& e)
{
    switch (hit(e.position))
    {
        case lowCut:  params.lowCut = kLowCutOff; break;
        case highCut: params.highCut = kHighCutOff; break;
        case band:    params.midGainDb = 0.0f; break;
        default:      return;
    }
    project.markDirty();
    repaint();
}

void StripEq::mouseWheelMove(const juce::MouseEvent& e, const juce::MouseWheelDetails& w)
{
    juce::ignoreUnused(e);
    const auto now = juce::Time::getMillisecondCounter();
    const float factor = std::pow(1.25f, (w.isReversed ? -w.deltaY : w.deltaY) * 4.0f);
    params.midQ = juce::jlimit(kMinQ, kMaxQ, params.midQ.load() * factor);
    if (now - lastWheel > 600)
        project.markDirty();
    lastWheel = now;
    repaint();
}
