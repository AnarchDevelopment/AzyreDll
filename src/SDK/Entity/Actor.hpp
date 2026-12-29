#pragma once

#include "Framework/Memory.hpp"
#include "Framework/Math.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "SDK/Engine/VTable/VTables.hpp"
#include "SDK/Network/Packets/AnimatePacket.hpp"
#include "SDK/Network/Packets/PacketSender.hpp"

#include <cmath>
#include <array>
#include <excpt.h>
#include <string>

namespace mc {

class Actor
{
public:
    Actor() = default;
    explicit Actor(uintptr_t a) : addr(a) {}

    bool valid() const
    {
        if (!addr || !mem::isReadable(addr, sizeof(uintptr_t)))
            return false;
        uintptr_t v = mem::read<uintptr_t>(addr);
        if (v != mem::resolve(vt::LocalPlayer) &&
            v != mem::resolve(vt::RemotePlayer) &&
            v != mem::resolve(vt::ServerPlayer))
            return false;
        float x = mem::read<float>(addr + off::player::PosX);
        float y = mem::read<float>(addr + off::player::PosY);
        float z = mem::read<float>(addr + off::player::PosZ);
        return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
    }

    uintptr_t address() const { return addr; }
    uintptr_t vtable() const { return mem::read<uintptr_t>(addr); }
    uint64_t runtimeId() const
    {
        uint64_t id = 0;
        if (addr)
            mem::rawRead(&id, addr + off::player::RuntimeID, sizeof(id));
        return id;
    }

    // Accessors confirmed from the active build's player renderer and armor
    // equipment packet paths. These virtuals return ItemStack objects owned by
    // the actor; they also work for remote players where InventoryPtr is not a
    // valid source for equipment.
    uintptr_t heldItemStackAddr() const
    {
        return equipmentStack(0x520, -1);
    }

    uintptr_t armorStackAddr(int slot) const
    {
        // 0=head, 1=torso, 2=legs, 3=feet (confirmed in sub_14041B760).
        if (slot < 0 || slot > 3)
            return 0;
        return equipmentStack(0x5F0, slot);
    }

    Vec3 pos() const
    {
        return {
            mem::read<float>(addr + off::player::PosX),
            mem::read<float>(addr + off::player::PosY),
            mem::read<float>(addr + off::player::PosZ),
        };
    }

    // Posicion REAL del actor (mPosition, +0xC): la que escribe Actor::setPos.
    // pos() devuelve la esquina MIN del AABB (+0xB4) — util para ESP pero no
    // para logica de movimiento.
    Vec3 posExact() const
    {
        return {
            mem::read<float>(addr + off::player::PosTrueX),
            mem::read<float>(addr + off::player::PosTrueY),
            mem::read<float>(addr + off::player::PosTrueZ),
        };
    }

    void setPos(const Vec3& v)
    {
        mem::write<float>(addr + off::player::PosX, v.x);
        mem::write<float>(addr + off::player::PosY, v.y);
        mem::write<float>(addr + off::player::PosZ, v.z);
    }

    float pitch() const { return mem::read<float>(addr + off::player::Pitch); }
    void setPitch(float v) { mem::write<float>(addr + off::player::Pitch, v); }

    float yaw() const { return mem::read<float>(addr + off::player::Yaw); }
    void setYaw(float v) { mem::write<float>(addr + off::player::Yaw, v); }

    Vec3 velocity() const
    {
        return {
            mem::read<float>(addr + off::player::VelocityX),
            mem::read<float>(addr + off::player::VelocityY),
            mem::read<float>(addr + off::player::VelocityZ),
        };
    }

    void setVelocity(const Vec3& v)
    {
        mem::write<float>(addr + off::player::VelocityX, v.x);
        mem::write<float>(addr + off::player::VelocityY, v.y);
        mem::write<float>(addr + off::player::VelocityZ, v.z);
    }

    void setVelocityXZ(const Vec3& v)
    {
        mem::write<float>(addr + off::player::VelocityX, v.x);
        mem::write<float>(addr + off::player::VelocityZ, v.z);
    }

    void zeroVelocity()
    {
        setVelocity({});
    }

