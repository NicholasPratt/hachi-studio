#include "Pedalboard.h"
#include "AutomationLanes.h"
#include "AudioEngine.h"

//==============================================================================
// Shapes

Automation::Shape Automation::shapeOf(const te::AutomatableParameter& param)
{
    Shape shape;
    shape.range = param.valueRange;

    if (auto* effect = dynamic_cast<EffectPlugin*>(param.getPlugin()))
    {
        for (auto& c : effect->getControls())
            if (c.param == &param && c.kind != EffectPlugin::Control::Kind::Knob)
            {
                shape.states = true;
                shape.toggle = c.kind == EffectPlugin::Control::Kind::Toggle;
                shape.stateNames = c.choices;
                for (int i = 0; i < c.choices.size(); ++i)
                    shape.stateValues.push_back((float) i);
            }
        return shape;
    }

    // Plugins that say their parameter has a few states (most VST3 switches and menus do).
    const int n = param.isDiscrete() ? param.getNumberOfStates() : 0;
    if (n >= 2 && n <= 64)
    {
        shape.states = true;
        auto& p = const_cast<te::AutomatableParameter&>(param);
        for (int i = 0; i < n; ++i)
        {
            const float v = param.getValueForState(i);
            shape.stateValues.push_back(v);
            auto name = param.hasLabels() ? param.getLabelForValue(v) : p.valueToString(v);
            shape.stateNames.add(name.isNotEmpty() ? name : juce::String(i + 1));
        }
        shape.toggle = n == 2 && shape.stateNames[0].equalsIgnoreCase("Off") && shape.stateNames[1].equalsIgnoreCase("On");
    }
    return shape;
}

float Automation::Shape::proportionOf(float value) const
{
    if (states)
        return stateValues.size() > 1 ? (float) stateOf(value) / (float) (stateValues.size() - 1) : 0.0f;
    if (range.getRange().getLength() <= 0.0f)
        return 0.5f;
    return juce::jlimit(0.0f, 1.0f, range.convertTo0to1(range.getRange().clipValue(value)));
}

float Automation::Shape::valueAt(float proportion) const
{
    proportion = juce::jlimit(0.0f, 1.0f, proportion);
    if (states)
        return stateValues.empty() ? 0.0f : stateValues[(size_t) juce::roundToInt(proportion * (float) (stateValues.size() - 1))];
    return range.convertFrom0to1(proportion);
}

float Automation::Shape::snap(float value) const
{
    if (states)
        return stateValues.empty() ? value : stateValues[(size_t) stateOf(value)];
    return range.snapToLegalValue(range.getRange().clipValue(value));
}

int Automation::Shape::stateOf(float value) const
{
    int best = 0;
    for (size_t i = 1; i < stateValues.size(); ++i)
        if (std::abs(stateValues[i] - value) < std::abs(stateValues[(size_t) best] - value))
            best = (int) i;
    return best;
}

//==============================================================================
// State blocks

std::vector<Automation::Block> Automation::blocks(const te::AutomatableParameter& param)
{
    auto& curve = param.getCurve();
    if (curve.getNumPoints() == 0)
        return { { 0.0, param.getCurrentBaseValue() } };

    std::vector<Block> out { { 0.0, curve.getPointValue(0) } };
    for (int i = 1; i < curve.getNumPoints(); ++i)
    {
        const float v = curve.getPointValue(i);
        if (std::abs(v - out.back().value) > 1.0e-6f)
            out.push_back({ curve.getPointTime(i).inSeconds(), v });
    }
    return out;
}

void Automation::clear(te::AutomatableParameter& param, juce::UndoManager* um)
{
    param.getCurve().clear(um);
    Pedalboard::syncAutomation(param, um);
}

void Automation::writeBlocks(te::AutomatableParameter& param, std::vector<Block> in, juce::UndoManager* um)
{
    std::sort(in.begin(), in.end(), [](const Block& a, const Block& b) { return a.start < b.start; });
    std::vector<Block> merged;
    for (auto& b : in)
    {
        if (!merged.empty() && std::abs(merged.back().value - b.value) <= 1.0e-6f)
            continue;
        if (!merged.empty() && b.start - merged.back().start < 1.0e-6)
        {
            merged.back().value = b.value;   // two changes at one moment: the later wins
            if (merged.size() > 1 && std::abs(merged[merged.size() - 2].value - b.value) <= 1.0e-6f)
                merged.pop_back();
            continue;
        }
        merged.push_back(b);
    }
    if (merged.empty())
        return;
    merged.front().start = 0.0;

    auto& curve = param.getCurve();
    curve.clear(um);
    curve.addPoint(te::TimePosition(), merged.front().value, 0.0f, um);
    for (size_t i = 1; i < merged.size(); ++i)
    {
        const auto at = te::TimePosition::fromSeconds(merged[i].start);
        curve.addPoint(at, merged[i - 1].value, 0.0f, um);   // holds until here...
        curve.addPoint(at, merged[i].value, 0.0f, um);       // ...then jumps
    }
    Pedalboard::syncAutomation(param, um);
}

