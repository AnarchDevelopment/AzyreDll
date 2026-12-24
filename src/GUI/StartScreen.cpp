#include "StartScreen.hpp"

#include "Render/DX11.hpp"
#include "GUI/Menu.hpp"
#include "Modules/impl/Interface/Interface.hpp"
#include "SDK/UI/MainMenuActions.hpp"
#include "SDK/UI/PlayScreenData.hpp"

#include <imgui.h>
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace mc::startscreen
{
namespace
{
enum class Page { Home, Worlds, Servers, EditWorld, AddServer, CreateWorld };
Page g_page = Page::Home;
ui::NetworkWorldGroup g_serverGroup = ui::NetworkWorldGroup::SavedServers;
bool g_altsOpen = false;
bool g_ownsCapture = false;
int g_editWorldIndex = -1;
std::array<char, 65> g_editWorldName{};
ui::LocalWorldSettings g_editWorldSettings{};
std::array<char, 65> g_createWorldName{};
ui::LocalWorldSettings g_createWorldSettings{};
std::set<std::string> g_worldsBeforeCreate;
bool g_pendingCreateSettings = false;
std::array<char, 6> g_newServerPortText{ '1','9','1','3','2','\0' };
std::array<char, 65> g_newServerName{};
std::array<char, 256> g_newServerAddress{};
bool g_confirmDeleteWorld = false;
bool g_editSettingsValid = false;
std::set<int> g_deletedWorlds;
std::map<int, std::string> g_renamedWorlds;
std::string g_operationMessage;

struct WindowEndGuard
{
    ~WindowEndGuard() { ImGui::End(); }
};

struct ChildEndGuard
{
    ~ChildEndGuard() { ImGui::EndChild(); }
};

int decimalOnly(ImGuiInputTextCallbackData* data)
{
    if (data->EventChar && (data->EventChar < '0' || data->EventChar > '9'))
        return 1;
    return 0;
}

void copyText(char* destination, size_t capacity, const std::string& value)
{
    if (!capacity)
        return;
    std::snprintf(destination, capacity, "%s", value.c_str());
}

bool menuButton(const char* id, const char* label, const ImVec2& pos,
                const ImVec2& size, bool wide = true, bool selected = false)
{
    (void)wide;
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##hitbox", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool held = ImGui::IsItemActive();
    const bool pressed = ImGui::IsItemClicked(ImGuiMouseButton_Left);

    const ImGuiID animId = ImGui::GetID("##hover");
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float hover = storage->GetFloat(animId, 0.0f);
    const float hoverTarget = hovered ? 1.0f : 0.0f;
    hover += (hoverTarget - hover) *
        (1.0f - std::exp(-ImGui::GetIO().DeltaTime * 16.0f));
    storage->SetFloat(animId, hover);

    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 max(pos.x + size.x, pos.y + size.y);
    const float press = held ? 0.055f : 0.0f;
    const ImU32 fill = selected ? IM_COL32(49, 49, 111, 246)
        : ImGui::ColorConvertFloat4ToU32(ImVec4(
            0.035f + hover * 0.035f + press,
            0.045f + hover * 0.045f + press,
            0.085f + hover * 0.12f + press, 0.94f));
    const ImU32 border = ImGui::ColorConvertFloat4ToU32(ImVec4(
        0.36f + hover * 0.22f, 0.29f + hover * 0.17f,
        0.64f + hover * 0.30f, 0.36f + hover * 0.48f));
    const ImU32 text = selected ? IM_COL32(231, 232, 255, 255)
        : ImGui::ColorConvertFloat4ToU32(ImVec4(
        0.50f + hover * 0.18f, 0.53f + hover * 0.16f,
        0.84f + hover * 0.12f, 0.96f));
    const float lift = hover * 1.5f;
    dl->AddRectFilled(ImVec2(pos.x, pos.y - lift), ImVec2(max.x, max.y - lift), fill, 10.0f);
    dl->AddRect(ImVec2(pos.x, pos.y - lift), ImVec2(max.x, max.y - lift),
                border, 10.0f, 0, 1.0f + hover * 0.65f);

    ImFont* font = dx11::riseFont();
    if (font)
        ImGui::PushFont(font, 0.0f);
    const ImVec2 labelSize = ImGui::CalcTextSize(label);
    dl->AddText(ImVec2(pos.x + (size.x - labelSize.x) * 0.5f,
                       pos.y + (size.y - labelSize.y) * 0.5f), text, label);
    if (font)
        ImGui::PopFont();
    ImGui::PopID();
    return pressed;
}

bool inputText(const char* id, const char* label, char* value, size_t capacity,
               const ImVec2& pos, float width, ImGuiInputTextFlags flags = 0)
{
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddText(ImVec2(pos.x, pos.y - 23.0f), IM_COL32(163, 168, 194, 235), label);
    ImGui::PushID(id);
    const ImGuiID animId = ImGui::GetID("##field");
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float focus = storage->GetFloat(animId, 0.0f);
    const ImVec2 max(pos.x + width, pos.y + 42.0f);
    dl->AddRectFilled(pos, max, IM_COL32(9, 12, 24, 238), 9.0f);

    ImGui::SetCursorScreenPos(ImVec2(pos.x + 1.0f, pos.y + 1.0f));
    ImGui::SetNextItemWidth(width - 2.0f);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, ImVec4(0, 0, 0, 0));
    ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.91f, 0.92f, 0.97f, 1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, 0.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 8.0f);
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, ImVec2(12.0f, 12.0f));
    ImGuiInputTextCallback callback =
        (flags & ImGuiInputTextFlags_CallbackCharFilter) ? decimalOnly : nullptr;
    const bool changed = ImGui::InputText("##field", value, capacity, flags,
                                          callback, nullptr);
    const bool hovered = ImGui::IsItemHovered();
    const bool active = ImGui::IsItemActive();
    ImGui::PopStyleVar(3);
    ImGui::PopStyleColor(4);

    const float focusTarget = active ? 1.0f : hovered ? 0.35f : 0.0f;
    focus += (focusTarget - focus) *
        (1.0f - std::exp(-ImGui::GetIO().DeltaTime * 18.0f));
    storage->SetFloat(animId, focus);
    const ImU32 border = ImGui::ColorConvertFloat4ToU32(ImVec4(
        0.30f + focus * 0.24f, 0.25f + focus * 0.18f,
        0.53f + focus * 0.34f, 0.35f + focus * 0.62f));
    dl->AddRect(pos, max, border, 9.0f, 0, 1.0f + focus * 0.7f);
    ImGui::PopID();
    return changed;
}