    // Starts the native consumable-use state from an ItemStack copy. The
    // native routine destroys the temporary stack itself, so the source stack
    // owned by the inventory is never passed directly to it.
    bool startUsingItem(uintptr_t stackAddress, int duration) const
    {
        if (!addr || !stackAddress || duration <= 0)
            return false;

        const uintptr_t copyAddress = mem::resolve(off::fn::ItemStackCopy);
        const uintptr_t startAddress = mem::resolve(off::fn::ActorStartUsingItem);
        if (!copyAddress || !startAddress)
            return false;

        alignas(16) unsigned char stackCopy[0x28] = {};
        bool copied = false;
        __try
        {
            using ItemStackCopyFn = void*(__fastcall*)(void*, void*);
            copied = reinterpret_cast<ItemStackCopyFn>(copyAddress)(
                         stackCopy, reinterpret_cast<void*>(stackAddress)) == stackCopy;
            if (!copied)
                return false;

            using StartUsingItemFn = void(__fastcall*)(void*, void*, int);
            reinterpret_cast<StartUsingItemFn>(startAddress)(
                reinterpret_cast<void*>(addr), stackCopy, duration);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }

        return mem::isReadable(addr + off::player::TicksUsingItem, sizeof(int)) &&
               mem::read<int>(addr + off::player::TicksUsingItem) > 0;
    }

    std::string name() const
    {
        uintptr_t nameAddr = addr + off::player::Name;
        char raw[64] = {};
        size_t strLen = 0;
        size_t strCap = 0;
        mem::rawRead(&strLen, nameAddr + 16, sizeof(strLen));
        mem::rawRead(&strCap, nameAddr + 24, sizeof(strCap));

        bool ok = false;
        if (strCap < 16 && strLen < 16)
        {
            size_t n = strLen > 0 ? strLen : 15;
            if (n > 63)
                n = 63;
            ok = mem::rawRead(raw, nameAddr, n);
        }
        else
        {
            uintptr_t heapPtr = 0;
            if (mem::rawRead(&heapPtr, nameAddr, sizeof(heapPtr)) && heapPtr > 0x10000)
            {
                size_t n = strLen;
                if (n == 0 || n > 60)
                    n = 60;
                ok = mem::rawRead(raw, heapPtr, n);
            }
        }
        if (!ok)
            mem::rawRead(raw, nameAddr, 15);
        raw[63] = '\0';

        std::string out;
        out.reserve(24);
        for (size_t i = 0; i < 63 && raw[i] != '\0'; ++i)
        {
            unsigned char c = (unsigned char)raw[i];
            if (c == 0xA7)
            {
                if (i + 1 < 63)
                    ++i;
                continue;
            }
            if (c == 0x0D || c == 0x0A)
                break;
            if (c < 32 || c > 126)
                continue;
            out.push_back((char)c);
        }
        return out;
    }

    bool onGround() const { return mem::read<uint8_t>(addr + off::player::OnGround) != 0; }
    void setOnGround(bool v) { mem::write<uint8_t>(addr + off::player::OnGround, v ? 1 : 0); }

    // Native CameraBuildView uses this virtual predicate for the crouched
    // camera branch. Keep the call guarded because the actor can disappear
    // between the render and Present hooks.
    bool isSneakingNative() const
    {
        if (!addr || !mem::isReadable(addr, sizeof(uintptr_t)))
            return false;

        const uintptr_t table = mem::read<uintptr_t>(addr);
        const uintptr_t slot = table + off::player::IsSneakingVtableOffset;
        if (!table || !mem::isReadable(slot, sizeof(uintptr_t)))
            return false;

        using IsSneakingFn = bool(__fastcall*)(uintptr_t);
        const IsSneakingFn fn = mem::read<IsSneakingFn>(slot);
        if (!fn || !mem::isReadable(reinterpret_cast<uintptr_t>(fn), 1))
            return false;

        bool result = false;
        __try
        {
            result = fn(addr);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            result = false;
        }
        return result;
    }

    bool isHurt() const { return mem::read<uint8_t>(addr + off::player::IsHurt) != 0; }
    int hurtTime() const { return (int)mem::read<uint8_t>(addr + off::player::HurtTime); }

    uintptr_t levelAddr() const { return mem::read<uintptr_t>(addr + off::player::LevelPtr); }

    bool isLocal() const
    {
        return valid() && vtable() == mem::resolve(vt::LocalPlayer);
    }

