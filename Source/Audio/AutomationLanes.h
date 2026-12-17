#pragma once

#include "Effects.h"

/**
    What an automation lane needs to know about the control it shows, and how state lanes
    are written.

    A control with a few states (a filter type, a sync switch, a delay division) is drawn
    as a row of named blocks, and its curve only ever holds one of its states: each change
    is a pair of points at the same moment, so the value jumps rather than sliding through
    the states in between. Anything else is a curve, drawn with the control's own taper
    (a frequency knob's lane spreads 20 Hz to 20 kHz like the knob does).
*/
namespace Automation
{
    struct Shape
    {
        bool states = false;              // blocks rather than a curve
        juce::StringArray stateNames;     // states: their names, in order
        std::vector<float> stateValues;   // states: the parameter value of each
        bool toggle = false;              // states: Off/On

        /** Position of a value in the lane, 0 (bottom) to 1, following the control's taper. */
        float proportionOf(float value) const;
        float valueAt(float proportion) const;
        /** The control's legal value nearest this one (its step, or nearest state). */
        float snap(float value) const;
        /** The state nearest a value, for states lanes. */
        int stateOf(float value) const;

        juce::NormalisableRange<float> range;
    };

    Shape shapeOf(const te::AutomatableParameter&);

    /** A states lane as blocks: each starts at a time and holds its value until the next. */
    struct Block { double start = 0; float value = 0; };
    std::vector<Block> blocks(const te::AutomatableParameter&);
    /** Rewrites the curve as these blocks (sorted, the first from 0), merging neighbours of
        the same value. */
    void clear(te::AutomatableParameter&, juce::UndoManager*);
    void writeBlocks(te::AutomatableParameter&, std::vector<Block>, juce::UndoManager*);
    /** Sets the state from one moment to the end of the block it falls in. */
    void setStateFrom(te::AutomatableParameter&, double time, float value, juce::UndoManager*);
    /** Moves the change at a block boundary (block index > 0), keeping it between its neighbours. */
    void moveBoundary(te::AutomatableParameter&, int block, double time, juce::UndoManager*);
    struct RangePoint { double offset; float value, curve; };
    std::vector<RangePoint> copyRange(te::AutomatableParameter&, double start, double end);
    void replaceRange(te::AutomatableParameter&, double start, double end,
                      const std::vector<RangePoint>&, float fallback, juce::UndoManager&);
}
