#include "FreeLook.hpp"

#include "Features/Rotation.hpp"
#include "Features/RotationHelper.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Client/MoveInputHandler.hpp"
#include "Framework/Math.hpp"

#include <cmath>

namespace mc {

namespace {
constexpr unsigned kRotationRefreshMs = 500;
constexpr int kFreeLookPriority = rot::PrioVisual;
}

FreeLook::FreeLook()
    : Module("FreeLook", "Look around while keeping the player facing unchanged",
             Category::Visuals, 0)
{
}

void FreeLook::onEnable()
{
    actor_ = 0;
    options_ = 0;
    savedYaw_ = 0.0f;
    savedPitch_ = 0.0f;
    savedPerspective_ = -1;
    captured_ = false;
    perspectiveCaptured_ = false;
    MoveInputHandler::installMovementYawHook();
}

void FreeLook::onFrame(float /*dt*/)
{
    Game& game = Game::get();
    LocalPlayer player = game.localPlayer();
    if (!player.valid() || !player.isLocal())
    {
        // Match Solstice's lifecycle: a held FreeLook cannot remain latched
        // across disconnects or while the local actor is absent.
        setEnabled(false);
        return;
    }

    const Client client = game.client();
    if (client.valid())
    {
        const uintptr_t currentOptions = client.optionsAddr();
        const int perspective = client.perspective();
        if (currentOptions && perspective >= 0 &&
            (!perspectiveCaptured_ || options_ != currentOptions))
        {
            options_ = currentOptions;
            savedPerspective_ = perspective;
            perspectiveCaptured_ = true;
        }

        // Rise forces rear third-person only for the duration of FreeLook;
        // preserve the user's original mode and restore it on release.
        if (perspectiveCaptured_ && options_ == currentOptions &&
            perspective != off::options::ThirdPersonBack)
            client.setPerspective(off::options::ThirdPersonBack);
    }

    const uintptr_t currentActor = player.address();
    if (!captured_ || actor_ != currentActor)
    {
        // A respawn can replace LocalPlayer while the module is active. Drop
        // the old requests and capture the new actor's camera orientation.
        if (captured_)
        {
            rot::clear(kFreeLookPriority);
            rotation_helper::clearClientRotation(kFreeLookPriority);
        }

        actor_ = currentActor;
        savedYaw_ = player.yaw();
        savedPitch_ = player.pitch();
        captured_ = std::isfinite(savedYaw_) && std::isfinite(savedPitch_);
        if (!captured_)
            return;
    }

    // Actor yaw/pitch remain available to the game as camera input. The
    // packet hook and render-scoped model helper hold the orientation that
    // was active when FreeLook started.
    MoveInputHandler::setMovementYawOffset(
        wrapDegrees(player.yaw() - savedYaw_));
    rot::request(savedPitch_, savedYaw_, kRotationRefreshMs,
                 kFreeLookPriority);
    rotation_helper::requestClientRotation(
        player, savedYaw_, savedPitch_, kFreeLookPriority);
}

void FreeLook::clearRotation(bool restoreCamera)
{
    if (restoreCamera && captured_ && actor_ &&
        Game::get().localAddr() == actor_)
    {
        LocalPlayer player(actor_);
        if (player.valid() && player.isLocal())
        {
            // FreeLook release returns the camera to the body direction that
            // was captured at activation, avoiding a body snap to the last
            // free-look angle.
            player.setYaw(savedYaw_);
            player.setPitch(savedPitch_);
        }
    }

    rot::clear(kFreeLookPriority);
    rotation_helper::clearClientRotation(kFreeLookPriority);
    MoveInputHandler::setMovementYawOffset(0.0f);
    restorePerspective();
    actor_ = 0;
    captured_ = false;
}

void FreeLook::restorePerspective()
{
    if (perspectiveCaptured_ && savedPerspective_ >= 0 &&
        Game::get().client().optionsAddr() == options_)
        Game::get().client().setPerspective(savedPerspective_);

    options_ = 0;
    savedPerspective_ = -1;
    perspectiveCaptured_ = false;
}

void FreeLook::onDisable()
{
    clearRotation(true);
}

void FreeLook::onShutdown()
{
    clearRotation(true);
    MoveInputHandler::uninstallMovementYawHook();
}

MC_REGISTER_MODULE(FreeLook);

}
