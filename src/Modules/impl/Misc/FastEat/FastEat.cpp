#include "FastEat.hpp"

#include "GUI/Menu.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Entity/LocalPlayer.hpp"

#include <algorithm>
#include <cmath>
#include <imgui.h>

namespace mc {

FastEat::FastEat()
    : Module("FastEat", "Accelerates the native use timer for food and consumables",
             Category::Misc, 0)
{
    markHasSettings();
}

bool FastEat::isFood(int itemId) const
{
    // Legacy item IDs present in the pre-1.16 build. Golden apples share ID
    // 322; metadata distinguishes the normal and enchanted variants.
    switch (itemId)
    {
    case 260: // apple
    case 282: // mushroom stew
    case 297: // bread
    case 319: // raw porkchop
    case 320: // cooked porkchop
    case 349: // raw fish
    case 350: // cooked fish
    case 354: // cake
    case 357: // cookie
    case 360: // melon
    case 363: // raw beef
    case 364: // steak
    case 365: // raw chicken
    case 366: // cooked chicken
    case 375: // rotten flesh
    case 391: // carrot
    case 392: // potato
    case 393: // baked potato
    case 394: // poisonous potato
    case 396: // golden carrot
    case 400: // pumpkin pie
    case 322: // golden apple
        return true;
    default:
        return false;
    }
}

void FastEat::onTick()
{
    if (menu::visible())
        return;

    const LocalPlayer player = Game::get().localPlayer();
    if (!player.isLocal() || !player.isUsingItem())
        return;

    const ItemInstance held = player.heldItem();
    if (!held.valid() || (foodOnly_ && !isFood(held.itemId())))
        return;

    const int current = player.ticksUsingItem();
    if (current <= 1)
        return;

    const float speed = std::clamp(speed_, 1.0f, 20.0f);
    const int accelerated = std::max(1, static_cast<int>(std::ceil(
        static_cast<float>(current) / speed)));
    if (accelerated < current)
        player.setTicksUsingItem(accelerated);
}

void FastEat::drawSettings()
{
    widgets::CSlider("Speed##fasteat", &speed_, 1.0f, 20.0f, "%.1fx");
    widgets::Checkbox("Food only##fasteat", &foodOnly_);
    ImGui::TextDisabled("Uses the native eating completion path.");
}

nlohmann::json FastEat::saveSettings() const
{
    return nlohmann::json{{"speed", speed_}, {"foodOnly", foodOnly_}};
}

void FastEat::loadSettings(const nlohmann::json& settings)
{
    speed_ = settings.value("speed", speed_);
    if (!std::isfinite(speed_))
        speed_ = 8.0f;
    speed_ = std::clamp(speed_, 1.0f, 20.0f);
    foodOnly_ = settings.value("foodOnly", foodOnly_);
}

MC_REGISTER_MODULE(FastEat);

} // namespace mc
