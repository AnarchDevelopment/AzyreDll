#include "Velocity.hpp"
#include "SDK/Core/Game.hpp"
#include "GUI/Menu.hpp"

#include "GUI/Widgets.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Network/Packets/SetEntityMotionPacket.hpp"

#include <imgui.h>
#include <mutex>
#include <cmath>
#include <atomic>

namespace mc {

namespace {

std::atomic<bool> g_active{false};
std::atomic<int> g_chance{100};
std::atomic<int> g_hPercent{100};
std::atomic<int> g_vPercent{100};

std::atomic<unsigned int> g_totalPackets{0};
std::atomic<unsigned int> g_modified{0};
std::atomic<unsigned int> g_skipped{0};
using Motion = packets::SetEntityMotionPacket;
std::atomic<bool> g_jumpReset{false};
std::atomic<float> g_lastVx{}, g_lastVy{}, g_lastVz{};

struct Impact
{
    uintptr_t actor = 0;
    uint64_t id = 0;
    ULONGLONG time = 0;
};

std::mutex impactMutex;
Impact pending;
Impact lastRoll;

void clearImpacts()
{
    std::lock_guard lock(impactMutex);
    pending = {};
    lastRoll = {};
}

thread_local uint32_t g_rng = GetTickCount() ^ GetCurrentThreadId() ^ 0x12345678u;

uint32_t randNext()
{
    uint32_t x = g_rng;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    g_rng = x;
    return x;
}

bool rollChance(int pct)
{
    if (pct <= 0)
        return false;
    if (pct >= 100)
        return true;
    return (randNext() % 100) < (uint32_t)pct;
}

// LegacyClientNetworkHandler resolves the packet ID in the current level,
// then tail-calls actor->setMotion(packet + 0x18). Scope the shared setter
// to that exact vector, including across nested packet dispatch.
constexpr uintptr_t kHandleMotion = 0x249AA0;
constexpr uintptr_t kSetMotion = 0x4B5830;
using HandleFn = uintptr_t(__fastcall*)(void*, void*, void*);
using SetMotionFn = uintptr_t(__fastcall*)(uintptr_t, const Vec3*);
HandleFn oHandle = nullptr;
SetMotionFn oSetMotion = nullptr;
thread_local const Vec3* packetMotion = nullptr;
bool g_installed = false;
std::atomic<unsigned> g_remote{0};

uintptr_t __fastcall hkHandle(void* handler, void* sender, void* packet)
{
    const auto previous = packetMotion;
    packetMotion = reinterpret_cast<const Vec3*>(
        reinterpret_cast<uintptr_t>(packet) + Motion::VelocityXOffset);
    __try { return oHandle(handler, sender, packet); }
    __finally { packetMotion = previous; }
}

uintptr_t __fastcall hkSetMotion(uintptr_t actor, const Vec3* motion)
{
    if (!packetMotion || motion != packetMotion || !g_active.load())
        return oSetMotion(actor, motion);

    const auto local = Game::get().localPlayer();
    if (!actor || actor != local.address() || !local.isLocal())
    {
        if (++g_remote == 1)
            MC_LOG("[Velocity] ignored recipient=%p local=%p", (void*)actor, (void*)local.address());
        return oSetMotion(actor, motion);
    }

    const Vec3 incoming = *motion;
    if (!std::isfinite(incoming.x) || !std::isfinite(incoming.y) || !std::isfinite(incoming.z))
        return oSetMotion(actor, motion);

    const auto count = ++g_totalPackets;
    if (g_jumpReset.load())
    {
        const bool grounded = local.onGround();
        const auto result = oSetMotion(actor, motion);
        if (grounded && (incoming.x != 0.f || incoming.z != 0.f))
        {
            std::lock_guard lock(impactMutex);
            if (g_active.load() && g_jumpReset.load())
                pending = {actor, local.runtimeId(), GetTickCount64()};
        }
        if (count <= 5)
            MC_LOG("[Velocity] Jump Reset local=%p grounded=%d", (void*)actor, grounded);
        return result;
    }

    if (!rollChance(g_chance.load()))
    {
        ++g_skipped;
        return oSetMotion(actor, motion);
    }
    const float horizontal = g_hPercent.load() * 0.01f;
    const float vertical = g_vPercent.load() * 0.01f;
    const Vec3 scaled{incoming.x * horizontal, incoming.y * vertical, incoming.z * horizontal};
    const auto result = oSetMotion(actor, &scaled);
    ++g_modified;
    g_lastVx.store(scaled.x);
    g_lastVy.store(scaled.y);
    g_lastVz.store(scaled.z);
    if (count <= 5)
        MC_LOG("[Velocity] local=%p motion=(%.3f,%.3f,%.3f) applied=(%.3f,%.3f,%.3f)",
               (void*)actor, incoming.x, incoming.y, incoming.z, scaled.x, scaled.y, scaled.z);
    return result;
}

bool installHook()
{
    if (g_installed)
        return true;
    constexpr uint8_t handlerBytes[] = {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0x49,0x50};
    constexpr uint8_t setterBytes[] = {0x8B,0x02,0x89,0x41,0x30,0x8B,0x42,0x04,0x89,0x41,0x34};
    const auto handler = mem::resolve(kHandleMotion);
    const auto setter = mem::resolve(kSetMotion);
    uint8_t h[sizeof(handlerBytes)], v[sizeof(setterBytes)];
    if (!mem::rawRead(h, handler, sizeof(h)) || !mem::rawRead(v, setter, sizeof(v)) ||
        !std::equal(h, h + sizeof(h), handlerBytes) || !std::equal(v, v + sizeof(v), setterBytes))
    {
        MC_LOG_ERROR("[Velocity] motion handler signature mismatch");
        return false;
    }
    if (!hook::create(reinterpret_cast<void*>(setter), reinterpret_cast<void*>(&hkSetMotion),
                      reinterpret_cast<void**>(&oSetMotion)))
        return false;
    if (!hook::create(reinterpret_cast<void*>(handler), reinterpret_cast<void*>(&hkHandle),
                      reinterpret_cast<void**>(&oHandle)))
    {
        hook::remove(reinterpret_cast<void*>(setter));
        oSetMotion = nullptr;
        return false;
    }
    g_installed = true;
    MC_LOG("[Velocity] client motion handler and actor setter installed");
    return true;
}

}

Velocity::Velocity()
    : Module("Velocity", "",
             Category::Combat, 0)
{
    markHasSettings();
}

void Velocity::syncSettings()
{
    g_chance.store(chance_);
    g_hPercent.store(hPercent_);
    g_vPercent.store(vPercent_);
    g_jumpReset.store(mode_ == 1);
    clearImpacts();
}

void Velocity::onEnable()
{
    syncSettings();
    g_remote.store(0);
    g_totalPackets.store(0);
    g_modified.store(0);
    g_skipped.store(0);
    g_active.store(installHook());
}

void Velocity::onFrame(float)
{
    if (mode_ != 1 || !g_active.load())
        return;

    const auto local = Game::get().localPlayer();
    const auto now = GetTickCount64();
    {
        std::lock_guard lock(impactMutex);
        if (!pending.actor)
            return;
        // Motion and damage can arrive in either order. Discard the request
        // on leaving the ground, switching worlds, or missing the damage window.
        if (now - pending.time > 150 || pending.actor != local.address() ||
            !local.isLocal() || local.runtimeId() != pending.id || !local.onGround() ||
            menu::uiOwnsInput() || Game::get().client().chatOpen())
        {
            pending = {};
            return;
        }
        const int timer = mem::read<int>(pending.actor + off::player::HurtRenderTime);
        const int duration = mem::read<int>(pending.actor + off::player::HurtDuration);
        if (timer <= 0 || duration < timer || duration - timer > 3)
            return;
        const Impact impact = pending;
        pending = {};
        if (lastRoll.actor == impact.actor && lastRoll.id == impact.id && now - lastRoll.time < 200)
            return;
        lastRoll = {impact.actor, impact.id, now};
    }

    if (!rollChance(jumpChance_))
        return;
    const uintptr_t jump = mem::read<uintptr_t>(local.vtable() + 0x668);
    if (jump == mem::resolve(off::fn::PlayerJumpFromGround))
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(jump)(local.address());
}

void Velocity::onDisable()
{
    g_active.store(false);
    clearImpacts();
}

void Velocity::onShutdown()
{
    onDisable();
    if (g_installed)
    {
        hook::remove(reinterpret_cast<void*>(mem::resolve(kHandleMotion)));
        hook::remove(reinterpret_cast<void*>(mem::resolve(kSetMotion)));
    }
    oSetMotion = nullptr;
    g_installed = false;
    oHandle = nullptr;
}

void Velocity::drawSettings()
{
    static const char* const modes[] = {"Standard", "Jump Reset"};
    if (widgets::CCombo("Mode##vel", &mode_, modes, 2))
        syncSettings();
    if (mode_ == 1)
    {
        widgets::CSlider("Chance##jumpReset", &jumpChance_, 0, 100, "%d%%");
        return;
    }

    if (widgets::CSlider("Chance##vel", &chance_, 0, 100, "%d%%"))
        g_chance.store(chance_);
    if (ImGui::Button("Legit##vel")) { chance_ = 40; g_chance.store(40); }
    ImGui::SameLine();
    if (ImGui::Button("Low##vel")) { chance_ = 60; g_chance.store(60); }
    ImGui::SameLine();
    if (ImGui::Button("Mid##vel")) { chance_ = 80; g_chance.store(80); }
    ImGui::SameLine();
    if (ImGui::Button("Aggr##vel")) { chance_ = 95; g_chance.store(95); }
    ImGui::SameLine();
    if (ImGui::Button("Max##vel")) { chance_ = 100; g_chance.store(100); }

    if (widgets::CSlider("Horizontal (X/Z)##vel", &hPercent_, 0, 100, "%d%%"))
        g_hPercent.store(hPercent_);
    if (widgets::CSlider("Vertical (Y)##vel", &vPercent_, 0, 100, "%d%%"))
        g_vPercent.store(vPercent_);

    ImGui::Separator();
    ImGui::TextDisabled("Hook: LocalPlayer motion%s",
                        g_installed ? "" : " - not installed");
    ImGui::TextDisabled("Modified: %u   Skipped: %u   Total: %u",
                        g_modified.load(), g_skipped.load(), g_totalPackets.load());
    ImGui::TextDisabled("My entity: %llu", Game::get().localPlayer().runtimeId());
    ImGui::TextDisabled("Last vel: (%.2f, %.2f, %.2f)", g_lastVx.load(), g_lastVy.load(), g_lastVz.load());
}

MC_REGISTER_MODULE(Velocity);

}
