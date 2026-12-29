#include "UnlockFPS.hpp"
#include "GUI/Widgets.hpp"

#include "Render/DX11.hpp"
#include "Render/FramePacing.hpp"
#include "Render/FrameStats.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/UI/Hooks/ChatHook.hpp"

namespace mc {

UnlockFPS::UnlockFPS()
    : Module("UnlockFPS", "Disables native VSync and allows extra game frames between XAML updates",
             Category::Misc, 0)
{
    markHasSettings();
}

void UnlockFPS::onEnable()
{
    // Config loading can precede DXGI initialization. Apply native changes
    // from the render thread once the first game frame is available.
    pacing::setMaxFps(maxFps_);
    pacing::setExtraFrames(extraFrames_);
    pacing::setOptimizeHudBlur(optimizeHudBlur_);
    dx11::setAllowTearing(tearing_);
    dx11::setUnlockFps(true);
    if (notify_)
        chathook::display("§7[§bUnlockFPS§7]§f Sync interval set to 0. Use FPSHud to check FPS.");
}

void UnlockFPS::onDisable()
{
    dx11::setUnlockFps(false);
    pacing::restoreNativeSync();
    restoreNativeLimit();
}

void UnlockFPS::onFrame(float)
{
    pacing::setMaxFps(maxFps_);
    pacing::setExtraFrames(extraFrames_);
    pacing::setOptimizeHudBlur(optimizeHudBlur_);
    dx11::setAllowTearing(tearing_);
    if (dx11::present1Installed())
        pacing::updateNativeSync();
    syncNativeLimit();
}

void UnlockFPS::onShutdown()
{
    onDisable();
}

void UnlockFPS::syncNativeLimit()
{
    const Client client = Game::get().client();
    const uintptr_t options = client.optionsAddr();
    bool limited = false;
    if (!options || !client.frameRateLimitEnabled(&limited))
        return;

    if (options_ != options)
    {
        options_ = options;
        previousNativeLimit_ = limited;
        nativeLimitCaptured_ = true;
    }
    if (limited)
        client.setFrameRateLimitEnabled(false);
}

void UnlockFPS::restoreNativeLimit()
{
    const Client client = Game::get().client();
    if (nativeLimitCaptured_ && previousNativeLimit_ && options_ && options_ == client.optionsAddr())
        client.setFrameRateLimitEnabled(true);
    options_ = 0;
    nativeLimitCaptured_ = false;
}

void UnlockFPS::drawSettings()
{
    widgets::Checkbox("Notify on enable##fps", &notify_);
    if (widgets::Checkbox("Allow tearing##fps", &tearing_))
        dx11::setAllowTearing(tearing_);
    if (widgets::Checkbox("Extra XAML frames##fps", &extraFrames_))
        pacing::setExtraFrames(extraFrames_);
    if (widgets::Checkbox("Max FPS##fps", &maxFps_))
        pacing::setMaxFps(maxFps_);
    if (maxFps_)
        ImGui::TextDisabled("Pauses HUD blur and MotionBlur during gameplay.");
    else if (widgets::Checkbox("Optimize HUD blur##fps", &optimizeHudBlur_))
        pacing::setOptimizeHudBlur(optimizeHudBlur_);

    const float fps = dx11::presentedFps();
    if (fps > 0.f)
        ImGui::TextDisabled("%.1f FPS  |  %.2f ms/frame", fps, 1000.f / fps);
    ImGui::TextDisabled("Tearing support: %s", dx11::swapchainTearingSupported() ? "yes" : "no");
    ImGui::TextDisabled("XAML callback: %s", pacing::callbackAvailable() ? "available" : "unavailable");
    if (enabled())
        ImGui::TextDisabled("VSync: %s", pacing::nativeSyncOff() ? "native off + DXGI" : "DXGI only");
}

MC_REGISTER_MODULE(UnlockFPS);

}
