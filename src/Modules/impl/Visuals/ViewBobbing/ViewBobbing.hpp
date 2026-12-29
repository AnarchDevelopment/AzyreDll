#pragma once

#include "Modules/Module.hpp"

namespace mc {

class ViewBobbing final : public Module
{
public:
    ViewBobbing();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onShutdown() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{{"onlyHandBobbing", onlyHandBobbing_}};
    }

    void loadSettings(const nlohmann::json& j) override
    {
        onlyHandBobbing_ = j.value("onlyHandBobbing", onlyHandBobbing_);
    }

private:
    bool onlyHandBobbing_ = false;
    bool warnedMissingOption_ = false;
};

}
