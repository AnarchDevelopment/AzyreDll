#include "NoHurtCam.hpp"

#include "GUI/Widgets.hpp"
#include "SDK/Gameplay/HurtEffects.hpp"
#include "Modules/impl/Visuals/Animations/Animations.hpp"

#include "Framework/Log.hpp"

namespace mc {

NoHurtCam::NoHurtCam()
    : Module("NoHurtCam", "Removes the camera shake when taking damage", Category::Visuals, 0)
{
    markHasSettings();
}

void NoHurtCam::onEnable()
{
    if (!animations::ensureMatrixRotateHook())
    {
        MC_LOG_ERROR("[NoHurtCam] Failed to activate shared matrix-rotate hook");
        return;
    }
    applyShakeSetting();
}

void NoHurtCam::onDisable()
{
    hurteffects::setCameraShakeScale(1.0f);
}

void NoHurtCam::onShutdown()
{
    hurteffects::setCameraShakeScale(1.0f);
}

void NoHurtCam::applyShakeSetting()
{
    // 0% completely suppresses the native hurt rotations; 100% is vanilla.
    hurteffects::setCameraShakeScale(shakePercent_ / 100.0f);
}

void NoHurtCam::drawSettings()
{
    if (widgets::CSlider("Shake Strength##nhc", &shakePercent_, 0.0f, 100.0f,
                         "%.0f%%"))
        applyShakeSetting();
}

MC_REGISTER_MODULE(NoHurtCam);

}
