#pragma once

#include "Framework/Math.hpp"
#include "Modules/Module.hpp"

#include <cstdint>
#include <unordered_map>
#include <vector>

namespace mc {

struct CameraView;

class KillEffect : public Module
{
public:
    KillEffect();

    void onEnable() override;
    void onDisable() override;
    void onRender() override;
    void drawSettings() override;

    std::string suffix() const override { return "Burst"; }

    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& settings) override;

private:
    struct TargetTrack
    {
        uint64_t runtimeId = 0;
        uint64_t lastSeenMs = 0;
        uint64_t missingSinceMs = 0;
        Vec3 position{};
        bool positionValid = false;
    };

    struct BurstParticle
    {
        Vec3 position{};
        Vec3 velocity{};
        float age = 0.0f;
        float lifetime = 0.8f;
        float size = 0.045f;
        float hueOffset = 0.0f;
    };

    struct RingEffect
    {
        Vec3 center{};
        float age = 0.0f;
        float lifetime = 0.65f;
    };

    void spawnEffect(const Vec3& center);
    void updateAndDraw(const CameraView& camera, float dt);
    float random01();

    std::unordered_map<uintptr_t, TargetTrack> targets_;
    std::vector<BurstParticle> particles_;
    std::vector<RingEffect> rings_;
    uint32_t rng_ = 0xA71E5EEDu;

    bool burstEnabled_ = true;
    bool ringEnabled_ = true;
    float duration_ = 0.85f;
    int particleCount_ = 28;
    float effectScale_ = 1.0f;
};

}
