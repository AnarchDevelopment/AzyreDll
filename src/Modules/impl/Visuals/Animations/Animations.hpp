#pragma once

#include "Modules/Module.hpp"

namespace mc {

namespace animations {
// Shares the native matrix-rotate hook with camera features that need to
// intercept render rotations without installing a conflicting MinHook hook.
bool ensureMatrixRotateHook();
// Shares the native matrix-translate hook with camera features.
bool ensureMatrixTranslateHook();
// Suppresses only the verified camera-bobbing call sites on the camera's
// MatrixStack. The helper and the item MatrixStack keep running for hand bob.
void setCameraBobbingSuppressed(bool suppressed);
// ItemPhysics shares the matrix hook with Animations so MinHook never installs
// two detours over the same native helper.
bool setItemPhysicsTransform(bool enabled, float tiltDegrees, float spinSpeed);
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
