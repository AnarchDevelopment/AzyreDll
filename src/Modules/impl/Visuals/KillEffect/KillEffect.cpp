#include "KillEffect.hpp"

#include "GUI/Theme.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Client/Camera.hpp"
#include "SDK/Core/Game.hpp"

#include <algorithm>
#include <cmath>
#include <windows.h>

namespace mc {
namespace {

constexpr float kEffectPi = 3.14159265358979323846f;
constexpr uint64_t kMissingConfirmMs = 180;
constexpr uint64_t kTrackExpiryMs = 8000;
constexpr float kMaxKillDistance = 32.0f;

ImU32 withAlpha(ImU32 color, float alpha)
{
    const ImU32 a = static_cast<ImU32>(std::clamp(alpha, 0.0f, 1.0f) * 255.0f);
    return (color & 0x00FFFFFFu) | (a << 24);
}

} // namespace

KillEffect::KillEffect()
    : Module("KillEffect", "Renders a themed burst when a recently hit player disappears",
             Category::Visuals, 0)
{
    markHasSettings();
}

void KillEffect::onEnable()
{
    targets_.clear();
    particles_.clear();
    rings_.clear();
    rng_ = 0xA71E5EEDu ^ static_cast<uint32_t>(GetTickCount64());
}

void KillEffect::onDisable()
{
    targets_.clear();
    particles_.clear();
    rings_.clear();
}

float KillEffect::random01()
{
    rng_ ^= rng_ << 13;
    rng_ ^= rng_ >> 17;
    rng_ ^= rng_ << 5;
    return static_cast<float>(rng_ & 0x00FFFFFFu) / 16777216.0f;
}

void KillEffect::spawnEffect(const Vec3& center)
{
    if (ringEnabled_)
        rings_.push_back({center, 0.0f, std::min(duration_, 0.85f)});

    if (!burstEnabled_)
        return;

    const int count = std::clamp(particleCount_, 8, 64);
    particles_.reserve(std::min<size_t>(particles_.size() + count, 256));
    for (int i = 0; i < count; ++i)
    {
        const float azimuth = random01() * 2.0f * kEffectPi;
        const float elevation = 0.18f + random01() * 0.78f;
        const float speed = (1.4f + random01() * 2.0f) * effectScale_;
        const float horizontal = std::sqrt(std::max(0.0f, 1.0f - elevation * elevation));

        BurstParticle particle;
        particle.position = center;
        particle.velocity = {
            std::cos(azimuth) * horizontal * speed,
            elevation * speed + 0.25f,
            std::sin(azimuth) * horizontal * speed,
        };
        particle.lifetime = duration_ * (0.65f + random01() * 0.35f);
        particle.size = (0.025f + random01() * 0.035f) * effectScale_;
        particle.hueOffset = random01() * 110.0f;
        particles_.push_back(particle);
    }

    if (particles_.size() > 256)
        particles_.erase(particles_.begin(), particles_.begin() +
            static_cast<std::ptrdiff_t>(particles_.size() - 256));
}

void KillEffect::onRender()
{
    Game& game = Game::get();
    if (!game.localFound())
    {
        targets_.clear();
        particles_.clear();
        rings_.clear();
        return;
    }

    LocalPlayer local = game.localPlayer();
    if (!local.valid())
        return;

    const uint64_t now = GetTickCount64();
    const Vec3 localPosition = local.posExact();
    auto& actors = game.remotePlayers();

    for (const Actor& actor : actors)
    {
        if (!actor.valid())
            continue;

        const uintptr_t address = actor.address();
        const uint64_t runtimeId = actor.runtimeId();
        TargetTrack& track = targets_[address];
        if (!track.lastSeenMs || track.runtimeId != runtimeId)
        {
            track = {};
            track.runtimeId = runtimeId;
        }

        track.lastSeenMs = now;
        track.missingSinceMs = 0;
        track.position = {actor.posExact().x,
            actor.pos().y + actor.height() * 0.55f, actor.posExact().z};
        track.positionValid = std::isfinite(track.position.x) &&
            std::isfinite(track.position.y) && std::isfinite(track.position.z);

    }

    for (auto it = targets_.begin(); it != targets_.end();)
    {
        TargetTrack& track = it->second;
        const bool present = track.lastSeenMs == now;
        if (!present)
        {
            if (!track.missingSinceMs)
                track.missingSinceMs = now;

            const float distance = track.positionValid
                ? distance3D(localPosition, track.position) : kMaxKillDistance + 1.0f;
            if (track.positionValid && distance <= kMaxKillDistance &&
                now - track.missingSinceMs >= kMissingConfirmMs)
            {
                spawnEffect(track.position);
                track.positionValid = false;
            }
        }

        if (now - track.lastSeenMs > kTrackExpiryMs &&
            !track.positionValid)
        {
            it = targets_.erase(it);
        }
        else
        {
            ++it;
        }
    }

    CameraView camera = getCameraView(local, game.client());
    const float dt = std::clamp(ImGui::GetIO().DeltaTime, 0.0f, 0.05f);
    updateAndDraw(camera, dt);
}

void KillEffect::updateAndDraw(const CameraView& camera, float dt)
{
    ImDrawList* draw = ImGui::GetForegroundDrawList();

    for (size_t i = 0; i < rings_.size();)
    {
        RingEffect& ring = rings_[i];
        ring.age += dt;
        if (ring.age >= ring.lifetime)
        {
            rings_.erase(rings_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }

        const float t = ring.age / ring.lifetime;
        const float radius = (0.12f + t * 1.05f) * effectScale_;
        const float alpha = (1.0f - t) * (1.0f - t);
        ImVec2 points[49];
        bool projected[49]{};
        for (int p = 0; p <= 48; ++p)
        {
            const float angle = (static_cast<float>(p) / 48.0f) * 2.0f * kEffectPi;
            Vec3 world{ring.center.x + std::cos(angle) * radius,
                       ring.center.y - 0.32f + 0.025f * std::sin(angle * 2.0f),
                       ring.center.z + std::sin(angle) * radius};
            Vec3 screen{};
            projected[p] = camera.project(world, screen) && screen.z > 0.0f;
            if (projected[p])
                points[p] = ImVec2(screen.x, screen.y);
        }

        for (int p = 0; p < 48; ++p)
        {
            if (!projected[p] || !projected[p + 1])
                continue;
            const ImU32 glow = theme::AccentAtU32(points[p].x, points[p].y, alpha * 0.20f);
            const ImU32 core = theme::AccentAtU32(points[p].x, points[p].y, alpha * 0.90f);
            draw->AddLine(points[p], points[p + 1], glow, 8.0f * (1.0f - t) + 1.0f);
            draw->AddLine(points[p], points[p + 1], core, 1.6f * (1.0f - t) + 0.5f);
        }
        ++i;
    }

    for (size_t i = 0; i < particles_.size();)
    {
        BurstParticle& particle = particles_[i];
        particle.age += dt;
        if (particle.age >= particle.lifetime)
        {
            particles_.erase(particles_.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }

        particle.position.x += particle.velocity.x * dt;
        particle.position.y += particle.velocity.y * dt;
        particle.position.z += particle.velocity.z * dt;
        particle.velocity.y -= 2.7f * dt;
        particle.velocity.x *= std::max(0.0f, 1.0f - 0.5f * dt);
        particle.velocity.z *= std::max(0.0f, 1.0f - 0.5f * dt);

        const float t = particle.age / particle.lifetime;
        const float alpha = (1.0f - t) * std::min(1.0f, (1.0f - t) * 4.0f);
        Vec3 screen{};
        if (camera.project(particle.position, screen) && screen.z > 0.0f)
        {
            const float pixels = std::clamp(particle.size * camera.screenH /
                std::max(screen.z, 1.0f) * 1.1f, 1.3f, 10.0f);
            const ImU32 color = theme::AccentAtU32(screen.x + particle.hueOffset,
                screen.y, alpha);
            const ImU32 halo = withAlpha(color, alpha * 0.22f);
            draw->AddCircleFilled(ImVec2(screen.x, screen.y), pixels * 2.8f, halo, 10);

            const float rotation = particle.age * 7.0f + particle.hueOffset;
            const float c = std::cos(rotation);
            const float s = std::sin(rotation);
            const ImVec2 diamond[4] = {
                {screen.x, screen.y - pixels},
                {screen.x + pixels * 0.58f, screen.y},
                {screen.x, screen.y + pixels},
                {screen.x - pixels * 0.58f, screen.y},
            };
            ImVec2 rotated[4];
            for (int j = 0; j < 4; ++j)
            {
                const float dx = diamond[j].x - screen.x;
                const float dy = diamond[j].y - screen.y;
                rotated[j] = {screen.x + dx * c - dy * s,
                              screen.y + dx * s + dy * c};
            }
            draw->AddConvexPolyFilled(rotated, 4, color);
        }
        ++i;
    }
}

void KillEffect::drawSettings()
{
    widgets::Checkbox("Particle Burst##ke", &burstEnabled_);
    widgets::Checkbox("Expanding Ring##ke", &ringEnabled_);
    widgets::CSlider("Duration##ke", &duration_, 0.3f, 2.0f, "%.1f s");
    if (burstEnabled_)
        widgets::CSlider("Particles##ke", &particleCount_, 8, 64);
    widgets::CSlider("Effect Scale##ke", &effectScale_, 0.5f, 2.0f, "%.1f");
    ImGui::TextDisabled("Triggers at the last observed position when a nearby actor disappears.");
}

nlohmann::json KillEffect::saveSettings() const
{
    return nlohmann::json{
        {"particleBurst", burstEnabled_},
        {"expandingRing", ringEnabled_},
        {"duration", duration_},
        {"particles", particleCount_},
        {"effectScale", effectScale_},
    };
}

void KillEffect::loadSettings(const nlohmann::json& settings)
{
    burstEnabled_ = settings.value("particleBurst", burstEnabled_);
    ringEnabled_ = settings.value("expandingRing", ringEnabled_);
    duration_ = std::clamp(settings.value("duration", duration_), 0.3f, 2.0f);
    particleCount_ = std::clamp(settings.value("particles", particleCount_), 8, 64);
    effectScale_ = std::clamp(settings.value("effectScale", effectScale_), 0.5f, 2.0f);
}

MC_REGISTER_MODULE(KillEffect);

} // namespace mc
