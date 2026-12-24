#pragma once

#include "Modules/Module.hpp"

#include <imgui.h>

namespace mc {

class NameTags : public Module
{
public:
    NameTags();

    void onRender() override;
    void drawSettings() override;
    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"showHealth", showHealth_},
            {"scaleDistance", scaleDistance_},
            {"fontSize", fontSize_},
            {"maxDistance", maxDistance_},
            {"blur", blur_},
            {"smooth", smooth_},
            {"hideNative", hideNative_},
            {"equipment", showEquipment_},
            {"heldItem", showHeldItem_},
            {"armor", showArmor_},
            {"enchantments", showEnchantments_},
            {"actorEffects", showActorEffects_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        showHealth_ = j.value("showHealth", showHealth_);
        scaleDistance_ = j.value("scaleDistance", scaleDistance_);
        fontSize_ = j.value("fontSize", fontSize_);
        maxDistance_ = j.value("maxDistance", maxDistance_);
        blur_ = j.value("blur", blur_);
        smooth_ = j.value("smooth", smooth_);
        hideNative_ = j.value("hideNative", hideNative_);
        showEquipment_ = j.value("equipment", showEquipment_);
        showHeldItem_ = j.value("heldItem", showHeldItem_);
        showArmor_ = j.value("armor", showArmor_);
        showEnchantments_ = j.value("enchantments", showEnchantments_);
        showActorEffects_ = j.value("actorEffects", showActorEffects_);
    }

    bool blurEnabled() const { return blur_ && enabled(); }

private:
    bool showHealth_ = true;
    bool scaleDistance_ = true;
    bool blur_ = false;
    bool smooth_ = true;
    bool hideNative_ = true;
    bool showEquipment_ = false;
    bool showHeldItem_ = true;
    bool showArmor_ = true;
    bool showEnchantments_ = true;
    bool showActorEffects_ = true;
    float maxDistance_ = 64.0f;
    float fontSize_ = 14.0f;
};

}
