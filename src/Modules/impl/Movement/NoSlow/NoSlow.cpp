#include "NoSlow.hpp"
#include "GUI/Widgets.hpp"

#include "Framework/Math.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Client/MoveInputHandler.hpp"

#include <imgui.h>
#include <windows.h>

#include <cmath>

namespace mc {

namespace {

constexpr float kVanillaSprintSpeed = 0.30f;
constexpr float kVanillaWalkSpeed = 0.123f;

// Teclas de movimiento (WASD). El slow solo pesa si hay desplazamiento
// intencionado: sin input no se escribe velocidad (nada de aceleron parado).
bool keyDown(int vk)
{
    return (GetAsyncKeyState(vk) & 0x8000) != 0;
}

void readMoveKeys(float& fwd, float& str)
{
    fwd = 0.0f;
    str = 0.0f;
    if (keyDown('W'))
        fwd += 1.0f;
    if (keyDown('S'))
        fwd -= 1.0f;
    if (keyDown('D'))
        str += 1.0f;
    if (keyDown('A'))
        str -= 1.0f;
}

} // namespace

NoSlow::NoSlow()
    : Module("NoSlow", "Cancels the item-use slowdown without adding speed", Category::Movement, 0)
{
    markHasSettings();
}

void NoSlow::onEnable()
{
    freeSpeed_ = 0.0f;
    writes_ = 0;
    if (!MoveInputHandler::installNoSlowHook())
        MC_LOG_ERROR("[NoSlow] Native movement hook unavailable");
}

void NoSlow::onDisable()
{
    freeSpeed_ = 0.0f;
    usingItem_ = false;
    MoveInputHandler::uninstallNoSlowHook();
}

void NoSlow::onTick()
{
    Game& game = Game::get();
    if (!game.localFound())
    {
        freeSpeed_ = 0.0f;
        usingItem_ = false;
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        return;
    }

    LocalPlayer local = game.localPlayer();
    Vec3 vel = local.velocity();
    const float speed = vecLength2D(vel);
    if (!std::isfinite(speed) || !std::isfinite(vel.y))
    {
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        return;
    }

    float fwd = 0.0f;
    float str = 0.0f;
    readMoveKeys(fwd, str);
    const bool hasInput = (std::fabs(fwd) > 0.01f || std::fabs(str) > 0.01f);

    // --- Referencia: velocidad horizontal LIBRE ---
    // Solo se muestrea cuando el jugador no esta usando item. Con input y
    // movimiento real, esa es la velocidad que el slow intenta recortar;
    // sin input se deja decaer para no arrastrar inercia de hace rato.
    // ticksUsingItem is the reliable native state; mouse state covers the
    // first frame before the game advances that counter.
    usingItem_ = local.isUsingItem() || keyDown(VK_RBUTTON);
    if (!usingItem_)
    {
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        if (hasInput && speed > 0.02f)
            freeSpeed_ = speed;
        else if (!hasInput && freeSpeed_ > 0.0f)
            freeSpeed_ *= 0.85f;
        return;
    }

    if (onlyGround_ && !local.onGround())
    {
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        return;
    }
    if (!hasInput)
    {
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        return; // usando item parado: el vanilla ya lo deja quieto
    }

    const float target = freeSpeed_ >= 0.02f
        ? std::min(freeSpeed_, kVanillaSprintSpeed)
        : kVanillaWalkSpeed;
    if (target < 0.02f)
    {
        MoveInputHandler::setNoSlowMovementMultiplier(1.0f);
        return;
    }

    // Keep a previously learned bypass multiplier through the use session;
    // resetting it as soon as speed recovered caused a 20Hz on/off oscillation.
    if (speed >= target - 0.005f)
        return;

    // Scale the native movement vector at its consumption point. Writing the
    // Actor velocity from Present was too late and was overwritten by the
    // next physics step.
    const float multiplier = std::clamp(target / speed, 1.0f, 5.0f);
    MoveInputHandler::setNoSlowMovementMultiplier(multiplier);

    if (debug_)
    {
        ++writes_;
        if ((writes_ % 20) == 1)
            MC_LOG("[NoSlow] input scale %.2f (speed=%.3f free=%.3f)",
                   multiplier, speed, freeSpeed_);
    }
}

void NoSlow::drawSettings()
{
    widgets::Checkbox("Only on ground##ns", &onlyGround_);
    widgets::Checkbox("Debug##ns", &debug_);

    ImGui::Separator();
    ImGui::TextDisabled("free=%.3f  using=%s  writes=%d",
                        freeSpeed_, usingItem_ ? "yes" : "no", writes_);
}

MC_REGISTER_MODULE(NoSlow);

}
