#include "Pedalboard.h"
#include "AudioEngine.h"
#include "ChorusEffect.h"
#include "Drive.h"
#include "EqDeEsser.h"
#include "ReverbEffect.h"
#include "SpringReverb.h"
#include "PluginModulation.h"

namespace Pedalboard
{
namespace
{
    const juce::Identifier boardType { "hachiPedalboard" }, slot { "hachiPedalSlot" };
    // The gate takes the slot after the pedals, so the saved pedal indices stay as they were.
    constexpr int gateSlot = count, cabSlot = count + 1, eqSlot = count + 2;
    using D = DriveEffect;
    using M = ChorusEffect::Mode;
    // Array order is the saved automation value. Keep existing indices stable.
    struct Sound
    {
        const char *genre, *guitarName, *bassName;
        D::Model model;
        float drive, tone, wah, chorus, delayMs, echo, ambience;
        float bassDrive, bassTone, bassBlend, bassChorus, bassEcho;
        M mod = M::CE2;   // the modulation pedal's type
    };

    constexpr Sound sounds[] {
        // Rock
        { "Rock", "Porch Light Clean", "Pocket Fingerstyle", D::Tube, 5, 61, 16, 0, 110, 0, 16, 8, 42, 48, 0, 0 },
        { "Rock", "Sunday Crunch", "Pick and Steel", D::GoldOverdrive, 17, 58, 0, 0, 120, 10, 12, 16, 59, 46, 0, 0 },
        { "Rock", "Copper Stack", "Valve Room", D::Overdrive, 24, 52, 0, 0, 165, 0, 9, 19, 49, 56, 0, 0 },
        { "Rock", "Highway Lead", "Arena Eight", D::GreenOverdrive, 28, 63, 0, 12, 325, 22, 18, 20, 62, 42, 12, 0 },
        { "Rock", "Desert Fuzz", "Subterranean Fuzz", D::PiFuzz, 34, 39, 0, 0, 310, 14, 10, 28, 36, 55, 0, 0 },
        // Metal
        { "Metal", "Iron Rhythm", "Steel Cable", D::RatDistortion, 36, 58, 0, 0, 220, 0, 0, 24, 63, 42, 0, 0 },
        { "Metal", "Drop Forge", "Low B Foundry", D::Distortion, 42, 49, 0, 0, 110, 0, 0, 30, 45, 52, 0, 0 },
        { "Metal", "Molten Lead", "Chrome Clank", D::OrangeDistortion, 33, 66, 0, 15, 355, 23, 10, 21, 75, 39, 0, 0, M::Dimension2 },
        { "Metal", "Doom Orchard", "Tar Pit", D::PiFuzz, 39, 31, 0, 0, 470, 12, 22, 34, 29, 62, 0, 0 },
        { "Metal", "Glacier Tremolo", "Frost Hammer", D::Distortion, 38, 72, 0, 10, 270, 14, 28, 27, 67, 49, 0, 0, M::Tremolo },
        // Punk
        { "Punk", "Garage Floor", "Garage DI", D::RatDistortion, 25, 62, 0, 0, 85, 0, 7, 18, 61, 35, 0, 0 },
        { "Punk", "Safety Pin", "Fast Downstroke", D::OrangeDistortion, 29, 68, 0, 0, 90, 0, 0, 22, 72, 47, 0, 0 },
        { "Punk", "Basement Tape", "Torn Speaker", D::Fuzz, 23, 36, 0, 0, 98, 13, 8, 25, 43, 52, 0, 0 },
        { "Punk", "Summer Anthem", "Skatepark Pick", D::Overdrive, 27, 59, 0, 12, 155, 0, 6, 14, 66, 32, 0, 0 },
        { "Punk", "After the Riot", "Cold Concrete", D::GoldOverdrive, 19, 51, 0, 36, 215, 15, 17, 14, 50, 43, 28, 8, M::Flanger },
        // Soul
        { "Soul", "Velvet Blues", "Flatwound Soul", D::GreenOverdrive, 16, 48, 0, 0, 140, 10, 18, 13, 24, 68, 0, 0 },
        { "Soul", "Memphis Linen", "Deep Pocket", D::Tube, 8, 49, 12, 0, 120, 0, 14, 7, 36, 57, 0, 0 },
        { "Soul", "Honey Slide", "Round Midnight", D::GoldOverdrive, 12, 43, 0, 14, 180, 12, 21, 10, 29, 64, 0, 0 },
        { "Soul", "Gospel Glass", "Choir Loft", D::Tube, 6, 65, 0, 26, 265, 16, 22, 5, 51, 38, 14, 0, M::Vibrato },
        { "Soul", "Silk Wah", "Butter Sweep", D::Overdrive, 10, 50, 42, 0, 125, 0, 17, 9, 40, 44, 0, 0 },
        // Jazz
        { "Jazz", "Smoky Hollow", "Upright Shadow", D::Tube, 4, 23, 0, 0, 165, 0, 14, 4, 20, 72, 0, 0 },
        { "Jazz", "Blue Chords", "Walking Home", D::GoldOverdrive, 6, 35, 0, 0, 180, 0, 11, 6, 32, 55, 0, 0 },
        { "Jazz", "Bop Lines", "Club Trio", D::Tube, 8, 39, 0, 0, 95, 7, 8, 8, 38, 46, 0, 0 },
        { "Jazz", "Fusion Run", "Fretless Moon", D::GreenOverdrive, 14, 51, 0, 24, 330, 17, 14, 7, 46, 42, 27, 13, M::Dimension2 },
        { "Jazz", "Rainy Standards", "Muted Bridge", D::Tube, 5, 30, 18, 19, 245, 9, 22, 5, 26, 59, 10, 0 },
        // Funk
        { "Funk", "Chicken Wire", "Slap Machine", D::Tube, 5, 77, 0, 0, 95, 0, 6, 6, 77, 28, 0, 0 },
        { "Funk", "Rubber Chops", "Rubber Boot", D::GoldOverdrive, 7, 64, 78, 0, 115, 0, 9, 8, 58, 32, 0, 0 },
        { "Funk", "Disco Mirror", "Octave Bounce", D::Tube, 4, 71, 28, 30, 125, 8, 12, 5, 63, 30, 17, 0, M::Phaser },
        { "Funk", "Reverse Duck", "Downstroke Quack", D::Overdrive, 11, 62, -76, 0, 150, 0, 6, 12, 49, 37, 0, 0 },
        { "Funk", "Space Suit", "Cosmic Thumb", D::GermaniumFuzz, 15, 55, 64, 23, 225, 18, 13, 18, 57, 47, 13, 8, M::Phaser },
        // Post-Rock
        { "Post-Rock", "First Light", "Distant Buoy", D::Tube, 5, 64, 0, 33, 560, 35, 41, 5, 48, 34, 19, 12, M::Dimension3 },
        { "Post-Rock", "Slow Avalanche", "Continental Shelf", D::PiFuzz, 29, 43, 0, 25, 670, 36, 38, 24, 38, 48, 16, 14 },
        { "Post-Rock", "Glass Harbour", "Still Current", D::GoldOverdrive, 9, 69, 24, 43, 475, 39, 36, 8, 51, 36, 25, 15, M::JunoI_II },
        { "Post-Rock", "Fault Line", "Seismic Floor", D::RatDistortion, 26, 54, 0, 12, 420, 29, 31, 22, 43, 54, 8, 9 },
        { "Post-Rock", "Endless Ascent", "Northbound Swell", D::Tube, 13, 55, 38, 36, 790, 42, 47, 10, 41, 42, 22, 17, M::JunoII },
        // Indie
        { "Indie", "Neon Skyline", "Night Bus", D::Tube, 6, 63, 0, 38, 380, 27, 22, 6, 52, 41, 20, 9, M::JunoI },
        { "Indie", "Festival Lights", "Main Stage Pulse", D::GoldOverdrive, 18, 68, 0, 21, 444, 31, 26, 17, 61, 38, 10, 7, M::Flanger },
        { "Indie", "Paper Jangle", "Short Scale", D::Tube, 5, 79, 0, 15, 135, 12, 19, 5, 64, 31, 0, 0 },
        { "Indie", "Cathedral Chorus", "Echo Arcade", D::GreenOverdrive, 15, 59, 0, 46, 510, 33, 40, 11, 54, 44, 30, 12 },
        { "Indie", "Last Encore", "Floodlit Bass", D::PiFuzz, 22, 61, 0, 30, 360, 24, 31, 21, 52, 39, 15, 8, M::Phaser },
        // Shoegaze
        { "Shoegaze", "Violet Haze", "Velour Low", D::PiFuzz, 27, 42, 0, 44, 540, 31, 44, 22, 36, 52, 24, 11, M::Vibrato },
        { "Shoegaze", "Soft Focus", "Slow Motion", D::Tube, 7, 47, 0, 49, 625, 36, 37, 6, 38, 41, 30, 13, M::JunoI_II },
        { "Shoegaze", "Silver Static", "Satin Buzz", D::Fuzz, 25, 70, 0, 32, 430, 24, 33, 18, 56, 46, 19, 8, M::Flanger },
        { "Shoegaze", "Rose Cathedral", "Deep Bloom", D::PiFuzz, 19, 56, 35, 39, 740, 37, 45, 14, 44, 48, 23, 15, M::Vibrato },
        { "Shoegaze", "Tape Clouds", "Washed Denim", D::GermaniumFuzz, 16, 38, -22, 40, 315, 26, 35, 12, 33, 43, 18, 9, M::Vibrato },
        // Surf & Dub
        { "Surf & Dub", "Sunset Surf", "Boardwalk Bounce", D::GoldOverdrive, 9, 72, 0, 0, 95, 12, 43, 8, 57, 33, 0, 6 },
        { "Surf & Dub", "Desert Twang", "Palm Mute", D::Tube, 8, 74, 0, 0, 128, 18, 29, 7, 42, 45, 0, 0 },
        { "Surf & Dub", "Space Western", "Low Rider", D::Overdrive, 15, 57, 0, 19, 260, 21, 34, 12, 45, 47, 9, 10, M::Tremolo },
        { "Surf & Dub", "Dub Hall", "King Tide", D::Tube, 6, 41, 28, 0, 460, 38, 39, 5, 22, 70, 0, 23 },
        { "Surf & Dub", "Midnight Pier", "Underwater", D::GoldOverdrive, 11, 48, -39, 28, 595, 30, 33, 10, 31, 59, 16, 18, M::Tremolo },
        // Country
        { "Country", "Telecaster Twang", "Nashville Root", D::Tube, 6, 78, 0, 0, 135, 18, 14, 5, 52, 40, 0, 0 },
        { "Country", "Chicken Pickin'", "Two-Step", D::GoldOverdrive, 9, 74, 0, 0, 110, 22, 10, 6, 58, 36, 0, 0 },
        { "Country", "Honky Tonk Crunch", "Saloon Floor", D::GreenOverdrive, 18, 62, 0, 0, 160, 12, 12, 12, 47, 45, 0, 0 },
        { "Country", "Steel Guitar Swell", "Prairie Hum", D::Tube, 5, 55, 0, 22, 420, 26, 34, 4, 34, 56, 10, 9, M::Dimension1 },
        { "Country", "Outlaw Rhythm", "Truck Stop", D::Overdrive, 14, 58, 0, 18, 180, 10, 18, 10, 42, 50, 0, 0, M::Tremolo },
    };
    // Appending keeps saved preset automation pointing at the same sounds.
    static_assert(std::size(sounds) == 55);

