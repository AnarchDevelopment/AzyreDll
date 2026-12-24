#pragma once

#include "Modules/Module.hpp"

namespace mc {

class Reach : public Module
{
public:
    Reach();

    void onEnable() override;
    void onTick() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    std::string suffix() const override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

private:
    float reach_ = 6.0f;
};

}
