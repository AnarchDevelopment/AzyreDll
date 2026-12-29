#pragma once

struct tagMSG;

namespace mc::keygate {

// Called by the shared user32 message hooks.
void gateMessage(tagMSG* msg);
bool panelOpen();

// Armar al abrir el panel; al desarmar queda una gracia corta para que el
// KEYDOWN de salida no despierte la pausa del juego.
void setArmed(bool armed);
// Bloquea T para Bedrock únicamente mientras hay LocalPlayer. La DLL detecta
// la misma tecla por su estado asíncrono y abre CustomChat.
void setTBlockArmed(bool armed);
bool shouldBlockT();
bool shouldCaptureKeyboard();


}
