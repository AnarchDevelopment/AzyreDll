#include "AimAssist.hpp"
#include "GUI/Widgets.hpp"

#include "Framework/Math.hpp"
#include "Features/Friends.hpp"
#include "Modules/ModuleManager.hpp"
#include "SDK/Core/Game.hpp"

#include <imgui.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdint>
#include <limits>

namespace mc {
namespace {

// Keep the lock briefly across gaps in the remote-player snapshot. During a
// gap we wait for the actor to return and do not rotate toward stale data.
constexpr auto kStickyMissingGrace = std::chrono::milliseconds(150);
constexpr float kStickyFovMargin = 5.0f;

Vec3 targetEyePosition(const Actor& actor)
{
    Vec3 eye = actor.eyePos();
    const Vec3 center = actor.posExact();
    eye.x = center.x;
    eye.z = center.z;
    return eye;
}

bool hasRuntimeId(std::uint64_t id)
{
    return id != 0 && id != std::numeric_limits<std::uint64_t>::max();
}

} // namespace

AimAssist::AimAssist()
    : Module("AimAssist", "Smooths your aim towards the nearest player", Category::Combat, 'R')
{
    markHasSettings();
}

void AimAssist::onFrame(float dt)
{
    Game& game = Game::get();
    if (!game.localFound())
    {
        clearStickyTarget();
        return;
    }

    // KillAura owns the combat rotation pipeline while it has control. This
    // module writes Actor yaw/pitch directly, which fights KillAura's shared
    // silent rotation and can also move the camera. Keep AimAssist for manual
    // attacks only.
    Module* killAura = ModuleManager::get().find("KillAura");
    if (killAura && killAura->enabled())
    {
        clearStickyTarget();
        return;
    }

    LocalPlayer local = game.localPlayer();
    Vec3 eye = targetEyePosition(local);
    float myYaw = local.yaw();
    float myPitch = local.pitch();

    bool aiming = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0;
    if (onlyWeapons_ && !aiming)
    {
        clearStickyTarget();
        return;
    }

    struct Candidate
    {
        Actor actor;
        std::uint64_t runtimeId = 0;
        float distance = 0.0f;
        float yaw = 0.0f;
        float pitch = 0.0f;
    };

    Candidate nearest{};
    Candidate sticky{};
    bool foundNearest = false;
    bool foundSticky = false;
    bool sawSticky = false;
    const auto now = std::chrono::steady_clock::now();
    const bool hasSticky = stickyTarget_ && stickyTargetAddress_ != 0;

    for (const Actor& other : game.remotePlayersSnapshot())
    {
        if (!other.valid())
            continue;

        const std::uint64_t id = other.runtimeId();
        const bool isSticky = hasSticky &&
            (hasRuntimeId(stickyTargetId_) ? id == stickyTargetId_
                                          : other.address() == stickyTargetAddress_);
        sawSticky = sawSticky || isSticky;

        Vec3 targetEye = targetEyePosition(other);
        float dist = distance3D(eye, targetEye);
        if (!std::isfinite(dist) || dist > range_ || dist < 0.1f)
            continue;
        if (friends::isFriend(other.name()))
            continue;

        AimAngles angles = calcAngles(eye, targetEye);
        float yawDiff = angleDiff(myYaw, angles.yaw);
        float pitchDiff = angles.pitch - myPitch;
        if (!std::isfinite(yawDiff) || !std::isfinite(pitchDiff))
            continue;

        Candidate candidate{other, id, dist, angles.yaw, angles.pitch};
        const float angle = std::max(std::fabs(yawDiff), std::fabs(pitchDiff));
        if (angle <= fov_ * 0.5f && (!foundNearest || dist < nearest.distance))
        {
            nearest = candidate;
            foundNearest = true;
        }

        // A small margin prevents a target at the edge of the FOV from
        // alternating between acquired and released as it moves.
        if (isSticky && angle <= fov_ * 0.5f + kStickyFovMargin)
        {
            sticky = candidate;
            foundSticky = true;
        }
    }

    if (!stickyTarget_)
        clearStickyTarget();

    if (foundSticky)
    {
        stickyTargetAddress_ = sticky.actor.address();
        if (hasRuntimeId(sticky.runtimeId))
            stickyTargetId_ = sticky.runtimeId;
        stickyLastSeen_ = now;
    }
    else if (hasSticky && !sawSticky && now - stickyLastSeen_ < kStickyMissingGrace)
    {
        return;
    }
    else if (stickyTarget_ && foundNearest)
    {
        stickyTargetAddress_ = nearest.actor.address();
        stickyTargetId_ = hasRuntimeId(nearest.runtimeId) ? nearest.runtimeId : 0;
        stickyLastSeen_ = now;
    }
    else if (!foundNearest)
    {
        clearStickyTarget();
        return;
    }

    const Candidate& selected = foundSticky ? sticky : nearest;

    const float targetYaw = selected.yaw;
    const float targetPitch = selected.pitch;

    // Exponential smoothing: newAngle = target - diff * exp(-speed*dt*60)
    // Esto garantiza convergencia suave sin overshoot ni micro-360,
    // porque el delta NUNCA cruza cero, se acerca asintoticamente.
    float yawDelta   = angleDiff(myYaw,   targetYaw);
    float pitchDelta = targetPitch - myPitch;

    // Dead-zone: ignorar correcciones menores a 0.01 grados para
    // evitar que precision flotante genere micro-rotaciones.
    const float kDeadZone = 0.01f;

    float decayH = std::exp(-speedH_ * dt * 60.0f);
    float decayV = std::exp(-speedV_ * dt * 60.0f);

    float newYaw   = myYaw;
    float newPitch = myPitch;

    if (std::fabs(yawDelta) > kDeadZone)
        newYaw = myYaw + yawDelta * (1.0f - decayH);
    if (std::fabs(pitchDelta) > kDeadZone)
        newPitch = myPitch + pitchDelta * (1.0f - decayV);

    local.setYaw(wrapDegrees(newYaw));
    local.setPitch(clampf(newPitch, -90.0f, 90.0f));
}

void AimAssist::onDisable()
{
    clearStickyTarget();
}

void AimAssist::clearStickyTarget()
{
    stickyTargetId_ = 0;
    stickyTargetAddress_ = 0;
    stickyLastSeen_ = {};
}

void AimAssist::drawSettings()
{
    widgets::CSlider("Range##aa", &range_, 1.0f, 8.0f, "%.1f");
    widgets::CSlider("FOV##aa", &fov_, 0.0f, 360.0f, "%.0f");
    widgets::CSlider("Horizontal Speed##aa", &speedH_, 0.02f, 1.0f, "%.2f");
    widgets::CSlider("Vertical Speed##aa", &speedV_, 0.02f, 1.0f, "%.2f");
    widgets::Checkbox("Only while attacking##aa", &onlyWeapons_);
    if (widgets::Checkbox("Sticky target##aa", &stickyTarget_) && !stickyTarget_)
        clearStickyTarget();
}

MC_REGISTER_MODULE(AimAssist);

}
