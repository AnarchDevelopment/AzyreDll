#pragma once

namespace mc::pacing {

void install();
void uninstall();
void setExtraFrames(bool enabled);
void setOptimizeHudBlur(bool enabled);
bool optimizeHudBlur();
bool callbackAvailable();
bool isExtraFrame();
bool nativeSyncOff();
void updateNativeSync();
void restoreNativeSync();

}