    bool isRemotePlayer() const
    {
        if (!valid())
            return false;
        const uintptr_t table = vtable();
        return table == mem::resolve(vt::RemotePlayer) ||
               table == mem::resolve(vt::ServerPlayer);
    }

    Vec3 eyePos() const
    {
        Vec3 p = pos();
        p.y += off::gameconst::EyeHeight;
        return p;
    }

    Vec3 headPos() const
    {
        Vec3 p = pos();
        p.y += off::gameconst::PlayerHeight;
        return p;
    }

    float height() const
    {
        float h = 0.0f;
        if (mem::rawRead(&h, addr + off::player::Height, sizeof(h)) && h >= 0.1f && h <= 2.5f)
            return h;
        return off::gameconst::PlayerHeight;
    }

    int health() const
    {
        const float hp = currentHealth();
        return std::isfinite(hp) && hp >= 0.0f
            ? static_cast<int>(std::lround(hp))
            : 0;
    }

    float maxHealth() const
    {
        if (!valid())
            return -1.0f;

        using GetAttributeFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t);
        const uintptr_t getterAddress = vtable() +
            off::attribute::ActorAttributeGetterVtableOffset;
        const uintptr_t attributeDefinition = mem::resolve(
            off::attribute::GenericHealth);
        if (!mem::isReadable(getterAddress, sizeof(GetAttributeFn)) ||
            !mem::isReadable(attributeDefinition, sizeof(uintptr_t)))
            return -1.0f;

        const GetAttributeFn getAttribute = mem::read<GetAttributeFn>(getterAddress);
        if (!getAttribute ||
            !mem::isReadable(reinterpret_cast<uintptr_t>(getAttribute), 1))
            return -1.0f;

        uintptr_t attributeInstance = 0;
        __try
        {
            attributeInstance = getAttribute(addr, attributeDefinition);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1.0f;
        }

        float value = -1.0f;
        const uintptr_t valueAddress = attributeInstance +
            off::attribute::InstanceCurrentMaxValue;
        if (!attributeInstance ||
            !mem::rawRead(&value, valueAddress, sizeof(value)) ||
            !std::isfinite(value) || value < 0.0f || value > 2048.0f)
            return -1.0f;
        return value;
    }

    float cachedHealth() const
    {
        if (!addr || !mem::isReadable(addr + off::player::Health, sizeof(int)))
            return -1.0f;
        int value = 0;
        if (!mem::rawRead(&value, addr + off::player::Health, sizeof(value)) ||
            value < 0 || value > 40)
            return -1.0f;
        return static_cast<float>(value);
    }

    float currentHealth() const
    {
        if (!valid())
            return -1.0f;

        using GetAttributeFn = uintptr_t(__fastcall*)(uintptr_t, uintptr_t);
        const uintptr_t tableAddress = this->vtable();
        const uintptr_t getterAddress = tableAddress +
            off::attribute::ActorAttributeGetterVtableOffset;
        const uintptr_t attributeDefinition = mem::resolve(
            off::attribute::GenericHealth);
        if (!mem::isReadable(getterAddress, sizeof(GetAttributeFn)) ||
            !mem::isReadable(attributeDefinition, sizeof(uintptr_t)))
            return -1.0f;

        const GetAttributeFn getAttribute = mem::read<GetAttributeFn>(getterAddress);
        if (!getAttribute ||
            !mem::isReadable(reinterpret_cast<uintptr_t>(getAttribute), 1))
            return -1.0f;

        uintptr_t attributeInstance = 0;
        __try
        {
            attributeInstance = getAttribute(addr, attributeDefinition);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return -1.0f;
        }

        float value = -1.0f;
        const uintptr_t valueAddress = attributeInstance +
            off::attribute::InstanceCurrentValue;
        if (!attributeInstance ||
            !mem::rawRead(&value, valueAddress, sizeof(value)) ||
            !std::isfinite(value) || value < 0.0f || value > 2048.0f)
            return -1.0f;
        return value;
    }

