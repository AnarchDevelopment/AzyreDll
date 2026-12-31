#include "FramePacing.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Input/KeySnapshot.hpp"
#include "Input/InputSystem.hpp"
#include "GUI/Menu.hpp"
#include "Render/DX11.hpp"
#include "Render/FrameBudget.hpp"
#include "Render/FrameStats.hpp"
#include "SDK/Core/Game.hpp"

#include <windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <cmath>
#include <intrin.h>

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
thread_local bool inExtraFrame = false;
// XAML dispatches OS input between callbacks. Keep the game queue drain
// active on every frame so a late event always reaches the native manager.
using Drain = bool(__fastcall*)(void*);
using Update = void(__fastcall*)(void*);
Drain drain = nullptr;
Update poll = nullptr;
std::atomic<bool> inputInstalled{false};
thread_local InputBatch batch;
thread_local bool mouseSampled = false, mouseMoved = false, mouseReset = false;

bool __fastcall drainOne(void* platform)
{
    const bool event = drain(platform);
    if (inExtraFrame)
        batch.observe(event);
    return event;
}

bool repeatInput()
{
    return inExtraFrame && batch.canReuse() && inputInstalled.load(std::memory_order_acquire) && dx11::unlockFps() &&
           input::frameKeys().gameplay && !menu::uiOwnsInput();
}

// 0.15.10 WinRT input host. The end of poll dispatches capture (1) or
// release (2) to the CoreWindow thread and clears the consumed request.
// Keep the game's intended capture pending until the last overlay closes.
bool cursorSupported = false;
constexpr int kCapture = 1, kRelease = 2;

void __fastcall pollDevices(void* devices)
{
    if (repeatInput())
        return;
    if (!cursorSupported || !devices || !menu::uiOwnsInput() || !input::windowActive())
        return poll(devices);

    auto* host = static_cast<unsigned char*>(devices);
    auto* request = reinterpret_cast<volatile LONG*>(host + 0x74);
    const LONG wanted = *request;
    const bool captured = host[0x71] != 0;
    if (wanted == kRelease || (wanted == 0 && !captured))
        return poll(devices);

    // The dispatcher is asynchronous. Avoid posting the same release for
    // every extra XAML frame while the first one is still queued.
    static thread_local ULONGLONG retryAt = 0;
    const auto now = GetTickCount64();
    const LONG temporary = captured && now >= retryAt ? kRelease : 0;
    if ((wanted != 0 && wanted != kCapture) ||
        InterlockedCompareExchange(request, temporary, wanted) != wanted)
        return poll(devices);
    if (temporary == kRelease)
    {
        retryAt = now + 100;
        MC_LOG("[Input] requesting native Windows cursor");
    }
    __try { poll(devices); }
    __finally
    {
        // A new native screen may have queued its own release during poll.
        InterlockedCompareExchange(request, kCapture, 0);
    }
}

// 0x179250 already applies the native sensitivity curve and consumes the
// current delta. The default turn path adds it to +1EC before applying it,
// but the caller only clears that pair conditionally at 0x179522.
using Turn = void(__fastcall*)(void*, const int*, float, float, float);
constexpr uintptr_t kTurn = 0x179570;
constexpr uintptr_t kTurnReturn = 0x1794E2;
constexpr uintptr_t kPendingTurn = 0x1EC;
Turn turn = nullptr;

void __fastcall applyTurn(void* controller, const int* mode, float pitch, float yaw, float time)
{
    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) == mem::resolve(kTurnReturn) &&
        dx11::unlockFps() && *mode == 1 && input::frameKeys().gameplay &&
        !menu::uiOwnsInput() && Game::get().localFound())
    {
        const auto delta = TurnDelta{pitch, yaw}.mouseTurn();
        pitch = delta.pitch;
        yaw = delta.yaw;
        mouseSampled = true;
        mouseMoved |= pitch != 0.f || yaw != 0.f;
        const auto address = reinterpret_cast<uintptr_t>(controller) + kPendingTurn;
        TurnDelta pending{};
        if (mem::rawRead(&pending, address, sizeof(pending)) && needsMouseReset(*mode, pending))
        {
            const TurnDelta zero{};
            mouseReset |= mem::rawWrite(address, &zero, sizeof(zero));
        }
    }
    turn(controller, mode, pitch, yaw, time);
}

constexpr uintptr_t kDrain = 0x6BCBB0, kPoll = 0x3EF4A0;
constexpr uint8_t drainBytes[] = {0x48,0x8B,0xC4,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57};
constexpr uint8_t pollBytes[] = {0x40,0x56,0x48,0x83,0xEC,0x30,0x48,0x89,0x5C,0x24,0x48};

