#include "MoveInputHandler.hpp"

#include "Framework/Memory.hpp"
#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"

#include <excpt.h>
#include <atomic>
#include <cmath>
#include <algorithm>

namespace mc {

namespace {
using UpdateFn = __int64(__fastcall*)(void* self, void* actor);

UpdateFn g_originalUpdate = nullptr;
void* g_updateTarget = nullptr;
std::atomic<float> g_yawOffsetDegrees{0.0f};
std::atomic<float> g_noSlowMultiplier{1.0f};
std::atomic<bool> g_yawHookRequested{false};
std::atomic<bool> g_noSlowHookRequested{false};
std::atomic<bool> g_omniSprintHookRequested{false};
std::atomic<bool> g_omniSprintEnabled{false};

__int64 __fastcall movementUpdateDetour(void* self, void* actor);

bool ensureMovementHook()
{
    if (g_updateTarget)
        return true;

    const uintptr_t target = mem::resolve(off::fn::MoveInputHandlerUpdate);
    if (!target || !mem::isReadable(target, 16) ||
        !hook::create(reinterpret_cast<void*>(target),
                      reinterpret_cast<void*>(&movementUpdateDetour),
                      reinterpret_cast<void**>(&g_originalUpdate)))
    {
        MC_LOG_ERROR("[MoveInput] Failed to hook MoveInputHandler update");
        return false;
    }

    g_updateTarget = reinterpret_cast<void*>(target);
    MC_LOG("[MoveInput] Movement update hook installed");
    return true;
}

void releaseMovementHookIfUnused()
{
    if (g_yawHookRequested.load(std::memory_order_acquire) ||
        g_noSlowHookRequested.load(std::memory_order_acquire) ||
        g_omniSprintHookRequested.load(std::memory_order_acquire))
        return;
    if (!g_updateTarget)
        return;

    hook::remove(g_updateTarget);
    g_updateTarget = nullptr;
    g_originalUpdate = nullptr;
}

__int64 __fastcall movementUpdateDetour(void* self, void* actor)
{
    const __int64 result = g_originalUpdate(self, actor);
    if (!self ||
        !mem::isReadable(reinterpret_cast<uintptr_t>(self) + off::input::MoveVectorX,
                         sizeof(float) * 2))
        return result;

    const float delta = g_yawOffsetDegrees.load(std::memory_order_relaxed);
    const uintptr_t input = reinterpret_cast<uintptr_t>(self);
    const float x = mem::read<float>(input + off::input::MoveVectorX);
    const float z = mem::read<float>(input + off::input::MoveVectorZ);
    if (!std::isfinite(x) || !std::isfinite(z))
        return result;

    float outX = x;
    float outZ = z;
    if (std::isfinite(delta) && std::abs(delta) >= 0.001f)
    {
        // The game's vector is (left/right, forward/back). Its world-space
        // basis rotates with camera yaw, so apply the inverse yaw delta.
        const float radians = delta * 0.01745329251994329577f;
        const float c = std::cos(radians);
        const float s = std::sin(radians);
        outX = c * x + s * z;
        outZ = -s * x + c * z;
    }

    // IDA: sub_140226050 writes the computed native move vector to handler
    // +0x08/+0x0C. Scale it here so the game's later item-use friction does
    // not permanently reduce the requested movement before physics consumes it.
    const float multiplier = std::clamp(
        g_noSlowMultiplier.load(std::memory_order_relaxed), 1.0f, 5.0f);
    outX *= multiplier;
    outZ *= multiplier;
    mem::write<float>(input + off::input::MoveVectorX, outX);
    mem::write<float>(input + off::input::MoveVectorZ, outZ);

    // IDA: sub_140225B30 clears +0x47 at entry and sets it only after the
    // vanilla forward-direction test. This is the final sprint result read by
    // the local-player movement path. OmniSprint changes that result after the
    // native routine, so the rest of the game's sprint checks remain intact.
    if (g_omniSprintEnabled.load(std::memory_order_relaxed) &&
        (std::abs(outX) > 0.001f || std::abs(outZ) > 0.001f) &&
        mem::isReadable(input + 0x47, 1) &&
        mem::isReadable(input + 0x62, 1) &&
        mem::isReadable(input + 0x98, 1) &&
        mem::isReadable(input + 0x81, 1) &&
        mem::read<unsigned char>(input + 0x62) == 0 &&
        mem::read<unsigned char>(input + 0x98) == 0 &&
        mem::read<unsigned char>(input + 0x81) == 0)
    {
        mem::write<unsigned char>(input + 0x47, 1);
    }
    return result;
}
}

bool MoveInputHandler::installMovementYawHook()
{
    g_yawHookRequested.store(true, std::memory_order_release);
    return ensureMovementHook();
}

void MoveInputHandler::setMovementYawOffset(float cameraMinusBodyYaw)
{
    g_yawOffsetDegrees.store(std::isfinite(cameraMinusBodyYaw)
                                 ? cameraMinusBodyYaw
                                 : 0.0f,
                             std::memory_order_relaxed);
}

void MoveInputHandler::uninstallMovementYawHook()
{
    setMovementYawOffset(0.0f);
    g_yawHookRequested.store(false, std::memory_order_release);
    releaseMovementHookIfUnused();
}

bool MoveInputHandler::installNoSlowHook()
{
    g_noSlowHookRequested.store(true, std::memory_order_release);
    return ensureMovementHook();
}

void MoveInputHandler::setNoSlowMovementMultiplier(float multiplier)
{
    if (!std::isfinite(multiplier))
        multiplier = 1.0f;
    g_noSlowMultiplier.store(std::clamp(multiplier, 1.0f, 5.0f),
                             std::memory_order_relaxed);
}

void MoveInputHandler::uninstallNoSlowHook()
{
    setNoSlowMovementMultiplier(1.0f);
    g_noSlowHookRequested.store(false, std::memory_order_release);
    releaseMovementHookIfUnused();
}

bool MoveInputHandler::installOmniSprintHook()
{
    g_omniSprintHookRequested.store(true, std::memory_order_release);
    return ensureMovementHook();
}

void MoveInputHandler::setOmniSprintEnabled(bool enabled)
{
    g_omniSprintEnabled.store(enabled, std::memory_order_release);
}

void MoveInputHandler::uninstallOmniSprintHook()
{
    setOmniSprintEnabled(false);
    g_omniSprintHookRequested.store(false, std::memory_order_release);
    releaseMovementHookIfUnused();
}

void MoveInputHandler::click()
{
    using Fn = void(__fastcall*)(void* self);
    auto fn = reinterpret_cast<Fn>(mem::resolve(off::fn::InputWrapper1));
    if (!fn || !valid())
        return;
    void* self = reinterpret_cast<void*>(addr);
    __try
    {
        fn(self);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

void MoveInputHandler::clickFast()
{
    using Fn = void(__fastcall*)(void* self);
    auto fn = reinterpret_cast<Fn>(mem::resolve(off::fn::InputWrapper2));
    if (!fn || !valid())
        return;
    void* self = reinterpret_cast<void*>(addr);
    __try
    {
        fn(self);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

}
