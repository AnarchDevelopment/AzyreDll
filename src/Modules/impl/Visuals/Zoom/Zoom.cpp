#include "Zoom.hpp"

#include "Framework/Log.hpp"
#include "Framework/Math.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Widgets.hpp"
#include "Input/KeyNames.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Client/CameraPatch.hpp"
#include "SDK/Client/Camera.hpp"

#include <imgui.h>
#include <windows.h>

#include <cmath>
#include <cstdio>
#include <cstring>

namespace mc {

namespace {
float g_fovOverride = 0.0f;
}

float zoomFovOverride()
{
    return g_fovOverride;
}

Zoom::Zoom()
    : Module("Zoom", "Adjustable FOV zoom", Category::Visuals, 0)
{
    markHasSettings();
}

bool Zoom::ensurePatch()
{
    if (!site_)
    {
        site_ = patch::patternScanImage(off::camera::ZoomFovPattern, sizeof(off::camera::ZoomFovPattern));
        if (site_)
            MC_LOG("[Zoom] FOV site found at 0x%p", (void*)site_);
        else
        {
            MC_LOG_ERROR("[Zoom] FOV pattern not found");
            return false;
        }
    }

    if (!patch_.init(site_, off::camera::ZoomOverwrittenBytes))
        return false;
    if (!patch_.allocCave())
        return false;

    unsigned char shell[off::camera::ZoomCaveSize] = {};
    // movss xmm0, [rip+disp32] followed by a jump to the original ret.
    shell[0] = 0xF3;
    shell[1] = 0x0F;
    shell[2] = 0x10;
    shell[3] = 0x05;
    const int32_t disp = static_cast<int32_t>(off::camera::ZoomFovSlotOffset - 8);
    memcpy(shell + 4, &disp, sizeof(disp));
    shell[off::camera::ZoomJumpInstructionOffset] = 0xE9;
    const int32_t relBack = static_cast<int32_t>(
        (site_ + off::camera::ZoomOverwrittenBytes) -
        (patch_.caveAddr() + off::camera::ZoomJumpRipAfterInstruction));
    memcpy(shell + off::camera::ZoomJumpInstructionOffset + 1, &relBack, sizeof(relBack));
    const float fov = fov_;
    memcpy(shell + off::camera::ZoomFovSlotOffset, &fov, sizeof(fov));
    if (!patch_.writeCave(0, shell, sizeof(shell)))
        return false;
    appliedFov_ = fov;
    return true;
}

void Zoom::onEnable()
{
    zooming_ = false;
    keyWasDown_ = false;
    patchReady_ = ensurePatch();
}

void Zoom::onDisable()
{
    patch_.disable();
    patchReady_ = false;
    zooming_ = false;
    g_fovOverride = 0.0f;
}

void Zoom::onShutdown()
{
    patch_.disable();
    patch_.freeCave();
    patchReady_ = false;
    g_fovOverride = 0.0f;
}

void Zoom::onRender()
{
    if (!patchReady_)
        return;

    ImGuiIO& io = ImGui::GetIO();
    float dt = io.DeltaTime;

    bool menuOpen = menu::visible() || menu::hudEditing() || io.WantTextInput;

    // --- Tecla de zoom (Hold / Toggle) ---
    bool down = (key_ > 0 && key_ <= 255) && (GetAsyncKeyState(key_) & 0x8000) != 0;
    if (mode_ == 0)
    {
        // Hold: zoom mientras la tecla este presionada (y sin GUI abierta).
        zooming_ = down && !menuOpen;
    }
    else if (!menuOpen)
    {
        // Toggle: un toque activa, otro desactiva.
        if (down && !keyWasDown_)
            zooming_ = !zooming_;
    }
    keyWasDown_ = down;

    // Adjust the FOV with the wheel only while zooming outside menus.
    if (scroll_ && zooming_ && !menuOpen && io.MouseWheel != 0.0f)
    {
        const float wheel = clampf(io.MouseWheel, -10.0f, 10.0f);
        fov_ = clampf(fov_ / powf(1.25f, wheel), 30.0f, 110.0f);
    }
    // Blend both zoom transitions and wheel changes using frame time.
    // Restore the original instruction once the exit transition completes.
    if (zooming_ || patch_.enabled)
    {
        const float baseFov = readNativeFov(Game::get().client(), readGameFov());
        const float target = zooming_ ? fov_ : baseFov;
        const float current = patch_.enabled ? appliedFov_ : baseFov;
        const float k = smooth_ ? 1.0f - expf(-smoothSpeed_ * clampf(dt, 0.0f, 0.1f)) : 1.0f;
        float next = current + (target - current) * k;
        if (std::fabs(target - next) < 0.05f)
            next = target;

        if (!zooming_ && next == target)
        {
            patch_.disable();
        }
        else
        {
            if (next == appliedFov_ ||
                patch_.writeCave(off::camera::ZoomFovSlotOffset, &next, sizeof(next)))
            {
                appliedFov_ = next;
                if (!patch_.enabled && !patch_.enableJmpToCave())
                    zooming_ = false;
            }
            else
            {
                zooming_ = false;
            }
        }
    }
    g_fovOverride = patch_.enabled ? appliedFov_ : 0.0f;

    // ========================================================================
    // Camara cinematica: puerto del MouseFilter de OptiFine 1.8.9. Mientras se
    // zoomea, la rotacion persigue la intencion del mouse con el filtro de
    // deltas de OptiFine (doble suavizado + clamp anti-spike).
    // ========================================================================
    if (!smoothCam_ || !zooming_)
    {
        // OptiFine recrea los filtros al soltar el zoom (new MouseFilter()).
        camSynced_ = false;
        filterX_.reset();
        filterY_.reset();
        return;
    }

    Game& game = Game::get();
    if (!game.localFound())
    {
        camSynced_ = false;
        filterX_.reset();
        filterY_.reset();
        return;
    }

    LocalPlayer lp = game.localPlayer();
    float curYaw = lp.yaw();
    float curPitch = lp.pitch();

    if (!camSynced_)
    {
        // Al iniciar el zoom partir de la rotacion actual (sin salto).
        smoothYaw_ = curYaw;
        smoothPitch_ = curPitch;
        filterX_.reset();
        filterY_.reset();
        camSynced_ = true;
        return;
    }

    // Delta que el juego aplico este frame (la intencion del mouse), con el
    // camino mas corto para el yaw (envuelve en Â±180).
    float dYaw = fmodf(curYaw - smoothYaw_ + 540.0f, 360.0f) - 180.0f;
    float dPitch = curPitch - smoothPitch_;

    // OptiFine: filterAmount = 0.05 * f1 (f1 = (sens*0.6+0.2)^3 * 8 = 1 con la
    // sensibilidad por defecto). Aqui ademas escala con el nivel de zoom:
    // 4x = OptiFine exacto (0.05), 30x = rapido, 1x = muy lento. El "por
    // frame @60fps" se convierte a independiente del framerate.
    float amount = clampf(0.05f * camSpeed_, 0.005f, 0.6f);
    float k = 1.0f - powf(1.0f - amount, dt * 60.0f);
    float lerpK = 1.0f - powf(0.5f, dt * 60.0f);

    // El filtro acumula la intencion en `in` (nada se pierde: hay catch-up al
    // soltar el mouse) y emite deltas suavizados que aplicamos a la rotacion.
    float fYaw = filterX_.smooth(dYaw, k, lerpK);
    float fPitch = filterY_.smooth(dPitch, k, lerpK);

    smoothYaw_ += fYaw;
    smoothPitch_ += fPitch;

    if (smoothPitch_ < -90.0f)
        smoothPitch_ = -90.0f;
    if (smoothPitch_ > 90.0f)
        smoothPitch_ = 90.0f;

    mem::write<float>(lp.address() + off::player::Yaw, smoothYaw_);
    mem::write<float>(lp.address() + off::player::Pitch, smoothPitch_);
}

void Zoom::drawSettings()
{
    const char* modes[] = {"Hold", "Toggle"};
    widgets::CCombo("Mode##zoom", &mode_, modes, 2);

    // --- Picker de tecla ---
    if (listening_)
    {
        ImGui::TextDisabled("Press any key... (ESC cancels)");
        bool cancel = (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        bool bound = false;
        for (int k = 1; k < 256 && !bound; ++k)
        {
            if (k == VK_LBUTTON || k == VK_RBUTTON || k == VK_MBUTTON ||
                k == VK_XBUTTON1 || k == VK_XBUTTON2 || k == VK_INSERT)
            {
                bindPrev_[k] = (GetAsyncKeyState(k) & 0x8000) != 0;
                continue;
            }
            bool kd = (GetAsyncKeyState(k) & 0x8000) != 0;
            bool pressed = kd && !bindPrev_[k];
            bindPrev_[k] = kd;
            if (pressed)
            {
                key_ = k;
                bound = true;
            }
        }
        if (bound || cancel)
            listening_ = false;
    }
    else
    {
        char btn[96];
        snprintf(btn, sizeof(btn), "Key: %s##zoomkey",
                 key_ > 0 ? input::keyName(key_).c_str() : "None");
        if (ImGui::SmallButton(btn))
            listening_ = true;
    }

    widgets::CSlider("FOV##zoom", &fov_, 30.0f, 110.0f, "%.1f");
    widgets::Checkbox("Scroll adjusts zoom##zoom", &scroll_);
    widgets::Checkbox("Smooth Zoom##zoom", &smooth_);
    if (smooth_)
        widgets::CSlider("Smooth Speed##zoom", &smoothSpeed_, 1.0f, 20.0f, "%.1f");
    ImGui::Separator();
    widgets::Checkbox("Smooth Camera##zoom", &smoothCam_);
    if (smoothCam_)
        widgets::CSlider("Camera Speed##zoom", &camSpeed_, 0.25f, 4.0f, "%.2f");

    if (site_)
        ImGui::TextDisabled("Site: 0x%llX%s", (unsigned long long)site_,
                            patch_.enabled ? " (patched)" : "");
    else
        ImGui::TextDisabled("Site: searching pattern...");
}

nlohmann::json Zoom::saveSettings() const
{
    return nlohmann::json{
        {"mode", mode_},
        {"key", key_},
        {"fov", fov_},
        {"scroll", scroll_},
        {"smooth", smooth_},
        {"smoothSpeed", smoothSpeed_},
        {"smoothCam", smoothCam_},
        {"camSpeed", camSpeed_},
    };
}

void Zoom::loadSettings(const nlohmann::json& j)
{
    mode_ = j.value("mode", mode_);
    if (mode_ < 0 || mode_ > 1)
        mode_ = 0;
    key_ = j.value("key", key_);
    if (key_ < 0 || key_ > 255)
        key_ = 0x43;
    fov_ = clampf(j.value("fov", fov_), 30.0f, 110.0f);
    scroll_ = j.value("scroll", scroll_);
    smooth_ = j.value("smooth", smooth_);
    smoothSpeed_ = clampf(j.value("smoothSpeed", j.value("speed", smoothSpeed_)), 1.0f, 20.0f);
    smoothCam_ = j.value("smoothCam", smoothCam_);
    camSpeed_ = j.value("camSpeed", camSpeed_);
    if (camSpeed_ < 0.25f)
        camSpeed_ = 0.25f;
    if (camSpeed_ > 4.0f)
        camSpeed_ = 4.0f;
}

MC_REGISTER_MODULE(Zoom);

}
