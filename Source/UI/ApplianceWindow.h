#pragma once

#include "Appliance.h"
#include <juce_gui_basics/juce_gui_basics.h>

// Desktop windows follow the OS stacking order. On the USB appliance the
// full-screen workspace must stay behind editors, even during menu tracking.
class ApplianceWindowLayer final : private juce::Timer
{
public:
    void attach(juce::DocumentWindow& owner)
    {
        if (!Appliance::isOn())
            return;

        window = &owner;
        timerCallback();
        startTimer(250);
    }

    void detach() { stopTimer(); }

private:
    void timerCallback() override
    {
        // Yield to dialogs even when a popup menu is modal above one.
        bool floatWindow = true;
        for (int i = 0; i < juce::Component::getNumCurrentlyModalComponents(); ++i)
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
