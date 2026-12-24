#pragma once

#include "Modules/Module.hpp"

#include <algorithm>

namespace mc {

class NoHurtCam : public Module
{
public:
    NoHurtCam();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{{"shakePercent", shakePercent_}};
    }

    void loadSettings(const nlohmann::json& j) override
    {
        shakePercent_ = std::clamp(j.value("shakePercent", shakePercent_),
                                   0.0f, 100.0f);
        if (enabled())
            applyShakeSetting();
    }

private:
    void applyShakeSetting();
    float shakePercent_ = 0.0f;
};

}
