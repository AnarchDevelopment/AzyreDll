#include "NativeCamera.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <atomic>

namespace mc::nativecam {

namespace {

using CameraBuildViewFn = uintptr_t(__fastcall*)(uintptr_t renderer,
                                                 float* outputMatrix,
                                                 float renderAlpha);

CameraBuildViewFn g_original = nullptr;
void* g_target = nullptr;
std::mutex g_viewMutex;
std::array<float, 16> g_view{};
bool g_haveView = false;
std::atomic<float> g_renderAlpha{-1.0f};

bool validMatrix(const float* matrix)
{
    if (!matrix)
        return false;

    bool nonZero = false;
    for (size_t i = 0; i < 16; ++i)
    {
        const float value = matrix[i];
        if (!std::isfinite(value) || std::fabs(value) > 1000000.0f)
            return false;
        nonZero = nonZero || std::fabs(value) > 0.000001f;
    }
    return nonZero;
}

uintptr_t __fastcall cameraBuildViewDetour(uintptr_t renderer,
                                           float* outputMatrix,
                                           float renderAlpha)
{
    if (!g_original)
        return 0;

    const uintptr_t result = g_original(renderer, outputMatrix, renderAlpha);
    if (std::isfinite(renderAlpha))
        g_renderAlpha.store(renderAlpha, std::memory_order_release);
    if (outputMatrix &&
        mem::isReadable(reinterpret_cast<uintptr_t>(outputMatrix),
                        sizeof(float) * 16) &&
        validMatrix(outputMatrix))
    {
        std::lock_guard lock(g_viewMutex);
        std::memcpy(g_view.data(), outputMatrix, sizeof(float) * g_view.size());
        g_haveView = true;
    }
    return result;
}

} // namespace

bool install()
{
    if (g_target)
        return true;

    const uintptr_t target = mem::resolve(off::fn::CameraBuildView);
    if (!target || !mem::isReadable(target, 16) ||
        !hook::create(reinterpret_cast<void*>(target),
                      reinterpret_cast<void*>(&cameraBuildViewDetour),
                      reinterpret_cast<void**>(&g_original)))
    {
        MC_LOG_ERROR("[NativeCamera] failed to install CameraBuildView hook");
        return false;
    }

    g_target = reinterpret_cast<void*>(target);
    MC_LOG("[NativeCamera] CameraBuildView hooked at %p", g_target);
    return true;
}

void uninstall()
{
    if (g_target)
    {
        hook::remove(g_target);
        g_target = nullptr;
        g_original = nullptr;
    }

    std::lock_guard lock(g_viewMutex);
    g_view.fill(0.0f);
    g_haveView = false;
    g_renderAlpha.store(-1.0f, std::memory_order_release);
}

bool readView(std::array<float, 16>& out)
{
    std::lock_guard lock(g_viewMutex);
    if (!g_haveView)
        return false;
    out = g_view;
    return true;
}

float renderAlpha()
{
    return g_renderAlpha.load(std::memory_order_acquire);
}

} // namespace mc::nativecam