void Automation::setStateFrom(te::AutomatableParameter& param, double time, float value, juce::UndoManager* um)
{
    auto list = blocks(param);
    size_t k = 0;
    for (size_t i = 0; i < list.size(); ++i)
        if (list[i].start <= time + 1.0e-9)
            k = i;
    if (std::abs(list[k].start - time) < 1.0e-6 || time <= 0.0)
        list[k].value = value;
    else
        list.insert(list.begin() + (long) k + 1, { time, value });
    writeBlocks(param, std::move(list), um);
}

void Automation::moveBoundary(te::AutomatableParameter& param, int block, double time, juce::UndoManager* um)
{
    auto list = blocks(param);
    if (block <= 0 || block >= (int) list.size())
        return;
    const double low = list[(size_t) block - 1].start + 1.0e-3;
    const double high = block + 1 < (int) list.size() ? list[(size_t) block + 1].start - 1.0e-3 : 1.0e9;
    list[(size_t) block].start = juce::jlimit(low, juce::jmax(low, high), time);
    writeBlocks(param, std::move(list), um);
}

//==============================================================================
// The lanes on each track

namespace
{
    const juce::Identifier& laneProperty(int lane)
    {
        static const std::array<juce::Identifier, AudioEngine::kAutomationLanes> ids { "hachiLane1", "hachiLane2",
                                                                                       "hachiLane3", "hachiLane4" };
        return ids[(size_t) lane];
    }
    const juce::Identifier lanesOpenProperty { "hachiLanesOpen" };
    const juce::Identifier shownLaneProperty { "hachiShownLane" };
}

juce::String AudioEngine::getLaneKey(int track, int lane) const
{
    auto* t = juce::isPositiveAndBelow(lane, kAutomationLanes) ? getAudioTrack(track) : nullptr;
    return t != nullptr ? t->state[laneProperty(lane)].toString() : juce::String();
}

te::AutomatableParameter* AudioEngine::getLaneTarget(int track, int lane) const
{
    return findAutomationTarget(track, getLaneKey(track, lane));
}

int AudioEngine::findLane(int track, const juce::String& key) const
{
    if (key.isEmpty())
        return -1;
    for (int lane = 0; lane < kAutomationLanes; ++lane)
        if (getLaneKey(track, lane) == key)
            return lane;
    return -1;
}

void AudioEngine::setLane(int track, int lane, const juce::String& key)
{
    auto* t = juce::isPositiveAndBelow(lane, kAutomationLanes) ? getAudioTrack(track) : nullptr;
    if (t == nullptr || edit == nullptr)
        return;
    const auto old = getLaneKey(track, lane);
    if (old == key)
        return;

    setMidiLaneArmed(track, lane, false);
    if (const int other = findLane(track, key); other >= 0)
        setMidiLaneArmed(track, other, false);
    auto& um = edit->getUndoManager();
    um.beginNewTransaction(key.isEmpty() ? "Empty automation lane" : "Automation lane");
    if (const int other = findLane(track, key); other >= 0)
        t->state.setProperty(laneProperty(other), juce::String(), &um);   // it moves here
    if (auto* replaced = findAutomationTarget(track, old))
        if (replaced->hasAutomationPoints())
            Automation::clear(*replaced, &um);
    t->state.setProperty(laneProperty(lane), key, &um);
    // Refresh preset-owned curves when an individual control takes over or returns.
    if (auto* first = Pedalboard::pedals(*this, track)[0])
        if (auto* selector = Pedalboard::parameter(*first, "boardPreset"); selector && selector->hasAutomationPoints())
            Pedalboard::syncAutomation(*selector, &um);
    um.beginNewTransaction();
}

void AudioEngine::clearLanes(int track, juce::UndoManager& um)
{
    for (auto& target : getAutomationTargets(track))
        if (target.param->hasAutomationPoints())
            Automation::clear(*target.param, &um);
    if (auto* t = getAudioTrack(track))
        for (int lane = 0; lane < kAutomationLanes; ++lane)
            if (getLaneKey(track, lane).isNotEmpty())
                t->state.setProperty(laneProperty(lane), juce::String(), &um);
}