    bool skinRgba(std::array<uint8_t, off::skin::PixelBytes>& pixels) const
    {
        if (!valid())
            return false;

        uintptr_t skinInfo = 0;
        uintptr_t skinVtable = 0;
        if (!mem::rawRead(&skinInfo, addr + off::player::SkinInfo, sizeof(skinInfo)) ||
            !skinInfo ||
            !mem::rawRead(&skinVtable, skinInfo, sizeof(skinVtable)))
            return false;

        uintptr_t pixelsBegin = 0;
        uintptr_t pixelsEnd = 0;
        if (skinVtable == mem::resolve(vt::ServerSkinInfoData))
        {
            if (!mem::rawRead(&pixelsBegin, skinInfo + off::skin::ServerPixelsBegin,
                              sizeof(pixelsBegin)) ||
                !mem::rawRead(&pixelsEnd, skinInfo + off::skin::ServerPixelsEnd,
                              sizeof(pixelsEnd)))
                return false;
        }
        else if (skinVtable == mem::resolve(vt::ClientSkinInfoData))
        {
            uintptr_t image = 0;
            if (!mem::rawRead(&image, skinInfo + off::skin::ClientImage, sizeof(image)) ||
                !image ||
                !mem::rawRead(&pixelsBegin, image + off::skin::ImagePixelsBegin,
                              sizeof(pixelsBegin)) ||
                !mem::rawRead(&pixelsEnd, image + off::skin::ImagePixelsEnd,
                              sizeof(pixelsEnd)))
                return false;
        }
        else
            return false;

        if (!pixelsBegin || pixelsEnd < pixelsBegin ||
            pixelsEnd - pixelsBegin != pixels.size() ||
            !mem::isReadable(pixelsBegin, pixels.size()))
            return false;

        return mem::rawRead(pixels.data(), pixelsBegin, pixels.size());
    }

    bool swing() const
    {
        if (!valid())
            return false;

        const uintptr_t fn = mem::resolve(off::fn::ActorSwing);
        if (!fn)
            return false;

        __try
        {
            reinterpret_cast<void(__fastcall*)(void*)>(fn)(
                reinterpret_cast<void*>(addr));
            return true;
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            return false;
        }
    }

    // Match the swing event cadence to the attack APS without changing native
    // animation duration. While the local arm is still in its vanilla swing
    // window, emit only the AnimatePacket; otherwise use ActorSwing, which
    // advances the local arm and emits that same event.
    bool swingAtCadence() const
    {
        if (!valid())
            return false;

        int duration = 6;
        const uintptr_t durationFn = mem::resolve(off::fn::ActorGetSwingDuration);
        if (durationFn)
        {
            __try
            {
                using GetDurationFn = int(__fastcall*)(void*);
                duration = reinterpret_cast<GetDurationFn>(durationFn)(
                    reinterpret_cast<void*>(addr));
            }
            __except (EXCEPTION_EXECUTE_HANDLER)
            {
                duration = 6;
            }
        }
        duration = duration > 0 ? duration : 1;

        const bool swinging = mem::read<uint8_t>(addr + off::player::IsSwinging) != 0;
        const int swingTime = mem::read<int>(addr + off::player::SwingTime);
        if (!swinging || swingTime < 0 || swingTime >= duration / 2)
            return swing();

        const uintptr_t sender = mem::read<uintptr_t>(addr + off::player::PacketSender);
        return packets::AnimatePacket::sendSwing(sender, runtimeId());
    }

protected:
    uintptr_t addr = 0;

private:
    uintptr_t equipmentStack(uintptr_t vtableOffset, int slot) const
    {
        if (!valid())
            return 0;
        const uintptr_t table = vtable();
        const uintptr_t entry = table + vtableOffset;
        if (!mem::isReadable(entry, sizeof(uintptr_t)))
            return 0;

        const uintptr_t getter = mem::read<uintptr_t>(entry);
        if (!getter || !mem::isReadable(getter, 1))
            return 0;

        uintptr_t result = 0;
        __try
        {
            if (vtableOffset == 0x520)
            {
                using HeldGetter = uintptr_t(__fastcall*)(uintptr_t);
                result = reinterpret_cast<HeldGetter>(getter)(addr);
            }
            else
            {
                using ArmorGetter = uintptr_t(__fastcall*)(uintptr_t, int);
                result = reinterpret_cast<ArmorGetter>(getter)(addr, slot);
            }
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
            result = 0;
        }
        return result && mem::isReadable(result, 0x20) ? result : 0;
    }
};

}
