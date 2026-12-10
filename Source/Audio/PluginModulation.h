#pragma once

#include <tracktion_engine/tracktion_engine.h>

namespace PluginModulation
{
    struct Assignment
    {
        tracktion::AutomatableParameter* parameter = nullptr;
        tracktion::LFOModifier::Ptr source;
        tracktion::AutomatableParameter::ModifierAssignment::Ptr connection;
    };

    tracktion::ModifierList* getModifierList(tracktion::Plugin&);
    Assignment find(tracktion::Plugin&);
    bool apply(tracktion::Plugin&, tracktion::AutomatableParameter&, int wave, bool bipolar, float rateHz, int rateType, float depth);
    void remove(tracktion::Plugin&);
}