bool AudioEngine::areLanesOpen(int track) const
{
    auto* t = getAudioTrack(track);
    return t != nullptr && (bool) t->state[lanesOpenProperty];
}

void AudioEngine::setLanesOpen(int track, bool open)
{
    if (auto* t = getAudioTrack(track))
        t->state.setProperty(lanesOpenProperty, open, nullptr);
}

int AudioEngine::getShownLane(int track) const
{
    auto* t = getAudioTrack(track);
    return t != nullptr ? juce::jlimit(0, kAutomationLanes - 1, (int) t->state[shownLaneProperty]) : 0;
}

void AudioEngine::setShownLane(int track, int lane)
{
    auto* t = juce::isPositiveAndBelow(lane, kAutomationLanes) ? getAudioTrack(track) : nullptr;
    if (t != nullptr)
        t->state.setProperty(shownLaneProperty, lane, nullptr);
}

void AudioEngine::adoptAutomation(int track)
{
    auto* t = getAudioTrack(track);
    if (t == nullptr)
        return;
    int firstAdopted = -1;
    auto* first = Pedalboard::pedals(*this, track)[0];
    auto* selector = first ? Pedalboard::parameter(*first, "boardPreset") : nullptr;
    for (auto& target : getAutomationTargets(track))
    {
        // The preset's generated curves are already represented by its single lane.
        if (selector && selector->hasAutomationPoints() && target.param != selector
            && target.param->getPlugin() && Pedalboard::owns(*target.param->getPlugin()))
            continue;
        if (!target.param->hasAutomationPoints() || findLane(track, target.key) >= 0)
            continue;
        for (int lane = 0; lane < kAutomationLanes; ++lane)
            if (getLaneTarget(track, lane) == nullptr)
            {
                t->state.setProperty(laneProperty(lane), target.key, nullptr);
                if (firstAdopted < 0)
                    firstAdopted = lane;
                break;
            }
    }
    if (firstAdopted >= 0)
    {
        setLanesOpen(track, true);
        if (getLaneTarget(track, getShownLane(track)) == nullptr)
            setShownLane(track, firstAdopted);
    }
}

namespace
{
    // A trimmed Bézier segment cannot always be represented by one Tracktion curve handle.
    // Sample only the trimmed piece, subdividing until linear interpolation follows it.
    template<class Evaluate, class Append>
    void sampleTrimmedCurve(double start, double end, float left, float right, float tolerance,
                            const Evaluate& evaluate, const Append& append, int depth = 0)
    {
        const double middle = (start + end) * 0.5;
        const float value = evaluate(middle);
        const auto error = [&](double at, float expected) { return std::abs(evaluate(at) - expected); };
        if (depth == 10 || (std::abs(value - std::lerp(left, right, 0.5f)) <= tolerance
                           && error(std::lerp(start, end, 0.25), std::lerp(left, right, 0.25f)) <= tolerance
                           && error(std::lerp(start, end, 0.75), std::lerp(left, right, 0.75f)) <= tolerance))
            return;

        sampleTrimmedCurve(start, middle, left, value, tolerance, evaluate, append, depth + 1);
        append(middle, value);
        sampleTrimmedCurve(middle, end, value, right, tolerance, evaluate, append, depth + 1);
    }
}

std::vector<Automation::RangePoint> Automation::copyRange(te::AutomatableParameter& param, double start, double end)
{
    auto& curve = param.getCurve();
    const auto time = [](double seconds) { return te::TimePosition::fromSeconds(seconds); };
    const float fallback = param.getCurrentBaseValue();
    if (shapeOf(param).states)
    {
        std::vector<RangePoint> points { { 0.0, fallback, 0.f } };
        float last = fallback;
        for (const auto& block : blocks(param))
        {
            if (block.start <= start)
                points.front().value = block.value;
            else if (block.start < end)
                points.push_back({ block.start - start, block.value, 0.f });
            if (block.start < end)
                last = block.value;
        }
        points.push_back({ end - start, last, 0.f });
        return points;
    }
    const auto valueAt = [&](double seconds) { return curve.getValueAt(time(seconds), fallback); };
    const auto tolerance = std::max(1.0e-7f, param.getValueRange().getLength() * 0.0001f);
    const int firstIndex = curve.indexBefore(time(start));
    const bool startsOnPoint = firstIndex >= 0 && curve.getPointTime(firstIndex) == time(start);
    std::vector<RangePoint> points { { 0.0, startsOnPoint ? curve.getPointValue(firstIndex) : valueAt(start), 0.f } };
    const auto append = [&](double seconds, float value) { points.push_back({ seconds - start, value, 0.f }); };
    for (int i = std::max(0, firstIndex); i < curve.getNumPoints(); ++i)
    {
        const double first = curve.getPointTime(i).inSeconds();
        if (first >= end)
            break;
        if (first > start)
            append(first, curve.getPointValue(i));
        if (i + 1 >= curve.getNumPoints() || curve.getPointCurve(i) == 0.f)
            continue;
        const double next = curve.getPointTime(i + 1).inSeconds();
        const double left = std::max(start, first), right = std::min(end, next);
        if (right > left)
        {
            if (first == left && next == right)
                points.back().curve = curve.getPointCurve(i);
            else
                sampleTrimmedCurve(left, right, left == first ? curve.getPointValue(i) : valueAt(left),
                                   right == next ? curve.getPointValue(i + 1) : valueAt(right), tolerance, valueAt, append);
        }
    }
    append(end, valueAt(end));
    return points;
}

