#pragma once

#include "Modules/Module.hpp"

namespace mc {

class FPSHud : public Module
{
public:
    FPSHud();
    void onRender() override;
    void drawSettings() override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

private:
    float size_ = 18.f;
    bool background_ = true;
    bool frameTime_ = false;
};

}
