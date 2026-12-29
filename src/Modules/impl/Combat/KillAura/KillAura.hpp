#pragma once

#include "Modules/Module.hpp"

#include <chrono>
#include <cstdint>
#include <unordered_map>

namespace mc {

class Actor;
class KillAura;

bool guardedKillAuraFrame(KillAura* module, float dt);
bool guardedKillAuraRender(KillAura* module);

class KillAura : public Module
{
public:
    KillAura();

    void onEnable() override;
    void onFrame(float dt) override;
    void onRender() override;
    void onDisable() override;
    void drawSettings() override;

    std::string suffix() const override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& j) override;

    uintptr_t targetAddress() const { return targetAddress_; }

private:
    bool selectTarget(const Actor& local, Actor& target, float& yaw, float& pitch);
    void clearTarget();
    void updateFrame(float dt);
    void updateRender();
    void recoverFromTransientFault();

    friend bool guardedKillAuraFrame(KillAura* module, float dt);
    friend bool guardedKillAuraRender(KillAura* module);

    float range_ = 4.0f;
    float fov_ = 180.0f;
    float cps_ = 8.0f;
    float dynamicRangeValue_ = 3.0f;
    float apsMin_ = 6.0f;
    float apsMax_ = 10.0f;
    float nextAttackDelayMs_ = 125.0f;
    float swingDelaySeconds_ = 0.25f;
    int targetMode_ = 0; // Single, Multi, Switch
    int rotateMode_ = 1; // None, Normal, Flick
    bool headYaw_ = false;
    bool dynamicRange_ = false;
    bool randomizeAps_ = false;
    bool swing_ = true;
    bool swingDelay_ = false;
    bool attackThroughWalls_ = true;
    bool autoDisableOnDimensionChange_ = true;
    bool targetRing_ = true;
    bool coloredSigmaRing_ = true;
    bool debug_ = false;
    uint64_t multiTargetCursor_ = 0;
    uintptr_t targetAddress_ = 0;
    uintptr_t lastDimension_ = 0;
    // Ack de la rotacion silenciosa: el server valida la mirada contra el
    // ultimo MovePlayerPacket recibido, asi que al cambiar de objetivo el
    // aura espera a que salga uno con la rotacion nueva antes de mandar el
    // InteractPacket. rotationAckBase_ es rot::appliedCount() al armarlo.
    uintptr_t rotationTarget_ = 0;
    uint64_t rotationAckBase_ = 0;
    bool rotationPending_ = false;
    std::chrono::steady_clock::time_point rotationRequestAt_{};
    std::chrono::steady_clock::time_point retryAfter_{};
    std::chrono::steady_clock::time_point lastSwing_{};
    std::chrono::steady_clock::time_point nextAttackAt_{};
    std::unordered_map<uintptr_t, std::chrono::steady_clock::time_point>
        lastTargetAttacks_;
};

}
