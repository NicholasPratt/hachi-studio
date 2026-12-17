#include "TrackIcon.h"
#include "../Audio/Pedalboard.h"
#include "../Audio/DrumSampler.h"
#include "../Audio/KeySampler.h"
#include "../Audio/NoiseGenerator.h"

TrackIcon::Kind TrackIcon::kindOf(AudioEngine& engine, int track)
{
    if (engine.isExternalTrack(track))
        return Kind::External;
    if (engine.getTrack(track).midi.load())
    {
        const auto* instrument = engine.getInstrument(track);
        const auto type = instrument != nullptr ? const_cast<te::Plugin*>(instrument)->getPluginType() : juce::String();
        return type == DrumSampler::xmlTypeName ? Kind::Drums : type == KeySampler::xmlTypeName ? Kind::Sampler
             : type == NoiseGenerator::xmlTypeName ? Kind::Noise : Kind::Midi;
    }
    const auto board = Pedalboard::kind(engine, track);
    return board == Pedalboard::Kind::Guitar ? Kind::Guitar : board == Pedalboard::Kind::Bass ? Kind::Bass : Kind::Audio;
}

void TrackIcon::draw(juce::Graphics& g, juce::Rectangle<float> bounds, Kind kind, juce::Colour colour)
{
    const float s = bounds.getWidth();
    g.setGradientFill(juce::ColourGradient(colour.brighter(0.25f), bounds.getX(), bounds.getY(),
                                           colour.darker(0.25f), bounds.getX(), bounds.getBottom(), false));
    g.fillRoundedRectangle(bounds, s * 0.18f);
    g.setColour(juce::Colours::white.withAlpha(0.18f));
    g.drawRoundedRectangle(bounds.reduced(0.5f), s * 0.18f, 1.0f);

    // Drawn on a 0..1 square, then scaled to the tile.
    const auto x = [&](float u) { return bounds.getX() + u * s; };
    const auto y = [&](float v) { return bounds.getY() + v * s; };
    const auto ink = juce::Colour(0xff0b0b0b).withAlpha(0.88f);
    const auto cut = colour.brighter(0.1f);   // holes in the silhouette show the tile
    juce::Path p;

    switch (kind)
    {
        case TrackIcon::Kind::Audio:   // a studio microphone on a stand
        {
            p.addRoundedRectangle(x(0.38f), y(0.12f), 0.24f * s, 0.42f * s, 0.12f * s);
            juce::Path cradle;
            cradle.addCentredArc(x(0.5f), y(0.40f), 0.19f * s, 0.19f * s, 0.0f,
                                 juce::MathConstants<float>::halfPi, juce::MathConstants<float>::halfPi * 3.0f, true);
            g.setColour(ink);
            g.strokePath(cradle, juce::PathStrokeType(0.05f * s, juce::PathStrokeType::curved, juce::PathStrokeType::rounded));
            p.addRectangle(x(0.475f), y(0.59f), 0.05f * s, 0.2f * s);
            p.addRoundedRectangle(x(0.33f), y(0.79f), 0.34f * s, 0.06f * s, 0.03f * s);
            g.fillPath(p);
            g.setColour(cut);   // the grille
            for (int i = 0; i < 3; ++i)
                g.fillRect(x(0.42f), y(0.2f + 0.07f * (float) i), 0.16f * s, 0.025f * s);
            return;
        }
        case TrackIcon::Kind::Guitar:   // a Strat-style headstock: six tuners in a line, a scoop by the nut, a rounded end
        {
            const auto edge = [](float v) { return 0.40f + (v - 0.16f) / 0.42f * 0.04f; };   // the tuners' side
            p.startNewSubPath(x(0.50f), y(0.98f));                       // neck
            p.lineTo(x(0.50f), y(0.64f));
            p.lineTo(x(0.44f), y(0.58f));
            p.lineTo(x(0.40f), y(0.16f));
            p.cubicTo(x(0.40f), y(0.04f), x(0.62f), y(0.02f), x(0.67f), y(0.13f));   // the rounded end
            p.cubicTo(x(0.71f), y(0.23f), x(0.63f), y(0.31f), x(0.59f), y(0.40f));   // into the scoop
            p.cubicTo(x(0.56f), y(0.48f), x(0.62f), y(0.56f), x(0.62f), y(0.64f));
            p.lineTo(x(0.62f), y(0.98f));
            p.closeSubPath();
            constexpr int tuners = 6;
            for (int i = 0; i < tuners; ++i)
            {
                const float py = 0.19f + 0.36f * (float) i / (float) (tuners - 1);
                const float ex = edge(py);
                p.addRectangle(x(ex - 0.07f), y(py - 0.012f), 0.08f * s, 0.024f * s);   // shaft
                p.addEllipse(x(ex - 0.14f), y(py - 0.03f), 0.08f * s, 0.06f * s);        // key
            }
            g.setColour(ink);
            g.fillPath(p);
            g.setColour(cut);
            g.fillRect(x(0.50f), y(0.625f), 0.12f * s, 0.022f * s);   // the nut
            for (int i = 0; i < tuners; ++i)
            {
                const float py = 0.19f + 0.36f * (float) i / (float) (tuners - 1);
                g.fillEllipse(x(edge(py) + 0.035f), y(py - 0.02f), 0.04f * s, 0.04f * s);   // string posts
            }
            g.fillEllipse(x(0.535f), y(0.25f), 0.03f * s, 0.03f * s);   // string tree
            return;
        }
        case TrackIcon::Kind::Bass:   // a headstock with four big tuners, two each side
        {
            constexpr int perSide = 2;
            constexpr float top = 0.08f, headBottom = 0.62f, peg = 0.12f;
            p.startNewSubPath(x(0.44f), y(0.96f));              // neck
            p.lineTo(x(0.44f), y(headBottom));
            p.lineTo(x(0.34f), y(headBottom - 0.06f));          // head flares out...
            p.lineTo(x(0.36f), y(top + 0.06f));
            p.quadraticTo(x(0.5f), y(top - 0.04f), x(0.64f), y(top + 0.06f));   // ...to a rounded crown
            p.lineTo(x(0.66f), y(headBottom - 0.06f));
            p.lineTo(x(0.56f), y(headBottom));
            p.lineTo(x(0.56f), y(0.96f));
            p.closeSubPath();
            const float span = headBottom - 0.12f - (top + 0.12f);
            for (int i = 0; i < perSide; ++i)
            {
                const float py = top + 0.12f + span * ((float) i + 0.5f) / (float) perSide;
                for (const float side : { -1.0f, 1.0f })
                {
                    const float edge = side < 0 ? 0.35f : 0.65f;
                    p.addRectangle(side < 0 ? x(edge - 0.1f) : x(edge), y(py - 0.015f), 0.1f * s, 0.03f * s);   // shaft
                    const float cx = edge + side * (0.1f + peg * 0.5f);
                    p.addEllipse(x(cx - peg * 0.5f), y(py - peg * 0.5f), peg * s, peg * s);                    // key
                }
            }
            g.setColour(ink);
            g.fillPath(p);
            g.setColour(cut);   // the nut, and the strings' posts
            g.fillRect(x(0.44f), y(headBottom - 0.005f), 0.12f * s, 0.025f * s);
            for (int i = 0; i < perSide; ++i)
            {
                const float py = top + 0.12f + span * ((float) i + 0.5f) / (float) perSide;
                for (const float px : { 0.42f, 0.58f })
                    g.fillEllipse(x(px - 0.025f), y(py - 0.025f), 0.05f * s, 0.05f * s);
            }
            return;
        }
        case TrackIcon::Kind::Midi:   // a synth: a panel of knobs over two octaves of keys
        {
            const juce::Rectangle<float> body(x(0.08f), y(0.22f), 0.84f * s, 0.54f * s);
            g.setColour(ink);
            g.fillRoundedRectangle(body, 0.04f * s);
            auto inside = body.reduced(0.035f * s);
            const auto panel = inside.removeFromTop(0.2f * s);
            const auto keys = inside.withTrimmedTop(0.02f * s);
            g.setColour(cut);
            g.fillRect(keys);
            constexpr int whites = 9;
            const float w = keys.getWidth() / whites;
            g.setColour(ink);
            for (int i = 1; i < whites; ++i)
                g.fillRect(keys.getX() + w * (float) i - 0.5f, keys.getY(), 1.0f, keys.getHeight());
            for (int i = 0; i < whites - 1; ++i)
                if (i % 7 != 2 && i % 7 != 6)   // no black key between E-F and B-C
                    g.fillRect(keys.getX() + w * ((float) i + 0.68f), keys.getY(), w * 0.64f, keys.getHeight() * 0.58f);

            // Knobs: rings with a pointer, each turned a different way.
            constexpr int knobs = 4;
            const float d = juce::jmin(panel.getHeight() * 0.85f, panel.getWidth() / (knobs + 1.0f));
            const float angles[knobs] { -2.0f, -0.6f, 0.9f, 2.1f };
            g.setColour(cut);
            for (int i = 0; i < knobs; ++i)
            {
                const juce::Point<float> c(panel.getX() + panel.getWidth() * ((float) i + 0.5f) / (knobs + 0.6f), panel.getCentreY());
                g.drawEllipse(juce::Rectangle<float>(d, d).withCentre(c), juce::jmax(1.0f, 0.025f * s));
                g.drawLine({ c, c.getPointOnCircumference(d * 0.45f, angles[i]) }, juce::jmax(1.0f, 0.025f * s));
            }
            // A slider at the right end of the panel.
            const float sx = panel.getRight() - panel.getWidth() * 0.08f;
            g.fillRect(sx - 0.5f, panel.getY() + 0.02f * s, 1.0f, panel.getHeight() - 0.04f * s);
            g.fillRect(sx - 0.03f * s, panel.getCentreY() - 0.015f * s, 0.06f * s, 0.03f * s);
            return;
        }
        case TrackIcon::Kind::Drums:   // a kit: kick, a tom on top, a crash on the left, hi-hat on the right
        {
            g.setColour(ink);
            const float stroke = juce::jmax(1.0f, 0.04f * s);
            g.drawLine(x(0.18f), y(0.22f), x(0.18f), y(0.9f), stroke);                              // crash stand
            g.drawLine(x(0.84f), y(0.36f), x(0.84f), y(0.9f), stroke);                              // hi-hat stand
            juce::Path crash;
            crash.addEllipse(-0.15f, -0.035f, 0.30f, 0.07f);
            crash.applyTransform(juce::AffineTransform::rotation(-0.25f).scaled(s).translated(x(0.2f), y(0.21f)));
            g.fillPath(crash);
            g.fillEllipse(x(0.71f), y(0.32f), 0.26f * s, 0.05f * s);                                 // hats
            g.fillEllipse(x(0.71f), y(0.37f), 0.26f * s, 0.05f * s);
            g.fillRoundedRectangle(x(0.42f), y(0.27f), 0.2f * s, 0.15f * s, 0.03f * s);              // tom
            g.fillEllipse(x(0.27f), y(0.44f), 0.46f * s, 0.46f * s);                                 // kick
            g.setColour(cut);
            g.drawEllipse(x(0.33f), y(0.5f), 0.34f * s, 0.34f * s, juce::jmax(1.0f, 0.03f * s));     // its head's hoop
            g.fillRect(x(0.42f), y(0.33f), 0.2f * s, juce::jmax(1.0f, 0.02f * s));                  // the tom's hoop
            return;
        }
        case TrackIcon::Kind::Sampler:   // a sampled sound's waveform: a sharp attack dying away
        {
            g.setColour(ink);
            constexpr int bars = 15;
            const float step = 0.74f / bars;
            const float jitter[] { 0.55f, 0.9f, 1.0f, 0.75f, 0.95f, 0.6f, 0.85f, 0.7f, 0.9f, 0.55f, 0.8f, 0.6f, 0.75f, 0.5f, 0.65f };
            for (int i = 0; i < bars; ++i)
            {
                const float u = (float) i / (bars - 1);
                const float envelope = u < 0.12f ? u / 0.12f : std::exp(-(u - 0.12f) * 2.6f);
                const float h = juce::jmax(0.03f, 0.36f * envelope * jitter[i]);
                g.fillRoundedRectangle(x(0.13f + step * (float) i), y(0.5f - h), juce::jmax(1.0f, step * 0.62f * s), 2.0f * h * s,
                                       0.01f * s);
            }
            g.fillRect(x(0.1f), y(0.5f) - 0.5f, 0.8f * s, 1.0f);   // the zero line
            return;
        }
        case TrackIcon::Kind::Noise:   // noise: a dense, jagged signal at an even level, with static around it
        {
            juce::Random random(7);   // the same scatter every time
            juce::Path trace;
            constexpr int points = 34;
            for (int i = 0; i <= points; ++i)
            {
                const float u = 0.1f + 0.8f * (float) i / points;
                const float v = 0.5f + (random.nextFloat() * 2.0f - 1.0f) * 0.24f;
                if (i == 0) trace.startNewSubPath(x(u), y(v));
                else        trace.lineTo(x(u), y(v));
            }
            g.setColour(ink);
            g.strokePath(trace, juce::PathStrokeType(juce::jmax(1.0f, 0.035f * s), juce::PathStrokeType::mitered));
            const float dot = juce::jmax(1.0f, 0.03f * s);
            for (int i = 0; i < 14; ++i)   // static above and below
            {
                const float u = 0.1f + 0.8f * random.nextFloat();
                const float v = random.nextBool() ? 0.12f + 0.1f * random.nextFloat() : 0.78f + 0.1f * random.nextFloat();
                g.fillRect(x(u), y(v), dot, dot);
            }
            return;
        }
        case TrackIcon::Kind::External:   // a rack sound module: screen, knobs, rack ears
        {
            const juce::Rectangle<float> unit(x(0.08f), y(0.3f), 0.84f * s, 0.4f * s);
            g.setColour(ink);
            g.fillRoundedRectangle(unit, 0.03f * s);
            g.setColour(cut);
            for (const float ex : { 0.11f, 0.86f })   // rack holes
                for (const float ey : { 0.36f, 0.6f })
                    g.fillEllipse(x(ex), y(ey), 0.035f * s, 0.035f * s);
            g.fillRoundedRectangle(x(0.2f), y(0.38f), 0.28f * s, 0.14f * s, 0.02f * s);   // display
            g.setColour(ink);
            g.fillRect(x(0.23f), y(0.43f), 0.15f * s, 0.025f * s);                         // text on it
            g.setColour(cut);
            for (int i = 0; i < 3; ++i)
            {
                const float kx = 0.56f + 0.1f * (float) i;
                g.drawEllipse(x(kx), y(0.39f), 0.07f * s, 0.07f * s, juce::jmax(1.0f, 0.02f * s));   // knobs
            }
            for (int i = 0; i < 4; ++i)
                g.fillRect(x(0.2f + 0.075f * (float) i), y(0.58f), 0.05f * s, 0.04f * s);         // buttons
            g.fillEllipse(x(0.8f), y(0.57f), 0.05f * s, 0.05f * s);                             // MIDI light
            return;
        }
    }
}
