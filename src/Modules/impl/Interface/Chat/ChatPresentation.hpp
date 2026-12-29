#pragma once

#include <algorithm>
#include <cmath>
#include <cstddef>
namespace mc::chatui {

// ChatHelper writes the same message to scrollback and to the formatted
// HUD. Consume only original rows, newest-first storage to oldest-first UI.
template<class Visitor>
void visitRows(std::size_t count, bool hud, Visitor visit)
{
    if (!hud)
        while (count)
            visit(--count);
}

inline float arrival(float elapsed)
{
    return elapsed >= 0.5f ? 0.f : std::exp2(-20.f * (std::max)(elapsed, 0.f));
}

inline float stripScale(float elapsed, bool opening)
{
    const float t = std::clamp(elapsed / (opening ? 0.85f : 0.30f), 0.f, 1.f);
    if (t >= 1.f)
        return opening ? 1.f : 0.f;
    if (!opening)
        return 1.f - std::exp2(10.f * (t - 1.f));
    const float bounce = -std::exp2(-10.f * t) * std::cos(20.943951f * t);
    return 1.f + (bounce > 0.f ? 0.4f : 1.f) * bounce;
}

inline float followCaret(float current, float target, float dt)
{
    // Closed form of Rise TextBox's per-millisecond 19:1 interpolation.
    return target + (current - target) * std::pow(0.95f, 1000.f * std::clamp(dt, 0.f, 0.5f));
}

} // namespace mc::chatui
