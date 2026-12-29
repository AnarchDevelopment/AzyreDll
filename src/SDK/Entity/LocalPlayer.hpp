#pragma once

#include "Framework/Memory.hpp"
#include "Framework/Math.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Entity/Actor.hpp"
#include "SDK/Inventory/Inventory.hpp"
#include "SDK/Inventory/ItemInstance/ItemInstance.hpp"

namespace mc {

class LocalPlayer : public Actor
{
public:
    LocalPlayer() = default;
    explicit LocalPlayer(uintptr_t a) : Actor(a) {}

    uintptr_t inventoryAddr() const { return mem::read<uintptr_t>(addr + off::player::InventoryPtr); }
    Inventory inventory() const { return Inventory(inventoryAddr()); }

    uintptr_t clientAddr() const { return mem::read<uintptr_t>(addr + off::player::MinecraftClientPtr); }
    uintptr_t moveInputAddr() const { return mem::read<uintptr_t>(addr + off::player::MoveInputPtr); }
    uintptr_t blockSourceAltAddr() const { return mem::read<uintptr_t>(addr + off::player::BlockSourceAlt); }

    int hotbarSlot() const { return mem::read<int>(addr + off::player::HotbarSlot); }
    void setHotbarSlot(int slot) { mem::write<int>(addr + off::player::HotbarSlot, slot); }

    bool leftClickFlag() const { return mem::read<uint8_t>(addr + off::player::LeftClickFlag) != 0; }
    void setLeftClickFlag(bool v) { mem::write<uint8_t>(addr + off::player::LeftClickFlag, v ? 1 : 0); }

    bool isUsingItem() const
    {
        if (!addr)
            return false;

        // The legacy offsets previously used as an item-use boolean were not
        // valid. The confirmed native elapsed-use counter is at +0xF78.
        return mem::read<int>(addr + off::player::TicksUsingItem) > 0;
    }

    int ticksUsingItem() const
    {
        if (!addr || !mem::isReadable(addr + off::player::TicksUsingItem,
                                      sizeof(int)))
            return 0;
        return mem::read<int>(addr + off::player::TicksUsingItem);
    }

    bool setTicksUsingItem(int ticks) const
    {
        if (!addr || !mem::isReadable(addr + off::player::TicksUsingItem,
                                      sizeof(int)))
            return false;
        return mem::rawWrite(addr + off::player::TicksUsingItem, &ticks,
                             sizeof(ticks));
    }

    uintptr_t heldItemAddr() const
    {
        Inventory inv = inventory();
        if (!inv.valid())
            return 0;
        return inv.hotbarItem(hotbarSlot());
    }

    ItemInstance heldItem() const { return ItemInstance(heldItemAddr()); }
};

}
