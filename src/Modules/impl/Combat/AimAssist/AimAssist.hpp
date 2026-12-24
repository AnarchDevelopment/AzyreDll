#pragma once

#include "Modules/Module.hpp"

#include <chrono>
#include <cstdint>

namespace mc {

class AimAssist : public Module
{
public:
    AimAssist();

    void onFrame(float dt) override;
    void onDisable() override;
    void drawSettings() override;

    std::string suffix() const override
    {
        char buf[32];
        snprintf(buf, sizeof(buf), "H:%.2f V:%.2f", speedH_, speedV_);
        return buf;
    }

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"range", range_},
            {"fov", fov_},
            {"speedH", speedH_},
            {"speedV", speedV_},
            {"onlyWeapons", onlyWeapons_},
            {"stickyTarget", stickyTarget_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        range_ = j.value("range", range_);
        fov_ = j.value("fov", fov_);
        speedH_ = j.value("speedH", speedH_);
        speedV_ = j.value("speedV", speedV_);
        onlyWeapons_ = j.value("onlyWeapons", onlyWeapons_);
        stickyTarget_ = j.value("stickyTarget", stickyTarget_);
    }

private:
    void clearStickyTarget();

    float range_ = 4.0f;
    float fov_ = 90.0f;
    float speedH_ = 0.35f;
    float speedV_ = 0.25f;
    bool onlyWeapons_ = false;
    bool stickyTarget_ = false;
    std::uint64_t stickyTargetId_ = 0;
    std::uintptr_t stickyTargetAddress_ = 0;
    std::chrono::steady_clock::time_point stickyLastSeen_{};
};

}