    /** How engineers finish a mic'd amp in each genre: the mix EQ after the cabinet.
        Starting points from mixing guides (Sound on Sound, Nail The Mix and others):
        high-pass the guitar 80-150 Hz and low-pass 6-10 kHz, lift pick attack around
        2-4 kHz, and catch palm-mute woof and high-gain fizz with dynamic bands so the
        tone keeps its weight between chugs. Bass: cut 200-350 Hz mud, growl at
        0.7-1.2 kHz for rock and metal, round and dark for jazz, soul and dub. */
    struct MixEq
    {
        float lowCut, mudHz, mudDb, voiceHz, voiceDb, voiceQ, topHz, topDb, highCut;
    };

    struct Profile { const char* genre; MixEq guitar, bass; };
    constexpr Profile profiles[] {
        //              lowCut mudHz mudDb voiceHz voiceDb Q    topHz  topDb highCut
        { "Rock",      { 90,  320, -2.0f, 2500,  2.0f, .9f, 9000,  1.0f, 10500 },
                       { 38,  260, -3.0f,  800,  3.0f, .9f, 2600,  2.0f,  8000 } },
        { "Metal",     { 95,  400, -2.5f, 1900,  1.5f, .8f, 3800,  0.0f,  8000 },
                       { 45,  280, -4.0f, 1000,  4.0f, .8f, 3000,  3.5f,  9000 } },
        { "Punk",      { 100, 350, -2.0f, 2200,  2.5f, .9f, 3800,  0.0f,  9000 },
                       { 40,  270, -3.0f,  900,  3.0f, .9f, 2800,  2.5f,  8500 } },
        { "Soul",      { 90,  300, -1.5f, 1500,  1.0f, .8f, 9500,  1.0f,  9500 },
                       { 35,  250, -2.0f,  700,  1.5f, .9f, 2500, -1.0f,  6000 } },
        { "Jazz",      { 70,  250, -1.0f, 1000, -1.0f, .7f, 9000,  0.0f,  7000 },
                       { 35,  240, -1.5f,  600, -1.0f, .7f, 2500, -2.0f,  5000 } },
        { "Funk",      { 120, 250, -3.0f, 2500,  3.0f, .9f, 10000, 2.0f, 12000 },
                       { 35,  500, -3.0f, 1500,  1.0f, .9f, 2500,  3.0f, 10000 } },
        { "Post-Rock", { 85,  300, -2.0f, 2500,  1.5f, .8f, 9000,  1.5f, 10000 },
                       { 36,  260, -2.5f,  800,  2.0f, .9f, 2600,  1.0f,  7500 } },
        { "Indie",     { 100, 320, -2.0f, 2800,  2.5f, .9f, 10000, 2.0f, 11000 },
                       { 38,  260, -2.5f,  900,  2.0f, .9f, 2600,  1.5f,  8000 } },
        { "Shoegaze",  { 85,  300, -1.5f, 1500, -1.0f, .7f, 9000,  1.0f,  9000 },
                       { 36,  250, -2.0f,  600,  1.0f, .8f, 2500, -1.0f,  6500 } },
        { "Surf & Dub",{ 100, 300, -2.0f, 2500,  2.0f, .9f, 10000, 1.5f, 11000 },
                       { 30,  300, -1.0f,  700, -3.0f, .7f, 2000, -4.0f,  2500 } },
        { "Country",   { 100, 300, -2.5f, 3000,  3.0f, 1.f, 10000, 2.0f, 12000 },
                       { 38,  260, -2.5f,  900,  1.5f, .9f, 2600,  1.0f,  7500 } },
    };

