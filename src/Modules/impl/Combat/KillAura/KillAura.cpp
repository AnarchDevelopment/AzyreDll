#include "KillAura.hpp"

#include "Features/Friends.hpp"
#include "Features/HitFeed.hpp"
#include "Features/Raycast.hpp"
#include "Features/Rotation.hpp"
#include "Features/RotationHelper.hpp"
#include "Framework/Log.hpp"
#include "Framework/Math.hpp"
#include "GUI/Menu.hpp"
#include "GUI/Theme.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Client/Camera.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"
#include "Features/Smoothing.hpp"
#include "Framework/Memory.hpp"
#include "SDK/Network/Packets/InteractPacket.hpp"

#include <imgui.h>
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>
#include <random>
#include <vector>

namespace mc {
namespace {

constexpr float kMinDistance = 0.1f;
constexpr float kTargetEyeHeight = 0.85f;
constexpr unsigned kRotationLifetimeMs = 120;
constexpr unsigned kFlickRotationLifetimeMs = 180;
// Espera maxima a que salga un MovePlayerPacket con la rotacion nueva. Es
// solo un limite: si el jugador esta quieto y no hay paquetes de movimiento,
// se ataca igual para no romper el CPS configurado.
constexpr int kRotationAckTimeoutMs = 100;
constexpr int kSigmaRingSegments = 64;

struct TargetCandidate
{
    Actor actor;
    float distance = 0.0f;
    float yaw = 0.0f;
    float pitch = 0.0f;
};

Vec3 targetPoint(const Actor& actor)
{
    Vec3 point = actor.posExact();
    point.y = actor.pos().y + actor.height() * kTargetEyeHeight;
    // Backtrack congela al TARGET escribiendo su mPosition/AABB: posExact() ya
    // devuelve el anchor congelado, no hace falta ningun historial aqui.
    return point;
}

bool hasLineOfSight(const Vec3& eye, const Vec3& point, float distance)
{
    const BlockSource blocks = Game::get().blockSource();
    if (!blocks.valid())
        return false;

    const Vec3 direction{point.x - eye.x, point.y - eye.y, point.z - eye.z};
    const RaycastHit hit = raycastBlock(blocks, eye, direction, distance);
    return !hit.hit || hit.distance + 0.05f >= distance;
}

float horizontalSpeed(const Actor& actor)
{
    const Vec3 velocity = actor.velocity();
    return std::sqrt(velocity.x * velocity.x + velocity.z * velocity.z);
}

ImVec4 sigmaRingColor(float angle, double nowMs, bool colored)
{
    if (!colored)
        return ImVec4(1.0f, 1.0f, 1.0f, 1.0f);

    const float blend = (std::sin(static_cast<float>(nowMs * 0.002) + angle) + 1.0f) * 0.5f;
    const ImVec4& a = theme::Accent;
    const ImVec4& b = theme::AccentTri ? theme::Accent3 : theme::Accent2;
    return ImVec4(a.x + (b.x - a.x) * blend,
                  a.y + (b.y - a.y) * blend,
                  a.z + (b.z - a.z) * blend, 1.0f);
}

ImU32 sigmaRingU32(float angle, double nowMs, bool colored, int alpha)
{
    ImVec4 color = sigmaRingColor(angle, nowMs, colored);
    color.w = static_cast<float>(alpha) / 255.0f;
    return ImGui::ColorConvertFloat4ToU32(color);
}

void writeSigmaRingQuad(ImDrawList* draw, const ImVec2 points[4],
                        const ImU32 colors[4])
{
    const ImVec2 uv = ImGui::GetFontTexUvWhitePixel();
    draw->PrimReserve(6, 4);
    const ImDrawIdx base = static_cast<ImDrawIdx>(draw->_VtxCurrentIdx);
    for (int i = 0; i < 4; ++i)
        draw->PrimWriteVtx(points[i], uv, colors[i]);
    draw->PrimWriteIdx(base);
    draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 1));
    draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 2));
    draw->PrimWriteIdx(base);
    draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 2));
    draw->PrimWriteIdx(static_cast<ImDrawIdx>(base + 3));
}

} // namespace

