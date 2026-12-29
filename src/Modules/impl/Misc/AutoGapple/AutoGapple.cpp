#include "AutoGapple.hpp"

#include "Framework/Log.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Network/Packets/UseItemPacket.hpp"

#include <imgui.h>
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace mc {

namespace {

constexpr int kGoldenAppleId = 322;
constexpr int kNormalAppleMetadata = 0;
constexpr ULONGLONG kUseStartGraceMs = 250;
constexpr ULONGLONG kUseFallbackMs = 2500;
constexpr ULONGLONG kAttemptCooldownMs = 1000;

    int readUseDuration(const ItemInstance& item)
    {
        const uintptr_t itemAddress = item.item();
        if (!itemAddress ||
            !mem::isReadable(itemAddress + off::item::UseDuration, sizeof(int)))
            return 0;
        return mem::read<int>(itemAddress + off::item::UseDuration);
    }

} // namespace

AutoGapple::AutoGapple()
    : Module("AutoGapple",
             "Automatically uses a golden apple when health reaches the configured threshold",
             Category::Misc, 0)
{
    markHasSettings();
}

void AutoGapple::onEnable()
{
    clearOverride();
    nextAttempt_ = 0;
    status_ = "Waiting for health threshold";
}

void AutoGapple::onDisable()
{
    restoreServerSlot();
    clearOverride();
}

int AutoGapple::findAppleSlot() const
{
    const LocalPlayer player = Game::get().localPlayer();
    if (!player.isLocal())
        return -1;
    Inventory inventory = player.inventory();
    if (!inventory.valid())
        return -1;

    int enchantedSlot = -1;
    for (int slot = 0; slot < 9; ++slot)
    {
        const ItemInstance item(inventory.hotbarItem(slot));
        // ItemInstance::count() is not confirmed for this build. Do not use it
        // as an exclusion gate: stale/incorrect reads would hide valid apples.
        if (!item.valid() || item.itemId() != kGoldenAppleId)
            continue;

        const int metadata = item.metadata();
        if (metadata == kNormalAppleMetadata)
            return slot;
        // Metadata is a separate, unverified ItemStack field in this build.
        // With enchanted apples enabled, accept any non-normal variant as a
        // fallback rather than risking a false negative from that accessor.
        if (useEnchantedApples_ && metadata != kNormalAppleMetadata &&
            enchantedSlot < 0)
            enchantedSlot = slot;
    }
    return enchantedSlot;
}

void AutoGapple::restoreServerSlot()
{
    if (overrideSlot_ < 0 || originalUserSlot_ < 0 || originalUserSlot_ > 8)
        return;

    LocalPlayer player = Game::get().localPlayer();
    if (player.isLocal())
    {
        Inventory inventory = player.inventory();
        if (inventory.valid())
            inventory.setSelectedSlot(originalUserSlot_);
        player.setHotbarSlot(originalUserSlot_);
    }
}

void AutoGapple::clearOverride()
{
    overrideSlot_ = -1;
    originalUserSlot_ = -1;
    overrideStarted_ = 0;
    sawUseAnimation_ = false;
}

void AutoGapple::onTick()
{
    const ULONGLONG now = GetTickCount64();
    LocalPlayer player = Game::get().localPlayer();
    if (!player.isLocal())
    {
        status_ = "Waiting for local player";
        if (overrideSlot_ >= 0)
        {
            restoreServerSlot();
            clearOverride();
        }
        return;
    }

    Inventory inventory = player.inventory();
    if (!inventory.valid())
    {
        status_ = "Inventory unavailable";
        return;
    }

    if (overrideSlot_ >= 0)
    {
        const bool usingItem = player.isUsingItem();
        sawUseAnimation_ = sawUseAnimation_ || usingItem;
        const ULONGLONG elapsed = now - overrideStarted_;
        // Keep the apple selected for the entire native use cycle. Restoring
        // the visible slot immediately after GameMode::useItem makes the
        // actor tick see a different stack and cancel the consumption.
        const bool userChangedSlot = player.hotbarSlot() != overrideSlot_;
        const bool failedToStart = elapsed >= kUseStartGraceMs && !sawUseAnimation_;
        const bool useFinished = elapsed >= kUseStartGraceMs && sawUseAnimation_ && !usingItem;
        const bool timedOut = elapsed >= kUseFallbackMs;
        if (userChangedSlot)
        {
            clearOverride();
            nextAttempt_ = now + kAttemptCooldownMs;
            status_ = "Restored after hotbar change";
        }
        else if (failedToStart || useFinished || timedOut)
        {
            restoreServerSlot();
            clearOverride();
            nextAttempt_ = now + kAttemptCooldownMs;
            status_ = failedToStart ? "Use animation did not start; restored slot"
                    : timedOut ? "Use timed out; restored slot"
                               : "Use finished; restored slot";
        }
        else
            status_ = "Using golden apple...";
        return;
    }

    if (now < nextAttempt_)
    {
        status_ = "Retry cooldown";
        return;
    }
    if (player.isUsingItem())
    {
        status_ = "Player is already using an item";
        return;
    }

    const float health = player.currentHealth();
    if (health <= 0.0f)
    {
        status_ = "Health attribute unavailable";
        return;
    }
    if (health > healthThreshold_)
    {
        status_ = "Health is above threshold";
        return;
    }

    const int appleSlot = findAppleSlot();
    const int userSlot = player.hotbarSlot();
    if (appleSlot < 0)
    {
        status_ = "No golden apple detected in hotbar";
        return;
    }
    if (userSlot < 0 || userSlot > 8)
    {
        status_ = "Visible hotbar slot is invalid";
        return;
    }

    const ItemInstance apple(inventory.hotbarItem(appleSlot));
    if (!apple.valid())
    {
        status_ = "Golden apple stack is invalid";
        nextAttempt_ = now + kAttemptCooldownMs;
        return;
    }

    // GameMode::useItem reads Inventory::selectedSlot for its UseItemPacket.
    // Keep both native slot fields on the apple until the use cycle completes.
    inventory.setSelectedSlot(appleSlot);
    player.setHotbarSlot(appleSlot);

    overrideSlot_ = appleSlot;
    originalUserSlot_ = userSlot;
    overrideStarted_ = now;

    // The native return value reports whether the ItemStack changed, not
    // whether a use action started. Consumables decrement after their use
    // duration, so a false result is normal while a golden apple is being eaten.
    // Prefer the actor-owned selected stack: this is the exact object used by
    // the normal input path after the hotbar slot changes. Fall back to the
    // inventory stack only when the actor getter is unavailable.
    const uintptr_t activeStackAddress = player.heldItemStackAddr();
    const ItemInstance activeStack(activeStackAddress);
    const ItemInstance& useStack = activeStack.valid() ? activeStack : apple;
    const bool packetSent = packets::sendUseItem(player, useStack, appleSlot);
    const int duration = readUseDuration(useStack);
    const bool forced = player.startUsingItem(useStack.address(), duration);
    sawUseAnimation_ = forced || player.isUsingItem();
    MC_LOG("[AutoGapple] use packet sent=%d duration=%d started=%d ticks=%d "
           "stack=%p actorStack=%p",
           packetSent ? 1 : 0, duration, sawUseAnimation_ ? 1 : 0,
           player.ticksUsingItem(), reinterpret_cast<void*>(useStack.address()),
           reinterpret_cast<void*>(activeStackAddress));
    if (!sawUseAnimation_)
    {
        restoreServerSlot();
        clearOverride();
        nextAttempt_ = now + kAttemptCooldownMs;
        status_ = packetSent ? "Use state did not start"
                             : "Use packet could not be sent";
        return;
    }

    status_ = "Using golden apple...";
}

void AutoGapple::drawSettings()
{
    widgets::CSlider("Health threshold##autogapple", &healthThreshold_, 1.0f, 20.0f,
                     "%.1f HP");
    widgets::Checkbox("Use enchanted apples##autogapple", &useEnchantedApples_);
    ImGui::TextDisabled("Prefers normal golden apples when both are available.");
    const LocalPlayer player = Game::get().localPlayer();
    if (player.isLocal())
    {
        ImGui::TextDisabled("Current health: %.1f HP", player.currentHealth());
        const int appleSlot = findAppleSlot();
        if (appleSlot >= 0)
            ImGui::TextDisabled("Golden apple detected in slot %d", appleSlot + 1);
        else
            ImGui::TextDisabled("No golden apple detected in hotbar");
    }
    ImGui::TextDisabled("Status: %s", status_);
    if (overrideSlot_ >= 0)
        ImGui::TextDisabled("Server equipment slot: %d", overrideSlot_ + 1);
}

nlohmann::json AutoGapple::saveSettings() const
{
    return nlohmann::json{{"healthThreshold", healthThreshold_},
                          {"useEnchantedApples", useEnchantedApples_}};
}

void AutoGapple::loadSettings(const nlohmann::json& j)
{
    healthThreshold_ = j.value("healthThreshold", healthThreshold_);
    if (!std::isfinite(healthThreshold_))
        healthThreshold_ = 10.0f;
    healthThreshold_ = std::clamp(healthThreshold_, 1.0f, 20.0f);
    useEnchantedApples_ = j.value("useEnchantedApples", useEnchantedApples_);
}

MC_REGISTER_MODULE(AutoGapple);

} // namespace mc