    const MixEq& mixFor(const Sound& s, bool bass)
    {
        for (const auto& profile : profiles)
            if (juce::String(profile.genre) == s.genre)
                return bass ? profile.bass : profile.guitar;
        return bass ? profiles[0].bass : profiles[0].guitar;
    }

    template<typename Set>
    void finishingEq(Kind type, const Sound& s, Set set)
    {
        using E = EqEffect;
        const bool bass = type == Kind::Bass;
        const bool highGain = !bass && s.drive >= 23;
        const auto& m = mixFor(s, bass);
        auto band = [&](int n, E::Type kind, float hz, float db, float q, float maxCut = 0, float threshold = -24)
        {
            const juce::String id = "band" + juce::String(n);
            set(eqSlot, (id + "On").toRawUTF8(), 1.f);
            set(eqSlot, (id + "Type").toRawUTF8(), (float) kind);
            set(eqSlot, (id + "Freq").toRawUTF8(), hz);
            set(eqSlot, (id + "Gain").toRawUTF8(), db);
            set(eqSlot, (id + "Q").toRawUTF8(), q);
            set(eqSlot, (id + "MaxCut").toRawUTF8(), maxCut);
            set(eqSlot, (id + "Threshold").toRawUTF8(), threshold);
        };
        band(1, E::LowCut, m.lowCut, 0, .707f);
        // Low mids. High gain: cut the chug's woof only while it booms. Bass: a fixed
        // mud cut, deeper when a note rings out.
        if (highGain)
            band(2, E::Bell, 160, 0, 1.2f, 5, -30);
        else
            band(2, E::Bell, m.mudHz, m.mudDb, 1.f, bass ? 3.f : 0.f, -28);
        band(3, E::Bell, m.voiceHz, m.voiceDb, m.voiceQ);
        // Top. High gain: duck fizz as the player digs in. Clean: a gentle air shelf.
        if (highGain)
            band(4, E::Bell, 3800, 0, 2.5f, 5, -32);
        else if (bass)
            band(4, E::Bell, m.topHz, m.topDb, 1.f);
        else
            band(4, E::HighShelf, m.topHz, m.topDb, .707f);
        band(5, E::HighCut, m.highCut, 0, .707f);
        set(eqSlot, "output", 0.f);
    }

