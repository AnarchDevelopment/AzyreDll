#pragma once

#include "Framework/Memory.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Engine/VTable/VTables.hpp"

namespace mc {

class MoveInputHandler
{
public:
    MoveInputHandler() = default;
    explicit MoveInputHandler(uintptr_t a) : addr(a) {}

    bool valid() const
    {
        if (!addr || !mem::isReadable(addr, sizeof(uintptr_t)))
            return false;
        return mem::read<uintptr_t>(addr) == mem::resolve(vt::MoveInputHandler);
    }
    uintptr_t address() const { return addr; }

    uintptr_t innerAddr() const { return mem::read<uintptr_t>(addr + off::input::InnerHandler); }

    int clickCooldown() const
    {
        uintptr_t inner = innerAddr();
        if (!inner || !mem::isReadable(inner + off::input::InnerClickCooldown, sizeof(int)))
            return -1;
        return mem::read<int>(inner + off::input::InnerClickCooldown);
    }

    void setClickCooldown(int ms)
    {
        uintptr_t inner = innerAddr();
        if (inner && mem::isReadable(inner + off::input::InnerClickCooldown, sizeof(int)))
            mem::write<int>(inner + off::input::InnerClickCooldown, ms);
    }

    void resetClickCounter()
    {
        uintptr_t inner = innerAddr();
        if (inner && mem::isReadable(inner + off::input::InnerClickCounter, sizeof(int)))
            mem::write<int>(inner + off::input::InnerClickCounter, 0);
    }

    void click();
    void clickFast();

    // Rotate the computed local movement vector while preserving the player's
    // world-space travel direction during FreeLook.
    static bool installMovementYawHook();
    static void setMovementYawOffset(float cameraMinusBodyYaw);
    static void uninstallMovementYawHook();

    // NoSlow scales the native movement vector after MoveInputHandler has
    // computed it. A value of 1 disables the adjustment.
    static bool installNoSlowHook();
    static void setNoSlowMovementMultiplier(float multiplier);
    static void uninstallNoSlowHook();

    // OmniSprint consumes the native sprint result after the input update has
    // evaluated its forward-direction gate.
    static bool installOmniSprintHook();
    static void setOmniSprintEnabled(bool enabled);
    static void uninstallOmniSprintHook();

private:
    uintptr_t addr = 0;
};

}
