#include "ViewBobbing.hpp"

#include "Framework/Log.hpp"
#include "GUI/Widgets.hpp"
#include "Modules/impl/Visuals/Animations/Animations.hpp"
#include "SDK/Core/Game.hpp"

#include <atomic>

namespace mc {
namespace {
std::atomic<bool> g_onlyHandBobbing{false};
}

ViewBobbing::ViewBobbing()
    : Module("View Bobbing", "Controls native camera and first-person hand bobbing",
             Category::Visuals, 0)
{
    markHasSettings();
}

void ViewBobbing::onEnable()
{
    bool nativeEnabled = false;
    if (!Game::get().client().viewBobbingEnabled(&nativeEnabled) || !nativeEnabled)
    {
        if (!warnedMissingOption_)
        {
            ModuleManager::get().notifyInfo(
                "View Bobbing requires Options::viewBobbing to be enabled", 5.0f);
            warnedMissingOption_ = true;
        }
        setEnabled(false);
        return;
    }

    warnedMissingOption_ = false;
    if (!animations::ensureMatrixTranslateHook() ||
        !animations::ensureMatrixRotateHook())
    {
        ModuleManager::get().notifyInfo("View Bobbing hook unavailable", 4.0f);
        setEnabled(false);
        return;
    }
    g_onlyHandBobbing.store(onlyHandBobbing_, std::memory_order_release);
    animations::setCameraBobbingSuppressed(onlyHandBobbing_);
}

void ViewBobbing::onDisable()
{
    g_onlyHandBobbing.store(false, std::memory_order_release);
    animations::setCameraBobbingSuppressed(false);
}

void ViewBobbing::onFrame(float)
{
    if (!enabled())
        return;

    bool nativeEnabled = false;
    if (!Game::get().client().viewBobbingEnabled(&nativeEnabled) || !nativeEnabled)
    {
        if (!warnedMissingOption_)
        {
            ModuleManager::get().notifyInfo(
                "View Bobbing requires Options::viewBobbing to be enabled", 5.0f);
            warnedMissingOption_ = true;
        }
        setEnabled(false);
        return;
    }
    g_onlyHandBobbing.store(onlyHandBobbing_, std::memory_order_release);
    animations::setCameraBobbingSuppressed(onlyHandBobbing_);
}

void ViewBobbing::onShutdown()
{
    onDisable();
}

void ViewBobbing::drawSettings()
{
    if (widgets::Checkbox("Only hand bobbing##viewbobbing", &onlyHandBobbing_) &&
        enabled())
    {
        g_onlyHandBobbing.store(onlyHandBobbing_, std::memory_order_release);
        animations::setCameraBobbingSuppressed(onlyHandBobbing_);
    }
    ImGui::TextDisabled("Requires native Options::viewBobbing = true");
}

MC_REGISTER_MODULE(ViewBobbing);

}