    // Use the same settings for manual recall and the stepped automation curves.
    template<typename Set>
    void settings(Kind type, const Sound& s, Set set)
    {
        const bool bass = type == Kind::Bass;
        const bool heavy = s.drive >= 23;
        const bool spacious = s.delayMs >= 360;
        const float tone = (bass ? s.bassTone : s.tone) / 100.f;
        const float drive = bass ? s.bassDrive : s.drive;
        set(0, "mode", bass ? 0 : 2);
        set(0, "cutoff", s.wah < 0 ? (bass ? 1400 : 3200) : (bass ? 115 : 330));
        set(0, "resonance", std::abs(s.wah) > 50 ? 3.2f : 1.7f);
        set(0, "sweep", s.wah < 0 ? -4.2f : 3.8f);
        set(0, "sensitivity", bass ? 18 : 16);
        set(0, "attack", spacious ? 48 : 3);
        set(0, "release", spacious ? 420 : 115);
        set(0, "mix", std::abs(s.wah) * (bass ? .008f : .01f));
        // Compression by genre: country and funk squeeze for even, snappy picking with a slow
        // attack to keep the pluck; distorted rhythm barely needs it; jazz stays open;
        // rock and metal bass are held flat so they sit under the guitars.
        const juce::String genre(s.genre);
        const bool country = genre == "Country", funk = genre == "Funk", jazz = genre == "Jazz";
        const bool loud = genre == "Rock" || genre == "Metal" || genre == "Punk";
        if (bass)
        {
            set(1, "threshold", loud ? -26 : jazz ? -18 : -23);
            set(1, "ratio", loud ? 5 : jazz ? 2.5f : 4);
            set(1, "attack", funk ? 40 : tone > .6f ? 30 : 15);
            set(1, "makeup", loud ? 4 : jazz ? 1.5f : 3);
        }
        else
        {
            set(1, "threshold", country ? -26 : funk ? -24 : jazz ? -16 : heavy ? -12 : -20);
            set(1, "ratio", country || funk ? 4 : jazz ? 2 : heavy ? 1.5f : 3);
            set(1, "attack", funk ? 30 : country ? 15 : heavy ? 24 : 10);
            set(1, "makeup", heavy ? 1 : 2);
        }
        set(2, "model", (float) s.model);
        // The cabinet sits at the end of the board, so the drive pedal's own stays off.
        set(2, "cab", D::NoCab);
        set(cabSlot, "cab", (float) CabinetEffect::choiceFor(bass ? D::BassCab : heavy ? D::ClosedStack
                                                             : tone > .65f ? D::OpenCombo : D::TwinCombo));
        set(2, "drive", drive);
        set(2, "tone", tone);
        set(2, "level", -2.f - drive * .47f);
        set(2, "mix", bass ? s.bassBlend * .01f : heavy ? 1.f : .85f);
        set(2, "tight", bass ? 0 : heavy ? 105 : 35);
        set(2, "bass", bass ? 1.5f : 0.f);
        set(2, "mids", bass ? (tone > .7f ? -3.f : 1.5f) : heavy ? 2.f : 0.f);
        // Bass keeps a chorus where the guitar wobbles in pitch or level.
        const M mod = bass && (s.mod == M::Vibrato || s.mod == M::Tremolo) ? M::CE2 : s.mod;
        set(3, "mode", (float) mod);
        const float amount = (bass ? s.bassChorus : s.chorus) * .01f;
        // Tremolo and vibrato only make sense fully wet, so the amount sets their depth.
        const bool wobble = mod == M::Tremolo || mod == M::Vibrato;
        switch (mod)
        {
            case M::Tremolo: set(3, "rate", spacious ? 3.6f : 5.2f); set(3, "depth", juce::jmin(.8f, amount * 2.f)); break;
            case M::Vibrato: set(3, "rate", spacious ? 3.2f : 4.6f); set(3, "depth", juce::jmin(.4f, amount * .7f)); break;
            case M::Phaser:  set(3, "rate", spacious ? .28f : .55f); set(3, "depth", .7f); break;
            case M::Flanger: set(3, "rate", .22f); set(3, "depth", .66f); break;
            default:         set(3, "rate", spacious ? .32f : .85f); set(3, "depth", spacious ? .78f : .46f); break;
        }
        set(3, "mix", wobble && amount > 0 ? 1.f : amount);
        set(4, "sync", 0);
        set(4, "time", s.delayMs);
        set(4, "feedback", spacious ? (bass ? .36f : .54f) : s.delayMs < 160 ? .13f : .28f);
        set(4, "mix", (bass ? s.bassEcho : s.echo) * .01f);
        if (bass)
        {
            set(5, "gain", 1);
            set(5, "ceiling", -1);
            set(5, "release", heavy ? 85 : 135);
        }
        else
        {
            set(5, "space", ReverbEffect::Hall);
            set(5, "preDelay", spacious ? 36 : 24);
            set(5, "size", spacious ? 130 : 85);
            set(5, "decay", spacious ? 2.15f : heavy ? .85f : 1.25f);
            set(5, "lowCut", heavy ? 250 : 190);
            set(5, "highCut", 4800.f + tone * 3000.f);
            set(5, "damping", .58f);
            set(5, "early", .15f);
            set(5, "mix", s.ambience * .005f);
        }
        finishingEq(type, s, set);
    }

