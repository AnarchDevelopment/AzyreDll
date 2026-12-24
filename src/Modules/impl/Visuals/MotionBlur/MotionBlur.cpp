#include "MotionBlur.hpp"
#include "GUI/Widgets.hpp"
#include "GUI/Menu.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"

#include <algorithm>

namespace mc {

MotionBlur::MotionBlur()
    : Module("MotionBlur", "Temporal motion blur with three modes",
             Category::Visuals, 0)
{
    markHasSettings();
}

void MotionBlur::onEnable()
{
    blur::setMotionBlurEnabled(true);
    blur::setMotionBlurMode(static_cast<blur::MotionBlurMode>(mode_));
    blur::setMotionBlurStrength(strength_ / 100.0f);
    blur::setMotionBlurFrames(static_cast<unsigned int>(v4Frames_ + 0.5f));
    blur::resetMotionBlur();
}

void MotionBlur::onDisable()
{
    blur::setMotionBlurEnabled(false);
    blur::resetMotionBlur();
}

void MotionBlur::onShutdown()
{
    blur::setMotionBlurEnabled(false);
    blur::resetMotionBlur();
}

void MotionBlur::onRender()
{
    // Sync settings in case strength changed:
    blur::setMotionBlurMode(static_cast<blur::MotionBlurMode>(mode_));
    blur::setMotionBlurStrength(strength_ / 100.0f);
    blur::setMotionBlurFrames(static_cast<unsigned int>(v4Frames_ + 0.5f));
    // Note: No draw calls in ImGui draw lists!
    // MotionBlur is rendered directly on the D3D11 backbuffer before ImGui renders,
    // ensuring the blur only affects the game world and never smears widgets or GUI.
}

void MotionBlur::drawSettings()
{
    const char* modes[] = {"Actual", "V4", "Adaptive"};
    widgets::CCombo("Mode##mb", &mode_, modes, 3);
    if (mode_ == 1)
        widgets::CSlider("Frames##mb", &v4Frames_, 1.0f, 30.0f, "%.0f");
    widgets::CSlider("Strength##mb", &strength_, 1.0f, 99.0f, "%.0f%%");
}

nlohmann::json MotionBlur::saveSettings() const
{
    return nlohmann::json{
        {"mode", mode_},
        {"v4Frames", v4Frames_},
        {"strength", strength_},
    };
}

void MotionBlur::loadSettings(const nlohmann::json& j)
{
    mode_ = std::clamp(j.value("mode", mode_), 0, 2);
    v4Frames_ = std::clamp(j.value("v4Frames", v4Frames_), 1.0f, 30.0f);
    if (j.contains("strength"))
    {
        strength_ = j.value("strength", strength_);
    }
    else if (j.contains("intensity")) // backwards compatibility
    {
        strength_ = j.value("intensity", 0.75f) * 100.0f;
    }
    strength_ = std::clamp(strength_, 1.0f, 99.0f);
    if (enabled())
    {
        blur::setMotionBlurMode(static_cast<blur::MotionBlurMode>(mode_));
        blur::setMotionBlurStrength(strength_ / 100.0f);
        blur::setMotionBlurFrames(static_cast<unsigned int>(v4Frames_ + 0.5f));
    }
}

MC_REGISTER_MODULE(MotionBlur);

}
