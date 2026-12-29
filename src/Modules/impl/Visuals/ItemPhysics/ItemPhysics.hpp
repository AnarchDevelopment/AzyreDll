#pragma once

#include "Modules/Module.hpp"

namespace mc {

class ItemPhysics : public Module
{
public:
    ItemPhysics();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
    void onFrame(float /*dt*/) override;
    void drawSettings() override;

    std::string suffix() const override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& settings) override;

private:
    float tiltDegrees_ = 90.0f;
    float spinSpeed_ = 1.0f;
    bool spin_ = true;
};

}
