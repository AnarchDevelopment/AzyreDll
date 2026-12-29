#pragma once

#include "Modules/Module.hpp"

#include "Framework/Math.hpp"

#include <chrono>
#include <cstdint>
#include <vector>

namespace mc {

class Actor;

class TeleportAura : public Module
{
public:
    TeleportAura();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onRender() override;
    void drawSettings() override;
    std::string suffix() const override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

private:
    bool buildPath(const Vec3& start, const Vec3& target,
                   std::vector<Vec3>& out) const;
    bool attackAlongPath(const Actor& target, const Vec3& home,
                         uint64_t expectedRuntimeId,
                         const std::vector<Vec3>& path);

    float range_ = 32.0f;
    float aps_ = 8.0f;
    int mode_ = 0; // Single / Multiple
    bool renderPath_ = true;

    uintptr_t targetAddress_ = 0;
    uintptr_t lastMultipleTargetAddress_ = 0;
    uintptr_t dimension_ = 0;
    Vec3 pathOrigin_{};
    std::vector<Vec3> path_;
    std::chrono::steady_clock::time_point lastTargetUpdate_{};
    std::chrono::steady_clock::time_point nextAttackAt_{};
};

}