    EffectPlugin* findSlot(te::AudioTrack* lane, int index)
    {
        if (lane != nullptr)
            for (auto* plugin : lane->pluginList)
                if ((int) plugin->state.getProperty(slot, -1) == index)
                    return dynamic_cast<EffectPlugin*>(plugin);
        return nullptr;
    }

    te::Plugin::Ptr createStage(te::Edit& edit, const juce::String& type, int index)
    {
        juce::ValueTree state(te::IDs::PLUGIN);
        state.setProperty(te::IDs::type, type, nullptr);
        state.setProperty(slot, index, nullptr);
        return edit.getPluginCache().createNewPlugin(state);
    }

    bool assigned(te::AudioTrack& lane, te::AutomatableParameter& param)
    {
        const auto key = AudioEngine::parameterKey(param);
        for (int i = 1; i <= AudioEngine::kAutomationLanes; ++i)
            if (lane.state["hachiLane" + juce::String(i)].toString() == key)
                return true;
        return false;
    }

    te::Plugin::Ptr createCabinet(te::Edit& edit, int choice)
    {
        auto plugin = createStage(edit, CabinetEffect::xmlTypeName, cabSlot);
        if (auto* c = dynamic_cast<CabinetEffect*>(plugin.get()))
        {
            c->cab->setParameter((float) choice, juce::dontSendNotification);
            return plugin;
        }
        return {};
    }

    te::Plugin::Ptr createMixEq(te::Edit& edit)
    {
        return createStage(edit, EqEffect::xmlTypeName, eqSlot);
    }

    te::Plugin::Ptr createGate(te::Edit& edit)
    {
        auto plugin = createStage(edit, GateEffect::xmlTypeName, gateSlot);
        if (auto* g = dynamic_cast<GateEffect*>(plugin.get()))
        {
            // Quiet enough to leave soft playing alone, but closes on hum and hiss between phrases.
            g->threshold->setParameter(-58.f, juce::dontSendNotification);
            g->release->setParameter(150.f, juce::dontSendNotification);
            return plugin;
        }
        return {};
    }

