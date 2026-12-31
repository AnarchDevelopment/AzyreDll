#pragma once

#include "Modules/Module.hpp"
#include <algorithm>

namespace mc {

class Velocity : public Module
{
public:
    Velocity();

    void onEnable() override;
    void onFrame(float dt) override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    std::string suffix() const override
    {
        if (mode_ == 1) return "Jump Reset";
        char buf[32];
        snprintf(buf, sizeof(buf), "H:%d%% V:%d%%", hPercent_, vPercent_);
        return buf;
    }

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"mode", mode_},
            {"jumpChance", jumpChance_},
            {"chance", chance_},
            {"hPercent", hPercent_},
            {"vPercent", vPercent_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        mode_ = j.value("mode", 0) == 1 ? 1 : 0;
        jumpChance_ = std::clamp(j.value("jumpChance", 100), 0, 100);
        chance_ = std::clamp(j.value("chance", chance_), 0, 100);
        hPercent_ = std::clamp(j.value("hPercent", hPercent_), 0, 100);
        vPercent_ = std::clamp(j.value("vPercent", vPercent_), 0, 100);
        if (enabled())
            syncSettings();
    }

private:
    void syncSettings();
    int mode_ = 0;
    int jumpChance_ = 100;
    int chance_ = 100;
    int hPercent_ = 100;
    int vPercent_ = 100;
};

}