template<class Fn>
bool installInput(uintptr_t rva, Fn replacement, Fn& trampoline)
{
    return hook::create(reinterpret_cast<void*>(mem::resolve(rva)),
                        reinterpret_cast<void*>(replacement), reinterpret_cast<void**>(&trampoline));
}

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
    const bool gameplay = input::frameKeys().gameplay;
    for (int i = 0; i < 15 && budget.fits(Milliseconds(now - start).count(), cost, gameplay, i == 0); ++i)
    {
        if (!dx11::unlockFps() || !extraFrames.load(std::memory_order_relaxed) ||
            !Game::get().localFound())
            break;
        before = dx11::presentedFrames();
        batch = {};
        mouseSampled = mouseMoved = mouseReset = false;
        const auto player = Game::get().localPlayer();
        const float yaw = player.yaw();
        inExtraFrame = true;
        original(self, sender, args);
        inExtraFrame = false;
        if (dx11::presentedFrames() != before + 1)
            break;
        const auto end = Clock::now();
        cost = Milliseconds(end - now).count();
        // Count residual yaw changes without writing to the player or
        // altering controller sensitivity, recoil or server corrections.
        static thread_local unsigned samples = 0, idle = 0, resets = 0, turned = 0;
        if (mouseSampled && !mouseMoved && Game::get().localFound())
        {
            ++idle;
            resets += mouseReset;
            const float delta = Game::get().localPlayer().yaw() - yaw;
            if (std::abs(std::remainder(delta, 360.f)) > 0.001f)
                ++turned;
        }
        if (++samples == 1024)
        {
            MC_LOG("[UnlockFPS] extras=%u turnIdle=%u idleResets=%u yawChangedOnIdle=%u",
                   samples, idle, resets, turned);
            samples = idle = resets = turned = 0;
        }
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
    constexpr uint8_t cursorBranch[] = {0x8B,0x46,0x74,0x83,0xF8,0x01,0x75,0x13,0x80,0x7E,0x71,0x00};
    constexpr uint8_t releaseBranch[] = {0x83,0xF8,0x02,0x75,0x13,0x80,0x7E,0x71,0x00,0x74,0x0D};
    cursorSupported = matches(0x3EF56F, cursorBranch) && matches(0x3EF58A, releaseBranch);
    const bool pollReady = poll || (matches(kPoll, pollBytes) && installInput(kPoll, pollDevices, poll));
    MC_LOG("[Input] native cursor routing=%d", pollReady && cursorSupported);
    if (!matches(kRenderingCallback, kCallbackBytes))
    {
        MC_LOG("[UnlockFPS] XAML callback signature mismatch, skipping");
        return;
    }
    auto* callback = reinterpret_cast<void*>(mem::resolve(kRenderingCallback));
    if (hook::create(callback, reinterpret_cast<void*>(&rendering), reinterpret_cast<void**>(&original)))
        target = callback;
    const bool inputReady = target && pollReady && matches(kDrain, drainBytes) &&
        installInput(kDrain, drainOne, drain);
    constexpr uint8_t turnBytes[] = {0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x40,0x48,0x8B,0x41,0x28};
    constexpr uint8_t turnCall[] = {0xE8,0x8E,0x00,0x00,0x00};
    const bool mouseReady = target && matches(kTurn, turnBytes) &&
        matches(kTurnReturn - 5, turnCall) && installInput(kTurn, applyTurn, turn);
    MC_LOG("[UnlockFPS] mouse turn reset installed=%d", mouseReady);
    inputInstalled.store(inputReady, std::memory_order_release);
    MC_LOG("[UnlockFPS] XAML callback installed=%d pollReuse=%d", target != nullptr, inputReady);
}

void uninstall()
{
    inputInstalled.store(false, std::memory_order_release);
    if (target)
        hook::remove(target);
    if (poll) hook::remove(reinterpret_cast<void*>(mem::resolve(kPoll)));
    if (drain) hook::remove(reinterpret_cast<void*>(mem::resolve(kDrain)));
    if (turn) hook::remove(reinterpret_cast<void*>(mem::resolve(kTurn)));
    turn = nullptr;
    poll = nullptr;
    drain = nullptr;
    target = nullptr;
    original = nullptr;
}

void setExtraFrames(bool enabled) { extraFrames.store(enabled, std::memory_order_relaxed); }
void setOptimizeHudBlur(bool enabled) { fastHud.store(enabled, std::memory_order_relaxed); }
bool optimizeHudBlur() { return dx11::unlockFps() && fastHud.load(std::memory_order_relaxed); }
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
