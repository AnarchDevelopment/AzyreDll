#pragma once
#include <cstdint>

namespace mc::packets {
struct AnimatePacket
{
    static constexpr uintptr_t VTableRva = 0xE64498;
    static bool sendSwing(uintptr_t sender, uint64_t runtimeId);
};
}
