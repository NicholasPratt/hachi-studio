#pragma once

#include "Appliance.h"
#include <juce_gui_basics/juce_gui_basics.h>

// Keeps plugin, tuner and lyric windows above the main window.
// - USB appliance: the full-screen workspace must stay behind editors, even during menu tracking.
// - macOS: the main window comes to the front with every tooltip (JUCE attaches tooltips as
//   child windows, and macOS raises a parent with its child), so a normal-level editor vanished
//   behind it as soon as the mouse moved. Editors float only while Hachi Studio is the active
//   app, so they never cover other apps.
// - Other desktops follow the OS stacking order (Linux's idea of the active app flickers as
//   focus moves between our own windows).
// All of them yield to dialogs.
class ApplianceWindowLayer final : private juce::Timer
{
public:
    void attach(juce::DocumentWindow& owner)
    {
       #if ! JUCE_MAC
        if (!Appliance::isOn())
            return;
       #endif

        window = &owner;
        timerCallback();
        startTimer(250);
    }

    void detach() { stopTimer(); }

private:
    void timerCallback() override
    {
        // Yield to dialogs even when a popup menu is modal above one.
        bool floatWindow = Appliance::isOn() || juce::Process::isForegroundProcess();
        for (int i = 0; floatWindow && i < juce::Component::getNumCurrentlyModalComponents(); ++i)
            if (dynamic_cast<juce::TopLevelWindow*>(juce::Component::getCurrentlyModalComponent(i)) != nullptr)
            {
                floatWindow = false;
                break;
            }

        if (window->isAlwaysOnTop() != floatWindow)
            window->setAlwaysOnTop(floatWindow);
    }

    juce::DocumentWindow* window = nullptr;
};