bool customToggle(const char* id, const char* label, bool& value, const ImVec2& pos)
{
    const ImVec2 size(50.0f, 27.0f);
    ImGui::PushID(id);
    ImGui::SetCursorScreenPos(pos);
    ImGui::InvisibleButton("##toggle", size);
    const bool hovered = ImGui::IsItemHovered();
    const bool clicked = ImGui::IsItemClicked(ImGuiMouseButton_Left);
    if (clicked) value = !value;
    const ImGuiID idValue = ImGui::GetID("##progress");
    ImGuiStorage* storage = ImGui::GetStateStorage();
    float t = storage->GetFloat(idValue, value ? 1.0f : 0.0f);
    const float target = value ? 1.0f : 0.0f;
    t += (target - t) * (1.0f - std::exp(-ImGui::GetIO().DeltaTime * 15.0f));
    storage->SetFloat(idValue, t);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 knobCenter(pos.x + 13.0f + t * 24.0f, pos.y + size.y * 0.5f);
    dl->AddRectFilled(pos, ImVec2(pos.x + size.x, pos.y + size.y),
        value ? IM_COL32(72, 91, 190, 245) :
            hovered ? IM_COL32(35, 40, 65, 240) : IM_COL32(24, 28, 44, 230), 14.0f);
    dl->AddCircleFilled(knobCenter, 9.0f, IM_COL32(239, 241, 250, 255), 20);
    dl->AddText(ImVec2(pos.x + size.x + 14.0f, pos.y + 5.0f),
                IM_COL32(196, 200, 220, 245), label);
    ImGui::PopID();
    return clicked;
}

void gameModeSelector(const char* id, int& mode, const ImVec2& pos, float width)
{
    const char* labels[] = { "Survival", "Creative" };
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddText(ImVec2(pos.x, pos.y - 23.0f), IM_COL32(163, 168, 194, 235), "Game mode");
    const float gap = 8.0f;
    const float optionW = (width - gap) * 0.5f;
    for (int i = 0; i < 2; ++i)
    {
        const ImVec2 itemPos(pos.x + i * (optionW + gap), pos.y);
        const ImVec2 itemMax(itemPos.x + optionW, itemPos.y + 42.0f);
        ImGui::PushID(id);
        ImGui::PushID(i);
        ImGui::SetCursorScreenPos(itemPos);
        ImGui::InvisibleButton("##mode", ImVec2(optionW, 42.0f));
        const bool hovered = ImGui::IsItemHovered();
        if (ImGui::IsItemClicked(ImGuiMouseButton_Left))
            mode = i;
        dl->AddRectFilled(itemPos, itemMax,
            mode == i ? IM_COL32(48, 52, 112, 245)
                      : hovered ? IM_COL32(17, 21, 39, 244) : IM_COL32(9, 12, 24, 238), 9.0f);
        dl->AddRect(itemPos, itemMax,
            mode == i ? IM_COL32(148, 130, 255, 220)
                      : IM_COL32(82, 71, 126, 145), 9.0f);
        const ImVec2 textSize = ImGui::CalcTextSize(labels[i]);
        dl->AddText(ImVec2(itemPos.x + (optionW - textSize.x) * 0.5f,
                           itemPos.y + 13.0f),
                    mode == i ? IM_COL32(231, 232, 255, 255)
                              : IM_COL32(167, 172, 198, 245), labels[i]);
        ImGui::PopID();
        ImGui::PopID();
    }
}