void Automation::replaceRange(te::AutomatableParameter& param, double start, double end,
                              const std::vector<RangePoint>& points, float fallback, juce::UndoManager& undo)
{
    if (end <= start || points.empty())
        return;
    auto& curve = param.getCurve();
    const auto time = [](double seconds) { return te::TimePosition::fromSeconds(seconds); };
    if (shapeOf(param).states)
    {
        auto states = curve.getNumPoints() > 0 ? blocks(param) : std::vector<Block> { { 0.0, fallback } };
        float right = fallback;
        for (const auto& block : states)
            if (block.start <= end)
                right = block.value;
        std::erase_if(states, [&](const Block& block) { return block.start >= start && block.start <= end; });
        for (const auto& point : points)
            if (start + point.offset < end)
                states.push_back({ start + point.offset, point.value });
        states.push_back({ end, right });
        writeBlocks(param, std::move(states), &undo);
        return;
    }

    const double edge = std::min(0.000001, (end - start) * 0.25);
    const auto before = time(std::max(0.0, start - edge));
    const auto after = time(end);
    const auto left = curve.getValueAt(before, fallback);
    const auto right = curve.getValueAt(after, fallback);
    const int leadingSegment = curve.indexBefore(before);
    const int followingSegment = curve.indexBefore(after);
    const bool exactEnd = followingSegment >= 0 && curve.getPointTime(followingSegment) == after;
    const auto valueAt = [&](double seconds) { return curve.getValueAt(time(seconds), fallback); };
    const auto tolerance = std::max(1.0e-7f, param.getValueRange().getLength() * 0.0001f);
    std::vector<RangePoint> boundaryPoints;
    const auto append = [&](double seconds, float value) { boundaryPoints.push_back({ seconds, value, 0.f }); };
    bool lineariseLeading = false;
    if (start > 0.0 && leadingSegment >= 0 && leadingSegment + 1 < curve.getNumPoints()
        && curve.getPointCurve(leadingSegment) != 0.f)
    {
        const auto first = curve.getPointTime(leadingSegment).inSeconds();
        if (first < before.inSeconds())
        {
            sampleTrimmedCurve(first, before.inSeconds(), curve.getPointValue(leadingSegment), left,
                               tolerance, valueAt, append);
            lineariseLeading = true;
        }
    }
    if (!exactEnd && followingSegment >= 0 && followingSegment + 1 < curve.getNumPoints()
        && curve.getPointCurve(followingSegment) != 0.f)
    {
        const auto next = curve.getPointTime(followingSegment + 1).inSeconds();
        sampleTrimmedCurve(end, next, right, curve.getPointValue(followingSegment + 1), tolerance, valueAt, append);
    }

    if (lineariseLeading)
        curve.setCurveValue(leadingSegment, 0.f, &undo);
    for (int i = curve.getNumPoints(); --i >= 0;)
        if (const double at = curve.getPointTime(i).inSeconds(); at >= start && at < end)
            curve.removePoint(i, &undo);

    if (start > 0.0 && (leadingSegment < 0 || curve.getPointTime(leadingSegment) != before))
        curve.addPoint(before, left, 0.f, &undo);
    for (const auto& point : points)
        curve.addPoint(time(std::min(end - edge, start + point.offset)), point.value, point.curve, &undo);
    if (!exactEnd)
        curve.addPoint(after, right, 0.f, &undo);
    for (const auto& point : boundaryPoints)
        curve.addPoint(time(point.offset), point.value, 0.f, &undo);
}
