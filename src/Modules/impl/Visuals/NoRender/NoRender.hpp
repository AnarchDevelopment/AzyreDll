#pragma once

#include "Modules/Module.hpp"

namespace mc {

class NoRender : public Module
{
public:
    NoRender();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"particles", particles_},
            {"shadows", shadows_},
            {"weather", weather_},
            {"clouds", clouds_},
            {"fog", fog_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        particles_ = j.value("particles", particles_);
        shadows_ = j.value("shadows", shadows_);
        weather_ = j.value("weather", weather_);
        clouds_ = j.value("clouds", clouds_);
        fog_ = j.value("fog", fog_);
    }

private:
    bool particles_ = true;
    bool shadows_ = true;
    bool weather_ = false;
    bool clouds_ = false;
    bool fog_ = false;
};

}
