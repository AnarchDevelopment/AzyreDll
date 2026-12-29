#include "FPSHud.hpp"

#include "Config/Config.hpp"
#include "Features/HudRegistry.hpp"
#include "GUI/Theme.hpp"
#include "GUI/Widgets.hpp"
#include "Render/DX11.hpp"
#include "Render/FrameStats.hpp"

#include <algorithm>
#include <cfloat>
#include <cstdio>
#include <imgui.h>

namespace mc {

FPSHud::FPSHud()
    : Module("FPSHud", "Shows game FPS and optional average frame time", Category::Visuals, 0)
{
    markHasSettings();
}

void FPSHud::onRender()
{
    const float fps = dx11::presentedFps();
    char text[64] = "-- FPS";
    if (fps > 0.f)
    {
        if (frameTime_)
            std::snprintf(text, sizeof(text), "%.0f FPS   %.2f ms", fps, 1000.f / fps);
        else
            std::snprintf(text, sizeof(text), "%.0f FPS", fps);
    }

    ImFont* font = dx11::hudFont();
    if (!font)
        font = ImGui::GetFont();
    const ImVec2 label = font->CalcTextSizeA(size_, FLT_MAX, 0.f, text);
    const ImVec2 bounds(label.x + 20.f, label.y + 10.f);
    auto& registry = hud::Registry::get();
    registry.setConfigPath(config::baseDir() + "\\hud.json");
    const ImVec2 pos = registry.report("FPSHud", ImVec2(12.f, 76.f), bounds);
    auto* draw = ImGui::GetForegroundDrawList();
    if (background_)
    {
        draw->AddRectFilled(pos, ImVec2(pos.x + bounds.x, pos.y + bounds.y),
                            IM_COL32(13, 16, 22, 195), 5.f);
        draw->AddRectFilled(ImVec2(pos.x + 3.f, pos.y + 5.f),
                            ImVec2(pos.x + 5.f, pos.y + bounds.y - 5.f), theme::AccentU32(1.f));
    }
    draw->AddText(font, size_, ImVec2(pos.x + 12.f, pos.y + 6.f), IM_COL32(0, 0, 0, 170), text);
    draw->AddText(font, size_, ImVec2(pos.x + 11.f, pos.y + 5.f), IM_COL32_WHITE, text);
}

void FPSHud::drawSettings()
{
    widgets::CSlider("Font size##fpshud", &size_, 10.f, 40.f, "%.0f px");
    widgets::Checkbox("Background##fpshud", &background_);
    widgets::Checkbox("Frame time##fpshud", &frameTime_);
}

nlohmann::json FPSHud::saveSettings() const
{
    return {{"size", size_}, {"background", background_}, {"frameTime", frameTime_}};
}

void FPSHud::loadSettings(const nlohmann::json& j)
{
    size_ = std::clamp(j.value("size", size_), 10.f, 40.f);
    background_ = j.value("background", background_);
    frameTime_ = j.value("frameTime", frameTime_);
}

MC_REGISTER_MODULE(FPSHud);

}
