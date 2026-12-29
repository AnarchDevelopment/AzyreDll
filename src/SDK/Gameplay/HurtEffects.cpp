#include "HurtEffects.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"

#include <MinHook.h>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstring>

namespace mc::hurteffects {

namespace {
using OverlayColorFn = float*(__fastcall*)(void* renderer, float* outColor,
                                           void* actor);

OverlayColorFn g_originalOverlayColor = nullptr;
void* g_overlayTarget = nullptr;
std::atomic<bool> g_hitColorEnabled{false};
std::array<std::atomic<float>, 4> g_hitColor{
    1.0f, 0.05f, 0.05f, 0.45f};
std::atomic<float> g_cameraShakeScale{1.0f};

float* __fastcall overlayColorDetour(void* renderer, float* outColor,
                                     void* actor)
{
    float* result = g_originalOverlayColor(renderer, outColor, actor);
    if (!g_hitColorEnabled.load(std::memory_order_relaxed) || !result ||
        !outColor || !actor)
        return result;

    const uintptr_t actorAddr = reinterpret_cast<uintptr_t>(actor);
    if (!mem::isReadable(actorAddr + off::player::HurtOverlayColor,
                         sizeof(float) * 4) ||
        !mem::isReadable(actorAddr + off::player::DeathRenderTime,
                         sizeof(int)) ||
        !mem::isReadable(reinterpret_cast<uintptr_t>(outColor),
                         sizeof(float) * 4))
        return result;

    const int hurtTime = mem::read<int>(actorAddr + off::player::HurtRenderTime);
    const int deathTime = mem::read<int>(actorAddr + off::player::DeathRenderTime);
    if (hurtTime <= 0 && deathTime <= 0)
        return result;

    // The native hit branch returns a byte-for-byte copy of Actor+0x1C0.
    // Matching that output avoids recoloring unrelated overlays such as fire.
    float nativeColor[4]{};
    if (!mem::rawRead(nativeColor,
                      actorAddr + off::player::HurtOverlayColor,
                      sizeof(nativeColor)) ||
        std::memcmp(outColor, nativeColor, sizeof(nativeColor)) != 0)
        return result;

    for (size_t i = 0; i < 4; ++i)
        outColor[i] = g_hitColor[i].load(std::memory_order_relaxed);
    return result;
}

bool installHook(uintptr_t rva, void* detour, void** original, void** targetOut,
                 const char* label)
{
    if (*targetOut)
        return true;

    const uintptr_t target = mem::resolve(rva);
    if (!target || !mem::isReadable(target, 16) ||
        !hook::create(reinterpret_cast<void*>(target), detour, original))
    {
        MC_LOG_ERROR("[HurtEffects] Failed to install %s hook", label);
        return false;
    }

    *targetOut = reinterpret_cast<void*>(target);
    MC_LOG("[HurtEffects] Installed %s hook @ %p", label, *targetOut);
    return true;
}

void removeHook(void*& target, void** original)
{
    if (!target)
        return;
    hook::remove(target);
    target = nullptr;
    *original = nullptr;
}
}

bool installHitColorHook()
{
    return installHook(off::fn::ActorHurtOverlayColor,
                       reinterpret_cast<void*>(&overlayColorDetour),
                       reinterpret_cast<void**>(&g_originalOverlayColor),
                       &g_overlayTarget, "actor hurt color");
}

void setHitColorEnabled(bool enabled)
{
    g_hitColorEnabled.store(enabled, std::memory_order_release);
}

void setHitColor(float r, float g, float b, float a)
{
    g_hitColor[0].store(std::clamp(r, 0.0f, 1.0f), std::memory_order_relaxed);
    g_hitColor[1].store(std::clamp(g, 0.0f, 1.0f), std::memory_order_relaxed);
    g_hitColor[2].store(std::clamp(b, 0.0f, 1.0f), std::memory_order_relaxed);
    g_hitColor[3].store(std::clamp(a, 0.0f, 1.0f), std::memory_order_relaxed);
}

void uninstallHitColorHook()
{
    setHitColorEnabled(false);
    removeHook(g_overlayTarget,
               reinterpret_cast<void**>(&g_originalOverlayColor));
}

void setCameraShakeScale(float scale)
{
    g_cameraShakeScale.store(std::isfinite(scale)
                                 ? std::clamp(scale, 0.0f, 1.0f)
                                 : 1.0f,
                             std::memory_order_relaxed);
}

float scaleCameraShakeAngle(uintptr_t caller, float angle)
{
    const bool isHurtRotation =
        caller == mem::resolve(off::fn::CameraHurtDirectionRotateReturn) ||
        caller == mem::resolve(off::fn::CameraHurtImpactRotateReturn) ||
        caller == mem::resolve(off::fn::CameraHurtRecoveryRotateReturn);
    return isHurtRotation
        ? angle * g_cameraShakeScale.load(std::memory_order_relaxed)
        : angle;
}

bool cameraHurtAngles(uintptr_t actor, float renderAlpha,
                     float& yawDelta, float& rollDelta)
{
    yawDelta = 0.0f;
    rollDelta = 0.0f;
    if (!actor || !mem::isReadable(actor + off::player::HurtRenderTime,
                                   sizeof(int)) ||
        !mem::isReadable(actor + off::player::HurtDuration, sizeof(int)) ||
        !mem::isReadable(actor + off::player::HurtDirection, sizeof(float)))
        return false;

    const int timer = mem::read<int>(actor + off::player::HurtRenderTime);
    const int duration = mem::read<int>(actor + off::player::HurtDuration);
    const float direction = mem::read<float>(actor + off::player::HurtDirection);
    if (timer <= 0 || duration <= 0 || !std::isfinite(direction))
        return false;

    // sub_140313CB0 computes ((timer - alpha) / duration), raises it to the
    // fourth power, indexes the 65536-entry sine table and multiplies the
    // result by -14 degrees for the roll. The first/last rotations are the
    // direction pair around Y; the SDK projection does not need to duplicate
    // the cancelling recovery pair when the native pose was captured.
    const float progress = std::clamp(
        (static_cast<float>(timer) - renderAlpha) /
            static_cast<float>(duration),
        0.0f, 1.0f);
    const float curve = progress * progress * progress * progress;
    const float scale = g_cameraShakeScale.load(std::memory_order_relaxed);
    yawDelta = -direction * scale;
    rollDelta = -14.0f * std::sin(curve * 3.14159265358979323846f) * scale;
    return std::isfinite(yawDelta) && std::isfinite(rollDelta);
}

}