// Keep a stale actor or transient renderer fault from making ModuleManager
// permanently disable KillAura. These leaf wrappers intentionally contain no
// C++ objects with destructors, so MSVC can safely establish the SEH boundary.
bool guardedKillAuraFrame(KillAura* module, float dt)
{
    if (!module)
        return false;
    __try
    {
        module->updateFrame(dt);
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

bool guardedKillAuraRender(KillAura* module)
{
    if (!module)
        return false;
    __try
    {
        module->updateRender();
        return true;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return false;
    }
}

KillAura::KillAura()
    : Module("KillAura", "Automatically attacks nearby players with silent rotations",
             Category::Combat, 0)
{
    markHasSettings();
}

bool KillAura::selectTarget(const Actor& local, Actor& target,
                            float& yaw, float& pitch)
{
    targetAddress_ = 0;
    if (!local.valid() || !local.isLocal())
        return false;

    Vec3 eye = local.posExact();
    eye.y = local.pos().y + off::gameconst::EyeHeight;
    const float viewYaw = local.yaw();
    const float viewPitch = local.pitch();
    const float speed = horizontalSpeed(local);
    const float effectiveRange = dynamicRange_ && speed < 0.05f
        ? dynamicRangeValue_
        : range_;
    std::vector<TargetCandidate> candidates;

    for (const Actor& candidate : Game::get().remotePlayersSnapshot())
    {
        // Validate the snapshot entry before reading any actor fields. Remote
        // actors can disappear between scanner refreshes, so their addresses
        // are not guaranteed to stay live for the whole frame.
        if (!candidate.valid() || candidate.address() == local.address())
            continue;

        // This game build does not replicate remote health. currentHealth() is
        // commonly unknown (and maxHealth() can also be unavailable), so using
        // either as an eligibility gate silently discards every server target.
        const uint64_t runtimeId = candidate.runtimeId();
        if (runtimeId == 0 || runtimeId == UINT64_MAX)
            continue;

        const std::string name = candidate.name();
        if (name.empty() || friends::isFriend(name))
            continue;

        const Vec3 point = targetPoint(candidate);
        const float distance = distance3D(eye, point);
        if (!std::isfinite(distance) || distance < kMinDistance || distance > effectiveRange)
            continue;

        if (!attackThroughWalls_ && !hasLineOfSight(eye, point, distance))
            continue;

        const AimAngles angles = calcAngles(eye, point);
        if (!std::isfinite(angles.yaw) || !std::isfinite(angles.pitch) ||
            std::fabs(angleDiff(viewYaw, angles.yaw)) > fov_ * 0.5f ||
            std::fabs(angles.pitch - viewPitch) > fov_ * 0.5f)
            continue;

        candidates.push_back({candidate, distance, angles.yaw, angles.pitch});
    }

    if (candidates.empty())
        return false;

    std::sort(candidates.begin(), candidates.end(),
        [](const TargetCandidate& a, const TargetCandidate& b) {
            return a.distance < b.distance;
        });

    size_t selected = 0;
    if (targetMode_ == 1) // Multi: cycle through all eligible targets.
    {
        selected = static_cast<size_t>(multiTargetCursor_ % candidates.size());
    }
    else if (targetMode_ == 2) // Switch: prefer the target attacked least recently.
    {
        auto lastAttackFor = [this](uintptr_t address) {
            const auto it = lastTargetAttacks_.find(address);
            return it == lastTargetAttacks_.end()
                ? std::chrono::steady_clock::time_point::min()
                : it->second;
        };
        for (size_t i = 1; i < candidates.size(); ++i)
        {
            const auto candidateTime = lastAttackFor(candidates[i].actor.address());
            const auto selectedTime = lastAttackFor(candidates[selected].actor.address());
            if (candidateTime < selectedTime)
                selected = i;
        }
    }

    target = candidates[selected].actor;
    targetAddress_ = target.address();
    yaw = candidates[selected].yaw;
    pitch = candidates[selected].pitch;
    return true;
}

void KillAura::clearTarget()
{
    rot::clear(rot::PrioCombat);
    rotation_helper::clearClientRotation(rot::PrioCombat);
    rotationTarget_ = 0;
    rotationPending_ = false;
}

void KillAura::onEnable()
{
    lastDimension_ = Game::get().levelAddr();
    nextAttackAt_ = {};
    lastSwing_ = {};
    multiTargetCursor_ = 0;
    lastTargetAttacks_.clear();
    rotationTarget_ = 0;
    rotationPending_ = false;
    retryAfter_ = {};
    nextAttackDelayMs_ = 1000.0f / clampf(cps_, 1.0f, 30.0f);
}

void KillAura::onFrame(float dt)
{
    const auto now = std::chrono::steady_clock::now();
    if (retryAfter_.time_since_epoch().count() != 0 && now < retryAfter_)
        return;

    try
    {
        if (guardedKillAuraFrame(this, dt))
            return;
    }
    catch (...)
    {
    }
    recoverFromTransientFault();
}

void KillAura::updateFrame(float /*dt*/)
{
    // Solo el menu del SDK y el chat vanilla deben parar el aura. El antiguo
    // gate de ImGui::WantCaptureMouse tambien disparaba cuando ImGui tomaba
    // el raton para una ventana invisible y mataba el aura durante tramos
    // enteros de pelea (los huecos sin ataques que se veian en el log).
    if (!Game::get().localFound() || menu::visible() ||
        Game::get().client().chatOpen())
    {
        targetAddress_ = 0;
        clearTarget();
        return;
    }

    LocalPlayer local = Game::get().localPlayer();
    if (!local.valid() || !local.isLocal())
    {
        targetAddress_ = 0;
        clearTarget();
        return;
    }

    const uintptr_t dimension = Game::get().levelAddr();
    if (dimension && !lastDimension_)
        lastDimension_ = dimension;
    else if (dimension && lastDimension_ && dimension != lastDimension_)
    {
        lastDimension_ = dimension;
        if (autoDisableOnDimensionChange_)
        {
            MC_LOG("[KillAura] disabled after dimension change");
            setEnabled(false);
            return;
        }
    }

    Actor target;
    float yaw = 0.0f;
    float pitch = 0.0f;
    if (!selectTarget(local, target, yaw, pitch))
    {
        clearTarget();
        return;
    }

    const auto now = std::chrono::steady_clock::now();

    if (rotateMode_ == 0)
    {
        // None disables rotation only. Target selection, CPS cadence, and
        // packet attacks remain active just like Solstice's no-rotation mode.
        clearTarget();
    }
    else
    {
        rotation_helper::requestClientRotation(local, yaw, pitch, rot::PrioCombat);
        if (rotateMode_ == 1)
            rot::request(pitch, yaw, kRotationLifetimeMs, rot::PrioCombat,
                         headYaw_ ? 90.0f : 0.0f);

        // Un cambio de objetivo invalida cualquier ack de una rotacion
        // anterior. Normal mantiene la request activa durante el intervalo;
        // esperar un ack nuevo justo antes de cada golpe reducia el APS.
        if (rotationTarget_ != target.address())
        {
            rotationTarget_ = target.address();
            rotationAckBase_ = rot::appliedCount();
            rotationRequestAt_ = now;
            rotationPending_ = true;
        }
    }

    const float delayMs = randomizeAps_
        ? nextAttackDelayMs_
        : 1000.0f / clampf(cps_, 1.0f, 30.0f);
    const auto period = std::chrono::duration_cast<
        std::chrono::steady_clock::duration>(
            std::chrono::duration<float, std::milli>(delayMs));
    if (nextAttackAt_.time_since_epoch().count() != 0 && now < nextAttackAt_)
        return;

    // Flick solicita un MPP nuevo por golpe. Normal ya viene enviando la
    // request durante todo el intervalo de ataque.
    if (rotateMode_ == 2 && !rotationPending_)
    {
        rotationAckBase_ = rot::appliedCount();
        rotationRequestAt_ = now;
        rotationPending_ = true;
        if (rotateMode_ == 2)
            rot::request(pitch, yaw, kFlickRotationLifetimeMs, rot::PrioCombat,
                         headYaw_ ? 90.0f : 0.0f);
    }

    if (rotationPending_ && rot::appliedCount() > rotationAckBase_)
        rotationPending_ = false;
    else if (rotationPending_ && now - rotationRequestAt_ <
             std::chrono::milliseconds(kRotationAckTimeoutMs))
    {
        // El server aun no vio la mirada nueva: se retiene este golpe.
        return;
    }
    else if (rotationPending_)
    {
        // Sin paquete de movimiento (jugador quieto o stream detenido), el
        // timeout conserva el fallback y no deja el aura bloqueada.
        rotationPending_ = false;
        if (debug_)
            MC_LOG("[KillAura] rotation ack timeout, attacking anyway");
    }

    if (!local.valid() || !target.valid() ||
        target.runtimeId() == 0 || target.runtimeId() == UINT64_MAX)
    {
        targetAddress_ = 0;
        clearTarget();
        return;
    }

    // Use the same lightweight route as AutoClicker: send the confirmed
    // VInteractPacket directly. GameMode::attack also calls the native local
    // prediction routine and queries remote health before/after it; those
    // remote attributes are stale in this build and the native prediction is
    // unnecessary for server-authoritative damage.
    const bool sent = packets::InteractPacket::sendAttack(target);
    if (sent && swing_ &&
        (!swingDelay_ || lastSwing_.time_since_epoch().count() == 0 ||
         now - lastSwing_ >= std::chrono::duration<float>(swingDelaySeconds_)))
    {
        (void)local.swingAtCadence();
        lastSwing_ = now;
    }
    if (sent)
    {
        const ItemInstance held = local.heldItem();
        const float damage = held.valid() ? held.attackDamage() : 1.0f;
        hitfeed::recordHit(target.address(), std::isfinite(damage) && damage > 0.0f
            ? damage : 1.0f);
    }
    // Keep the configured cadence after a successful send. If the actor
    // despawned or the sender was temporarily unavailable, retry promptly so
    // one failed packet does not suppress the next real attack for a full APS
    // interval.
    if (!sent)
    {
        nextAttackAt_ = now + std::chrono::duration_cast<
            std::chrono::steady_clock::duration>(
                std::chrono::duration<float, std::milli>(std::min(delayMs, 50.0f)));
    }
    else
    {
        if (nextAttackAt_.time_since_epoch().count() == 0)
            nextAttackAt_ = now + period;
        else
        {
            do
                nextAttackAt_ += period;
            while (nextAttackAt_ <= now);
        }
    }
    if (debug_)
    {
        static auto lastLog = std::chrono::steady_clock::time_point{};
        if (lastLog.time_since_epoch().count() == 0 ||
            now - lastLog >= std::chrono::seconds(1))
        {
            MC_LOG("[KillAura] target=%s distance=%.2f packet-call=%s aps=%.1f",
                   target.name().c_str(), distance3D(local.eyePos(), targetPoint(target)),
                   sent ? "ok" : "failed",
                   randomizeAps_ ? 1000.0f / std::max(nextAttackDelayMs_, 1.0f) : cps_);
            lastLog = now;
        }
    }

    if (sent)
    {
        lastTargetAttacks_[target.address()] = now;
        if (targetMode_ == 1)
            ++multiTargetCursor_;
    }

    if (randomizeAps_)
    {
        static thread_local std::mt19937 rng{std::random_device{}()};
        std::uniform_real_distribution<float> apsDistribution(
            clampf(apsMin_, 1.0f, 30.0f), clampf(apsMax_, 1.0f, 30.0f));
        const float aps = apsDistribution(rng);
        nextAttackDelayMs_ = 1000.0f / clampf(aps, 1.0f, 30.0f);
    }
}

void KillAura::onRender()
{
    const auto now = std::chrono::steady_clock::now();
    if (retryAfter_.time_since_epoch().count() != 0 && now < retryAfter_)
        return;

    try
    {
        if (guardedKillAuraRender(this))
            return;
    }
    catch (...)
    {
    }
    recoverFromTransientFault();
}

void KillAura::updateRender()
{
    if (!targetRing_ || targetAddress_ == 0 || !Game::get().localFound())
        return;

    Actor target(targetAddress_);
    if (!target.valid() || target.runtimeId() == 0 ||
        target.runtimeId() == UINT64_MAX)
        return;

    ImGuiIO& io = ImGui::GetIO();
    const float screenW = io.DisplaySize.x;
    const float screenH = io.DisplaySize.y;
    if (screenW <= 0.0f || screenH <= 0.0f)
        return;

    LocalPlayer local = Game::get().localPlayer();
    if (!local.valid() || !local.isLocal() || !Game::get().client().valid())
        return;
    const CameraView camera = getCameraView(local, Game::get().client());
    const float fov = readNativeFov(Game::get().client(), readGameFov());

    // Rise interpolates the entity origin between game updates. Reuse Azyre's
    // shared renderer interpolation so the ring remains attached to its model.
    const Vec3 raw = target.pos();
    const Vec3 exact = target.posExact();
    Vec3 anchor{exact.x, raw.y, exact.z};
    const Vec3 feet = smooth::entityPos(target.address(), anchor);
    float width = off::gameconst::PlayerWidth;
    float actorWidth = 0.0f;
    if (mem::rawRead(&actorWidth, target.address() + off::player::AabbWidth,
                     sizeof(actorWidth)) &&
        std::isfinite(actorWidth) && actorWidth >= 0.1f && actorWidth <= 2.5f)
        width = actorWidth;
    const float radius = width * 1.1f;
    const float height = target.height();
    const double nowMs = ImGui::GetTime() * 1000.0;
    const float bob = static_cast<float>(std::sin(nowMs / 200.0));
    const float bandOffset = static_cast<float>(std::cos(nowMs / 200.0) * 0.5);
    const float topY = feet.y + height * 0.5445f + bob;
    const float bottomY = topY - bandOffset;

    ImDrawList* draw = ImGui::GetForegroundDrawList();
    Vec3 projectedTop[kSigmaRingSegments];
    Vec3 projectedBottom[kSigmaRingSegments];
    bool visible[kSigmaRingSegments]{};
    for (int i = 0; i < kSigmaRingSegments; ++i)
    {
        const float angle = static_cast<float>(i) * (2.0f * kPi / kSigmaRingSegments);
        const float x = feet.x + radius * std::cos(angle);
        const float z = feet.z + radius * std::sin(angle);
        Vec3 top{x, topY, z};
        Vec3 bottom{x, bottomY, z};
        visible[i] = camera.project(top, projectedTop[i]) &&
                     camera.project(bottom, projectedBottom[i]);
    }

    for (int i = 0; i < kSigmaRingSegments; ++i)
    {
        const int next = (i + 1) % kSigmaRingSegments;
        if (!visible[i] || !visible[next])
            continue;

        const float a0 = static_cast<float>(i) * (2.0f * kPi / kSigmaRingSegments);
        const float a1 = static_cast<float>(i + 1) * (2.0f * kPi / kSigmaRingSegments);
        const ImVec2 ribbon[4] = {
            ImVec2(projectedTop[i].x, projectedTop[i].y),
            ImVec2(projectedTop[next].x, projectedTop[next].y),
            ImVec2(projectedBottom[next].x, projectedBottom[next].y),
            ImVec2(projectedBottom[i].x, projectedBottom[i].y),
        };
        const ImU32 ribbonColors[4] = {
            sigmaRingU32(a0, nowMs, coloredSigmaRing_, 63),
            sigmaRingU32(a1, nowMs, coloredSigmaRing_, 63),
            sigmaRingU32(a1, nowMs, coloredSigmaRing_, 0),
            sigmaRingU32(a0, nowMs, coloredSigmaRing_, 0),
        };
        writeSigmaRingQuad(draw, ribbon, ribbonColors);

        draw->AddLine(ImVec2(projectedTop[i].x, projectedTop[i].y),
                      ImVec2(projectedTop[next].x, projectedTop[next].y),
                      sigmaRingU32(a0, nowMs, coloredSigmaRing_, 255), 0.5f);
    }
}

void KillAura::recoverFromTransientFault()
{
    targetAddress_ = 0;
    rotationTarget_ = 0;
    rotationPending_ = false;
    nextAttackAt_ = std::chrono::steady_clock::now() +
                    std::chrono::milliseconds(250);
    retryAfter_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
    clearTarget();
}

void KillAura::onDisable()
{
    targetAddress_ = 0;
    clearTarget();
    lastDimension_ = 0;
    multiTargetCursor_ = 0;
    lastTargetAttacks_.clear();
    retryAfter_ = {};
    nextAttackAt_ = {};
}

std::string KillAura::suffix() const
{
    char buf[32];
    const char* modes[] = {"Single", "Multi", "Switch"};
    std::snprintf(buf, sizeof(buf), "%.1fm %.0fAPS %s", range_,
                  randomizeAps_ ? (apsMin_ + apsMax_) * 0.5f : cps_,
                  modes[targetMode_]);
    return buf;
}

nlohmann::json KillAura::saveSettings() const
{
    return nlohmann::json{
        {"range", range_},
        {"fov", fov_},
        {"cps", cps_},
        {"targetMode", targetMode_},
        {"rotateMode", rotateMode_},
        {"headYaw", headYaw_},
        {"dynamicRange", dynamicRange_},
        {"dynamicRangeValue", dynamicRangeValue_},
        {"randomizeAps", randomizeAps_},
        {"apsMin", apsMin_},
        {"apsMax", apsMax_},
        {"swing", swing_},
        {"swingDelay", swingDelay_},
        {"swingDelaySeconds", swingDelaySeconds_},
        {"attackThroughWalls", attackThroughWalls_},
        {"autoDisableOnDimensionChange", autoDisableOnDimensionChange_},
        {"targetRing", targetRing_},
        {"coloredSigmaRing", coloredSigmaRing_},
        {"debug", debug_},
    };
}

void KillAura::loadSettings(const nlohmann::json& j)
{
    range_ = clampf(j.value("range", range_), 1.0f, 25.0f);
    fov_ = clampf(j.value("fov", fov_), 0.0f, 360.0f);
    cps_ = clampf(j.value("cps", cps_), 1.0f, 30.0f);
    targetMode_ = std::clamp(j.value("targetMode", targetMode_), 0, 2);
    rotateMode_ = std::clamp(j.value("rotateMode", rotateMode_), 0, 2);
    headYaw_ = j.value("headYaw", headYaw_);
    dynamicRange_ = j.value("dynamicRange", dynamicRange_);
    dynamicRangeValue_ = clampf(j.value("dynamicRangeValue", dynamicRangeValue_), 1.0f, 25.0f);
    randomizeAps_ = j.value("randomizeAps", randomizeAps_);
    apsMin_ = clampf(j.value("apsMin", apsMin_), 1.0f, 30.0f);
    apsMax_ = clampf(j.value("apsMax", apsMax_), apsMin_, 30.0f);
    swing_ = j.value("swing", swing_);
    swingDelay_ = j.value("swingDelay", swingDelay_);
    swingDelaySeconds_ = clampf(j.value("swingDelaySeconds", swingDelaySeconds_), 0.0f, 10.0f);
    attackThroughWalls_ = j.value("attackThroughWalls", attackThroughWalls_);
    autoDisableOnDimensionChange_ = j.value("autoDisableOnDimensionChange", autoDisableOnDimensionChange_);
    targetRing_ = j.value("targetRing", targetRing_);
    coloredSigmaRing_ = j.value("coloredSigmaRing", coloredSigmaRing_);
    debug_ = j.value("debug", debug_);
    nextAttackDelayMs_ = 1000.0f / cps_;
}

void KillAura::drawSettings()
{
    static const char* targetModes[] = {"Single", "Multi", "Switch"};
    static const char* rotateModes[] = {"None", "Normal", "Flick"};
    widgets::CCombo("Mode##ka", &targetMode_, targetModes, 3);
    widgets::CCombo("Rotate Mode##ka", &rotateMode_, rotateModes, 3);
    widgets::CSlider("Range##ka", &range_, 1.0f, 25.0f, "%.1f");
    widgets::CSlider("FOV##ka", &fov_, 0.0f, 360.0f, "%.0f");
    widgets::Checkbox("Head Yaw##ka", &headYaw_);
    widgets::Checkbox("Dynamic Range##ka", &dynamicRange_);
    if (dynamicRange_)
        widgets::CSlider("Dynamic Value##ka", &dynamicRangeValue_, 1.0f, 25.0f, "%.1f");

    widgets::Checkbox("Randomize APS##ka", &randomizeAps_);
    if (randomizeAps_)
    {
        widgets::CSlider("APS Min##ka", &apsMin_, 1.0f, 30.0f, "%.1f");
        widgets::CSlider("APS Max##ka", &apsMax_, apsMin_, 30.0f, "%.1f");
    }
    else
        widgets::CSlider("APS##ka", &cps_, 1.0f, 30.0f, "%.1f");

    widgets::Checkbox("Swing##ka", &swing_);
    if (swing_)
    {
        widgets::Checkbox("Swing Delay##ka", &swingDelay_);
        if (swingDelay_)
            widgets::CSlider("Swing Delay Value##ka", &swingDelaySeconds_, 0.0f, 10.0f, "%.2f s");
    }
    widgets::Checkbox("Attack Through Walls##ka", &attackThroughWalls_);
    widgets::Checkbox("Target Ring##ka", &targetRing_);
    if (targetRing_)
        widgets::Checkbox("Colored Sigma Ring##ka", &coloredSigmaRing_);
    widgets::Checkbox("Auto Disable on Dimension Change##ka", &autoDisableOnDimensionChange_);
    widgets::Checkbox("Debug##ka", &debug_);
}

MC_REGISTER_MODULE(KillAura);

}
