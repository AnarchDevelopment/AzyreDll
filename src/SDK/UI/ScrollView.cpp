#include "ScrollView.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"

#include <MinHook.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <windows.h>

namespace mc::scrollview {
namespace {

constexpr uintptr_t kScrollOffset = 112;
constexpr float kResponse = 16.0f;
constexpr float kFinishDistance = 0.12f;

using WheelEventFn = __int64(__fastcall*)(void*, __int64, __int64, __int64,
                                         __int64, short*);
using SetPositionFn = char(__fastcall*)(void*, float*);
using AnimationStepFn = __int64(__fastcall*)(void*, float*);

WheelEventFn g_originalWheelEvent = nullptr;
SetPositionFn g_originalSetPosition = nullptr;
AnimationStepFn g_originalAnimationStep = nullptr;
void* g_wheelEventTarget = nullptr;
void* g_setPositionTarget = nullptr;
void* g_animationStepTarget = nullptr;
std::atomic_bool g_enabled{false};
std::atomic_bool g_hookLifecycleReady{false};
thread_local uintptr_t g_wheelComponent = 0;

struct ScrollState {
    float target = 0.0f;
    ULONGLONG touchedAt = 0;
};

std::mutex g_statesMutex;
std::unordered_map<uintptr_t, ScrollState> g_states;

bool readOffset(uintptr_t component, float& value)
{
    const uintptr_t field = component + kScrollOffset;
    if (!component || !mem::isReadable(field, sizeof(value)))
        return false;
    value = mem::read<float>(field);
    return std::isfinite(value);
}

void writeOffset(uintptr_t component, float value)
{
    const uintptr_t field = component + kScrollOffset;
    if (component && std::isfinite(value) &&
        mem::isReadable(field, sizeof(value)))
        mem::write<float>(field, value);
}

void pruneStates(ULONGLONG now)
{
    std::lock_guard<std::mutex> lock(g_statesMutex);
    for (auto it = g_states.begin(); it != g_states.end();) {
        if (now - it->second.touchedAt > 10000ull)
            it = g_states.erase(it);
        else
            ++it;
    }
}

__int64 __fastcall wheelEventDetour(void* self, __int64 a2, __int64 a3,
                                    __int64 a4, __int64 a5, short* result)
{
    if (!g_originalWheelEvent)
        return 0;

    if (!g_enabled.load(std::memory_order_relaxed))
        return g_originalWheelEvent(self, a2, a3, a4, a5, result);

    const uintptr_t previous = g_wheelComponent;
    g_wheelComponent = reinterpret_cast<uintptr_t>(self);
    const __int64 handled = g_originalWheelEvent(self, a2, a3, a4, a5, result);
    g_wheelComponent = previous;
    return handled;
}

char __fastcall setPositionDetour(void* self, float* requested)
{
    if (!g_originalSetPosition || !requested)
        return 0;

    const uintptr_t component = reinterpret_cast<uintptr_t>(self);
    if (!g_enabled.load(std::memory_order_relaxed) ||
        component != g_wheelComponent)
        return g_originalSetPosition(self, requested);

    if (!mem::isReadable(reinterpret_cast<uintptr_t>(requested), sizeof(float) * 2))
        return g_originalSetPosition(self, requested);

    float current = 0.0f;
    if (!readOffset(component, current) ||
        !std::isfinite(requested[0]) || !std::isfinite(requested[1]))
        return g_originalSetPosition(self, requested);

    // The native setter consumes a Vec2, not a scalar: horizontal scroll uses
    // element 0 and vertical scroll uses element 1. Passing only one float
    // made vertical lists read unrelated stack data and clamp to zero.
    const int axis = std::fabs(requested[0]) > std::fabs(requested[1]) ? 0 : 1;

    const ULONGLONG now = GetTickCount64();
    pruneStates(now);

    float previousTarget = current;
    {
        std::lock_guard<std::mutex> lock(g_statesMutex);
        const auto it = g_states.find(component);
        if (it != g_states.end())
            previousTarget = it->second.target;
    }

    // The native handler computes a destination from the currently rendered
    // offset. Rebase that delta on the pending destination so rapid wheel
    // events accumulate instead of repeatedly replacing it.
    const float delta = requested[axis] - current;
    float accumulated[2] = {requested[0], requested[1]};
    accumulated[axis] = previousTarget + delta;
    const char handled = g_originalSetPosition(self, accumulated);

    float clampedTarget = accumulated[axis];
    if (!readOffset(component, clampedTarget))
        return handled;

    {
        std::lock_guard<std::mutex> lock(g_statesMutex);
        g_states[component] = {clampedTarget, now};
    }

    // The setter also updates the child layout immediately. Restore the
    // visible offset; the component's animation callback will advance it.
    writeOffset(component, current);
    return handled;
}

__int64 __fastcall animationStepDetour(void* self, float* timeStep)
{
    if (!g_originalAnimationStep)
        return 0;

    const uintptr_t component = reinterpret_cast<uintptr_t>(self);
    ScrollState state{};
    bool found = false;
    {
        std::lock_guard<std::mutex> lock(g_statesMutex);
        const auto it = g_states.find(component);
        if (it != g_states.end()) {
            state = it->second;
            found = true;
        }
    }

    if (found) {
        float current = 0.0f;
        if (!readOffset(component, current)) {
            std::lock_guard<std::mutex> lock(g_statesMutex);
            g_states.erase(component);
        } else if (!g_enabled.load(std::memory_order_relaxed)) {
            writeOffset(component, state.target);
            std::lock_guard<std::mutex> lock(g_statesMutex);
            g_states.erase(component);
        } else {
            float dt = (timeStep && mem::isReadable(
                reinterpret_cast<uintptr_t>(timeStep), sizeof(float)))
                ? mem::read<float>(reinterpret_cast<uintptr_t>(timeStep))
                : 0.0f;
            if (!std::isfinite(dt))
                dt = 0.0f;
            dt = std::clamp(dt, 0.0f, 0.1f);

            const float blend = 1.0f - std::exp(-kResponse * dt);
            float next = current + (state.target - current) * blend;
            const bool finished = std::fabs(state.target - next) <= kFinishDistance;
            if (finished)
                next = state.target;
            writeOffset(component, next);

            std::lock_guard<std::mutex> lock(g_statesMutex);
            const auto it = g_states.find(component);
            if (it != g_states.end()) {
                if (finished)
                    g_states.erase(it);
                else
                    it->second.touchedAt = GetTickCount64();
            }
        }
    }

    // The native callback applies this frame's offset to the scroll children.
    return g_originalAnimationStep(self, timeStep);
}

bool installOne(uintptr_t rva, void* detour, void** original, void** target)
{
    *target = reinterpret_cast<void*>(mem::resolve(rva));
    if (!*target || !mem::isReadable(reinterpret_cast<uintptr_t>(*target), 16) ||
        !hook::create(*target, detour, original)) {
        *target = nullptr;
        *original = nullptr;
        return false;
    }
    return true;
}

} // namespace

void setSmoothScrolling(bool enabled)
{
    const bool previous = g_enabled.exchange(enabled, std::memory_order_relaxed);
    if (previous == enabled || !g_hookLifecycleReady.load(std::memory_order_acquire))
        return;

    if (enabled) {
        if (!install())
            MC_LOG_ERROR("[SmoothScroll] enable requested but native hooks failed");
    } else {
        uninstall();
    }
}

bool smoothScrolling()
{
    return g_enabled.load(std::memory_order_relaxed);
}

bool install()
{
    g_hookLifecycleReady.store(true, std::memory_order_release);
    if (!g_enabled.load(std::memory_order_relaxed))
        return true;
    if (g_wheelEventTarget && g_setPositionTarget && g_animationStepTarget)
        return true;
    if (!hook::initialize()) {
        MC_LOG_ERROR("[SmoothScroll] MinHook initialization failed");
        return false;
    }

    const bool wheelOk = installOne(off::fn::ScrollViewWheelEvent,
        reinterpret_cast<void*>(&wheelEventDetour),
        reinterpret_cast<void**>(&g_originalWheelEvent), &g_wheelEventTarget);
    const bool setterOk = wheelOk && installOne(off::fn::ScrollViewSetPosition,
        reinterpret_cast<void*>(&setPositionDetour),
        reinterpret_cast<void**>(&g_originalSetPosition), &g_setPositionTarget);
    const bool animationOk = setterOk && installOne(off::fn::ScrollViewAnimationStep,
        reinterpret_cast<void*>(&animationStepDetour),
        reinterpret_cast<void**>(&g_originalAnimationStep), &g_animationStepTarget);

    if (!animationOk) {
        if (g_animationStepTarget) hook::remove(g_animationStepTarget);
        if (g_setPositionTarget) hook::remove(g_setPositionTarget);
        if (g_wheelEventTarget) hook::remove(g_wheelEventTarget);
        g_animationStepTarget = g_setPositionTarget = g_wheelEventTarget = nullptr;
        g_originalAnimationStep = nullptr;
        g_originalSetPosition = nullptr;
        g_originalWheelEvent = nullptr;
        MC_LOG_ERROR("[SmoothScroll] failed to hook native ScrollViewComponent");
        return false;
    }

    MC_LOG("[SmoothScroll] native ScrollViewComponent hooks installed");
    return true;
}

void uninstall()
{
    if (g_animationStepTarget) hook::remove(g_animationStepTarget);
    if (g_setPositionTarget) hook::remove(g_setPositionTarget);
    if (g_wheelEventTarget) hook::remove(g_wheelEventTarget);
    g_animationStepTarget = g_setPositionTarget = g_wheelEventTarget = nullptr;
    g_originalAnimationStep = nullptr;
    g_originalSetPosition = nullptr;
    g_originalWheelEvent = nullptr;
    std::lock_guard<std::mutex> lock(g_statesMutex);
    g_states.clear();
}

} // namespace mc::scrollview