void releaseCapture()
{
    if (g_ownsCapture)
    {
        menu::setUiCapture(false);
        g_ownsCapture = false;
    }
}

bool beginOverlay(const ImGuiIO& io)
{
    ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowSize(io.DisplaySize, ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration |
        ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize |
        ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoBackground |
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse |
        ImGuiWindowFlags_NoNavFocus;
    return ImGui::Begin("##AzyreStartScreen", nullptr, flags);
}

void coverNativeWidgets(const ImGuiIO& io)
{
    ImGui::GetWindowDrawList()->AddRectFilled(
        ImVec2(0.0f, 0.0f), io.DisplaySize, IM_COL32(1, 2, 8, 224));
}

void drawBrand(ImDrawList* dl, float centerX, float y)
{
    ImFont* logoFont = dx11::hudFont();
    if (logoFont)
        ImGui::PushFont(logoFont, 48.0f);
    const char* logo = "Azyre";
    const ImVec2 logoSize = ImGui::CalcTextSize(logo);
    dl->AddText(ImVec2(centerX - logoSize.x * 0.5f, y),
                IM_COL32(229, 231, 243, 248), logo);
    if (logoFont)
        ImGui::PopFont();

    const char* version = "1.1.1";
    const ImVec2 versionSize = ImGui::CalcTextSize(version);
    dl->AddText(ImVec2(centerX - versionSize.x * 0.5f, y + 53.0f),
                IM_COL32(150, 153, 180, 185), version);
}

bool renderWorlds(const ImGuiIO& io)
{
    const float panelW = (io.DisplaySize.x < 760.0f) ? 600.0f : 840.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 420.0f : 560.0f;
    const ImVec2 panel((io.DisplaySize.x - panelW) * 0.5f,
                       (io.DisplaySize.y - panelH) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float centerX = panel.x + panelW * 0.5f;
    drawBrand(dl, centerX, panel.y - 80.0f);

    dl->AddRectFilled(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                      IM_COL32(5, 8, 17, 222), 16.0f);
    dl->AddRect(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                IM_COL32(104, 83, 168, 112), 16.0f);
    ImGui::SetCursorScreenPos(ImVec2(panel.x + 24.0f, panel.y + 18.0f));
    ImGui::TextColored(ImVec4(0.66f, 0.68f, 1.0f, 1.0f), "Your worlds");
    ImGui::SameLine(panel.x + panelW - 204.0f);
    if (menuButton("##create_world", "Create world",
            ImVec2(panel.x + panelW - 204.0f, panel.y + 18.0f),
            ImVec2(180.0f, 36.0f)))
    {
        g_createWorldName.fill(0);
        copyText(g_createWorldName.data(), g_createWorldName.size(), "New World");
        g_createWorldSettings = {};
        g_operationMessage.clear();
        g_page = Page::CreateWorld;
    }
    if (!g_operationMessage.empty())
    {
        ImGui::SetCursorScreenPos(ImVec2(panel.x + 26.0f, panel.y + 52.0f));
        ImGui::TextDisabled("%s", g_operationMessage.c_str());
    }

    const auto worlds = ui::localWorlds();
    if (g_pendingCreateSettings)
    {
        const auto created = std::find_if(worlds.begin(), worlds.end(), [](const auto& world)
        {
            return world.name == g_createWorldName.data() &&
                !g_worldsBeforeCreate.contains(world.name);
        });
        if (created != worlds.end())
        {
            if (ui::writeLocalWorldSettings(created->index, g_createWorldSettings))
                g_operationMessage = "Custom game mode and day settings were applied. Reopen the world to use them.";
            else
                g_operationMessage = "The world was created, but its custom settings could not be saved.";
            g_pendingCreateSettings = false;
            g_worldsBeforeCreate.clear();
        }
    }
    const float listX = panel.x + 20.0f;
    const float listY = panel.y + (g_operationMessage.empty() ? 62.0f : 82.0f);
    const float listW = panelW - 40.0f;
    const float listH = panelH - (g_operationMessage.empty() ? 78.0f : 98.0f);
    ImGui::SetCursorScreenPos(ImVec2(listX, listY));
    ImGui::BeginChild("##AzyreWorldList", ImVec2(listW, listH),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ChildEndGuard worldListEnd;
    if (worlds.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled("No local worlds are available.");
    }
    else
    {
        for (const auto& world : worlds)
        {
            if (g_deletedWorlds.contains(world.index))
                continue;
            const auto renamed = g_renamedWorlds.find(world.index);
            const std::string& displayName = renamed == g_renamedWorlds.end()
                ? world.name : renamed->second;
            const ImVec2 rowPos = ImGui::GetCursorScreenPos();
            const float editW = 142.0f;
            const float playW = 110.0f;
            const float rowGap = 8.0f;
            const float nameW = listW - 30.0f - editW - playW - rowGap * 2.0f;
            char id[48]{};
            std::snprintf(id, sizeof(id), "##world_%d", world.index);
            if (menuButton(id, displayName.c_str(), rowPos, ImVec2(nameW, 52.0f)))
                ui::openLocalWorld(world.index);
            const float actionX = rowPos.x + nameW + rowGap;
            if (menuButton((std::string("##world_edit_") + std::to_string(world.index)).c_str(),
                           "Edit / Delete", ImVec2(actionX, rowPos.y), ImVec2(editW, 52.0f)))
            {
                g_editWorldIndex = world.index;
                copyText(g_editWorldName.data(), g_editWorldName.size(), displayName);
                g_editWorldSettings = {};
                g_editSettingsValid = ui::readLocalWorldSettings(
                    world.index, g_editWorldSettings);
                if (!g_editSettingsValid)
                    g_operationMessage = "Could not read world settings. Close the world before editing.";
                else
                    g_operationMessage.clear();
                g_editWorldSettings.gameMode = std::clamp(g_editWorldSettings.gameMode, 0, 1);
                g_page = Page::EditWorld;
                return true;
            }
            if (menuButton((std::string("##world_play_") + std::to_string(world.index)).c_str(),
                           "Play", ImVec2(actionX + editW + rowGap, rowPos.y),
                           ImVec2(playW, 52.0f)))
                ui::openLocalWorld(world.index);
            ImGui::Dummy(ImVec2(1.0f, 8.0f));
        }
    }
    return true;
}

bool renderServers(const ImGuiIO& io)
{
    const float panelW = (io.DisplaySize.x < 760.0f) ? 600.0f : 840.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 440.0f : 560.0f;
    const ImVec2 panel((io.DisplaySize.x - panelW) * 0.5f,
                       (io.DisplaySize.y - panelH) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const float centerX = panel.x + panelW * 0.5f;
    drawBrand(dl, centerX, panel.y - 80.0f);
    dl->AddRectFilled(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                      IM_COL32(5, 8, 17, 222), 16.0f);
    dl->AddRect(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                IM_COL32(104, 83, 168, 112), 16.0f);

    ImGui::SetCursorScreenPos(ImVec2(panel.x + 24.0f, panel.y + 18.0f));
    ImGui::TextColored(ImVec4(0.66f, 0.68f, 1.0f, 1.0f), "Multiplayer");
    ImGui::SameLine(panel.x + panelW - 204.0f);
    if (menuButton("##open_add_server", "Add server",
            ImVec2(panel.x + panelW - 204.0f, panel.y + 18.0f),
            ImVec2(180.0f, 36.0f)))
    {
        g_newServerName.fill(0);
        g_newServerAddress.fill(0);
        g_newServerPortText = { '1','9','1','3','2','\0' };
        g_operationMessage.clear();
        g_page = Page::AddServer;
        return true;
    }

    int selectedGroup = g_serverGroup == ui::NetworkWorldGroup::SavedServers ? 0
        : g_serverGroup == ui::NetworkWorldGroup::Lan ? 1 : 2;
    const char* labels[] = { "Saved servers", "LAN", "Friends" };
    const ui::NetworkWorldGroup groups[] = {
        ui::NetworkWorldGroup::SavedServers,
        ui::NetworkWorldGroup::Lan,
        ui::NetworkWorldGroup::Friends,
    };
    for (int i = 0; i < 3; ++i)
    {
        const std::string label = std::string(labels[i]) + " (" +
            std::to_string(ui::networkWorldCount(groups[i])) + ")";
        const ImVec2 tabPos(panel.x + 24.0f + i * 180.0f, panel.y + 66.0f);
        if (menuButton((std::string("##server_group_") + std::to_string(i)).c_str(),
                label.c_str(), tabPos, ImVec2(170.0f, 34.0f), true,
                selectedGroup == i))
        {
            selectedGroup = i;
            g_serverGroup = groups[i];
        }
    }
    if (!g_operationMessage.empty())
    {
        ImGui::SetCursorScreenPos(ImVec2(panel.x + 26.0f, panel.y + 99.0f));
        ImGui::TextDisabled("%s", g_operationMessage.c_str());
    }

    const float listX = panel.x + 20.0f;
    const float listY = panel.y + (g_operationMessage.empty() ? 108.0f : 128.0f);
    const float listW = panelW - 40.0f;
    const float listH = panelH - (g_operationMessage.empty() ? 132.0f : 152.0f);
    ImGui::SetCursorScreenPos(ImVec2(listX, listY));
    ImGui::BeginChild("##AzyreServerList", ImVec2(listW, listH),
                      ImGuiChildFlags_Borders, ImGuiWindowFlags_AlwaysVerticalScrollbar);
    ChildEndGuard serverListEnd;
    const auto worlds = ui::networkWorlds(g_serverGroup);
    if (worlds.empty())
    {
        ImGui::Spacing();
        ImGui::TextDisabled(g_serverGroup == ui::NetworkWorldGroup::Lan
            ? "No LAN games are currently visible."
            : g_serverGroup == ui::NetworkWorldGroup::Friends
                ? "No joinable friends are currently listed."
                : "No saved servers are available.");
    }
    else
    {
        for (const auto& world : worlds)
        {
            const ImVec2 rowPos = ImGui::GetCursorScreenPos();
            const float rowH = 72.0f;
            const float joinW = 112.0f;
            const float rowW = listW - 30.0f;
            const float cardW = rowW - joinW - 10.0f;
            ImGui::SetCursorScreenPos(rowPos);
            const std::string rowId = "##server_" + std::to_string(world.index);
            ImGui::InvisibleButton(rowId.c_str(), ImVec2(cardW, rowH));
            const bool hovered = ImGui::IsItemHovered();
            const bool selected = ImGui::IsItemClicked(ImGuiMouseButton_Left);
            ImDrawList* rowDraw = ImGui::GetWindowDrawList();
            const ImVec2 cardMax(rowPos.x + cardW, rowPos.y + rowH);
            rowDraw->AddRectFilled(rowPos, cardMax,
                hovered ? IM_COL32(17, 21, 39, 245) : IM_COL32(10, 13, 24, 228), 10.0f);
            rowDraw->AddRect(rowPos, cardMax,
                hovered ? IM_COL32(135, 107, 227, 190) : IM_COL32(94, 73, 157, 95),
                10.0f, 0, hovered ? 1.6f : 1.0f);

            std::string title = world.name;
            if (!world.version.empty())
                title += "  -  v" + world.version;
            if (title.empty())
                title = g_serverGroup == ui::NetworkWorldGroup::Lan ? "LAN game" :
                    g_serverGroup == ui::NetworkWorldGroup::Friends ? "Friend world" : "Server";
            const ImU32 titleColor = hovered ? IM_COL32(183, 185, 255, 255)
                                               : IM_COL32(225, 227, 241, 250);
            rowDraw->AddText(ImVec2(rowPos.x + 16.0f, rowPos.y + 12.0f),
                             titleColor, title.c_str());

            std::string info = world.details;
            if (!world.players.empty())
            {
                if (!info.empty())
                    info += "   |   ";
                info += world.players;
            }
            if (!info.empty())
            {
                rowDraw->PushClipRect(ImVec2(rowPos.x + 14.0f, rowPos.y + 35.0f),
                                      ImVec2(cardMax.x - 12.0f, cardMax.y - 6.0f), true);
                rowDraw->AddText(ImVec2(rowPos.x + 16.0f, rowPos.y + 42.0f),
                                 IM_COL32(157, 162, 185, 235), info.c_str());
                rowDraw->PopClipRect();
            }

            if (selected || menuButton((std::string("##server_join_") +
                                std::to_string(world.index)).c_str(),
                                "Join", ImVec2(rowPos.x + rowW - joinW, rowPos.y + 9.0f),
                                ImVec2(joinW, rowH - 18.0f)))
            {
                ui::connectNetworkWorld(world.index, g_serverGroup);
            }
            ImGui::Dummy(ImVec2(1.0f, 8.0f));
        }
    }
    return true;
}

void drawFormPanel(const ImGuiIO& io, const char* title, Page backPage)
{
    const float panelW = (io.DisplaySize.x < 760.0f) ? 540.0f : 660.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 360.0f : 430.0f;
    const ImVec2 panel((io.DisplaySize.x - panelW) * 0.5f,
                       (io.DisplaySize.y - panelH) * 0.5f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    drawBrand(dl, panel.x + panelW * 0.5f, panel.y - 80.0f);
    dl->AddRectFilled(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                      IM_COL32(5, 8, 17, 238), 16.0f);
    dl->AddRect(panel, ImVec2(panel.x + panelW, panel.y + panelH),
                IM_COL32(104, 83, 168, 142), 16.0f);
    ImGui::SetCursorScreenPos(ImVec2(panel.x + 26.0f, panel.y + 22.0f));
    ImGui::TextColored(ImVec4(0.72f, 0.72f, 1.0f, 1.0f), "%s", title);
    if (menuButton("##form_back", "Back",
            ImVec2(panel.x + panelW - 124.0f, panel.y + 18.0f),
            ImVec2(96.0f, 34.0f)))
        g_page = backPage;
}

bool renderWorldEditor(const ImGuiIO& io)
{
    drawFormPanel(io, "Edit world", Page::Worlds);
    const float panelW = (io.DisplaySize.x < 760.0f) ? 540.0f : 660.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 360.0f : 430.0f;
    const float x = (io.DisplaySize.x - panelW) * 0.5f + 28.0f;
    const float y = (io.DisplaySize.y - panelH) * 0.5f + 86.0f;
    inputText("world_name", "World name", g_editWorldName.data(),
              g_editWorldName.size(), ImVec2(x, y + 18.0f), panelW - 56.0f);

    gameModeSelector("world_mode", g_editWorldSettings.gameMode,
                     ImVec2(x, y + 102.0f), panelW - 56.0f);
    customToggle("world_always_day", "Always Day",
                 g_editWorldSettings.alwaysDay, ImVec2(x, y + 170.0f));
    ImGui::SetCursorScreenPos(ImVec2(x, y + 218.0f));
    ImGui::TextDisabled("Settings are saved to level.dat when the world is closed.");

    const float actionY = (io.DisplaySize.y + panelH) * 0.5f - 68.0f;
    if (g_editSettingsValid && menuButton("##world_save", "Save changes", ImVec2(x, actionY),
                   ImVec2(180.0f, 40.0f)))
    {
        const bool settingsSaved = ui::writeLocalWorldSettings(
            g_editWorldIndex, g_editWorldSettings);
        const bool renamed = settingsSaved &&
            ui::renameLocalWorld(g_editWorldIndex, g_editWorldName.data());
        if (renamed)
        {
            g_renamedWorlds[g_editWorldIndex] = g_editWorldName.data();
            g_operationMessage = "World name and settings saved.";
            g_page = Page::Worlds;
        }
        else
        {
            g_operationMessage = "One or more changes could not be saved. Close the world and retry.";
        }
    }
    if (!g_editSettingsValid)
    {
        ImGui::SetCursorScreenPos(ImVec2(x, actionY - 26.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.56f, 0.62f, 1.0f),
                           "Saving is disabled until the world settings can be read.");
    }
    if (menuButton("##world_delete", "Delete world",
            ImVec2(x + 194.0f, actionY), ImVec2(150.0f, 40.0f)))
    {
        g_confirmDeleteWorld = true;
    }

    if (g_confirmDeleteWorld)
    {
        ImDrawList* dl = ImGui::GetWindowDrawList();
        const ImVec2 modalPos(io.DisplaySize.x * 0.5f - 210.0f,
                              io.DisplaySize.y * 0.5f - 88.0f);
        const ImVec2 modalSize(420.0f, 176.0f);
        dl->AddRectFilled(modalPos,
            ImVec2(modalPos.x + modalSize.x, modalPos.y + modalSize.y),
            IM_COL32(5, 8, 18, 252), 14.0f);
        dl->AddRect(modalPos,
            ImVec2(modalPos.x + modalSize.x, modalPos.y + modalSize.y),
            IM_COL32(145, 87, 125, 210), 14.0f);
        ImGui::SetCursorScreenPos(ImVec2(modalPos.x + 22.0f, modalPos.y + 22.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.52f, 0.65f, 1.0f), "Delete this world permanently?");
        ImGui::SetCursorScreenPos(ImVec2(modalPos.x + 22.0f, modalPos.y + 55.0f));
        ImGui::TextDisabled("The saved world folder and all of its data will be removed.");
        const float buttonY = modalPos.y + 112.0f;
        if (menuButton("##world_confirm_delete", "Delete permanently",
                ImVec2(modalPos.x + 22.0f, buttonY), ImVec2(210.0f, 40.0f)))
        {
            if (ui::deleteLocalWorld(g_editWorldIndex))
            {
                g_deletedWorlds.insert(g_editWorldIndex);
                g_renamedWorlds.erase(g_editWorldIndex);
                g_operationMessage = "World deleted.";
                g_page = Page::Worlds;
            }
            else
            {
                g_operationMessage = "Could not identify this world's storage folder; nothing was deleted.";
            }
            g_confirmDeleteWorld = false;
        }
        if (menuButton("##world_cancel_delete", "Cancel",
                ImVec2(modalPos.x + 244.0f, buttonY), ImVec2(150.0f, 40.0f)))
        {
            g_confirmDeleteWorld = false;
        }
    }
    return true;
}

bool renderAddServer(const ImGuiIO& io)
{
    drawFormPanel(io, "Add server", Page::Servers);
    const float panelW = (io.DisplaySize.x < 760.0f) ? 540.0f : 660.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 360.0f : 430.0f;
    const float x = (io.DisplaySize.x - panelW) * 0.5f + 28.0f;
    const float y = (io.DisplaySize.y - panelH) * 0.5f + 82.0f;
    inputText("server_name", "Server name", g_newServerName.data(),
              g_newServerName.size(), ImVec2(x, y + 8.0f), 480.0f);
    inputText("server_address", "Address", g_newServerAddress.data(),
              g_newServerAddress.size(), ImVec2(x, y + 82.0f), 480.0f);
    inputText("server_port", "Port", g_newServerPortText.data(),
              g_newServerPortText.size(), ImVec2(x, y + 156.0f), 180.0f,
              ImGuiInputTextFlags_CharsDecimal | ImGuiInputTextFlags_CharsNoBlank |
              ImGuiInputTextFlags_CallbackCharFilter);

    if (menuButton("##add_server_submit", "Add server",
            ImVec2(x, (io.DisplaySize.y + panelH) * 0.5f - 68.0f),
            ImVec2(180.0f, 40.0f)))
    {
        int port = 0;
        const char* begin = g_newServerPortText.data();
        const char* end = begin + std::strlen(begin);
        const auto parsed = std::from_chars(begin, end, port);
        if (parsed.ec == std::errc{} && parsed.ptr == end && port >= 1 && port <= 65535 &&
            ui::addExternalServer(g_newServerName.data(), g_newServerAddress.data(), port))
        {
            g_operationMessage = "Server saved. Return to the title screen and reopen Multiplayer to refresh the list.";
            g_page = Page::Servers;
        }
        else
        {
            g_operationMessage = "Server could not be saved. Check the fields and active game data folder.";
        }
    }
    return true;
}

bool renderCreateWorld(const ImGuiIO& io)
{
    drawFormPanel(io, "Create world", Page::Worlds);
    const float panelW = (io.DisplaySize.x < 760.0f) ? 540.0f : 660.0f;
    const float panelH = (io.DisplaySize.y < 600.0f) ? 360.0f : 430.0f;
    const float x = (io.DisplaySize.x - panelW) * 0.5f + 28.0f;
    const float y = (io.DisplaySize.y - panelH) * 0.5f + 86.0f;
    inputText("new_world_name", "World name", g_createWorldName.data(),
              g_createWorldName.size(), ImVec2(x, y + 8.0f), panelW - 56.0f);

    gameModeSelector("new_world_mode", g_createWorldSettings.gameMode,
                     ImVec2(x, y + 94.0f), panelW - 56.0f);
    customToggle("new_world_always_day", "Always Day",
                 g_createWorldSettings.alwaysDay, ImVec2(x, y + 156.0f));

    ImGui::SetCursorScreenPos(ImVec2(x, y + 202.0f));
    ImGui::TextWrapped("Bedrock performs world generation. Continue to its save screen and enter the same name; Azyre applies these two settings to the saved world when it returns to the list.");

    const float actionY = (io.DisplaySize.y + panelH) * 0.5f - 68.0f;
    if (menuButton("##create_world_continue", "Continue to world creation",
                   ImVec2(x, actionY), ImVec2(250.0f, 40.0f)))
    {
        const std::string name = g_createWorldName.data();
        if (name.empty())
        {
            g_operationMessage = "Enter a world name first.";
            return true;
        }

        g_worldsBeforeCreate.clear();
        for (const auto& world : ui::localWorlds())
            g_worldsBeforeCreate.insert(world.name);
        g_pendingCreateSettings = true;
        g_page = Page::Home;
        if (!mainmenu::invokePlayCreateWorld())
        {
            g_pendingCreateSettings = false;
            g_page = Page::CreateWorld;
            g_operationMessage = "Bedrock could not open its world creation screen.";
        }
    }
    if (!g_operationMessage.empty())
    {
        ImGui::SetCursorScreenPos(ImVec2(x, actionY - 28.0f));
        ImGui::TextColored(ImVec4(1.0f, 0.64f, 0.72f, 1.0f), "%s",
                           g_operationMessage.c_str());
    }
    return true;
}
}

bool render()
{
    if (!gui::customInterface())
    {
        mainmenu::setStartScreenActive(false);
        releaseCapture();
        g_page = Page::Home;
        return false;
    }

    const bool selectorActive = g_page != Page::Home && mainmenu::playScreenActive();
    const bool homeActive = !selectorActive && mainmenu::active();
    if (!homeActive && !selectorActive)
    {
        mainmenu::setStartScreenActive(false);
        releaseCapture();
        g_page = Page::Home;
        g_altsOpen = false;
        g_deletedWorlds.clear();
        g_renamedWorlds.clear();
        g_operationMessage.clear();
        return false;
    }

    mainmenu::setStartScreenActive(true);

    if (!g_ownsCapture)
    {
        menu::setUiCapture(true);
        g_ownsCapture = true;
    }

    ImGuiIO& io = ImGui::GetIO();
    if (io.DisplaySize.x < 1.0f || io.DisplaySize.y < 1.0f)
        return false;

    const bool rootVisible = beginOverlay(io);
    WindowEndGuard rootEnd;
    if (!rootVisible)
        return false;
    coverNativeWidgets(io);

    if (selectorActive && g_page == Page::Worlds)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            g_page = Page::Home;
            releaseCapture();
            return false;
        }
        const bool result = renderWorlds(io);
        return result;
    }
    if (selectorActive && g_page == Page::Servers)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
        {
            g_page = Page::Home;
            releaseCapture();
            return false;
        }
        const bool result = renderServers(io);
        return result;
    }
    if (selectorActive && g_page == Page::EditWorld)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            g_page = Page::Worlds;
        const bool result = renderWorldEditor(io);
        return result;
    }
    if (selectorActive && g_page == Page::AddServer)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            g_page = Page::Servers;
        const bool result = renderAddServer(io);
        return result;
    }
    if (selectorActive && g_page == Page::CreateWorld)
    {
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            g_page = Page::Worlds;
        const bool result = renderCreateWorld(io);
        return result;
    }

    const float panelW = (io.DisplaySize.x < 740.0f) ? 320.0f : 360.0f;
    const float buttonH = 48.0f;
    const float gap = 12.0f;
    const float x = (io.DisplaySize.x - panelW) * 0.5f;
    const float y = io.DisplaySize.y * 0.405f;
    ImDrawList* dl = ImGui::GetWindowDrawList();

    drawBrand(dl, x + panelW * 0.5f, y - 78.0f);

    if (menuButton("##start_singleplayer", "Singleplayer",
            ImVec2(x, y), ImVec2(panelW, buttonH)))
    {
        g_page = Page::Worlds;
        mainmenu::invoke(mainmenu::Action::Play);
    }

    if (menuButton("##start_multiplayer", "Multiplayer",
            ImVec2(x, y + buttonH + gap), ImVec2(panelW, buttonH)))
    {
        g_page = Page::Servers;
        mainmenu::invoke(mainmenu::Action::Play);
    }

    const float halfW = (panelW - gap) * 0.5f;
    const float lowerY = y + (buttonH + gap) * 2.0f;
    if (menuButton("##start_options", "Options",
            ImVec2(x, lowerY), ImVec2(halfW, buttonH), false))
        mainmenu::invoke(mainmenu::Action::Options);
    if (menuButton("##start_alts", "Alts",
            ImVec2(x + halfW + gap, lowerY), ImVec2(halfW, buttonH), false))
        g_altsOpen = true;

    if (menuButton("##start_skins", "Skins",
            ImVec2(x, lowerY + buttonH + 10.0f), ImVec2(panelW, 36.0f)))
        mainmenu::invoke(mainmenu::Action::Skins);

    if (g_altsOpen)
    {
        const ImVec2 modalSize(410.0f, 210.0f);
        ImGui::SetNextWindowSize(modalSize, ImGuiCond_Always);
        ImGui::SetNextWindowPos(ImVec2((io.DisplaySize.x - modalSize.x) * 0.5f,
                                      (io.DisplaySize.y - modalSize.y) * 0.5f),
                                ImGuiCond_Always);
        if (ImGui::Begin("Alt accounts", &g_altsOpen,
                ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse |
                ImGuiWindowFlags_NoSavedSettings))
        {
            ImGui::TextWrapped("This build currently uses the active Bedrock profile. Switching to an offline username from this panel is not connected to the game's session/authentication system yet.");
            ImGui::Spacing();
            ImGui::TextDisabled("No account data is changed here.");
        }
        ImGui::End();
    }

    return true;
}
}
