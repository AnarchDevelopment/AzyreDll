#pragma once

namespace mc::sound {

enum class ModuleSoundStyle
{
    Celestial,
    Pop,
};

void setModule(void* moduleHandle);
bool init();
void shutdown();

ModuleSoundStyle moduleSoundStyle();
void setModuleSoundStyle(ModuleSoundStyle style);

void playOn();
void playOff();
// Staff alert (Sounds/Alert.wav) — louder than the toggle sounds.
void playAlert();
void playStartup();

}
