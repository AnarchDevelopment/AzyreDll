#include "FramePacing.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Input/KeySnapshot.hpp"
#include "GUI/Menu.hpp"
#include "Render/DX11.hpp"
#include "Render/FrameBudget.hpp"
#include "Render/FrameStats.hpp"
#include "SDK/Core/Game.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>

namespace mc::pacing {
namespace {

// Minecraft 0.15.10.0. See ANALYSIS.md for both IDA call sites.
constexpr uintptr_t kPresentBranch = 0x7A1F23;
constexpr uintptr_t kRendererSettings = 0xEBBEF8;
constexpr uintptr_t kVsync = 0x30;
constexpr uintptr_t kRenderingCallback = 0x6E4AA0;
constexpr uint8_t kBranchBytes[] = {
    0x48,0x8B,0x05,0xCE,0x9F,0x71,0x00,0x80,0x78,0x30,0x01,0x75,0x13
};
constexpr uint8_t kCallbackBytes[] = {
    0x48,0x8B,0x81,0xF8,0,0,0,0x0F,0xB6,0x40,0x20,0x84,0xC0,0x74,0x0C,
    0x48,0x8B,0x89,0xF8,0,0,0,0xE9,0x55,0x32,0xFD,0xFF,0xC3
};

template<size_t N>
bool matches(uintptr_t rva, const uint8_t (&expected)[N])
{
    uint8_t actual[N]{};
    return mem::rawRead(actual, mem::resolve(rva), N) && std::memcmp(actual, expected, N) == 0;
}

using Rendering = void(__fastcall*)(void*, void*, void*);
Rendering original = nullptr;
void* target = nullptr;
std::atomic<bool> extraFrames{true};
std::atomic<bool> fastHud{true};
std::atomic<bool> maximum{true};
thread_local bool inExtraFrame = false;
uintptr_t settings = 0;
bool changedSync = false;
bool syncOff = false;

bool foreground()
{
    HWND window = GetForegroundWindow();
    if (!window || IsIconic(window))
        return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    if (pid == GetCurrentProcessId())
        return true;
    // UWP may be hosted by ApplicationFrameHost.
    GUITHREADINFO info{sizeof(info)};
    if (!GetGUIThreadInfo(0, &info) || !info.hwndFocus)
        return false;
    GetWindowThreadProcessId(info.hwndFocus, &pid);
    return pid == GetCurrentProcessId();
}

// XAML may only ask for one frame per refresh. Stay on the original UI
// thread, inside the lifetime of this callback. Never loop on Present alone.
void __fastcall rendering(void* self, void* sender, void* args)
{
    using Clock = dx11::FrameMeter::Clock;
    using Milliseconds = std::chrono::duration<double, std::milli>;
    static thread_local FrameBudget budget;
    static thread_local Clock::time_point previous{};
    static thread_local bool busy = false;
    static thread_local bool reported = false;
    if (busy)
        return original(self, sender, args);
    if (!dx11::unlockFps() || !extraFrames.load(std::memory_order_relaxed))
    {
        previous = {};
        budget = {};
        return original(self, sender, args);
    }

    struct Guard
    {
        Guard() { busy = true; }
        ~Guard() { inExtraFrame = false; busy = false; }
    } guard;
    const auto start = Clock::now();
    const auto interval = start - previous;
    previous = start;
    auto before = dx11::presentedFrames();
    original(self, sender, args);
    if (!budget.begin(Milliseconds(interval).count()) || dx11::presentedFrames() != before + 1 ||
        !Game::get().localFound() || !foreground())
        return;

    auto now = Clock::now();
    double cost = Milliseconds(now - start).count();
    const bool boost = maxFps() && input::frameKeys().gameplay;
    for (int i = 0; i < 15 && budget.fits(Milliseconds(now - start).count(), cost, boost); ++i)
    {
        if (!dx11::unlockFps() || !extraFrames.load(std::memory_order_relaxed) ||
            !Game::get().localFound())
            break;
        before = dx11::presentedFrames();
        inExtraFrame = true;
        original(self, sender, args);
        inExtraFrame = false;
        if (dx11::presentedFrames() != before + 1)
            break;
        const auto end = Clock::now();
        cost = Milliseconds(end - now).count();
        budget.observe(cost);
        now = end;
        if (!reported)
        {
            reported = true;
            MC_LOG("[UnlockFPS] extra XAML frame accepted; callback interval=%.2f ms",
                   std::chrono::duration<double, std::milli>(interval).count());
        }
    }
}

} // namespace

void install()
{
    if (target)
        return;
    if (!matches(kRenderingCallback, kCallbackBytes))
    {
        MC_LOG("[UnlockFPS] XAML callback signature mismatch, skipping");
        return;
    }
    auto* callback = reinterpret_cast<void*>(mem::resolve(kRenderingCallback));
    if (hook::create(callback, reinterpret_cast<void*>(&rendering), reinterpret_cast<void**>(&original)))
        target = callback;
    MC_LOG("[UnlockFPS] XAML callback installed=%d", target != nullptr);
}

void uninstall()
{
    if (target)
        hook::remove(target);
    target = nullptr;
    original = nullptr;
}

void setExtraFrames(bool enabled) { extraFrames.store(enabled, std::memory_order_relaxed); }
void setOptimizeHudBlur(bool enabled) { fastHud.store(enabled, std::memory_order_relaxed); }
bool optimizeHudBlur() { return dx11::unlockFps() && fastHud.load(std::memory_order_relaxed); }
void setMaxFps(bool enabled) { maximum.store(enabled, std::memory_order_relaxed); }
bool maxFps() { return dx11::unlockFps() && maximum.load(std::memory_order_relaxed); }
bool skipGameplayBlur()
{
    return maxFps() && input::frameKeys().gameplay && !menu::uiOwnsInput() &&
           menu::animationAlpha() <= 0.001f;
}
bool callbackAvailable() { return target != nullptr; }
bool isExtraFrame() { return inExtraFrame; }
bool nativeSyncOff() { return syncOff; }

void updateNativeSync()
{
    static const bool verified = matches(kPresentBranch, kBranchBytes);
    if (!verified)
        return;
    const auto current = mem::readPtr(mem::resolve(kRendererSettings));
    uint8_t flag = 0;
    syncOff = false;
    if (!current || !mem::rawRead(&flag, current + kVsync, sizeof(flag)) || flag > 1)
        return;
    if (settings != current)
    {
        settings = current;
        changedSync = false;
        MC_LOG("[UnlockFPS] native vsync=%u", unsigned(flag));
    }
    const uint8_t off = 0;
    if (flag && !mem::rawWrite(current + kVsync, &off, sizeof(off)))
        return;
    changedSync |= flag != 0;
    syncOff = true;
}

void restoreNativeSync()
{
    if (changedSync && settings && settings == mem::readPtr(mem::resolve(kRendererSettings)))
    {
        const uint8_t on = 1;
        mem::rawWrite(settings + kVsync, &on, sizeof(on));
    }
    settings = 0;
    changedSync = syncOff = false;
}

}
