#pragma once

namespace mc::pacing {

void install();
void uninstall();
void setExtraFrames(bool enabled);
void setOptimizeHudBlur(bool enabled);
bool optimizeHudBlur();
void setMaxFps(bool enabled);
bool maxFps();
bool skipGameplayBlur();
bool callbackAvailable();
bool isExtraFrame();
bool nativeSyncOff();
void updateNativeSync();
void restoreNativeSync();

}
