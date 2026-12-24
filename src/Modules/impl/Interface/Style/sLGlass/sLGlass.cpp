#include "sLGlass.hpp"

#include "Config/Config.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Theme.hpp"
#include "Modules/ModuleManager.hpp"
#include "Modules/impl/Interface/Interface.hpp"
#include "Render/BlurHelper/BlurHelper.hpp"

#include <imgui.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <map>

namespace mc::gui::sLGlass {
namespace {

constexpr float kWindowRadius = 24.0f;
constexpr float kCardRadius = 17.0f;
constexpr Category kCategories[] = {Category::Combat, Category::Movement, Category::Visuals,
                                    Category::Misc, Category::Scripting, Category::Interface};

float clamp01(float value)
{
    return std::max(0.0f, std::min(1.0f, value));
}

ImU32 accent(float alpha)
{
    return ImGui::ColorConvertFloat4ToU32(
        ImVec4(theme::Accent.x, theme::Accent.y, theme::Accent.z, clamp01(alpha)));
}

bool containsCaseInsensitive(const std::string& value, const char* query)
{
    if (!query || !*query)
        return true;
    std::string lhs = value;
    std::string rhs = query;
    for (char& ch : lhs) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    for (char& ch : rhs) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    return lhs.find(rhs) != std::string::npos;
}

void drawGlassSurface(ImDrawList* draw, const ImVec2& min, const ImVec2& max,
                      float rounding, float alphaScale, bool selected = false)
{
    draw->AddRectFilled(ImVec2(min.x, min.y + 7.0f), ImVec2(max.x, max.y + 7.0f),
                        IM_COL32(0, 0, 0, static_cast<int>(32.0f * alphaScale)), rounding + 2.0f);
    draw->AddRectFilled(min, max, IM_COL32(255, 255, 255,
                        static_cast<int>((selected ? 34.0f : 20.0f) * alphaScale)), rounding);
    draw->AddRectFilledMultiColor(ImVec2(min.x + 1.0f, min.y + 1.0f),
                                  ImVec2(max.x - 1.0f, min.y + (max.y - min.y) * 0.52f),
                                  IM_COL32(255, 255, 255, static_cast<int>(selected ? 28.0f * alphaScale : 19.0f * alphaScale)),
                                  IM_COL32(255, 255, 255, static_cast<int>(11.0f * alphaScale)),
                                  IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
    if (selected)
        draw->AddRectFilled(min, max, accent(0.12f * alphaScale), rounding);
    draw->AddRect(min, max, IM_COL32(255, 255, 255,
                  static_cast<int>((selected ? 78.0f : 42.0f) * alphaScale)), rounding, 0, 1.0f);
}

bool drawSwitch(const char* id, bool value, float width = 42.0f, float height = 25.0f)
{
    ImGui::PushID(id);
    ImGui::InvisibleButton("##switch", ImVec2(width, height));
    const bool pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    const bool hovered = ImGui::IsItemHovered();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float motion = gui::glassMotion() == 2 ? 1.0f : 1.0f - std::exp(-ImGui::GetIO().DeltaTime * 19.0f);
    const ImGuiID stateId = ImGui::GetID("##switch_position");
    float knobT = ImGui::GetStateStorage()->GetFloat(stateId, value ? 1.0f : 0.0f);
    knobT += ((value ? 1.0f : 0.0f) - knobT) * motion;
    ImGui::GetStateStorage()->SetFloat(stateId, knobT);

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const float radius = height * 0.5f;
    const ImU32 track = value ? accent(0.96f) : IM_COL32(112, 116, 124, hovered ? 230 : 190);
    draw->AddRectFilled(min, max, track, radius);
    draw->AddRect(min, max, IM_COL32(255, 255, 255, value ? 80 : 34), radius, 0, 1.0f);
    const float pad = 3.0f;
    const float x = min.x + pad + knobT * (width - height);
    draw->AddCircleFilled(ImVec2(x + radius - pad, (min.y + max.y) * 0.5f), radius - pad,
                          IM_COL32(255, 255, 255, 255), 24);
    ImGui::PopID();
    return pressed;
}

bool drawAppleButton(const char* label, const ImVec2& size, bool primary = false)
{
    const bool pressed = ImGui::Button(label, size);
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    if (primary)
    {
        ImGui::GetWindowDrawList()->AddRect(min, max, accent(0.72f), 12.0f, 0, 1.0f);
    }
    return pressed;
}

void drawCategoryPills(float dt, int& activeCategory, int& previousCategory)
{
    constexpr int count = static_cast<int>(sizeof(kCategories) / sizeof(kCategories[0]));
    activeCategory = std::max(0, std::min(activeCategory, count - 1));
    constexpr float height = 46.0f;
    ImGui::BeginChild("##lglass_navigation", ImVec2(-1.0f, 58.0f), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    const ImVec2 origin = ImGui::GetWindowPos();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float barWidth = std::min(avail.x, 920.0f);
    const float x = origin.x + (ImGui::GetWindowSize().x - barWidth) * 0.5f;
    const float y = origin.y + 5.0f;
    const float slot = barWidth / count;
    const float pillWidth = slot - 6.0f;

    static bool initialized = false;
    static float selectorX = 0.0f;
    static float hover[count]{};
    static float press[count]{};
    static float ripple[count];
    static ImVec2 ripplePoint[count]{};
    static bool rippleReady = false;
    if (!rippleReady)
    {
        for (float& age : ripple) age = -1.0f;
        rippleReady = true;
    }

    const float targetX = x + activeCategory * slot + 3.0f;
    if (!initialized)
    {
        selectorX = targetX;
        initialized = true;
    }
    else
    {
        const float follow = gui::glassMotion() == 2 ? 1.0f : 1.0f - std::exp(-dt * 17.0f);
        selectorX += (targetX - selectorX) * follow;
    }

    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 trackMin(x, y);
    const ImVec2 trackMax(x + barWidth, y + height);
    draw->AddRectFilled(trackMin, trackMax, IM_COL32(255, 255, 255, 23), height * 0.5f);
    draw->AddRect(trackMin, trackMax, IM_COL32(255, 255, 255, 49), height * 0.5f, 0, 1.0f);
    const ImVec2 selectorMin(selectorX, y + 3.0f);
    const ImVec2 selectorMax(selectorX + pillWidth, y + height - 3.0f);
    draw->AddRectFilled(selectorMin, selectorMax, IM_COL32(255, 255, 255, 236), height * 0.5f);
    draw->AddRect(selectorMin, selectorMax, accent(0.55f), height * 0.5f, 0, 1.0f);

    const ImVec2 savedCursor = ImGui::GetCursorScreenPos();
    draw->PushClipRect(trackMin, trackMax, true);
    for (int i = 0; i < count; ++i)
    {
        const float itemX = x + i * slot;
        ImGui::SetCursorScreenPos(ImVec2(itemX, y));
        ImGui::PushID(i);
        ImGui::InvisibleButton("##tab", ImVec2(slot, height));
        const bool isHovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
        {
            activeCategory = i;
            if (gui::glassMotion() != 2)
            {
                press[i] = 1.0f;
                ripple[i] = 0.0f;
                ripplePoint[i] = ImGui::GetIO().MousePos;
            }
        }
        ImGui::PopID();

        const float ease = std::min(1.0f, dt * 15.0f);
        hover[i] += ((isHovered ? 1.0f : 0.0f) - hover[i]) * ease;
        press[i] = std::max(0.0f, press[i] - dt * 5.5f);
        if (isHovered && i != activeCategory)
            draw->AddRectFilled(ImVec2(itemX + 3.0f, y + 3.0f),
                                ImVec2(itemX + slot - 3.0f, y + height - 3.0f),
                                IM_COL32(255, 255, 255, static_cast<int>(25.0f * hover[i])),
                                height * 0.5f);
        if (ripple[i] >= 0.0f)
        {
            ripple[i] += dt;
            const float t = clamp01(ripple[i] / 0.38f);
            draw->AddCircle(ripplePoint[i], 7.0f + 38.0f * t,
                            accent(0.24f * (1.0f - t)), 32, 1.4f);
            if (t >= 1.0f) ripple[i] = -1.0f;
        }

        char label[64];
        std::snprintf(label, sizeof(label), "%s  %02u", categoryName(kCategories[i]),
                      static_cast<unsigned>(ModuleManager::get().byCategory(kCategories[i]).size()));
        const ImVec2 labelSize = ImGui::CalcTextSize(label);
        ImU32 color = i == activeCategory ? IM_COL32(34, 39, 47, 255)
                                          : IM_COL32(239, 242, 247, 224);
        if (labelSize.x <= slot - 8.0f)
            draw->AddText(ImVec2(itemX + (slot - labelSize.x) * 0.5f,
                                 y + (height - labelSize.y) * 0.5f - press[i] * 2.0f),
                          color, label);
        else
        {
            const char shortLabel[] = {categoryName(kCategories[i])[0], '\0'};
            const ImVec2 shortSize = ImGui::CalcTextSize(shortLabel);
            draw->AddText(ImVec2(itemX + (slot - shortSize.x) * 0.5f,
                                 y + (height - shortSize.y) * 0.5f), color, shortLabel);
        }
    }
    draw->PopClipRect();
    ImGui::SetCursorScreenPos(savedCursor);
    ImGui::EndChild();
    if (activeCategory != previousCategory)
        previousCategory = activeCategory;
}

void drawModuleCard(Module* module, Module*& selected)
{
    if (!module) return;
    const bool isSelected = selected == module;
    const float width = ImGui::GetContentRegionAvail().x;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(15.0f, 12.0f));
    ImGui::BeginChild("##lglass_module_card", ImVec2(width, 132.0f), false,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 min = ImGui::GetWindowPos();
    const ImVec2 size = ImGui::GetWindowSize();
    const ImVec2 max(min.x + size.x, min.y + size.y);
    drawGlassSurface(draw, min, max, kCardRadius, 1.0f, isSelected);

    ImGui::PushID(module);
    ImGui::TextDisabled("%s", module->enabled() ? "ENABLED" : "MODULE");
    ImGui::SameLine(size.x - 15.0f - 40.0f);
    if (drawSwitch("##enabled", module->enabled(), 40.0f, 23.0f))
    {
        module->toggle();
        config::saveAll();
    }
    ImGui::Spacing();
    if (ImGui::Selectable(module->name().c_str(), isSelected, 0, ImVec2(-1.0f, 24.0f)))
        selected = module;
    ImGui::Spacing();
    ImGui::TextWrapped("%s", module->description().c_str());
    ImGui::PopID();
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

} // namespace

bool toggle(const char* label, bool* value)
{
    if (!value) return false;
    ImGui::BeginGroup();
    ImGui::AlignTextToFramePadding();
    const char* labelEnd = label;
    while (*labelEnd && !(labelEnd[0] == '#' && labelEnd[1] == '#')) ++labelEnd;
    if (labelEnd != label)
        ImGui::TextUnformatted(label, labelEnd);
    else
        ImGui::TextUnformatted(label);
    const float switchWidth = 43.0f;
    ImGui::SameLine(ImGui::GetWindowWidth() - switchWidth - ImGui::GetStyle().WindowPadding.x);
    const bool pressed = drawSwitch(label, *value, switchWidth, 25.0f);
    if (pressed) *value = !*value;
    ImGui::EndGroup();
    return pressed;
}

bool slider(const char* label, float* value, float minValue, float maxValue,
            const char* format, bool integer)
{
    if (!value || maxValue <= minValue) return false;
    const float width = ImGui::GetContentRegionAvail().x;
    const float height = 42.0f;
    char display[64];
    if (integer) std::snprintf(display, sizeof(display), format, static_cast<int>(*value));
    else std::snprintf(display, sizeof(display), format, *value);
    const float startY = ImGui::GetCursorPosY();
    const char* visibleEnd = label;
    while (*visibleEnd && !(visibleEnd[0] == '#' && visibleEnd[1] == '#')) ++visibleEnd;
    if (visibleEnd != label) ImGui::TextUnformatted(label, visibleEnd);
    else ImGui::TextUnformatted(label);
    ImGui::SameLine(width - ImGui::CalcTextSize(display).x - 2.0f);
    ImGui::TextDisabled("%s", display);
    ImGui::SetCursorPosY(startY + 20.0f);
    ImGui::InvisibleButton("##lglass_slider", ImVec2(width, height - 20.0f));
    const bool active = ImGui::IsItemActive();
    const ImVec2 min = ImGui::GetItemRectMin();
    const ImVec2 max = ImGui::GetItemRectMax();
    const float inset = 7.0f;
    const float trackMin = min.x + inset;
    const float trackMax = max.x - inset;
    const float cy = (min.y + max.y) * 0.5f;
    bool changed = false;
    if (active && trackMax > trackMin)
    {
        float t = clamp01((ImGui::GetIO().MousePos.x - trackMin) / (trackMax - trackMin));
        float next = minValue + t * (maxValue - minValue);
        if (integer) next = std::floor(next + 0.5f);
        if (next != *value)
        {
            *value = next;
            changed = true;
        }
    }
    const float t = clamp01((*value - minValue) / (maxValue - minValue));
    ImDrawList* draw = ImGui::GetWindowDrawList();
    draw->AddRectFilled(ImVec2(trackMin, cy - 2.0f), ImVec2(trackMax, cy + 2.0f),
                        IM_COL32(255, 255, 255, 62), 2.0f);
    draw->AddRectFilled(ImVec2(trackMin, cy - 2.0f), ImVec2(trackMin + (trackMax - trackMin) * t, cy + 2.0f),
                        accent(0.98f), 2.0f);
    draw->AddCircleFilled(ImVec2(trackMin + (trackMax - trackMin) * t, cy), active ? 7.0f : 6.0f,
                          IM_COL32(255, 255, 255, 255), 24);
    return changed;
}

bool combo(const char* label, int* currentItem, const std::vector<std::string>& items)
{
    if (!currentItem || items.empty()) return false;
    const char* visibleEnd = label;
    while (*visibleEnd && !(visibleEnd[0] == '#' && visibleEnd[1] == '#')) ++visibleEnd;
    if (visibleEnd != label) ImGui::TextUnformatted(label, visibleEnd);
    else ImGui::TextUnformatted(label);
    const char* preview = (*currentItem >= 0 && *currentItem < static_cast<int>(items.size()))
        ? items[*currentItem].c_str() : "Select...";
    bool changed = false;
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_PopupRounding, 14.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(13.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.085f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(theme::Accent.x, theme::Accent.y, theme::Accent.z, 0.26f));
    ImGui::PushStyleColor(ImGuiCol_PopupBg, ImVec4(0.10f, 0.12f, 0.16f, 0.98f));
    if (ImGui::BeginCombo("##lglass_combo", preview, ImGuiComboFlags_HeightLargest))
    {
        for (int i = 0; i < static_cast<int>(items.size()); ++i)
        {
            const bool selected = *currentItem == i;
            if (ImGui::Selectable(items[i].c_str(), selected))
            {
                *currentItem = i;
                changed = true;
            }
            if (selected) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    ImGui::PopStyleColor(4);
    ImGui::PopStyleVar(3);
    return changed;
}

bool inputText(const char* label, char* buffer, size_t size)
{
    const char* visibleEnd = label;
    while (*visibleEnd && !(visibleEnd[0] == '#' && visibleEnd[1] == '#')) ++visibleEnd;
    if (visibleEnd != label) ImGui::TextUnformatted(label, visibleEnd);
    else ImGui::TextUnformatted(label);
    ImGui::SetNextItemWidth(-1.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(13.0f, 9.0f));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.085f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(theme::Accent.x, theme::Accent.y, theme::Accent.z, 0.22f));
    const bool changed = ImGui::InputText("##lglass_input", buffer, size);
    ImGui::PopStyleColor(3);
    ImGui::PopStyleVar(2);
    return changed;
}

bool colorEdit3(const char* label, float* color, int components)
{
    return components == 4 ? ImGui::ColorEdit4(label, color)
                           : ImGui::ColorEdit3(label, color);
}

void render(float anim)
{
    ImGuiIO& io = ImGui::GetIO();
    const ImVec2 screen = io.DisplaySize;
    if (screen.x < 420.0f || screen.y < 320.0f) return;
    static int activeCategory = 0;
    static int previousCategory = 0;
    static Module* selectedModule = nullptr;
    static char search[96]{};
    static float glowTime = 0.0f;
    const float dt = std::min(io.DeltaTime, 0.05f);
    const float fade = clamp01(anim);
    const bool motionReduced = gui::glassMotion() == 2;
    glowTime += dt * 0.32f;

    const float panelWidth = std::min(1080.0f, screen.x - 40.0f);
    const float panelHeight = std::min(740.0f, screen.y - 36.0f);
    const float scale = motionReduced ? 1.0f : 0.97f + fade * 0.03f;
    const ImVec2 panelSize(panelWidth * scale, panelHeight * scale);
    const ImVec2 panelPos((screen.x - panelSize.x) * 0.5f,
                          (screen.y - panelSize.y) * 0.5f + (motionReduced ? 0.0f : (1.0f - fade) * 12.0f));

    ImDrawList* background = ImGui::GetBackgroundDrawList();
    background->AddRectFilled(ImVec2(0, 0), screen, IM_COL32(5, 8, 15, static_cast<int>(132.0f * fade)));
    if (blur::ready() && blur::srv())
        background->AddImage(ImTextureRef((void*)blur::srv()), ImVec2(0, 0), screen,
                             ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, static_cast<int>(170.0f * fade)));
    for (int i = 5; i >= 0; --i)
    {
        const float radius = 100.0f + 32.0f * i;
        const float x = screen.x * (0.25f + 0.04f * std::sin(glowTime));
        const float y = screen.y * (0.31f + 0.035f * std::cos(glowTime * 0.83f));
        background->AddCircleFilled(ImVec2(x, y), radius,
            accent((0.025f + (5 - i) * 0.009f) * fade), 48);
    }

    ImGui::SetNextWindowPos(panelPos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(panelSize, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, fade);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(25.0f, 20.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, kWindowRadius);
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, kCardRadius);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10.0f, 10.0f));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.96f, 0.97f, 0.99f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_TextDisabled, ImVec4(0.67f, 0.70f, 0.76f, 1.0f));
    ImGui::PushStyleColor(ImGuiCol_Border, ImVec4(1.0f, 1.0f, 1.0f, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(1.0f, 1.0f, 1.0f, 0.09f));
    ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.16f));
    ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(theme::Accent.x, theme::Accent.y, theme::Accent.z, 0.36f));
    ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1.0f, 1.0f, 1.0f, 0.08f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(1.0f, 1.0f, 1.0f, 0.14f));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(theme::Accent.x, theme::Accent.y, theme::Accent.z, 0.24f));
    ImGui::PushStyleColor(ImGuiCol_CheckMark, theme::Accent);

    const ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoSavedSettings |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoScrollbar;
    if (ImGui::Begin("##AzyreLiquidGlass", nullptr, flags))
    {
        ImDrawList* draw = ImGui::GetWindowDrawList();
        const ImVec2 pos = ImGui::GetWindowPos();
        const ImVec2 size = ImGui::GetWindowSize();
        const ImVec2 end(pos.x + size.x, pos.y + size.y);
        const float opacity = gui::glassOpacity();
        draw->AddRectFilled(pos, end, IM_COL32(18, 22, 30, static_cast<int>(231.0f * opacity)), kWindowRadius);
        draw->AddRectFilled(pos, ImVec2(end.x, pos.y + 150.0f), accent(0.075f * fade), kWindowRadius);
        draw->AddRectFilledMultiColor(ImVec2(pos.x + 1, pos.y + 1), ImVec2(end.x - 1, pos.y + 170),
            IM_COL32(255, 255, 255, static_cast<int>(27.0f * fade)),
            IM_COL32(255, 255, 255, static_cast<int>(9.0f * fade)),
            IM_COL32(255, 255, 255, 0), IM_COL32(255, 255, 255, 0));
        draw->AddRect(pos, end, IM_COL32(255, 255, 255, static_cast<int>(77.0f * fade)), kWindowRadius, 0, 1.1f);

        ImGui::TextColored(theme::Accent, "Azyre");
        ImGui::SameLine();
        ImGui::TextDisabled("  CONTROL CENTER");
        ImGui::SameLine(size.x - 174.0f);
        ImGui::TextDisabled("LIQUID GLASS  ·  %s", "LIVE");
        ImGui::Spacing();
        ImGui::Separator();
        ImGui::Spacing();
        drawCategoryPills(dt, activeCategory, previousCategory);
        if (selectedModule && selectedModule->category() != kCategories[activeCategory])
            selectedModule = nullptr;

        const float bodyHeight = std::max(150.0f, ImGui::GetContentRegionAvail().y - 1.0f);
        const float bodyWidth = ImGui::GetContentRegionAvail().x;
        const bool showInspector = bodyWidth >= 760.0f;
        const float inspectorWidth = showInspector ? std::min(302.0f, bodyWidth * 0.34f) : 0.0f;
        const float gap = 16.0f;
        const float listWidth = bodyWidth - inspectorWidth - (showInspector ? gap : 0.0f);
        ImGui::BeginChild("##lglass_library", ImVec2(listWidth, bodyHeight), false,
                          ImGuiWindowFlags_AlwaysVerticalScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
        ImGui::Text("%s", categoryName(kCategories[activeCategory]));
        ImGui::SameLine();
        ImGui::TextDisabled(" / Library");
        ImGui::SetNextItemWidth(-1.0f);
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 12.0f);
        ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(1, 1, 1, 0.075f));
        ImGui::InputTextWithHint("##lglass_search", "Search modules", search, sizeof(search));
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::Spacing();
        ImGui::BeginChild("##lglass_module_list", ImVec2(-1.0f, -1.0f), false,
                          ImGuiWindowFlags_AlwaysVerticalScrollbar);
        const std::vector<Module*> modules = ModuleManager::get().byCategory(kCategories[activeCategory]);
        int shown = 0;
        for (Module* module : modules)
        {
            if (!containsCaseInsensitive(module->name(), search) &&
                !containsCaseInsensitive(module->description(), search))
                continue;
            if (shown > 0) ImGui::Spacing();
            drawModuleCard(module, selectedModule);
            ++shown;
        }
        if (shown == 0) ImGui::TextDisabled("No modules match your search.");
        ImGui::EndChild();
        ImGui::EndChild();

        if (showInspector)
        {
            ImGui::SameLine(0.0f, gap);
            ImGui::BeginChild("##lglass_inspector", ImVec2(inspectorWidth, bodyHeight), false,
                              ImGuiWindowFlags_AlwaysVerticalScrollbar);
            const ImVec2 inspectorPos = ImGui::GetWindowPos();
            const ImVec2 inspectorSize = ImGui::GetWindowSize();
            drawGlassSurface(ImGui::GetWindowDrawList(), inspectorPos,
                ImVec2(inspectorPos.x + inspectorSize.x, inspectorPos.y + inspectorSize.y),
                kCardRadius, 0.85f, selectedModule != nullptr);
            ImGui::SetCursorPos(ImVec2(17.0f, 16.0f));
            if (selectedModule)
            {
                ImGui::TextDisabled("MODULE SETTINGS");
                ImGui::Spacing();
                ImGui::TextWrapped("%s", selectedModule->name().c_str());
                ImGui::TextDisabled("%s", categoryName(selectedModule->category()));
                ImGui::Separator();
                ImGui::Spacing();
                ImGui::TextWrapped("%s", selectedModule->description().c_str());
                ImGui::Spacing();
                if (selectedModule->hasSettings())
                    selectedModule->drawSettings();
                else
                    ImGui::TextDisabled("No extra settings for this module.");
            }
            else
            {
                ImGui::TextDisabled("QUICK SETTINGS");
                ImGui::Spacing();
                ImGui::TextWrapped("Select a module tile to view its settings here.");
                ImGui::Spacing();
                ImGui::TextColored(theme::Accent, "Glass surfaces");
                ImGui::TextDisabled("A soft material keeps the game visible behind the controls.");
            }
            ImGui::EndChild();
        }
    }
    ImGui::End();
    ImGui::PopStyleColor(11);
    ImGui::PopStyleVar(6);
    menu::renderHudChrome();
}

} // namespace mc::gui::sLGlass
