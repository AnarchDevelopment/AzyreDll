#include "ItemInstance.hpp"

#include "SDK/Engine/Memory/FunctionRvas.hpp"

#include <algorithm>
#include <array>
#include <cstring>

#include <excpt.h>

namespace mc {

int ItemInstance::itemId() const
{
    uintptr_t ip = item();
    if (!ip || !mem::isReadable(ip + off::item::LegacyId, sizeof(int16_t)))
        return -1;

    int result = -1;
    __try
    {
        result = static_cast<int>(mem::read<int16_t>(ip + off::item::LegacyId));
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        result = -1;
    }
    return result;
}

namespace {

// Keep SEH in a POD-only helper: the native calls parse the item's `ench`
// compound list into three vector fields, then format the result with the
// game's localization table.
bool buildLocalizedEnchantments(uintptr_t stack, void* model, void* text)
{
    using ExtractFn = void*(__fastcall*)(void*, void*);
    using FormatFn = void*(__fastcall*)(void*, void*);

    const uintptr_t extractAddress = mem::resolve(off::fn::ItemStackEnchantments);
    const uintptr_t formatAddress = mem::resolve(off::fn::FormatEnchantments);
    if (!stack || !extractAddress || !formatAddress)
        return false;

    bool ok = false;
    __try
    {
        reinterpret_cast<ExtractFn>(extractAddress)(
            reinterpret_cast<void*>(stack), model);
        // sub_140542070 writes a std::vector<std::string>, not a std::string.
        reinterpret_cast<FormatFn>(formatAddress)(model, text);
        ok = true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        ok = false;
    }
    return ok;
}

void releaseNativeEnchantments(void* model, void* strings)
{
    using VectorDtorFn = void(__fastcall*)(void*);
    using FreeFn = void(__fastcall*)(void*, size_t, size_t);
    using StringVectorDtorFn = void(__fastcall*)(void*, void*);

    auto* vectorFields = static_cast<uintptr_t*>(strings);
    const uintptr_t begin = vectorFields[0];
    const uintptr_t end = vectorFields[1];
    const uintptr_t capacity = vectorFields[2];
    if (begin && end >= begin && capacity >= end &&
        (end - begin) % 0x20 == 0 && (capacity - begin) % 0x20 == 0 &&
        (capacity - begin) / 0x20 <= 32 &&
        mem::isReadable(begin, static_cast<size_t>(end - begin)))
    {
        const uintptr_t dtorAddress = mem::resolve(
            off::fn::EnchantmentStringVectorDestructor);
        const uintptr_t freeAddress = mem::resolve(off::fn::StringBufferFree);
        __try
        {
            if (dtorAddress && end > begin)
                reinterpret_cast<StringVectorDtorFn>(dtorAddress)(
                    reinterpret_cast<void*>(begin), reinterpret_cast<void*>(end));
            if (freeAddress && capacity > begin)
                reinterpret_cast<FreeFn>(freeAddress)(
                    reinterpret_cast<void*>(begin),
                    static_cast<size_t>((capacity - begin) / 0x20), 0x20);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

    const uintptr_t vectorDtor = mem::resolve(off::fn::VectorPointerDestructor);
    if (vectorDtor)
    {
        auto dtor = reinterpret_cast<VectorDtorFn>(vectorDtor);
        auto* bytes = static_cast<unsigned char*>(model);
        __try
        {
            for (size_t i = 0; i < 3; ++i)
                dtor(bytes + 8 + i * 0x18);
        }
        __except (EXCEPTION_EXECUTE_HANDLER)
        {
        }
    }

}

} // namespace

std::string ItemInstance::enchantmentsText() const
{
    if (!valid())
        return {};

    alignas(16) std::array<unsigned char, 0x50> model{};
    alignas(16) std::array<unsigned char, 0x18> strings{};
    if (!buildLocalizedEnchantments(addr, model.data(), strings.data()))
    {
        releaseNativeEnchantments(model.data(), strings.data());
        return {};
    }

    std::string result;
    const uintptr_t begin = *reinterpret_cast<const uintptr_t*>(strings.data());
    const uintptr_t end = *reinterpret_cast<const uintptr_t*>(strings.data() + 8);
    const uintptr_t capacity = *reinterpret_cast<const uintptr_t*>(strings.data() + 16);
    if (begin && end >= begin && capacity >= end &&
        (end - begin) % 0x20 == 0 && (capacity - begin) % 0x20 == 0 &&
        (end - begin) / 0x20 <= 32)
    {
        const size_t count = static_cast<size_t>((end - begin) / 0x20);
        for (size_t i = 0; i < count; ++i)
        {
            const uintptr_t stringAddress = begin + i * 0x20;
            if (!mem::isReadable(stringAddress, 0x20))
                break;
            uint64_t length = 0;
            uint64_t stringCapacity = 0;
            std::memcpy(&length, reinterpret_cast<const void*>(stringAddress + 0x10),
                        sizeof(length));
            std::memcpy(&stringCapacity,
                        reinterpret_cast<const void*>(stringAddress + 0x18),
                        sizeof(stringCapacity));
            if (length == 0 || length > 256 || stringCapacity < length ||
                stringCapacity > 4096)
                continue;

            const char* chars = stringCapacity < 16
                ? reinterpret_cast<const char*>(stringAddress)
                : reinterpret_cast<const char*>(
                    *reinterpret_cast<const uintptr_t*>(stringAddress));
            if (!chars || !mem::isReadable(reinterpret_cast<uintptr_t>(chars),
                                           static_cast<size_t>(length)))
                continue;
            if (!result.empty())
                result += " ";
            result.append(chars, static_cast<size_t>(length));
        }
    }

    releaseNativeEnchantments(model.data(), strings.data());
    return result;
}

float ItemInstance::attackDamage() const
{
    // Tabla de dano base de PE 0.15 (compatible con la de Java 1.8): el server
    // aplica este valor al impactar, sin contar encantamientos ni armadura.
    switch (itemId())
    {
    case 267: return 6.0f; // iron_sword
    case 268: return 4.0f; // wooden_sword
    case 272: return 5.0f; // stone_sword
    case 276: return 7.0f; // diamond_sword
    case 283: return 4.0f; // golden_sword
    case 258: return 5.0f; // iron_axe
    case 271: return 3.0f; // wooden_axe
    case 275: return 4.0f; // stone_axe
    case 279: return 6.0f; // diamond_axe
    case 286: return 3.0f; // golden_axe
    case 257: return 4.0f; // iron_pickaxe
    case 270: return 2.0f; // wooden_pickaxe
    case 274: return 3.0f; // stone_pickaxe
    case 278: return 5.0f; // diamond_pickaxe
    case 285: return 2.0f; // golden_pickaxe
    case 256: return 4.5f; // iron_shovel
    case 269: return 2.5f; // wooden_shovel
    case 273: return 3.5f; // stone_shovel
    case 277: return 5.5f; // diamond_shovel
    case 284: return 2.5f; // golden_shovel
    default: return 1.0f; // puno / item sin dano melee
    }
}

}
