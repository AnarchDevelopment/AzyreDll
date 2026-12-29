#include "ItemPhysics.hpp"

#include "Framework/Log.hpp"
#include "GUI/Widgets.hpp"
#include "Modules/impl/Visuals/Animations/Animations.hpp"

#include <algorithm>

namespace mc {

namespace {

bool publish(bool enabled, float tilt, float spinSpeed, bool spin)
{
    return animations::setItemPhysicsTransform(enabled, tilt, spin ? spinSpeed : 0.0f);
}

}

ItemPhysics::ItemPhysics()
    : Module("ItemPhysics", "Makes dropped items rest flat and rotate naturally",
             Category::Visuals, 0)
{
    markHasSettings();
}

void ItemPhysics::onEnable()
{
    if (!publish(true, tiltDegrees_, spinSpeed_, spin_))
        MC_LOG_ERROR("[ItemPhysics] Dropped-item render hook is unavailable");
}

void ItemPhysics::onDisable()
{
    publish(false, tiltDegrees_, spinSpeed_, spin_);
}

void ItemPhysics::onShutdown()
{
    onDisable();
}

void ItemPhysics::onFrame(float /*dt*/)
{
    if (enabled())
        publish(true, tiltDegrees_, spinSpeed_, spin_);
}

void ItemPhysics::drawSettings()
{
    bool changed = false;
    changed |= widgets::CSlider("Tilt##itemphysics", &tiltDegrees_, -180.0f, 180.0f, "%.0f°");
    changed |= widgets::Checkbox("Spin##itemphysics", &spin_);
    if (spin_)
        changed |= widgets::CSlider("Spin speed##itemphysics", &spinSpeed_, 0.0f, 3.0f, "%.2fx");

    if (changed && enabled())
        publish(true, tiltDegrees_, spinSpeed_, spin_);
}

std::string ItemPhysics::suffix() const
{
    return spin_ ? "Flat" : "Flat static";
}

nlohmann::json ItemPhysics::saveSettings() const
{
    return nlohmann::json{
        {"tilt", tiltDegrees_},
        {"spinSpeed", spinSpeed_},
        {"spin", spin_},
    };
}

void ItemPhysics::loadSettings(const nlohmann::json& settings)
{
    tiltDegrees_ = std::clamp(settings.value("tilt", tiltDegrees_), -180.0f, 180.0f);
    spinSpeed_ = std::clamp(settings.value("spinSpeed", spinSpeed_), 0.0f, 3.0f);
    spin_ = settings.value("spin", spin_);
    if (enabled())
        publish(true, tiltDegrees_, spinSpeed_, spin_);
}

MC_REGISTER_MODULE(ItemPhysics);

}
