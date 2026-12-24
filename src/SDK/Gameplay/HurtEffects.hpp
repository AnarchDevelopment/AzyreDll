#pragma once

namespace mc::hurteffects {

bool installHitColorHook();
void setHitColorEnabled(bool enabled);
void setHitColor(float r, float g, float b, float a);
void uninstallHitColorHook();

void setCameraShakeScale(float scale);
float scaleCameraShakeAngle(uintptr_t caller, float angle);

}
