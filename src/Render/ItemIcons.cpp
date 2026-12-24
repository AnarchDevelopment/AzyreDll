#include "Render/ItemIcons.hpp"

#include "Framework/Log.hpp"
#include "Framework/stb_image.h"
#include "Render/DX11.hpp"

#include <d3d11.h>
#include <nlohmann/json.hpp>
#include <windows.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

namespace mc::itemicons {

namespace {

namespace fs = std::filesystem;
using json = nlohmann::json;
using ordered_json = nlohmann::ordered_json;

struct Sprite
{
    ID3D11ShaderResourceView* srv = nullptr;
    bool tried = false;
};

std::unordered_map<uint64_t, Sprite> g_sprites;
std::vector<fs::path> g_packRoots;
std::vector<std::string> g_blockTextureNames;
fs::file_time_type g_packListWriteTime{};
ULONGLONG g_lastPackCheck = 0;
bool g_rootsInitialized = false;

fs::path executableDirectory();

const char* textureName(int id, int metadata)
{
    switch (id)
    {
    case 256: return "iron_shovel";
    case 257: return "iron_pickaxe";
    case 258: return "iron_axe";
    case 259: return "flint_and_steel";
    case 260: return "apple";
    case 261: return "bow_standby";
    case 262: return "arrow";
    case 263: return metadata == 1 ? "charcoal" : "coal";
    case 264: return "diamond";
    case 265: return "iron_ingot";
    case 266: return "gold_ingot";
    case 267: return "iron_sword";
    case 268: return "wood_sword";
    case 269: return "wood_shovel";
    case 270: return "wood_pickaxe";
    case 271: return "wood_axe";
    case 272: return "stone_sword";
    case 273: return "stone_shovel";
    case 274: return "stone_pickaxe";
    case 275: return "stone_axe";
    case 276: return "diamond_sword";
    case 277: return "diamond_shovel";
    case 278: return "diamond_pickaxe";
    case 279: return "diamond_axe";
    case 280: return "stick";
    case 281: return "bowl";
    case 282: return "mushroom_stew";
    case 283: return "gold_sword";
    case 284: return "gold_shovel";
    case 285: return "gold_pickaxe";
    case 286: return "gold_axe";
    case 287: return "string";
    case 288: return "feather";
    case 289: return "gunpowder";
    case 290: return "wood_hoe";
    case 291: return "stone_hoe";
    case 292: return "iron_hoe";
    case 293: return "diamond_hoe";
    case 294: return "gold_hoe";
    case 295: return "seeds_wheat";
    case 296: return "wheat";
    case 297: return "bread";
    case 298: return "leather_helmet";
    case 299: return "leather_chestplate";
    case 300: return "leather_leggings";
    case 301: return "leather_boots";
    case 302: return "chainmail_helmet";
    case 303: return "chainmail_chestplate";
    case 304: return "chainmail_leggings";
    case 305: return "chainmail_boots";
    case 306: return "iron_helmet";
    case 307: return "iron_chestplate";
    case 308: return "iron_leggings";
    case 309: return "iron_boots";
    case 310: return "diamond_helmet";
    case 311: return "diamond_chestplate";
    case 312: return "diamond_leggings";
    case 313: return "diamond_boots";
    case 314: return "gold_helmet";
    case 315: return "gold_chestplate";
    case 316: return "gold_leggings";
    case 317: return "gold_boots";
    case 318: return "flint";
    case 319: return "porkchop_raw";
    case 320: return "porkchop_cooked";
    case 321: return "painting";
    case 322: return "apple_golden";
    case 323: return "sign";
    case 324: return "door_wood";
    case 325: return "bucket_empty";
    case 326: return "bucket_water";
    case 327: return "bucket_lava";
    case 328: return "minecart_normal";
    case 329: return "saddle";
    case 330: return "door_iron";
    case 331: return "redstone_dust";
    case 332: return "snowball";
    case 333: return "boat";
    case 334: return "leather";
    case 335: return "bucket_milk";
    case 336: return "clay_ball";
    case 337: return "brick";
    case 339: return "paper";
    case 340: return "book_normal";
    case 341: return "slimeball";
    case 342: return "minecart_chest";
    case 343: return "minecart_furnace";
    case 344: return "egg";
    case 345: return "compass_item";
    case 346: return "fishing_rod_uncast";
    case 347: return "clock_item";
    case 348: return "glowstone_dust";
    case 349: return "fish_raw";
    case 350: return "fish_cooked";
    case 352: return "bone";
    case 353: return "sugar";
    case 354: return "cake";
    case 355: return "bed";
    case 356: return "repeater";
    case 357: return "cookie";
    case 360: return "melon";
    case 359: return "shears";
    case 363: return "beef_raw";
    case 364: return "beef_cooked";
    case 365: return "chicken_raw";
    case 366: return "chicken_cooked";
    case 367: return "rotten_flesh";
    case 368: return "ender_pearl";
    case 369: return "blaze_rod";
    case 370: return "ghast_tear";
    case 371: return "gold_nugget";
    case 372: return "nether_wart";
    case 373: return "potion_bottle_drinkable";
    case 375: return "spider_eye";
    case 377: return "blaze_powder";
    case 378: return "magma_cream";
    case 379: return "brewing_stand";
    case 380: return "cauldron";
    case 381: return "ender_eye";
    case 382: return "melon_speckled";
    case 386: return "book_writable";
    case 387: return "book_written";
    case 388: return "emerald";
    case 389: return "item_frame";
    case 390: return "flower_pot";
    case 391: return "carrot";
    case 392: return "potato";
    case 393: return "potato_baked";
    case 394: return "potato_poisonous";
    case 396: return "carrot_golden";
    case 397: return "skull_steve";
    case 398: return "carrot_on_a_stick";
    case 399: return "nether_star";
    case 400: return "pumpkin_pie";
    case 401: return "fireworks";
    case 402: return "fireworks_charge";
    case 403: return "book_enchanted";
    case 404: return "comparator";
    case 405: return "netherbrick";
    case 406: return "quartz";
    case 407: return "minecart_hopper";
    case 408: return "minecart_tnt";
    case 409: return "prismarine_shard";
    case 410: return "prismarine_crystals";
    case 411: return "rabbit_raw";
    case 412: return "rabbit_cooked";
    case 413: return "rabbit_stew";
    case 414: return "rabbit_foot";
    case 415: return "rabbit_hide";
    case 417: return "iron_horse_armor";
    case 418: return "gold_horse_armor";
    case 419: return "diamond_horse_armor";
    case 420: return "lead";
    case 421: return "name_tag";
    default: return nullptr;
    }
}

std::string firstTextureName(const ordered_json& value)
{
    if (value.is_string())
        return value.get<std::string>();
    if (value.is_array())
        return value.empty() ? std::string{} : firstTextureName(value.front());
    if (value.is_object())
    {
        for (const char* face : {"side", "up", "north", "down"})
        {
            const auto found = value.find(face);
            if (found != value.end())
                return firstTextureName(*found);
        }
        return value.empty() ? std::string{} : firstTextureName(value.begin().value());
    }
    return {};
}

void loadBlockTextureNames()
{
    g_blockTextureNames.clear();
    const fs::path blocksPath = executableDirectory() /
        L"data" / L"resourcepacks" / L"vanilla" / L"blocks.json";
    std::ifstream input(blocksPath, std::ios::binary);
    if (!input)
        return;

    try
    {
        const ordered_json blocks = ordered_json::parse(input, nullptr, false, true);
        if (!blocks.is_object())
            return;

        for (auto it = blocks.begin(); it != blocks.end(); ++it)
        {
            std::string texture;
            if (it.value().is_object())
            {
                const auto carried = it.value().find("carried_textures");
                if (carried != it.value().end())
                    texture = firstTextureName(*carried);
                if (texture.empty())
                {
                    const auto regular = it.value().find("textures");
                    if (regular != it.value().end())
                        texture = firstTextureName(*regular);
                }
            }
            g_blockTextureNames.push_back(std::move(texture));
        }
    }
    catch (...)
    {
        g_blockTextureNames.clear();
    }
}

std::string blockTextureName(int id, int metadata)
{
    if (id < 0 || id > 255 || static_cast<size_t>(id) >= g_blockTextureNames.size())
        return {};

    // Legacy variant blocks share one block ID but have separate item PNGs.
    static constexpr const char* kWoodVariants[] = {
        "planks_oak", "planks_spruce", "planks_birch", "planks_jungle",
        "planks_acacia", "planks_big_oak"};
    static constexpr const char* kLogVariants[] = {
        "log_oak", "log_spruce", "log_birch", "log_jungle",
        "log_acacia", "log_big_oak"};
    static constexpr const char* kLeafVariants[] = {
        "leaves_oak", "leaves_spruce", "leaves_birch", "leaves_jungle",
        "leaves_acacia", "leaves_big_oak"};
    const int variant = std::clamp(metadata, 0, 5);
    if (id == 5)
        return kWoodVariants[variant];
    if (id == 17)
        return kLogVariants[variant];
    if (id == 18)
        return kLeafVariants[variant];
    if (id == 1)
    {
        static constexpr const char* kStoneVariants[] = {
            "stone", "granite", "granite_smooth", "diorite",
            "diorite_smooth", "andesite", "andesite_smooth"};
        return kStoneVariants[std::clamp(metadata, 0, 6)];
    }
    if (id == 24)
    {
        static constexpr const char* kSandstoneVariants[] = {
            "sandstone_normal", "sandstone_carved", "sandstone_smooth"};
        return kSandstoneVariants[std::clamp(metadata, 0, 2)];
    }
    return g_blockTextureNames[static_cast<size_t>(id)];
}

fs::path executableDirectory()
{
    std::array<wchar_t, 32768> path{};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(),
                                           static_cast<DWORD>(path.size()));
    if (!length || length >= path.size())
        return {};
    return fs::path(std::wstring(path.data(), length)).parent_path();
}

fs::path comMojangDirectory()
{
    const wchar_t* localAppData = _wgetenv(L"LOCALAPPDATA");
    if (!localAppData || !*localAppData)
        return {};
    return fs::path(localAppData) /
        L"Packages" / L"Microsoft.MinecraftUWP_8wekyb3d8bbwe" /
        L"LocalState" / L"games" / L"com.mojang";
}

std::string normalizedUuid(const json& value)
{
    if (!value.is_string())
        return {};
    std::string uuid = value.get<std::string>();
    std::transform(uuid.begin(), uuid.end(), uuid.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return uuid;
}

void findActivePackRoots(const fs::path& packsDirectory,
                         const std::vector<std::string>& activeIds,
                         std::vector<fs::path>& out)
{
    std::error_code ec;
    if (!fs::is_directory(packsDirectory, ec))
        return;

    std::unordered_map<std::string, fs::path> manifests;
    fs::directory_iterator it(
        packsDirectory, fs::directory_options::skip_permission_denied, ec);
    const fs::directory_iterator end;
    while (!ec && it != end)
    {
        if (it->is_directory(ec))
        {
            const fs::path manifestPath = it->path() / L"manifest.json";
            if (fs::is_regular_file(manifestPath, ec))
            {
                std::ifstream input(manifestPath, std::ios::binary);
                if (input)
                {
                    try
                    {
                        json manifest = json::parse(input, nullptr, false, true);
                        if (manifest.is_object() && manifest.contains("header") &&
                            manifest["header"].is_object())
                        {
                            const std::string uuid = normalizedUuid(
                                manifest["header"].value("uuid", json{}));
                            if (!uuid.empty())
                                manifests.emplace(uuid, it->path());
                        }
                    }
                    catch (...)
                    {
                    }
                }
            }
        }
        it.increment(ec);
    }

    for (const std::string& activeId : activeIds)
    {
        const auto found = manifests.find(activeId);
        if (found != manifests.end())
            out.push_back(found->second);
    }
}

fs::path packListPath()
{
    const fs::path comMojang = comMojangDirectory();
    return comMojang.empty() ? fs::path{} :
        comMojang / L"minecraftpe" / L"global_resource_packs.json";
}

void rebuildPackRoots()
{
    g_packRoots.clear();
    loadBlockTextureNames();
    const fs::path comMojang = comMojangDirectory();
    std::vector<std::string> activeIds;
    const fs::path packList = packListPath();
    if (!packList.empty())
    {
        std::ifstream input(packList, std::ios::binary);
        if (input)
        {
            try
            {
                const json list = json::parse(input, nullptr, false, true);
                if (list.is_array())
                {
                    for (const json& pack : list)
                    {
                        if (pack.is_object() && pack.contains("pack_id"))
                        {
                            std::string id = normalizedUuid(pack["pack_id"]);
                            if (!id.empty())
                                activeIds.push_back(std::move(id));
                        }
                    }
                }
            }
            catch (...)
            {
            }
        }
        std::error_code ec;
        if (fs::exists(packList, ec))
            g_packListWriteTime = fs::last_write_time(packList, ec);
        else
            g_packListWriteTime = {};
    }

    if (!comMojang.empty())
    {
        findActivePackRoots(comMojang / L"resource_packs", activeIds, g_packRoots);
        findActivePackRoots(comMojang / L"development_resource_packs",
                            activeIds, g_packRoots);
    }

    const fs::path vanilla = executableDirectory() /
        L"data" / L"resourcepacks" / L"vanilla";
    std::error_code ec;
    if (fs::is_directory(vanilla, ec))
        g_packRoots.push_back(vanilla);

    g_rootsInitialized = true;
}

void releaseSprites()
{
    for (auto& [key, sprite] : g_sprites)
    {
        (void)key;
        if (sprite.srv)
        {
            sprite.srv->Release();
            sprite.srv = nullptr;
        }
    }
    g_sprites.clear();
}

void refreshPackRootsIfChanged()
{
    const ULONGLONG now = GetTickCount64();
    if (g_rootsInitialized && now - g_lastPackCheck < 1500)
        return;
    g_lastPackCheck = now;

    const fs::path packList = packListPath();
    std::error_code ec;
    const fs::file_time_type writeTime = !packList.empty() &&
        fs::exists(packList, ec) ? fs::last_write_time(packList, ec) :
                                   fs::file_time_type{};
    if (!g_rootsInitialized || writeTime != g_packListWriteTime)
    {
        releaseSprites();
        rebuildPackRoots();
    }
}

fs::path findTexture(const std::string& name, bool blockTexture)
{
    if (name.empty())
        return {};
    const std::array<fs::path, 2> itemSuffixes = {
        fs::path(L"images") / L"items",
        fs::path(L"textures") / L"items",
    };
    const std::array<fs::path, 2> blockSuffixes = {
        fs::path(L"images") / L"blocks",
        fs::path(L"textures") / L"blocks",
    };

    std::error_code ec;
    for (const fs::path& root : g_packRoots)
    {
        const auto trySuffixes = [&](const auto& suffixes) -> fs::path
        {
            for (const fs::path& suffix : suffixes)
            {
                for (const char* extension : {".png", ".tga"})
                {
                    const fs::path candidate = root / suffix /
                        fs::path(name + extension);
                    if (fs::is_regular_file(candidate, ec))
                        return candidate;
                    ec.clear();
                }
            }
            return {};
        };
        const fs::path found = blockTexture ? trySuffixes(blockSuffixes)
                                            : trySuffixes(itemSuffixes);
        if (!found.empty())
            return found;
    }
    return {};
}

bool loadIcon(int id, int metadata, Sprite& sprite)
{
    ID3D11Device* device = static_cast<ID3D11Device*>(dx11::d3dDevice());
    if (!device)
        return false;

    const char* itemName = textureName(id, metadata);
    const bool isBlock = itemName == nullptr && id >= 0 && id <= 255;
    const std::string name = itemName ? itemName : blockTextureName(id, metadata);
    const fs::path path = findTexture(name, isBlock);
    if (path.empty())
    {
        sprite.tried = true;
        return false;
    }

    std::ifstream file(path, std::ios::binary);
    if (!file)
    {
        sprite.tried = true;
        return false;
    }
    std::vector<unsigned char> encoded(
        (std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
    if (encoded.empty() || encoded.size() > static_cast<size_t>(INT_MAX))
    {
        sprite.tried = true;
        return false;
    }

    int width = 0;
    int height = 0;
    int channels = 0;
    stbi_uc* pixels = stbi_load_from_memory(
        encoded.data(), static_cast<int>(encoded.size()),
        &width, &height, &channels, 4);
    (void)channels;
    if (!pixels || width <= 0 || height <= 0 || width > 2048 || height > 2048)
    {
        stbi_image_free(pixels);
        sprite.tried = true;
        return false;
    }

    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = static_cast<UINT>(width);
    desc.Height = static_cast<UINT>(height);
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.Usage = D3D11_USAGE_IMMUTABLE;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init{};
    init.pSysMem = pixels;
    init.SysMemPitch = static_cast<UINT>(width * 4);

    ID3D11Texture2D* texture = nullptr;
    const HRESULT textureHr = device->CreateTexture2D(&desc, &init, &texture);
    if (SUCCEEDED(textureHr) && texture)
    {
        const HRESULT viewHr = device->CreateShaderResourceView(
            texture, nullptr, &sprite.srv);
        texture->Release();
        if (FAILED(viewHr))
            sprite.srv = nullptr;
    }

    stbi_image_free(pixels);
    sprite.tried = true;
    if (sprite.srv)
        MC_LOG("[ItemIcons] loaded item %d from active pack: %ls",
               id, path.c_str());
    return sprite.srv != nullptr;
}

} // namespace

void* srv(int legacyItemId, int metadata)
{
    refreshPackRootsIfChanged();
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(legacyItemId)) << 32) |
                         static_cast<uint32_t>(metadata);
    if (!textureName(legacyItemId, metadata) &&
        (legacyItemId < 0 || legacyItemId > 255 ||
         static_cast<size_t>(legacyItemId) >= g_blockTextureNames.size()))
        return nullptr;

    Sprite& sprite = g_sprites[key];
    if (!sprite.tried)
        loadIcon(legacyItemId, metadata, sprite);
    return sprite.srv;
}

std::filesystem::path resourceFile(const std::filesystem::path& relativePath)
{
    if (relativePath.empty() || relativePath.is_absolute())
        return {};

    refreshPackRootsIfChanged();
    std::error_code ec;
    for (const fs::path& root : g_packRoots)
    {
        const fs::path candidate = root / relativePath;
        if (fs::is_regular_file(candidate, ec))
            return candidate;
        ec.clear();
    }

    // Some packaged Bedrock builds keep runtime assets beside the executable
    // under data/images instead of exposing them through the resource-pack tree.
    const fs::path executableAsset = executableDirectory() / relativePath;
    if (fs::is_regular_file(executableAsset, ec))
        return executableAsset;
    return {};
}

void unloadAll()
{
    releaseSprites();
    g_packRoots.clear();
    g_rootsInitialized = false;
    g_lastPackCheck = 0;
}

} // namespace mc::itemicons
