#include "Reach.hpp"

#include "Features/ReachOverride.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"

#include <algorithm>
#include <cstdio>
#include <imgui.h>

namespace mc {

Reach::Reach()
    : Module("Reach", "Extended attack reach (shared game float)", Category::Combat, 0)
{
    markHasSettings();
}

void Reach::onEnable()
{
    reach_override::update(reach_override::Owner::ReachModule, reach_);
}

void Reach::onTick()
{
    reach_override::update(reach_override::Owner::ReachModule, reach_);
}

void Reach::onDisable()
{
    reach_override::clear(reach_override::Owner::ReachModule);
}

void Reach::onShutdown()
{
    reach_override::clear(reach_override::Owner::ReachModule);
}

void Reach::drawSettings()
{
    if (widgets::CSlider("Reach##rc", &reach_, 3.0f, 15.0f, "%.1f"))
    {
        if (enabled())
            reach_override::update(reach_override::Owner::ReachModule, reach_);
    }

    ImGui::TextDisabled("Uses base+0x%llX while enabled; restores the original value on disable.",
                        static_cast<unsigned long long>(off::misc::Reach));
}

std::string Reach::suffix() const
{
    char buf[16];
    std::snprintf(buf, sizeof(buf), "%.2fm", reach_);
    return buf;
}

nlohmann::json Reach::saveSettings() const
{
    return nlohmann::json{{"reach", reach_}};
}

void Reach::loadSettings(const nlohmann::json& j)
{
    reach_ = std::clamp(j.value("reach", reach_), 3.0f, 15.0f);
}

MC_REGISTER_MODULE(Reach);

}
