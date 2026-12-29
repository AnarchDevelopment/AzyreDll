#pragma once

namespace mc::hurteffects {

bool installHitColorHook();
void setHitColorEnabled(bool enabled);
void setHitColor(float r, float g, float b, float a);
void uninstallHitColorHook();

void setCameraShakeScale(float scale);
float scaleCameraShakeAngle(uintptr_t caller, float angle);

// Rebuilds the rotation part of sub_140313CB0 for the SDK projection. The
// native matrix contains a roll that cannot be represented by the old
// yaw/pitch-only worldToScreen helper, so Camera.hpp consumes this when it
// uses its fallback projection.
bool cameraHurtAngles(uintptr_t actor, float renderAlpha,
                     float& yawDelta, float& rollDelta);

}
