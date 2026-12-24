#pragma once

#include <cstdint>

namespace mc::mainmenu
{
enum class Action
{
    Play,
    Options,
    Skins,
};

bool install();
void uninstall();
void observeLocalPlayer(bool present);
bool active();
bool invoke(Action action);
bool playScreenActive();
uintptr_t playScreenController();
void suspendPlayScreenOverlay();
bool invokePlayCreateWorld();
bool invokePlayAddServer();
bool invokePlaySelection(uintptr_t model, int index, int mode, int group);
void setStartScreenActive(bool active);
bool startScreenActive();
}
