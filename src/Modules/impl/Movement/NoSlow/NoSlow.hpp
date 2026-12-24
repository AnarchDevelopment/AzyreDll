#pragma once

#include "Modules/Module.hpp"
#include "Framework/Math.hpp"

namespace mc {

// NoSlow — repone únicamente la velocidad perdida durante el uso de ítems.
// La referencia se aprende mientras se mueve sin usar ítems y queda limitada
// a la velocidad vanilla de sprint. La componente Y nunca se modifica.
class NoSlow : public Module
{
public:
    NoSlow();

    void onEnable() override;
    void onDisable() override;
    void onTick() override;
    void drawSettings() override;

    std::string suffix() const override
    {
        return usingItem_ ? "Using" : "Idle";
    }

    nlohmann::json saveSettings() const override
    {
        return nlohmann::json{
            {"onlyGround", onlyGround_},
            {"debug", debug_},
        };
    }

    void loadSettings(const nlohmann::json& j) override
    {
        onlyGround_ = j.value("onlyGround", onlyGround_);
        debug_ = j.value("debug", debug_);
    }

private:
    bool onlyGround_ = false;
    bool debug_ = false;

    // Ultima velocidad horizontal alcanzada sin el slow.
    float freeSpeed_ = 0.0f;
    bool usingItem_ = false;
    int writes_ = 0;
};

}
