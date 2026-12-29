#include "MouseHook.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Input/WheelHook.hpp"
#include "SDK/UI/Hooks/KeyGateHook.hpp"

#include <atomic>
#include <cstring>

namespace mc::mousehook {
namespace {
// 0.15.10 mouse queue, called at 0x6BCDAA with seven arguments.
constexpr uintptr_t kFeed = 0x780AF0;
using Feed = void(__fastcall*)(void*, unsigned char, signed char, short, short, short, short);
Feed original = nullptr;
std::atomic<int> pendingX{}, pendingY{};

void __fastcall feed(void* self, unsigned char action, signed char data,
                     short x, short y, short dx, short dy)
{
    if (keygate::panelOpen() && reinterpret_cast<uintptr_t>(self) == mem::resolve(0xFDD470))
    {
        if (action == 0)
        {
            pendingX.fetch_add(dx, std::memory_order_relaxed);
            pendingY.fetch_add(dy, std::memory_order_relaxed);
            return;
        }
        if (action == 4)
        {
            if (data) wheel::addGameDelta(data > 0 ? 120 : -120);
            return;
        }
        // Allow releases of buttons already held when opening chat.
        if (action <= 3 && data != 0)
            return;
    }
    original(self, action, data, x, y, dx, dy);
}
}

void consumeMotion(int& dx, int& dy)
{
    const int x = pendingX.exchange(0), y = pendingY.exchange(0);
    if (!dx && !dy && keygate::panelOpen())
    {
        dx = x;
        dy = y;
    }
}

bool install()
{
    if (original)
        return true;
    constexpr unsigned char signature[] = {0x4C,0x8B,0xDC,0x49,0x89,0x5B,0x18,0x66,0x45,0x89,0x4B,0x20};
    unsigned char actual[sizeof(signature)]{};
    const auto addr = mem::resolve(kFeed);
    if (!mem::rawRead(actual, addr, sizeof(actual)) ||
        std::memcmp(actual, signature, sizeof(actual)) ||
        !hook::create(reinterpret_cast<void*>(addr), reinterpret_cast<void*>(&feed),
                      reinterpret_cast<void**>(&original)))
    {
        original = nullptr;
        MC_LOG_ERROR("[MouseHook] native chat pointer fallback unavailable");
        return false;
    }
    MC_LOG("[MouseHook] native chat pointer fallback installed");
    return true;
}

void uninstall()
{
    if (original)
        hook::remove(reinterpret_cast<void*>(mem::resolve(kFeed)));
    original = nullptr;
}
}
