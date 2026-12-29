#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc::pacing {

// Preserve the native response curve. Only reduce its effective gain
// above the original 60 Hz cadence, without editing serialized Options.
inline float mouseScale(float gain, float fps)
{
    if (!(gain > 0.f) || !std::isfinite(gain) || !(fps > 60.f) || !std::isfinite(fps))
        return 1.f;
    const float effective = gain * (60.f / fps);
    return effective / gain;
}

// Sample successful presents on the input thread. The HUD's 500 ms
// reading is only for display and must not step the gain during a sweep.
struct MouseResponse
{
    double last = -1, start = 0, motion = -1;
    std::uint64_t baseline = 0;
    float rate = 0, scale = 1;
    bool adjusting = false;

    float update(double now, std::uint64_t frames, float gain)
    {
        if (last < 0 || now < last || now - last > 0.5 || frames < baseline)
        {
            // Keep the last known gain across UI pauses. The next sample
            // will use only frames presented since returning to gameplay.
            const float previous = scale;
            *this = {};
            scale = previous;
            last = start = now;
            baseline = frames;
            return scale;
        }
        const double dt = now - last;
        last = now;
        const double span = now - start;
        if (span >= 0.16)
        {
            const float hz = static_cast<float>((frames - baseline) / span);
            if (hz > 0)
                rate = rate == 0 ? hz : rate + (hz - rate) * float(-std::expm1(-span / 0.7));
            baseline = frames;
            start = now;
        }
        if (rate <= 0 || dt <= 0)
            return scale;
        const float target = mouseScale(gain, rate);
        const float error = std::abs(target - scale) / scale;
        const bool moving = motion >= 0 && now - motion < 0.15;
        // Lock ordinary FPS variations throughout a gesture. A sustained
        // mode change (e.g. 60 -> 180) must still converge while tracking.
        if (error < (adjusting ? 0.008f : 0.03f))
        {
            adjusting = false;
            return scale;
        }
        if (error >= 0.22f)
            adjusting = true;
        if (moving && !adjusting)
            return scale;
        const double tau = moving ? 0.55 : 0.22;
        scale += (target - scale) * float(-std::expm1(-dt / tau));
        return scale;
    }
};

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
