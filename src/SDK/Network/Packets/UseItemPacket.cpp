#include "UseItemPacket.hpp"

#include "Framework/Memory.hpp"
#include "SDK/Entity/LocalPlayer.hpp"
#include "SDK/Inventory/ItemInstance/ItemInstance.hpp"
#include "SDK/Network/Packets/PacketSender.hpp"

namespace mc::packets {

namespace {

void destroyItemStackCopy(uintptr_t stackAddress)
{
    uintptr_t owner = 0;
    if (!mem::rawRead(&owner, stackAddress + sizeof(uintptr_t), sizeof(owner)) ||
        !owner || !mem::isReadable(owner, sizeof(uintptr_t)))
        return;

    const uintptr_t ownerVtable = mem::read<uintptr_t>(owner);
    if (!ownerVtable || !mem::isReadable(ownerVtable, sizeof(uintptr_t)))
        return;

    const uintptr_t destroy = mem::read<uintptr_t>(ownerVtable);
    if (!destroy)
        return;

    __try
    {
        using DestroyFn = void(__fastcall*)(void*, int);
        reinterpret_cast<DestroyFn>(destroy)(reinterpret_cast<void*>(owner), 1);
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
    }
}

} // namespace

bool sendUseItem(const mc::LocalPlayer& player, const mc::ItemInstance& item,
                 int hotbarSlot)
{
    if (!player.isLocal() || !item.valid() || hotbarSlot < 0 || hotbarSlot > 8)
        return false;

    const uintptr_t ctorAddress = mem::resolve(UseItemPacket::CtorVariantRva);
    const uintptr_t packetVtable = mem::resolve(UseItemPacket::VTableRva);
    if (!ctorAddress || !packetVtable)
        return false;

    alignas(16) unsigned char packet[0x90] = {};
    bool built = false;
    __try
    {
        using CtorFn = void*(__fastcall*)(void*, void*, int);
        reinterpret_cast<CtorFn>(ctorAddress)(
            packet, reinterpret_cast<void*>(item.address()), hotbarSlot);
        built = mem::read<uintptr_t>(reinterpret_cast<uintptr_t>(packet)) ==
                packetVtable;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        built = false;
    }
    if (!built)
        return false;

    const bool sent = PacketSender::sendGameplay(packet);
    destroyItemStackCopy(reinterpret_cast<uintptr_t>(packet) +
                         UseItemPacket::ItemOffset);
    return sent;
}

} // namespace mc::packets
