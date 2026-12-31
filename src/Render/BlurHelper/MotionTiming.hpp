#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc::blur::motion {
struct Scene
{
    uintptr_t level{}, player{};
    int perspective{};
    float x{}, y{}, z{}, yaw{}, pitch{};
};

inline bool discontinuity(const Scene& a, const Scene& b)
{
    if (!a.player || a.player != b.player || a.level != b.level ||
        a.perspective != b.perspective)
        return true;
    const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    const float yaw = std::remainder(b.yaw - a.yaw, 360.f);
    const float pitch = b.pitch - a.pitch;
    return !(dx * dx + dy * dy + dz * dz < 64.f && yaw * yaw + pitch * pitch < 3600.f);
}

inline bool continuous(float dt) { return dt > 0.f && dt < 0.125f; }

// Adaptive strength is retention at 60 Hz. Raise it to elapsed reference frames
// so that splitting an interval into multiple Presents gives the same decay.
inline float retention(float strength, float dt)
{
    if (!continuous(dt))
        return 0.f;
    return std::pow(std::clamp(strength, 0.f, 0.99f), dt * 60.f);
}

bool prepare(const Scene& scene);
}
