#pragma once

#include "AudioEngine.h"

class MonitorBuffer
{
public:
    static constexpr auto setting = "liveInputBuffer";

    static constexpr int defaultSize = 32;

    // Match only a measured duplex route. A different rate or buffer needs its own test.
    static double loopbackMs(const juce::StringArray& results, const juce::AudioDeviceManager::AudioDeviceSetup& setup)
    {
        if (setup.inputDeviceName.isEmpty() || setup.inputDeviceName != setup.outputDeviceName)
            return 0;
        const auto prefix = "PASS " + setup.inputDeviceName + " " + juce::String(setup.sampleRate, 0)
                          + " Hz " + juce::String(setup.bufferSize) + " frames ";
        for (const auto& line : results)
            if (line.startsWith(prefix) && line.endsWith(" ms"))
                return line.substring(prefix.length()).getDoubleValue();
        return 0;
    }

    struct DropoutWatch
    {
        int previous = -1;
        bool pending = false, offered = false;

        bool poll(int count, bool canPrompt)
        {
            if (previous >= 0 && count > previous)
                pending = true;
            previous = count;
            if (!pending || offered || !canPrompt)
                return false;
            offered = true;
            return true;
        }
    };

    bool offerFallback(AudioEngine& engine, bool stopped)
    {
        auto& dm = engine.getDeviceManager();
        auto* device = dm.getCurrentAudioDevice();
        if (!active || lastTarget != 32 || !device || applied.bufferSize != 32 || normal < 64
            || device->getCurrentBufferSizeSamples() != 32 || dm.getAudioDeviceSetup() != applied)
            return false;
        return watch.poll(device->getXRunCount(), stopped) && device->getAvailableBufferSizes().contains(64);
    }

    static bool listens(const TrackParams& p)
    {
        const auto mode = (MonitorMode) p.monitor.load();
        return !p.midi.load() && p.inputType.load() != (int) InputType::Mix
            && (mode == MonitorMode::On || (mode == MonitorMode::Auto && p.armed.load()));
    }

    static int choose(int normal, int target, const juce::Array<int>& sizes)
    {
        int best = normal;
        if (target > 0)
            for (int size : sizes)
                if (size >= target && size < best)
                    best = size;
        return best;
    }

    // Called on the message thread only while stopped. Never fight a manual buffer change.
    void update(AudioEngine& engine)
    {
        auto& dm = engine.getDeviceManager();
        auto* device = dm.getCurrentAudioDevice();
        if (!device)
        {
            active = false;
            return;
        }
        auto setup = dm.getAudioDeviceSetup();
        bool listening = false;
        for (int t = 0; t < kNumTracks; ++t)
        {
            auto& p = engine.getTrack(t);
            if (listens(p) && setup.inputChannels[p.inputChannel.load()])
            {
                listening = true;
                break;
            }
        }
        const int target = listening ? engine.getTracktion().getPropertyStorage().getPropertiesFile()
                                             .getIntValue(setting, defaultSize) : 0;
        if (active && (setup.inputDeviceName != applied.inputDeviceName
                       || setup.outputDeviceName != applied.outputDeviceName
                       || !juce::approximatelyEqual(setup.sampleRate, applied.sampleRate)
                       || dm.getCurrentAudioDeviceType() != type))
            active = false;

        if (!active && !target)
            return;
        if (!active || setup.bufferSize != applied.bufferSize)
            normal = setup.bufferSize;
        if (active && target == lastTarget)
        {
            applied = setup;
            return;
        }

        watch = {};
        type = dm.getCurrentAudioDeviceType();
        lastTarget = target;
        active = target != 0;
        applied = setup;
        const auto size = choose(normal, target, device->getAvailableBufferSizes());
        if (size == setup.bufferSize)
            return;

        auto& transport = engine.getEdit()->getTransport();
        transport.freePlaybackContext();
        auto requested = setup;
        requested.bufferSize = size;
        // Temporary setup. Keep JUCE's saved device preference intact.
        auto error = dm.setAudioDeviceSetup(requested, false);
        if (error.isNotEmpty())
        {
            const auto rollback = dm.setAudioDeviceSetup(setup, false);
            if (rollback.isNotEmpty())
                error += "\n" + rollback;
            juce::AlertWindow::showMessageBoxAsync(juce::MessageBoxIconType::WarningIcon,
                                                   "Monitoring buffer", error);
        }
        applied = dm.getAudioDeviceSetup();
        transport.ensureContextAllocated();
    }

private:
    DropoutWatch watch;
    juce::AudioDeviceManager::AudioDeviceSetup applied;
    juce::String type;
    int normal = 0, lastTarget = 0;
    bool active = false;
};
