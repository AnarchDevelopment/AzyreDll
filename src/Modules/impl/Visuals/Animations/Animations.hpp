#pragma once

#include "Modules/Module.hpp"

namespace mc {

namespace animations {
// Shares the native matrix-rotate hook with camera features that need to
// intercept render rotations without installing a conflicting MinHook hook.
bool ensureMatrixRotateHook();
}

class Animations : public Module
{
public:
    Animations();

    void onEnable() override;
    void onDisable() override;
    void onShutdown() override;
    void drawSettings() override;

    std::string suffix() const override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& settings) override;

private:
    int blockAnimation_ = 0;
    int swingAnimation_ = 0;
    int swingSpeed_ = 1;
    bool updatePositionOnlyWhenBlocking_ = true;
    float x_ = 0.0f;
    float y_ = 0.0f;
    float z_ = 0.0f;
    float scale_ = 1.0f;
    bool alwaysShow_ = false;
};

}