    void apply(te::AudioTrack* lane, const Chain& chain, Kind type, int index)
    {
        for (auto* pedal : chain)
            if (auto* on = parameter(*pedal, "pedalOn"); on && !on->hasAutomationPoints())
                on->setParameter(1.f, juce::sendNotification);
        parameter(*chain[0], "boardPreset")->setParameter((float) index, juce::sendNotification);
        settings(type, sounds[index], [&](int i, const char* id, float value)
        {
            auto* pedal = i >= count ? findSlot(lane, i) : chain[(size_t) i];
            if (pedal == nullptr)
                return;
            if (value <= 0 && juce::String(id) == "mix")
            {
                if (auto* on = parameter(*pedal, "pedalOn"); on && !on->hasAutomationPoints())
                    on->setParameter(0.f, juce::sendNotification);
                value = i == 0 ? .65f : i == 5 ? .12f : .25f;
            }
            if (auto* param = parameter(*pedal, id); param && !param->hasAutomationPoints())
                param->setParameter(value, juce::sendNotification);
        });
    }
}

te::AutomatableParameter* parameter(EffectPlugin& effect, const juce::String& id)
{
    for (const auto& control : effect.getControls())
        if (control.param->paramID == id)
            return control.param;
    return nullptr;
}

Kind kind(const AudioEngine& engine, int track)
{
    if (auto* lane = engine.getAudioTrack(track))
    {
        const auto value = lane->state[boardType].toString();
        if (value == "guitar") return Kind::Guitar;
        if (value == "bass") return Kind::Bass;
    }
    return Kind::None;
}

bool owns(const te::Plugin& plugin) { return plugin.state.hasProperty(slot); }

static Chain chainFor(te::AudioTrack* lane)
{
    Chain result {};
    if (lane != nullptr)
        for (auto* plugin : lane->pluginList)
        {
            const int index = plugin->state.getProperty(slot, -1);
            if (juce::isPositiveAndBelow(index, count))
                result[(size_t) index] = dynamic_cast<EffectPlugin*>(plugin);
        }
    return result;
}

Chain pedals(const AudioEngine& engine, int track)
{
    return chainFor(engine.getAudioTrack(track));
}

EffectPlugin* gate(const AudioEngine& engine, int track)
{
    return kind(engine, track) != Kind::None ? findSlot(engine.getAudioTrack(track), gateSlot) : nullptr;
}

EffectPlugin* cabinet(const AudioEngine& engine, int track)
{
    return kind(engine, track) != Kind::None ? findSlot(engine.getAudioTrack(track), cabSlot) : nullptr;
}

EffectPlugin* mixEq(const AudioEngine& engine, int track)
{
    return kind(engine, track) != Kind::None ? findSlot(engine.getAudioTrack(track), eqSlot) : nullptr;
}

void addMissingStages(AudioEngine& engine, int track)
{
    if (kind(engine, track) == Kind::None)
        return;
    const auto chain = pedals(engine, track);
    if (std::find(chain.begin(), chain.end(), nullptr) != chain.end())
        return;
    auto& list = engine.getAudioTrack(track)->pluginList;
    bool legacySwitches = false;
    // Older boards used plugin bypass, which prevents playback of automation.
    for (auto* plugin : list)
        if (auto* stage = dynamic_cast<EffectPlugin*>(plugin); stage && owns(*stage))
        {
            const juce::Identifier saved { "manualPedalEnabled" };
            if (!stage->isEnabled() || stage->state.hasProperty(saved))
            {
                if (auto* on = parameter(*stage, "pedalOn"))
                    on->setParameter((bool) stage->state.getProperty(saved, stage->isEnabled()) ? 1.f : 0.f, juce::dontSendNotification);
                stage->setEnabled(true);
                stage->state.removeProperty(saved, nullptr);
                legacySwitches = true;
            }
        }
    if (legacySwitches)
        if (auto* selector = parameter(*chain[0], "boardPreset"); selector && selector->hasAutomationPoints())
            syncAutomation(*selector, nullptr);
    if (gate(engine, track) == nullptr)
        if (auto plugin = createGate(*engine.getEdit()))
            list.insertPlugin(plugin, list.indexOf(chain[0]), nullptr);
    if (cabinet(engine, track) == nullptr)
    {
        // Move the drive pedal's cabinet to the end. A loaded IR file stays on the pedal.
        auto* driveCab = parameter(*chain[2], "cab");
        const int moved = driveCab ? CabinetEffect::choiceFor(juce::roundToInt(driveCab->getCurrentBaseValue())) : -1;
        if (auto plugin = createCabinet(*engine.getEdit(), juce::jmax(0, moved)))
        {
            list.insertPlugin(plugin, list.indexOf(chain[count - 1]) + 1, nullptr);
            if (moved > 0)
                driveCab->setParameter((float) DriveEffect::NoCab, juce::dontSendNotification);
            if (auto* selector = parameter(*chain[0], "boardPreset"); selector && selector->hasAutomationPoints())
                syncAutomation(*selector, nullptr);
        }
    }
    if (mixEq(engine, track) == nullptr && cabinet(engine, track) != nullptr)
        if (auto plugin = createMixEq(*engine.getEdit()))
        {
            list.insertPlugin(plugin, list.indexOf(cabinet(engine, track)) + 1, nullptr);
            auto* eq = dynamic_cast<EffectPlugin*>(plugin.get());
            auto* selector = parameter(*chain[0], "boardPreset");
            if (eq == nullptr || selector == nullptr)
                return;
            if (selector->hasAutomationPoints())
                syncAutomation(*selector, nullptr);
            else
            {
                // Give the board's EQ the current preset's mix, leaving the pedals as they are.
                const int preset = juce::jlimit(0, (int) std::size(sounds) - 1, juce::roundToInt(selector->getCurrentBaseValue()));
                const auto type = kind(engine, track);
                finishingEq(type, sounds[preset], [&](int, const char* id, float value)
                {
                    if (auto* param = parameter(*eq, id))
                        param->setParameter(value, juce::dontSendNotification);
                });
            }
        }
}

// Write held values to the existing DSP parameters in the same undo transaction.
// Tracktion then evaluates them during playback, seeking and offline rendering.
void syncAutomation(te::AutomatableParameter& selector, juce::UndoManager* undo)
{
    if (selector.paramID != "boardPreset" || !selector.getPlugin() || !owns(*selector.getPlugin()))
        return;
    auto* lane = dynamic_cast<te::AudioTrack*>(selector.getPlugin()->getOwnerTrack());
    auto chain = chainFor(lane);
    if (std::find(chain.begin(), chain.end(), nullptr) != chain.end())
        return;
    const auto type = lane->state[boardType].toString() == "bass" ? Kind::Bass : Kind::Guitar;
    const bool active = selector.getCurve().getNumPoints() > 0;
    std::map<te::AutomatableParameter*, std::vector<Automation::Block>> values;
    for (const auto& block : Automation::blocks(selector))
    {
        const int index = juce::jlimit(0, (int) std::size(sounds) - 1, juce::roundToInt(block.value));
        std::array<bool, count> enabled;
        enabled.fill(true);
        settings(type, sounds[index], [&](int i, const char* id, float value)
        {
            if (i < count && juce::String(id) == "mix" && value <= 0.f)
            {
                enabled[(size_t) i] = false;
                if (auto* on = parameter(*chain[(size_t) i], "pedalOn"); on && assigned(*lane, *on))
                    value = i == 0 ? .65f : i == 5 ? .12f : .25f;
            }
            auto* target = i >= count ? findSlot(lane, i) : chain[(size_t) i];
            if (auto* param = target ? parameter(*target, id) : nullptr)
                values[param].push_back({ block.start, value });
        });
        for (size_t i = 0; i < chain.size(); ++i)
            if (auto* on = parameter(*chain[i], "pedalOn"))
                values[on].push_back({ block.start, enabled[i] ? 1.f : 0.f });
    }
    for (auto& [param, blocks] : values)
        if (assigned(*lane, *param))
            continue;
        else if (active)
            Automation::writeBlocks(*param, std::move(blocks), undo);
        else
            param->getCurve().clear(undo);
}

void upgradeGuitarReverb(AudioEngine& engine, int track)
{
    if (kind(engine, track) != Kind::Guitar)
        return;
    const auto chain = pedals(engine, track);
    auto* spring = dynamic_cast<SpringReverb*>(chain[5]);
    if (!spring || !chain[0])
        return;

    auto* selector = parameter(*chain[0], "boardPreset");
    if (!selector)
        return;
    auto plugin = createStage(*engine.getEdit(), ReverbEffect::xmlTypeName, 5);
    auto* hall = dynamic_cast<ReverbEffect*>(plugin.get());
    if (!hall)
        return;

    const juce::Identifier saved { "manualPedalEnabled" };
    if (spring->state.hasProperty(saved))
        hall->state.setProperty(saved, spring->state[saved], nullptr);
    hall->setEnabled(spring->isEnabled());
    const int preset = juce::jlimit(0, (int) std::size(sounds) - 1, juce::roundToInt(selector->getCurrentBaseValue()));
    settings(Kind::Guitar, sounds[preset], [&](int i, const char* id, float value)
    {
        if (i == 5)
            if (auto* param = parameter(*hall, id))
                param->setParameter(value, juce::dontSendNotification);
    });
    // Spring decay is normalised, whereas the hall uses seconds.
    hall->decay->setParameter(.2f + 2.5f * spring->decay->getCurrentBaseValue(), juce::dontSendNotification);
    hall->mix->setParameter(.5f * spring->wet->getCurrentBaseValue(), juce::dontSendNotification);
    hall->highCut->setParameter(4800.f + 3000.f * spring->tone->getCurrentBaseValue(), juce::dontSendNotification);
    auto& list = engine.getAudioTrack(track)->pluginList;
    list.insertPlugin(plugin, list.indexOf(spring), nullptr);
    if (list.indexOf(hall) < 0)
        return;
    spring->deleteFromParent();
    if (selector->hasAutomationPoints())
        syncAutomation(*selector, nullptr);
}

void remove(AudioEngine& engine, int track)
{
    if (kind(engine, track) == Kind::None)
        return;
    auto& edit = *engine.getEdit();
    for (int i = 0; i < AudioEngine::kAutomationLanes; ++i)
        if (auto* target = engine.getLaneTarget(track, i); target && target->getPlugin() && owns(*target->getPlugin()))
        {
            engine.setMidiLaneArmed(track, i, false);
            engine.getAudioTrack(track)->state.removeProperty("hachiLane" + juce::String(i + 1), &edit.getUndoManager());
        }
    auto doomed = pedals(engine, track);
    std::vector<EffectPlugin*> all(doomed.begin(), doomed.end());
    all.push_back(gate(engine, track));
    all.push_back(cabinet(engine, track));
    all.push_back(mixEq(engine, track));
    for (auto* pedal : all)
        if (pedal != nullptr)
        {
            edit.flushPluginStateIfNeeded(*pedal);
            PluginModulation::remove(*pedal);
            pedal->deleteFromParent();
        }
    engine.getAudioTrack(track)->state.removeProperty(boardType, &edit.getUndoManager());
}

bool configure(AudioEngine& engine, int track, Kind type)
{
    if (!juce::isPositiveAndBelow(track, kNumTracks) || !engine.getEdit() || engine.isTrackMidi(track)
        || engine.getState() == AudioEngine::State::Recording)
        return false;
    if (kind(engine, track) == type)
        return true;
    auto& edit = *engine.getEdit();
    std::array<te::Plugin::Ptr, count> created;
    te::Plugin::Ptr noiseGate, cabPlugin, eqPlugin;
    Chain chain {};
    if (type != Kind::None)
    {
        noiseGate = createGate(edit);
        cabPlugin = createCabinet(edit, 0);
        eqPlugin = createMixEq(edit);
        if (!noiseGate || !cabPlugin || !eqPlugin) return false;
        const char* types[] = { "hachiEnvelopeFilter", "hachiCompressor", "hachiDrive", "hachiChorus", "hachiDelay",
                                type == Kind::Bass ? "hachiLimiter" : ReverbEffect::xmlTypeName };
        for (size_t i = 0; i < created.size(); ++i)
        {
            juce::ValueTree state(te::IDs::PLUGIN);
            state.setProperty(te::IDs::type, types[i], nullptr);
            if (i == 0)
                state.setProperty("hachiBoardBank", type == Kind::Bass ? "bass" : "guitar", nullptr);
            state.setProperty(slot, (int) i, nullptr);
            created[i] = edit.getPluginCache().createNewPlugin(state);
            chain[i] = dynamic_cast<EffectPlugin*>(created[i].get());
            if (!chain[i]) return false;
            chain[i]->setTempo(engine.bpm.load());
        }
    }
    auto& undo = edit.getUndoManager();
    undo.beginNewTransaction("Change pedalboard");
    remove(engine, track);
    if (type != Kind::None)
    {
        auto* lane = engine.getAudioTrack(track);
        lane->state.setProperty(boardType, type == Kind::Bass ? "bass" : "guitar", &undo);
        lane->pluginList.insertPlugin(noiseGate, 0, nullptr);
        for (size_t i = 0; i < created.size(); ++i)
            lane->pluginList.insertPlugin(created[i], (int) i + 1, nullptr);
        lane->pluginList.insertPlugin(cabPlugin, (int) created.size() + 1, nullptr);
        lane->pluginList.insertPlugin(eqPlugin, (int) created.size() + 2, nullptr);
        apply(lane, chain, type, 0);
    }
    undo.beginNewTransaction();
    return true;
}

juce::StringArray presets(Kind type)
{
    juce::StringArray names;
    for (const auto& sound : sounds)
        names.add(juce::String(sound.genre) + " / " + (type == Kind::Bass ? sound.bassName : sound.guitarName));
    return names;
}

bool recall(AudioEngine& engine, int track, int preset)
{
    const auto type = kind(engine, track);
    const auto chain = pedals(engine, track);
    if (type == Kind::None || !juce::isPositiveAndBelow(preset, (int) std::size(sounds))
        || std::find(chain.begin(), chain.end(), nullptr) != chain.end())
        return false;
    auto& undo = engine.getEdit()->getUndoManager();
    undo.beginNewTransaction("Load pedalboard preset");
    auto* selector = parameter(*chain[0], "boardPreset");
    if (selector->hasAutomationPoints())
        Automation::setStateFrom(*selector, engine.toTime(engine.getPosition()).inSeconds(), (float) preset, &undo);
    else
        apply(engine.getAudioTrack(track), chain, type, preset);
    undo.beginNewTransaction();
    return true;
}
}
