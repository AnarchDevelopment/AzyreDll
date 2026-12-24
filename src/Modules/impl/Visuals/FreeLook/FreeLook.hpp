#pragma once

#include "Modules/Module.hpp"

namespace mc {

class FreeLook : public Module
{
public:
    FreeLook();

    void onEnable() override;
    void onDisable() override;
    void onFrame(float dt) override;
    void onShutdown() override;

    // FreeLook behaves like Rise/Solstice: the bind is a hold key, not a
    // toggle. The camera is free only while the key remains down.
    bool holdToActivate() const override { return true; }

private:
    void clearRotation(bool restoreCamera);
    void restorePerspective();

    uintptr_t actor_ = 0;
    uintptr_t options_ = 0;
    float savedYaw_ = 0.0f;
    float savedPitch_ = 0.0f;
    int savedPerspective_ = -1;
    bool captured_ = false;
    bool perspectiveCaptured_ = false;
};

}
