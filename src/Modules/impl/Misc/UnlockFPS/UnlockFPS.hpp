#pragma once

#include "Modules/Module.hpp"

namespace mc {

class UnlockFPS : public Module
{
public:
    UnlockFPS();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onShutdown() override;
    void drawSettings() override;

    std::string suffix() const override { return "Native + DXGI"; }

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"notify", notify_},
            {"allowTearing", tearing_},
            {"extraFrames", extraFrames_},
            {"optimizeHudBlur", optimizeHudBlur_},
            {"maxFps", maxFps_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        notify_ = j.value("notify", notify_);
        tearing_ = j.value("allowTearing", tearing_);
        extraFrames_ = j.value("extraFrames", extraFrames_);
        optimizeHudBlur_ = j.value("optimizeHudBlur", optimizeHudBlur_);
        maxFps_ = j.value("maxFps", maxFps_);
    }

private:
    void syncNativeLimit();
    void restoreNativeLimit();

    bool notify_ = true;
    bool tearing_ = true;
    bool extraFrames_ = true;
    bool optimizeHudBlur_ = true;
    bool maxFps_ = true;
    uintptr_t options_ = 0;
    bool previousNativeLimit_ = true;
    bool nativeLimitCaptured_ = false;
};

}
