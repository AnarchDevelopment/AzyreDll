#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc::pacing {

struct TurnDelta
{
    float pitch, yaw;

    TurnDelta mouseTurn() const
    {
        // Fixed gain after the game's sensitivity curve, independent of frame count.
        constexpr float gain = 2.f;
        return {pitch * gain, yaw * gain};
    }
};

inline bool needsMouseReset(int mode, TurnDelta pending)
{
    return mode == 1 && (pending.pitch != 0.f || pending.yaw != 0.f);
}

// A drain ends in false even when it just delivered a button or delta.
// Preserve that earlier result for the entire extra frame.
struct InputBatch
{
    bool empty = false;
    bool received = false;

    void observe(bool event)
    {
        received |= event;
        empty = !event;
    }

    bool canReuse() const { return empty && !received; }
};

// Times in milliseconds. The first render can be much more expensive than
// subsequent renders (input, scheduled ticks and HUD backdrop capture).
struct FrameBudget
{
    double period = 0;
    double extraCost = 0;
    int recovery = 0;

    bool begin(double interval)
    {
        if (interval < 1.0 || interval > 30.0)
        {
            if (interval > 100.0)
                *this = {};
            else
                recovery = 5;
            return false;
        }
        if (period && interval > period * 1.35)
            recovery = 5;
        else if (recovery > 0)
            --recovery;
        // A missed refresh must not double the next slice of UI thread time.
        if (period == 0 || interval < period * 0.7)
            period = interval;
        else if (interval < period * 1.5)
            period += (interval - period) * 0.2;
        else
            period += 0.15;
        return true;
    }

    bool fits(double elapsed, double lastCost, bool gameplay = false, bool first = false) const
    {
        const double deadline = (std::min)(period, 16.75) - 0.35;
        if (elapsed >= deadline || lastCost <= 0)
            return false;
        // Do not let a single expensive input frame become the permanent
        // estimate for the following renders in the same callback.
        // Only the primary frame drains the usual dispatcher burst. Use
        // measured extra-frame cost after a costly primary, including clicks.
        const bool warm = gameplay && !recovery && extraCost > 0;
        const double estimate = warm && first ? extraCost : extraCost > 0 ?
            (std::clamp)(extraCost, lastCost * 0.6, lastCost * 1.1) : lastCost;
        if (warm)
        {
            // At 60 Hz a 6 ms frame would otherwise leave ~4.7 ms idle.
            // Limit predicted overrun and back off after a missed callback.
            const double allowance = (std::min)(2.0, period * 0.12);
            return elapsed + estimate <= deadline + allowance &&
                   elapsed + (first ? estimate : lastCost) * 0.5 <= deadline;
        }
        return elapsed + estimate <= deadline + (std::min)(1.0, estimate * 0.15);
    }

    void observe(double cost)
    {
        // Bound isolated spikes. A 25 ms stall should not suppress several
        // subsequent callbacks simply because their frames cost 5 ms.
        if (extraCost > 0)
            cost = (std::min)(cost, extraCost * 1.5);
        extraCost = extraCost > 0 ? extraCost * 0.65 + cost * 0.35 : cost;
    }
};

}
