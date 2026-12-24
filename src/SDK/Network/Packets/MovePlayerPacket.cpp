#include "MovePlayerPacket.hpp"

#include "SDK/UI/Hooks/ChatHook.hpp"

#include <array>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>

namespace mc::packets {

namespace {

std::mutex g_templateMutex;
std::array<unsigned char, MovePlayerPacket::CopySize> g_template{};
bool g_templateReady = false;
std::atomic<bool> g_captureEnabled{false};

} // namespace

void MovePlayerPacket::setTemplateCaptureEnabled(bool enabled)
{
    if (enabled)
    {
        std::lock_guard<std::mutex> lock(g_templateMutex);
        g_templateReady = false;
    }
    g_captureEnabled.store(enabled, std::memory_order_release);
}

bool MovePlayerPacket::templateCaptureEnabled()
{
    return g_captureEnabled.load(std::memory_order_acquire);
}

bool MovePlayerPacket::captureTemplate(uintptr_t address)
{
    if (!templateCaptureEnabled() || !address ||
        mem::read<uintptr_t>(address) != mem::resolve(VTableRva))
        return false;

    std::array<unsigned char, CopySize> copy{};
    if (!mem::rawRead(copy.data(), address, copy.size()))
        return false;

    std::lock_guard<std::mutex> lock(g_templateMutex);
    g_template = copy;
    g_templateReady = true;
    return true;
}

bool MovePlayerPacket::sendPosition(const Vec3& position, bool onGround)
{
    if (!LayoutConfirmed || !std::isfinite(position.x) ||
        !std::isfinite(position.y) || !std::isfinite(position.z))
        return false;

    std::array<unsigned char, CopySize> packet{};
    {
        std::lock_guard<std::mutex> lock(g_templateMutex);
        if (!g_templateReady)
            return false;
        packet = g_template;
    }

    std::memcpy(packet.data() + XOffset, &position.x, sizeof(float));
    std::memcpy(packet.data() + YOffset, &position.y, sizeof(float));
    std::memcpy(packet.data() + ZOffset, &position.z, sizeof(float));
    // TeleportAura follows Rise's C04 position route: each path waypoint is a
    // normal position update marked grounded. Other callers retain the native
    // onGround bit unless they explicitly request this behavior.
    if (onGround)
    {
        const uint8_t grounded = 1;
        std::memcpy(packet.data() + OnGroundOffset, &grounded, sizeof(grounded));
    }
    return chathook::sendRawPacket(packet.data());
}

} // namespace mc::packets
