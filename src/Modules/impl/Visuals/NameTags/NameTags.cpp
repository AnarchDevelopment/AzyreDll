#include "NameTags.hpp"
#include "GUI/Widgets.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Framework/Math.hpp"
#include "Render/DX11.hpp"
#include "Render/ItemIcons.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"
#include "SDK/Client/Camera.hpp"
#include "Features/Friends.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Engine/Memory/FunctionRvas.hpp"
#include "SDK/Gameplay/Effects.hpp"
#include "SDK/Inventory/ItemInstance/ItemInstance.hpp"
#include "Features/Smoothing.hpp"

#include <atomic>
#include <cstdio>
#include <unordered_map>
#include <string>
#include <vector>
#include <windows.h>

namespace mc {

namespace {

using NativeNameTagRenderFn = uintptr_t(__fastcall*)(void*, uintptr_t, void*,
                                                      uintptr_t, float*);
NativeNameTagRenderFn g_nativeNameTagRender = nullptr;
void* g_nativeNameTagTarget = nullptr;
std::atomic_bool g_hideNativeNameTags{false};

struct EnchantmentCacheEntry
{
    uintptr_t extraData = 0;
    int itemId = -1;
    ULONGLONG updatedAt = 0;
    std::string text;
};
std::unordered_map<uintptr_t, EnchantmentCacheEntry> g_enchantmentCache;

uintptr_t __fastcall hideNativeNameTag(void* renderer, uintptr_t context,
                                       void* element, uintptr_t state,
                                       float* bounds)
{
    if (g_hideNativeNameTags.load(std::memory_order_relaxed) &&
        Game::get().localFound())
        return 0;

    return g_nativeNameTagRender
        ? g_nativeNameTagRender(renderer, context, element, state, bounds)
        : 0;
}

bool ensureNativeNameTagHook()
{
    if (g_nativeNameTagTarget)
        return true;

    g_nativeNameTagTarget = reinterpret_cast<void*>(
        mem::resolve(off::fn::NameTagRendererRender));
    if (!g_nativeNameTagTarget ||
        !hook::create(g_nativeNameTagTarget,
                      reinterpret_cast<void*>(&hideNativeNameTag),
                      reinterpret_cast<void**>(&g_nativeNameTagRender)))
    {
        MC_LOG_ERROR("[NameTags] Could not hook native NameTagRenderer");
        g_nativeNameTagTarget = nullptr;
        g_nativeNameTagRender = nullptr;
        return false;
    }

    MC_LOG("[NameTags] Hooked native NameTagRenderer at %p",
           g_nativeNameTagTarget);
    return true;
}

const std::string& cachedEnchantments(const ItemInstance& item)
{
    static const std::string kEmpty;
    if (!item.valid())
        return kEmpty;

    const ULONGLONG now = GetTickCount64();
    const uintptr_t address = item.address();
    const uintptr_t extraData = mem::read<uintptr_t>(address + 8);
    const int id = item.itemId();
    EnchantmentCacheEntry& entry = g_enchantmentCache[address];
    const bool changed = entry.extraData != extraData || entry.itemId != id;
    if (changed || now - entry.updatedAt >= 500)
    {
        entry.extraData = extraData;
        entry.itemId = id;
        entry.updatedAt = now;
        entry.text = item.enchantmentsText();
    }

    if (g_enchantmentCache.size() > 512)
    {
        for (auto it = g_enchantmentCache.begin(); it != g_enchantmentCache.end();)
        {
            if (now - it->second.updatedAt > 30000)
                it = g_enchantmentCache.erase(it);
            else
                ++it;
        }
    }
    return entry.text;
}

struct EquippedIcon
{
    int itemId = -1;
    int metadata = 0;
    void* texture = nullptr;
    std::string enchantments;
};

void appendEquipmentIcon(std::vector<EquippedIcon>& items, uintptr_t stack,
                         bool showEnchantments)
{
    const ItemInstance item(stack);
    if (!item.valid())
        return;

    const int id = item.itemId();
    if (id < 0)
        return;

    EquippedIcon equipped;
    equipped.itemId = id;
    equipped.metadata = item.metadata();
    equipped.texture = itemicons::srv(equipped.itemId, equipped.metadata);
    if (!equipped.texture)
        return;
    if (showEnchantments)
        equipped.enchantments = cachedEnchantments(item);
    items.push_back(std::move(equipped));
}

const char* effectRoman(int level)
{
    static constexpr const char* kRoman[] = {
        "", "I", "II", "III", "IV", "V", "VI", "VII", "VIII", "IX", "X"};
    if (level < 1)
        return "";
    if (level > 10)
        return "X";
    return kRoman[level];
}

void drawActorEffects(ImDrawList* drawList, ImFont* font,
                      const Actor& actor, ImVec2 headScreen,
                      float fontSize, float screenWidth, float screenHeight)
{
    const std::vector<effects::Effect> active = effects::forActor(actor.address());
    if (active.empty())
        return;

    struct EffectRow
    {
        std::string name;
        std::string duration;
        float nameWidth = 0.0f;
        float durationWidth = 0.0f;
    };
    std::vector<EffectRow> rows;
    rows.reserve(active.size());
    const float textSize = std::max(9.0f, fontSize * 0.78f);
    float maxNameWidth = 0.0f;
    float maxDurationWidth = 0.0f;
    for (const effects::Effect& effect : active)
    {
        const char* baseName = effects::displayName(effect.id);
        if (!baseName)
            continue;

        EffectRow row;
        row.name = baseName;
        if (effect.amp > 0)
        {
            row.name += " ";
            row.name += effectRoman(effect.amp + 1);
        }
        if (effect.ticks >= 900000)
            row.duration = "inf";
        else
        {
            const int seconds = std::max(0, effect.ticks / 20);
            char time[20]{};
            std::snprintf(time, sizeof(time), "%d:%02d", seconds / 60, seconds % 60);
            row.duration = time;
        }
        row.nameWidth = font->CalcTextSizeA(
            textSize, FLT_MAX, 0.0f, row.name.c_str(), row.name.c_str() + row.name.size()).x;
        row.durationWidth = font->CalcTextSizeA(
            textSize, FLT_MAX, 0.0f, row.duration.c_str(),
            row.duration.c_str() + row.duration.size()).x;
        maxNameWidth = std::max(maxNameWidth, row.nameWidth);
        maxDurationWidth = std::max(maxDurationWidth, row.durationWidth);
        rows.push_back(std::move(row));
    }
    if (rows.empty())
        return;

    const float padX = 6.0f;
    const float padY = 4.0f;
    const float rowHeight = textSize + 4.0f;
    const float rowGap = 1.0f;
    const float panelWidth = padX * 2.0f + maxNameWidth + 10.0f + maxDurationWidth;
    const float rowCount = static_cast<float>(rows.size());
    const float panelHeight = padY * 2.0f + rowCount * rowHeight +
                              (rowCount - 1.0f) * rowGap;
    float panelX = headScreen.x + 24.0f;
    if (panelX + panelWidth > screenWidth - 4.0f)
        panelX = headScreen.x - 24.0f - panelWidth;
    const float panelY = std::clamp(headScreen.y - 3.0f, 4.0f,
                                    std::max(4.0f, screenHeight - panelHeight - 4.0f));
    const ImVec2 p0(panelX, panelY);
    const ImVec2 p1(panelX + panelWidth, panelY + panelHeight);

    widgets::SoftShadow(drawList, p0, p1, 4.0f, 28.0f, 10.0f);
    drawList->AddRectFilled(p0, p1, IM_COL32(8, 10, 12, 205), 4.0f);
    drawList->AddRect(p0, p1, IM_COL32(255, 255, 255, 22), 4.0f);

    float y = panelY + padY;
    for (const EffectRow& row : rows)
    {
        drawList->AddText(font, textSize, ImVec2(panelX + padX, y),
                          IM_COL32(238, 240, 244, 245), row.name.c_str());
        drawList->AddText(font, textSize,
                          ImVec2(panelX + panelWidth - padX - row.durationWidth, y),
                          IM_COL32(185, 190, 198, 240), row.duration.c_str());
        y += rowHeight + rowGap;
    }
}

} // namespace

NameTags::NameTags()
    : Module("NameTags", "Floating name tags with health over players", Category::Visuals, 0)
{
    markHasSettings();
}

void NameTags::onEnable()
{
    const bool hooked = ensureNativeNameTagHook();
    g_hideNativeNameTags.store(hideNative_ && hooked,
                               std::memory_order_relaxed);
}

void NameTags::onDisable()
{
    g_hideNativeNameTags.store(false, std::memory_order_relaxed);
}

void NameTags::onShutdown()
{
    g_hideNativeNameTags.store(false, std::memory_order_relaxed);
}

void NameTags::onRender()
{
    if (hideNative_)
    {
        const bool hooked = ensureNativeNameTagHook();
        g_hideNativeNameTags.store(hooked, std::memory_order_relaxed);
    }
    else
        g_hideNativeNameTags.store(false, std::memory_order_relaxed);

    Game& game = Game::get();
    if (!game.localFound())
        return;

    LocalPlayer local = game.localPlayer();
    ImGuiIO& io = ImGui::GetIO();
    float sw = io.DisplaySize.x;
    float sh = io.DisplaySize.y;
    if (sw <= 0.0f || sh <= 0.0f)
        return;

    CameraView cam = getCameraView(local, game.client());
    ImDrawList* d = ImGui::GetForegroundDrawList();
    ImFont* font = ImGui::GetFont();

    for (const Actor& other : game.remotePlayers())
    {
        if (!other.valid())
            continue;

        std::string name = other.name();
        bool hasName = !name.empty();
        if (!hasName)
            name = "Player";
        bool fr = hasName && friends::isFriend(name);

        // Ancla en el CENTRO horizontal (mPosition +0x0C) y pies (AABB +0xB4.y)
        // — mismo encuadre del ESP: anclar la esquina +0xB4 dejaba la etiqueta
        // medio bloque a un lado del modelo (el motor ancla el render en el
        // centro +0x0C).
        Vec3 anchor{other.posExact().x, other.pos().y, other.posExact().z};
        Vec3 feet = smooth_ ? smooth::entityPos(other.address(), anchor) : anchor;
        float dist = distance3D(cam.pos, {feet.x, feet.y + 1.0f, feet.z});
        if (dist > maxDistance_ || dist < 0.5f)
            continue;

        float ht = other.height();
        Vec3 head{feet.x, feet.y + ht + 0.40f, feet.z};
        Vec3 s;
        if (!cam.project(head, s))
            continue;
        if (s.x < -150.0f || s.x > sw + 150.0f || s.y < -80.0f || s.y > sh + 80.0f)
            continue;

        float fs = fontSize_;
        if (scaleDistance_)
        {
            fs = fontSize_ * clampf(9.0f / dist, 0.60f, 1.70f);
            if (fs < 9.0f)
                fs = 9.0f;
        }

        int hp = other.health();
        std::string label = name;
        if (showHealth_)
        {
            label += " [";
            label += std::to_string(hp);
            label += "]";
        }

        std::vector<EquippedIcon> equipment;
        if (showEquipment_)
        {
            equipment.reserve(5);
            if (showHeldItem_)
                appendEquipmentIcon(equipment, other.heldItemStackAddr(),
                                    showEnchantments_);
            if (showArmor_)
            {
                appendEquipmentIcon(equipment, other.armorStackAddr(0), showEnchantments_);
                appendEquipmentIcon(equipment, other.armorStackAddr(1), showEnchantments_);
                appendEquipmentIcon(equipment, other.armorStackAddr(2), showEnchantments_);
                appendEquipmentIcon(equipment, other.armorStackAddr(3), showEnchantments_);
            }
        }

        ImVec2 ts = font->CalcTextSizeA(fs, FLT_MAX, 0.0f,
                                        label.c_str(), label.c_str() + label.size());
        float padX = 6.0f;
        float padY = 4.0f;
        ImVec2 c(s.x, s.y);
        constexpr float iconSize = 18.0f;
        constexpr float iconGap = 2.0f;
        const float iconRowWidth = equipment.empty() ? 0.0f :
            static_cast<float>(equipment.size()) * iconSize +
            static_cast<float>(equipment.size() - 1) * iconGap;
        std::string enchantmentLabel;
        for (const EquippedIcon& item : equipment)
        {
            if (item.enchantments.empty())
                continue;
            if (!enchantmentLabel.empty())
                enchantmentLabel += "  ";
            enchantmentLabel += item.enchantments;
        }
        const float enchantmentFontSize = fs * 0.72f;
        ImVec2 enchantmentSize{};
        if (!enchantmentLabel.empty())
        {
            enchantmentSize = font->CalcTextSizeA(
                enchantmentFontSize, FLT_MAX, 0.0f,
                enchantmentLabel.c_str(),
                enchantmentLabel.c_str() + enchantmentLabel.size());
        }
        const float contentWidth = std::max({ts.x, iconRowWidth, enchantmentSize.x});
        const float topExtra = (equipment.empty() ? 0.0f : iconSize + 5.0f) +
                               (enchantmentLabel.empty() ? 0.0f : enchantmentSize.y + 2.0f);
        ImVec2 p0(c.x - contentWidth * 0.5f - padX,
                  c.y - ts.y * 0.5f - padY - topExtra);
        ImVec2 p1(c.x + ts.x * 0.5f + padX, c.y + ts.y * 0.5f + padY);
        p1.x = c.x + contentWidth * 0.5f + padX;

        // Fondo: blur del backdrop (mecanismo probado) o oscuro tradicional.
        // Siempre con glow negro estilo Fluent (como ArrayList y Watermark).
        widgets::SoftShadow(d, p0, p1, 4.0f, 34.0f, 14.0f);
        if (blur_)
            blur::requestFullRate();
        void* blurTexture = (blur_ && blur::wanted() && blur::ready()) ? blur::srv() : nullptr;
        if (blurTexture)
        {
            // Muestrear la sub-region del blur global para este rect.
            ImVec2 uv0(p0.x / sw, p0.y / sh);
            ImVec2 uv1(p1.x / sw, p1.y / sh);
            d->AddImageRounded(ImTextureRef(blurTexture),
                               p0, p1, uv0, uv1,
                               IM_COL32(255, 255, 255, 255), 4.0f);
            // Scrim ligero para legibilidad.
            d->AddRectFilled(p0, p1, IM_COL32(10, 14, 20, 70), 4.0f);
        }
        else
        {
            d->AddRectFilled(p0, p1, IM_COL32(8, 10, 12, 195), 4.0f);
        }
        if (fr)
            d->AddRectFilled(p0, ImVec2(p0.x + 3.0f, p1.y), friends::colorU32(), 4.0f);

        ImU32 col = fr ? friends::colorU32() : IM_COL32(240, 242, 245, 255);
        d->AddText(font, fs, ImVec2(c.x - ts.x * 0.5f, c.y - ts.y * 0.5f), col,
                   label.c_str(), label.c_str() + label.size());

        if (showActorEffects_)
            drawActorEffects(d, font, other, ImVec2(s.x, s.y), fs, sw, sh);

        if (!equipment.empty())
        {
            const float rowWidth = iconRowWidth;
            float iconX = c.x - rowWidth * 0.5f;
            const float iconY = p0.y + 4.0f;
            for (const EquippedIcon& item : equipment)
            {
                const ImVec2 iconMin(iconX, iconY);
                const ImVec2 iconMax(iconX + iconSize, iconY + iconSize);
                d->AddImage(ImTextureRef(item.texture), iconMin, iconMax);
                if (!item.enchantments.empty())
                    d->AddRect(iconMin, iconMax, IM_COL32(135, 95, 255, 170), 2.0f);
                iconX += iconSize + iconGap;
            }
        }

        if (!enchantmentLabel.empty())
        {
            const float enchantY = p0.y + 4.0f +
                (equipment.empty() ? 0.0f : iconSize + 4.0f);
            d->AddText(font, enchantmentFontSize,
                       ImVec2(c.x - enchantmentSize.x * 0.5f, enchantY),
                       IM_COL32(205, 190, 255, 235), enchantmentLabel.c_str());
        }

        if (showHealth_)
        {
            float barW = ts.x + padX * 2.0f - 4.0f;
            float hFrac = clampf((float)hp / 20.0f, 0.0f, 1.0f);
            ImVec2 b0(p0.x + 2.0f, p1.y + 2.0f);
            ImVec2 b1(p0.x + 2.0f + barW, p1.y + 5.0f);
            d->AddRectFilled(b0, b1, IM_COL32(0, 0, 0, 170), 2.0f);
            ImU32 hCol = IM_COL32((int)(255 * (1.0f - hFrac)), (int)(255 * hFrac), 40, 255);
            d->AddRectFilled(b0, ImVec2(b0.x + barW * hFrac, b1.y), hCol, 2.0f);
        }
    }
}

void NameTags::drawSettings()
{
    widgets::Checkbox("Health##nt", &showHealth_);
    widgets::Checkbox("Hide native name tags##nt", &hideNative_);
    widgets::Checkbox("Smooth##nt", &smooth_);
    widgets::Checkbox("Scale with distance##nt", &scaleDistance_);
    widgets::Checkbox("Blur background##nt", &blur_);
    widgets::Checkbox("Equipment##nt", &showEquipment_);
    if (showEquipment_)
    {
        widgets::Checkbox("Held item##nt", &showHeldItem_);
        widgets::Checkbox("Armor##nt", &showArmor_);
        widgets::Checkbox("Enchantments##nt", &showEnchantments_);
    }
    widgets::Checkbox("Actor effects##nt", &showActorEffects_);
    widgets::CSlider("Font size##nt", &fontSize_, 10.0f, 24.0f, "%.0f");
    widgets::CSlider("Max distance##nt", &maxDistance_, 8.0f, 128.0f, "%.0f");
}

MC_REGISTER_MODULE(NameTags);

}
