#include "HitColor.hpp"

#include "GUI/Widgets.hpp"
#include "SDK/Gameplay/HurtEffects.hpp"

#include <algorithm>

namespace mc {

HitColor::HitColor()
    : Module("Hit Color", "Customize the actor damage flash", Category::Visuals, 0)
{
    markHasSettings();
}

void HitColor::onEnable()
{
    if (hurteffects::installHitColorHook())
    {
        applyColor();
        hurteffects::setHitColorEnabled(true);
    }
}

void HitColor::onDisable()
{
    hurteffects::setHitColorEnabled(false);
}

void HitColor::onShutdown()
{
    hurteffects::uninstallHitColorHook();
}

void HitColor::applyColor()
{
    hurteffects::setHitColor(color_.x, color_.y, color_.z, color_.w);
}

void HitColor::drawSettings()
{
    if (widgets::ColorEdit4("Damage Color##hitcolor", &color_.x))
        applyColor();
}

void HitColor::loadSettings(const nlohmann::json& j)
{
    if (j.contains("color") && j["color"].is_array() &&
        j["color"].size() == 4)
    {
        color_.x = std::clamp(j["color"][0].get<float>(), 0.0f, 1.0f);
        color_.y = std::clamp(j["color"][1].get<float>(), 0.0f, 1.0f);
        color_.z = std::clamp(j["color"][2].get<float>(), 0.0f, 1.0f);
        color_.w = std::clamp(j["color"][3].get<float>(), 0.0f, 1.0f);
        if (enabled())
            applyColor();
    }
}

MC_REGISTER_MODULE(HitColor);

}
