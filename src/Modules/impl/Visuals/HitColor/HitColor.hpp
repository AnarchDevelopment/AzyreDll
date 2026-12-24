#pragma once

#include "Modules/Module.hpp"

#include <imgui.h>

namespace mc {

class HitColor : public Module
{
public:
    HitColor();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"color", {color_.x, color_.y, color_.z, color_.w}},
        };
    }

    void loadSettings(const nlohmann::json& j) override;

private:
    void applyColor();
    ImVec4 color_{1.0f, 0.05f, 0.05f, 0.45f};
};

}
