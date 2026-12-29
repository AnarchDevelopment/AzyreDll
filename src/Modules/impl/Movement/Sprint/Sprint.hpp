#pragma once

#include "Modules/Module.hpp"
#include "SDK/Engine/Memory/CodePatch.hpp"

namespace mc {

class Sprint : public Module
{
public:
    Sprint();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onShutdown() override;
    void drawSettings() override;

    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

private:
    void updateOmniMode();

    uintptr_t site_ = 0;
    bool legit_ = true;
    patch::CodePatch sprintPatch_;
};

}
