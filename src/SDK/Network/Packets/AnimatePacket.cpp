#include "AnimatePacket.hpp"

#include "Framework/Memory.hpp"
#include "SDK/Network/Packets/PacketSender.hpp"

#include <cstddef>

namespace mc::packets {

namespace {

struct AnimateSwingData
{
    uintptr_t vtable;
    uint32_t type;
    uint32_t field;
    uint64_t runtimeId;
    uint8_t action;
    uint8_t padding[3];
    uint32_t data;
};
static_assert(sizeof(AnimateSwingData) == 0x20);
static_assert(offsetof(AnimateSwingData, runtimeId) == 0x10);
static_assert(offsetof(AnimateSwingData, action) == 0x18);

} // namespace

bool AnimatePacket::sendSwing(uintptr_t sender, uint64_t runtimeId)
{
    if (!sender || !runtimeId || runtimeId == UINT64_MAX)
        return false;

    AnimateSwingData packet{};
    packet.vtable = mem::resolve(VTableRva);
    if (!packet.vtable)
        return false;
    packet.type = 2;
    packet.field = 1;
    packet.runtimeId = runtimeId;
    packet.action = 1; // Native ActorSwing action.
    return PacketSender::send(sender, &packet);
}

} // namespace mc::packets
