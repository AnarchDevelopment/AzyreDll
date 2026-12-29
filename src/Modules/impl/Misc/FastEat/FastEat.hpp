#pragma once

#include "Modules/Module.hpp"

namespace mc {

class FastEat final : public Module
{
public:
    FastEat();

    void onTick() override;
    void drawSettings() override;
    nlohmann::json saveSettings() const override;
    void loadSettings(const nlohmann::json& settings) override;

private:
    bool isFood(int itemId) const;

    float speed_ = 8.0f;
    bool foodOnly_ = true;
};

} // namespace mc
