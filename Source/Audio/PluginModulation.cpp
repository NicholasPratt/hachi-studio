#include "PluginModulation.h"

namespace te = tracktion;

namespace
{
    const juce::Identifier pluginLfo { "hachiPluginLfo" };
}

te::ModifierList* PluginModulation::getModifierList(te::Plugin& plugin)
{
    if (auto* track = plugin.getOwnerTrack())
        return track->getModifierList();

    if (plugin.edit.getMasterPluginList().contains(&plugin) || plugin.edit.getMasterVolumePlugin().get() == &plugin)
        if (auto* master = plugin.edit.getMasterTrack())
            return master->getModifierList();

    return nullptr;
}

PluginModulation::Assignment PluginModulation::find(te::Plugin& plugin)
{
    for (auto* parameter : plugin.getAutomatableParameters())
        for (auto connection : parameter->getAssignments())
            if (auto* assignment = dynamic_cast<te::LFOModifier::Assignment*>(connection))
                if (auto source = assignment->getLFOModifier(); source != nullptr && (bool) source->state[pluginLfo])
                    return { parameter, source, connection };
    return {};
}

bool PluginModulation::apply(te::Plugin& plugin, te::AutomatableParameter& target, int wave, bool bipolar, float rateHz, int rateType, float depth)
{
    auto* list = getModifierList(plugin);
    if (list == nullptr || !plugin.getAutomatableParameters().contains(&target))
        return false;

    auto existing = find(plugin);
    auto& undo = plugin.edit.getUndoManager();
    undo.beginNewTransaction("Set plug-in modulation");

    auto source = existing.source;
    if (source == nullptr)
    {
        juce::ValueTree state(te::IDs::LFO);
        state.setProperty(pluginLfo, true, nullptr);
        state.setProperty(te::IDs::rateType, (int) te::ModifierCommon::hertz, nullptr);
        auto modifier = list->insertModifier(state, 0, nullptr);
        source = dynamic_cast<te::LFOModifier*>(modifier.get());
        if (source == nullptr)
            return false;
    }

    auto connection = target.addModifier(*source, depth);
    if (connection == nullptr)
    {
        if (existing.source == nullptr)
            source->remove();
        return false;
    }

    if (existing.parameter != nullptr && existing.parameter != &target)
        existing.parameter->removeModifier(*existing.connection);

    source->bipolarParam->setParameter(bipolar ? 1.f : 0.f, juce::sendNotification);
    source->waveParam->setParameter((float) wave, juce::sendNotification);
    const bool synced = rateType != te::ModifierCommon::hertz;
    source->rateTypeParam->setParameter((float) rateType, juce::sendNotification);
    source->syncTypeParam->setParameter(synced ? te::ModifierCommon::transport : te::ModifierCommon::free,
                                        juce::sendNotification);
    source->rateParam->setParameter(synced ? 1.f : rateHz, juce::sendNotification);
    connection->value = depth;
    undo.beginNewTransaction();
    return true;
}

void PluginModulation::remove(te::Plugin& plugin)
{
    if (auto assignment = find(plugin); assignment.source != nullptr)
    {
        assignment.parameter->removeModifier(*assignment.connection);
        if (te::getAllParametersBeingModifiedBy(plugin.edit, *assignment.source).isEmpty())
            assignment.source->remove();
    }
}
