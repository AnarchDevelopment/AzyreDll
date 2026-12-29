#include "Sprint.hpp"

#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Client/MoveInputHandler.hpp"
#include "SDK/Engine/VTable/VTables.hpp"

#include <imgui.h>
#include <cstring>

namespace mc {

namespace {

}

Sprint::Sprint()
    : Module("Sprint", "Automatic vanilla or omnidirectional sprint", Category::Movement, 0)
{
    markHasSettings();
}

void Sprint::onEnable()
{
    if (!site_)
    {
        static const unsigned char pattern[] = {
            0x0F, 0xB6, 0x41, 0x63, 0x48, 0x8D, 0x2D,
            0x39, 0xE0, 0xC3, 0x00,
        };
        site_ = patch::patternScanImage(pattern, sizeof(pattern));
        if (site_)
            MC_LOG("[Sprint] Pattern found at 0x%p", (void*)site_);
        else
            MC_LOG_ERROR("[Sprint] Pattern not found");
    }

    if (!site_)
        return;

    if (!sprintPatch_.init(site_, 11))
    {
        MC_LOG_ERROR("[Sprint] Failed to initialize sprint patch");
        return;
    }
    if (!sprintPatch_.allocCave())
        return;

    // The old patch skipped the original LEA that initializes RBP with the
    // LocalPlayer vtable. Rebuild that value in the cave before returning so
    // the surrounding native routine keeps its original control flow.
    unsigned char shell[64] = {};
    int p = 0;

    shell[p++] = 0xB8; // mov eax, 6 (sprint state)
    const int sprintValue = 6;
    std::memcpy(shell + p, &sprintValue, sizeof(sprintValue));
    p += sizeof(sprintValue);

    shell[p++] = 0x48; // mov rbp, imm64 (LocalPlayer vtable)
    shell[p++] = 0xBD;
    const uintptr_t localPlayerVtable = mem::resolve(vt::LocalPlayer);
    std::memcpy(shell + p, &localPlayerVtable, sizeof(localPlayerVtable));
    p += sizeof(localPlayerVtable);

    shell[p++] = 0xE9; // return after the overwritten movzx + lea
    const uintptr_t retAddr = sprintPatch_.addr + sprintPatch_.overwriteLen;
    const int32_t relBack = static_cast<int32_t>(
        retAddr - (sprintPatch_.caveAddr() + p + sizeof(int32_t)));
    std::memcpy(shell + p, &relBack, sizeof(relBack));
    p += sizeof(relBack);

    if (!sprintPatch_.writeCave(0, shell, static_cast<size_t>(p)) ||
        !sprintPatch_.enableJmpToCave())
    {
        MC_LOG_ERROR("[Sprint] Failed to enable sprint patch");
        return;
    }

    if (!MoveInputHandler::installOmniSprintHook())
    {
        MC_LOG_ERROR("[Sprint] Failed to install OmniSprint movement hook");
        sprintPatch_.disable();
        return;
    }

    updateOmniMode();
    MC_LOG("[Sprint] %s mode enabled at 0x%p",
           legit_ ? "Legit" : "Omni", (void*)site_);
}

void Sprint::updateOmniMode()
{
    MoveInputHandler::setOmniSprintEnabled(!legit_);
}

void Sprint::onFrame(float /*dt*/)
{
    if (enabled())
        updateOmniMode();
}

void Sprint::onDisable()
{
    MoveInputHandler::uninstallOmniSprintHook();
    sprintPatch_.disable();
}

void Sprint::onShutdown()
{
    onDisable();
    sprintPatch_.freeCave();
}

void Sprint::drawSettings()
{
    widgets::Checkbox("Legit##sprint", &legit_);

    if (site_)
        ImGui::TextDisabled("Site: 0x%llX%s%s",
                           (unsigned long long)site_,
                           sprintPatch_.enabled ? " (patched)" : "",
                           legit_ ? " [vanilla direction]" : " [omnidirectional hook]");
    else
        ImGui::TextDisabled("Site: searching pattern...");
}

nlohmann::json Sprint::saveSettings() const
{
    return nlohmann::json{{"legit", legit_}};
}

void Sprint::loadSettings(const nlohmann::json& j)
{
    legit_ = j.value("legit", legit_);
}

MC_REGISTER_MODULE(Sprint);

}
