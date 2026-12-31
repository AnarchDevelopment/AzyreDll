#pragma once
#include <cstdint>
namespace mc::packets {
struct SetEntityMotionPacket
{
    static constexpr uintptr_t VTableRva = 0xE6A1A0;
    static constexpr int HandleSlot = 4;
    // 0x3943E0 reads a 64-bit ID after the common packet header.
    static constexpr uintptr_t RuntimeIdOffset = 0x10;
    static constexpr uintptr_t EntityIdOffset = RuntimeIdOffset;

    static constexpr bool targetsLocal(uint64_t recipient, uint64_t local)
    {
        return local != 0 && local != UINT64_MAX && recipient == local;
    }
    static constexpr uintptr_t VelocityXOffset = 0x18;
    static constexpr uintptr_t VelocityYOffset = 0x1C;
    static constexpr uintptr_t VelocityZOffset = 0x20;
};
}
