#pragma once

#include "Framework/Math.hpp"
#include "Framework/Log.hpp"
#include "Framework/Memory.hpp"
#include "Features/Smoothing.hpp"
#include "SDK/Client/Client.hpp"
#include "SDK/Client/NativeCamera.hpp"
#include "SDK/Gameplay/HurtEffects.hpp"
#include "SDK/Entity/LocalPlayer.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/type_ptr.hpp>

#include <windows.h>
#include <imgui.h>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace mc {

// Definida mas abajo (lee options.txt). Se declara aqui porque computeView
// construye la proyeccion.
inline float readGameFov(float fallback = 110.0f);

// ============================================================================
// Camara del SDK — view/proj con GLM.
//
// Convencion del juego (la misma de worldToScreen): yaw 0 mira a +Z, pitch
// positivo mira hacia abajo.
//   forward = (-sinY*cosP, -sinP,  cosY*cosP)
//   right   = (-cosY,       0,    -sinY)
//   up      = (-sinY*sinP,  cosP,  cosY*sinP)
// La view se monta en convencion OpenGL (row2 = -forward) para poder usar
// glm::perspective y proyectar con clip = proj * view * (p,1).
// ============================================================================

// Estado de la camara compartida. Es LOGICA, no un modulo: todos los
// overlays (ESP, NameTags, Tracers, Backtrack, ...) leen la misma camara y
// quedan pegados al modelo del jugador sin configuracion por modulo.
namespace cam {

// These controls are kept as compatibility knobs for scripts/configs. The
// camera is now sourced from the native CameraBuildView matrix, so the old
// RendererCamera Vec4 heuristic is intentionally no longer used.
inline std::atomic<bool> g_useFirstPersonOffset{true};
inline std::atomic<float> g_firstPersonScale{1.0f};
constexpr float kMaxFirstPersonOffset = 0.35f;
// The native matrix is captured for diagnostics, but its engine convention is
// not yet safe to feed directly into the overlay's GLM projection. Keep the
// proven overlay view active until a runtime matrix calibration confirms the
// row/column and clip-space conventions on this build.
inline std::atomic<bool> g_useNativeWorldToView{false};

// Shake de camara (bloques). API para cualquier logica que quiera sacudir
// la proyeccion (dano, impacto, landing):
//   cam::shake(0.10f, 250.0);
// Solo afecta a los overlays; no escribe la camara del render.
inline std::atomic<float> g_shakeAmp{0.0f};
inline std::atomic<double> g_shakeUntilMs{0.0};

// Lineas de diagnostico [CamDbg]. Se auto-arman una vez por sesion para
// dejar evidencia de la fuente nativa y el modo de perspectiva.
inline std::atomic<int> g_probeLines{60};

inline void probe(int lines)
{
    g_probeLines.store(lines, std::memory_order_relaxed);
}

// Sacude la proyeccion de los overlays durante `ms`. Es la unica entrada
// publica: ningun modulo necesita configurar nada para que la camara calce.
inline void shake(float ampBlocks, double ms)
{
    g_shakeAmp.store(ampBlocks, std::memory_order_relaxed);
    g_shakeUntilMs.store((double)GetTickCount64() + ms, std::memory_order_relaxed);
}

} // namespace cam

struct CameraView
{
    Vec3 pos;
    float yaw = 0.0f;
    float pitch = 0.0f;
    float fovDeg = 70.0f;
    float aspect = 16.0f / 9.0f;
    float screenW = 1920.0f;
    float screenH = 1080.0f;
    float roll = 0.0f;
    bool nativeMatrix = false;
    int nativeDepthSign = -1;

    glm::mat4 view{1.0f};
    glm::mat4 proj{1.0f};

    // Proyeccion mundo -> pantalla. `out.z` = profundidad en view space
    // (delante > 0), igual que el worldToScreen clasico.
    bool project(const Vec3& world, Vec3& out) const
    {
        // Keep the established positive-depth projection for the normal
        // overlay path. The native renderer uses a different clip-space
        // convention on this build, so feeding its matrix directly to GLM
        // makes valid points look behind the camera.
        if (!nativeMatrix)
        {
            if (!worldToScreen(world, pos, yaw, pitch, fovDeg,
                               screenW, screenH, out))
                return false;
            if (std::fabs(roll) > 0.001f)
            {
                // Native MatrixStack rotates the camera in a Y-up basis while
                // screen coordinates grow downwards. Convert the native roll
                // with the opposite sign for the 2D overlay projection.
                const float radians = -deg2rad(roll);
                const float c = std::cos(radians);
                const float s = std::sin(radians);
                const float dx = out.x - screenW * 0.5f;
                const float dy = out.y - screenH * 0.5f;
                out.x = screenW * 0.5f + dx * c - dy * s;
                out.y = screenH * 0.5f + dx * s + dy * c;
            }
            return true;
        }

        glm::vec4 viewSpace = view * glm::vec4(world.x, world.y, world.z, 1.0f);
        if (nativeDepthSign > 0)
            viewSpace.z = -viewSpace.z;
        const glm::vec4 clip = proj * viewSpace;
        if (!(clip.w > 0.1f) || !std::isfinite(clip.w))
            return false;

        const float invW = 1.0f / clip.w;
        const float ndcX = clip.x * invW;
        const float ndcY = clip.y * invW;
        if (!std::isfinite(ndcX) || !std::isfinite(ndcY))
            return false;

        out.x = (ndcX * 0.5f + 0.5f) * screenW;
        out.y = (0.5f - ndcY * 0.5f) * screenH;
        out.z = clip.w; // profundidad delante de la camara
        return true;
    }
};

namespace cam::detail {

inline double nowMs()
{
    static LARGE_INTEGER freq{};
    if (freq.QuadPart == 0)
        QueryPerformanceFrequency(&freq);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return (double)c.QuadPart * 1000.0 / (double)freq.QuadPart;
}

// View matrix en convencion GL (row2 = -forward). Ver cabecera.
inline glm::mat4 buildView(const Vec3& eye, float yawDeg, float pitchDeg)
{
    const float yR = deg2rad(yawDeg);
    const float pR = deg2rad(pitchDeg);
    const float cy = std::cos(yR), sy = std::sin(yR);
    const float cp = std::cos(pR), sp = std::sin(pR);

    const glm::vec3 f{-sy * cp, -sp, cy * cp};
    const glm::vec3 r{-cy, 0.0f, -sy};
    const glm::vec3 u{-sy * sp, cp, cy * sp};
    const glm::vec3 e{eye.x, eye.y, eye.z};

    glm::mat4 m(1.0f);
    // glm es column-major: m[columna][fila].
    m[0][0] = r.x; m[1][0] = r.y; m[2][0] = r.z; m[3][0] = -glm::dot(r, e);
    m[0][1] = u.x; m[1][1] = u.y; m[2][1] = u.z; m[3][1] = -glm::dot(u, e);
    m[0][2] = -f.x; m[1][2] = -f.y; m[2][2] = -f.z; m[3][2] = glm::dot(f, e);
    return m;
}

inline int nativeViewDepthSign(const glm::mat4& view, const CameraView& camera,
                               int perspective)
{
    const float yR = deg2rad(camera.yaw);
    const float pR = deg2rad(camera.pitch);
    const float cp = std::cos(pR);
    const float frontSign = perspective == off::options::ThirdPersonFront ? -1.0f : 1.0f;
    const glm::vec3 forward{
        -std::sin(yR) * cp * frontSign,
        -std::sin(pR) * frontSign,
        std::cos(yR) * cp * frontSign,
    };
    const glm::vec3 eye{camera.pos.x, camera.pos.y, camera.pos.z};
    const glm::vec4 ahead = view * glm::vec4(eye + forward * 2.0f, 1.0f);
    const glm::vec4 behind = view * glm::vec4(eye - forward * 2.0f, 1.0f);

    // CameraView::project uses an OpenGL projection, where points in front of
    // the camera have negative view-space Z and therefore positive clip W.
    // This rejects the DirectX/row-major interpretation that previously made
    // every ESP point fail its clip.w gate.
    if (!std::isfinite(ahead.z) || !std::isfinite(behind.z) ||
        !std::isfinite(ahead.w) || !std::isfinite(behind.w) ||
        ahead.w < 0.01f || behind.w < 0.01f)
        return 0;

    // The native MatrixStack can be stored with either depth convention.
    // Return -1 for the OpenGL-style negative forward Z and +1 when the
    // native forward Z must be flipped before the GLM projection.
    if (ahead.z < behind.z && ahead.z < -0.01f)
        return -1;
    if (ahead.z > behind.z && ahead.z > 0.01f)
        return 1;
    return 0;
}

inline bool extractNativePose(const glm::mat4& view, const CameraView& expected,
                              Vec3& position, float& yaw, float& pitch,
                              float* rollOut = nullptr)
{
    const glm::vec3 row0{view[0][0], view[1][0], view[2][0]};
    const glm::vec3 row1{view[0][1], view[1][1], view[2][1]};
    const glm::vec3 row2{view[0][2], view[1][2], view[2][2]};
    const glm::vec3 translation{view[3][0], view[3][1], view[3][2]};
    const float l0 = glm::length(row0);
    const float l1 = glm::length(row1);
    const float l2 = glm::length(row2);
    if (!std::isfinite(l0) || !std::isfinite(l1) || !std::isfinite(l2) ||
        std::fabs(l0 - 1.0f) > 0.15f || std::fabs(l1 - 1.0f) > 0.15f ||
        std::fabs(l2 - 1.0f) > 0.15f)
        return false;

    const glm::vec3 eye = -(row0 * translation.x + row1 * translation.y +
                            row2 * translation.z);
    const glm::vec3 forward = -row2;
    const float horizontal = std::sqrt(forward.x * forward.x + forward.z * forward.z);
    if (!std::isfinite(eye.x) || !std::isfinite(eye.y) || !std::isfinite(eye.z) ||
        !std::isfinite(horizontal) || horizontal < 0.05f)
        return false;

    const float distance = std::sqrt(
        (eye.x - expected.pos.x) * (eye.x - expected.pos.x) +
        (eye.y - expected.pos.y) * (eye.y - expected.pos.y) +
        (eye.z - expected.pos.z) * (eye.z - expected.pos.z));
    if (!std::isfinite(distance) || distance > 16.0f)
        return false;

    position = {eye.x, eye.y, eye.z};
    yaw = wrapDegrees(rad2deg(std::atan2(-forward.x, forward.z)));
    pitch = clampf(rad2deg(std::atan2(-forward.y, horizontal)), -90.0f, 90.0f);
    if (rollOut)
    {
        const float yR = deg2rad(yaw);
        const float pR = deg2rad(pitch);
        const float cy = std::cos(yR), sy = std::sin(yR);
        const float cp = std::cos(pR), sp = std::sin(pR);
        const glm::vec3 expectedRight{-cy, 0.0f, -sy};
        const glm::vec3 expectedUp{-sy * sp, cp, cy * sp};
        const glm::vec3 actualRight = glm::normalize(row0);
        *rollOut = rad2deg(std::atan2(glm::dot(actualRight, expectedUp),
                                      glm::dot(actualRight, expectedRight)));
        if (!std::isfinite(*rollOut))
            *rollOut = 0.0f;
    }
    return std::isfinite(yaw) && std::isfinite(pitch);
}

inline void probeLog(const CameraView& cv, bool nativePose, int perspective,
                     float thirdPersonDistance, bool sneaking,
                     float eyeHeight)
{
    if (cam::g_probeLines.load(std::memory_order_relaxed) <= 0)
        return;
    cam::g_probeLines.fetch_sub(1, std::memory_order_relaxed);
    MC_LOG("[CamDbg] source=%s perspective=%d crouch=%d eye=%.3f distance=%.3f "
           "cam=(%.3f,%.3f,%.3f) rot=(%.2f,%.2f)",
           nativePose ? "native-pose" : "fallback", perspective,
           sneaking ? 1 : 0, eyeHeight, thirdPersonDistance,
           cv.pos.x, cv.pos.y, cv.pos.z, cv.yaw, cv.pitch);
}

// CameraBuildView's first-person path does not use the AABB corner or the
// logical yaw/pitch directly. It interpolates the actor camera fields with the
// native renderAlpha, then applies the eye-height/crouch adjustment. Mirroring
// that small pose stage keeps ESP/NameTags in the same render frame as the
// first-person world camera even when the game is rendering between ticks.
inline bool readNativeFirstPersonPose(const LocalPlayer& local, bool sneaking,
                                      Vec3& position, float& yaw, float& pitch)
{
    const uintptr_t actor = local.address();
    if (!actor)
        return false;

    const float alpha = nativecam::renderAlpha();
    if (!std::isfinite(alpha) || alpha < 0.0f || alpha > 1.0f)
        return false;

    auto readFloat = [actor](uintptr_t offset, float& out) {
        return mem::isReadable(actor + offset, sizeof(float)) &&
               mem::rawRead(&out, actor + offset, sizeof(out)) &&
               std::isfinite(out);
    };

    float x = 0.0f, y = 0.0f, z = 0.0f;
    float prevX = 0.0f, prevY = 0.0f, prevZ = 0.0f;
    float cameraPitch = 0.0f, cameraYaw = 0.0f;
    float previousPitch = 0.0f, previousYaw = 0.0f;
    float eyeHeight = 0.0f;
    if (!readFloat(off::player::PosTrueX, x) ||
        !readFloat(off::player::PosTrueY, y) ||
        !readFloat(off::player::PosTrueZ, z) ||
        !readFloat(off::player::CameraPrevPosX, prevX) ||
        !readFloat(off::player::CameraPrevPosY, prevY) ||
        !readFloat(off::player::CameraPrevPosZ, prevZ) ||
        !readFloat(off::player::Pitch, cameraPitch) ||
        !readFloat(off::player::Yaw, cameraYaw) ||
        !readFloat(off::player::CameraPrevPitch, previousPitch) ||
        !readFloat(off::player::CameraPrevYaw, previousYaw) ||
        !readFloat(off::player::AabbYAdjA, eyeHeight) ||
        eyeHeight <= 0.5f || eyeHeight >= 2.5f)
        return false;

    const auto interpolate = [alpha](float current, float previous) {
        return previous + (current - previous) * alpha;
    };
    const auto interpolateAngle = [alpha](float current, float previous) {
        const float delta = wrapDegrees(current - previous);
        return wrapDegrees(previous + delta * alpha);
    };

    position = {
        interpolate(x, prevX),
        interpolate(y, prevY) + (eyeHeight - off::gameconst::EyeHeight),
        interpolate(z, prevZ),
    };
    if (sneaking)
        position.y -= off::player::CameraCrouchDrop;

    pitch = interpolate(cameraPitch, previousPitch);
    yaw = interpolateAngle(cameraYaw, previousYaw);
    return std::isfinite(position.x) && std::isfinite(position.y) &&
           std::isfinite(position.z) && std::isfinite(yaw) &&
           std::isfinite(pitch);
}

} // namespace cam::detail

// Reads the value produced by Options::fov() and the native movement/FOV
// pipeline. RendererNativeFov is preferred because it already includes the
// sprint multiplier, interpolation and the underwater/death adjustments.
// The Options field remains a safe fallback during the first render frames.
inline float readNativeFov(const Client& client, float fallback)
{
    if (!client.valid())
        return fallback;

    float optionFov = readGameFov(fallback);
    const uintptr_t options = client.optionsAddr();
    float optionField = 0.0f;
    if (options &&
        mem::isReadable(options + off::options::FieldOfView, sizeof(optionField)) &&
        mem::rawRead(&optionField, options + off::options::FieldOfView,
                     sizeof(optionField)) &&
        std::isfinite(optionField) && optionField >= 30.0f && optionField <= 110.0f)
    {
        optionFov = optionField;
    }
    optionFov = clampf(optionFov, 30.0f, 110.0f);

    const uintptr_t renderer = client.rendererAddr();
    if (!renderer)
        return optionFov;

    auto readRendererFloat = [renderer](uintptr_t offset, float& out) {
        return mem::isReadable(renderer + offset, sizeof(float)) &&
               mem::rawRead(&out, renderer + offset, sizeof(out)) &&
               std::isfinite(out);
    };

    float modifier = 1.0f;
    float modifierPrevious = 1.0f;
    float final = 0.0f;
    float finalPrevious = 0.0f;
    if (!readRendererFloat(off::chain::RendererFovModifier, modifier) ||
        !readRendererFloat(off::chain::RendererFovModifierPrev, modifierPrevious) ||
        !readRendererFloat(off::chain::RendererFovFinal, final) ||
        !readRendererFloat(off::chain::RendererFovFinalPrev, finalPrevious))
        return optionFov;

    float alpha = nativecam::renderAlpha();
    if (!std::isfinite(alpha))
        alpha = 1.0f;
    alpha = clampf(alpha, 0.0f, 1.0f);

    // Mirrors sub_1403140A0:
    // base = Options::fov() * lerp(Renderer+0x175C, Renderer+0x1758)
    // final = lerp(Renderer+0x1764, Renderer+0x1760) + base.
    const float effectiveModifier = modifierPrevious +
                                    (modifier - modifierPrevious) * alpha;
    const float effectiveFinal = finalPrevious +
                                 (final - finalPrevious) * alpha;
    const float nativeFov = effectiveFinal + optionFov * effectiveModifier;
    return std::isfinite(nativeFov) ? clampf(nativeFov, 30.0f, 110.0f)
                                    : optionFov;
}

inline CameraView computeView(const LocalPlayer& local, const Client& client,
                              float eyeHeight, float screenW = 1920.0f,
                              float screenH = 1080.0f)
{
    CameraView cam;
    cam.screenW = screenW;
    cam.screenH = screenH;

    // El ojo esta sobre el CENTRO horizontal del player (mPosition +0x0C) y
    // a la altura de los PIES (AABB min +0xB4.y) + eyeHeight.
    const Vec3 feet = local.pos();
    const Vec3 exact = local.posExact();
    Vec3 base{exact.x, feet.y, exact.z};
    base = smooth::interp(smooth::channel::Camera, base);

    cam.pos = {base.x, base.y + eyeHeight, base.z};
    // Actor +0xE4 is the native camera/eye-height field. It changes while
    // crouching, and is also what CameraBuildView uses before building its
    // first/third-person matrix. Keep the fallback path aligned with it.
    float nativeEyeHeight = 0.0f;
    float nativeEyeDelta = 0.0f;
    const bool nativeSneaking = local.isSneakingNative();
    if (local.address() &&
        mem::isReadable(local.address() + off::player::AabbYAdjA, sizeof(float)) &&
        mem::rawRead(&nativeEyeHeight,
                     local.address() + off::player::AabbYAdjA,
                     sizeof(nativeEyeHeight)) &&
        std::isfinite(nativeEyeHeight) && nativeEyeHeight > 0.5f &&
        nativeEyeHeight < 2.5f)
    {
        nativeEyeDelta = nativeEyeHeight - off::gameconst::EyeHeight;
        if (nativeSneaking)
            nativeEyeDelta -= off::player::CameraCrouchDrop;
        cam.pos.y += nativeEyeDelta;
    }
    else if (nativeSneaking)
    {
        // Keep the fallback aligned when the actor's eye-height field is not
        // readable during a transition between render frames.
        cam.pos.y -= off::player::CameraCrouchDrop;
    }
    cam.yaw = local.yaw();
    cam.pitch = local.pitch();

    const int perspective = client.perspective();
    const bool thirdPerson = perspective == off::options::ThirdPersonBack ||
                             perspective == off::options::ThirdPersonFront;
    bool hasNativePose = false;
    bool hasNativeMatrixPose = false;
    float nativeMatrixRoll = 0.0f;
    if (perspective == off::options::FirstPerson &&
        cam::detail::readNativeFirstPersonPose(local, nativeSneaking,
                                                cam.pos, cam.yaw, cam.pitch))
    {
        hasNativePose = true;
    }

    // The old +0x2548 Vec4 read was invalid for this build: +0x2548 starts a
    // 0x480-byte renderer state block. The native builder already accounts for
    // first/third person, crouching, collision clipping, bobbing and hurt cam.
    std::array<float, 16> nativeView{};
    // Capture is always read for pose extraction. Direct native matrix use is
    // still opt-in because its clip-space convention differs from GLM.
    const bool haveCapturedView = nativecam::readView(nativeView);
    // Keep direct MatrixStack projection opt-in. Its native depth convention
    // changes with the camera branch; the normal path extracts the pose and
    // rebuilds a stable view instead of allowing ESP/NameTags to disappear.
    bool hasNativeView = haveCapturedView &&
                         cam::g_useNativeWorldToView.load(std::memory_order_relaxed);
    glm::mat4 selectedNativeView(1.0f);
    int selectedNativeDepthSign = -1;

    if (haveCapturedView)
    {
        const glm::mat4 direct = glm::make_mat4(nativeView.data());
        const glm::mat4 transposed = glm::transpose(direct);
        Vec3 nativePosition{};
        float nativeYaw = 0.0f;
        float nativePitch = 0.0f;
        bool extracted = false;
        if (!hasNativePose)
        {
            extracted = cam::detail::extractNativePose(direct, cam, nativePosition,
                                                       nativeYaw, nativePitch) ||
                        cam::detail::extractNativePose(transposed, cam,
                                                       nativePosition, nativeYaw,
                                                       nativePitch);
        }
        else if (perspective == off::options::FirstPerson)
        {
            // The actor fields reproduce the native interpolation, while the
            // final MatrixStack also contains the small first-person camera
            // offset, bobbing and any render-stage adjustment. Accept only a
            // matrix pose that remains close to the actor-derived pose so a
            // wrong row/column interpretation cannot move overlays away.
            float bestScore = 1.0e30f;
            auto consider = [&](const glm::mat4& candidate) {
                Vec3 candidatePos{};
                float candidateYaw = 0.0f;
                float candidatePitch = 0.0f;
                float candidateRoll = 0.0f;
                if (!cam::detail::extractNativePose(candidate, cam,
                                                    candidatePos, candidateYaw,
                                                    candidatePitch, &candidateRoll))
                    return;

                const float dx = candidatePos.x - cam.pos.x;
                const float dy = candidatePos.y - cam.pos.y;
                const float dz = candidatePos.z - cam.pos.z;
                const float positionError = std::sqrt(dx * dx + dy * dy + dz * dz);
                const float yawError = std::fabs(wrapDegrees(candidateYaw - cam.yaw));
                const float pitchError = std::fabs(candidatePitch - cam.pitch);
                if (positionError > 0.5f || yawError > 12.0f || pitchError > 12.0f)
                    return;

                const float score = positionError +
                                    (yawError + pitchError) * 0.0025f;
                if (score < bestScore)
                {
                    bestScore = score;
                    nativePosition = candidatePos;
                    nativeYaw = candidateYaw;
                    nativePitch = candidatePitch;
                    nativeMatrixRoll = candidateRoll;
                }
            };

            consider(direct);
            consider(transposed);
            extracted = bestScore < 1.0e30f;
        }

        if (extracted)
        {
            hasNativePose = true;
            cam.pos = nativePosition;
            cam.yaw = nativeYaw;
            cam.pitch = nativePitch;
            if (perspective == off::options::FirstPerson &&
                std::fabs(nativeMatrixRoll) > 0.001f)
            {
                cam.roll = nativeMatrixRoll;
                hasNativeMatrixPose = true;
            }
            if (nativeSneaking)
                cam.pos.y -= off::player::CameraCrouchDrop;
        }

        const int directDepthSign = hasNativeView
            ? cam::detail::nativeViewDepthSign(direct, cam, perspective) : 0;
        const int transposedDepthSign = hasNativeView
            ? cam::detail::nativeViewDepthSign(transposed, cam, perspective) : 0;
        if (directDepthSign != 0)
        {
            selectedNativeView = direct;
            selectedNativeDepthSign = directDepthSign;
        }
        else if (transposedDepthSign != 0)
        {
            selectedNativeView = transposed;
            selectedNativeDepthSign = transposedDepthSign;
        }
        else
            hasNativeView = false;
    }

    float thirdPersonDistance = 0.0f;
    if (client.valid())
    {
        const uintptr_t renderer = client.rendererAddr();
        auto readRendererFloat = [renderer](uintptr_t offset, float& out) {
            return renderer && mem::isReadable(renderer + offset, sizeof(float)) &&
                   mem::rawRead(&out, renderer + offset, sizeof(out)) &&
                   std::isfinite(out);
        };

        float clipped = 0.0f;
        float distance = 0.0f;
        if (readRendererFloat(off::chain::RendererThirdPersonClippedDistance, clipped) &&
            clipped > 0.05f && clipped < 64.0f)
            thirdPersonDistance = clipped;
        else if (readRendererFloat(off::chain::RendererThirdPersonDistance, distance) &&
                 distance > 0.05f && distance < 64.0f)
            thirdPersonDistance = distance;

        // This is only a fallback for the short interval before the native
        // hook has produced its first matrix. It uses the same perspective
        // convention as CameraBuildView, including front third person.
        if (!hasNativePose && !hasNativeView && thirdPerson &&
            thirdPersonDistance > 0.0f)
        {
            const float yR = deg2rad(cam.yaw), pR = deg2rad(cam.pitch);
            const float cy = std::cos(yR), sy = std::sin(yR);
            const float cp = std::cos(pR), sp = std::sin(pR);
            const float fx = -sy * cp, fy = -sp, fz = cy * cp;
            const float sign = perspective == off::options::ThirdPersonFront ? 1.0f : -1.0f;
            cam.pos.x += fx * thirdPersonDistance * sign;
            cam.pos.y += fy * thirdPersonDistance * sign;
            cam.pos.z += fz * thirdPersonDistance * sign;
            if (perspective == off::options::ThirdPersonFront)
            {
                cam.yaw += 180.0f;
                cam.pitch = -cam.pitch;
            }
        }
    }

    // CameraBuildView applies hurt rotations to the native matrix. When the
    // matrix is only used as a pose source, preserve the missing roll and the
    // fallback path's hurt orientation for ESP/NameTags as well. NoHurtCam
    // controls the same scale through HurtEffects.
    float hurtYaw = 0.0f;
    float hurtRoll = 0.0f;
    if (hurteffects::cameraHurtAngles(local.address(), 0.0f,
                                      hurtYaw, hurtRoll))
    {
        if (!hasNativePose)
            cam.yaw += hurtYaw;
        if (!hasNativeMatrixPose)
            cam.roll += hurtRoll;
    }

    // --- Shake de camara (solo proyeccion de los overlays) ---
    const float shakeAmp = hasNativeView ? 0.0f
                                         : cam::g_shakeAmp.load(std::memory_order_relaxed);
    const double until = cam::g_shakeUntilMs.load(std::memory_order_relaxed);
    const double t = (double)GetTickCount64();
    if (shakeAmp > 0.0f && t < until)
    {
        const double secs = t * 0.001;
        const float k = clampf((float)((until - t) / 250.0), 0.0f, 1.0f);
        cam.pos.x += std::sin((float)secs * 61.0f) * shakeAmp * k;
        cam.pos.y += std::sin((float)secs * 47.0f) * shakeAmp * k;
        cam.pos.z += std::cos((float)secs * 53.0f) * shakeAmp * k;
    }

    // --- Matrices ---
    const float fov = readNativeFov(client, readGameFov());
    cam.fovDeg = fov;
    cam.aspect = (screenH > 1.0f) ? (screenW / screenH) : (16.0f / 9.0f);

    const float overrideFov = zoomFovOverride();
    const float effectiveFov = clampf(overrideFov > 0.0f ? overrideFov : fov, 1.0f, 179.0f);
    if (hasNativeView)
        cam.view = selectedNativeView;
    else
        cam.view = cam::detail::buildView(cam.pos, cam.yaw, cam.pitch);
    cam.nativeMatrix = hasNativeView;
    cam.nativeDepthSign = selectedNativeDepthSign;
    cam.proj = glm::perspective(deg2rad(effectiveFov), cam.aspect, 0.05f, 2048.0f);

    cam::detail::probeLog(cam, hasNativePose || hasNativeView,
                          perspective, thirdPersonDistance,
                          nativeSneaking, nativeEyeHeight);
    return cam;
}

inline CameraView getCameraView(const LocalPlayer& local, const Client& client,
                                float eyeHeight = off::gameconst::EyeHeight)
{
    static int s_frame = -1;
    static CameraView s_cached{};
    static ULONGLONG s_lastGc = 0;

    const ImGuiIO& io = ImGui::GetIO();
    const int frame = ImGui::GetFrameCount();
    if (frame == s_frame)
        return s_cached;

    CameraView cam = computeView(local, client, eyeHeight, io.DisplaySize.x, io.DisplaySize.y);

    ULONGLONG now = GetTickCount64();
    if (now - s_lastGc > 2000)
    {
        s_lastGc = now;
        smooth::gc();
    }

    s_cached = cam;
    s_frame = frame;
    return cam;
}

inline float readGameFov(float fallback)
{
    static float cached = 0.0f;
    static ULONGLONG lastCheck = 0;
    ULONGLONG now = GetTickCount64();
    if (cached != 0.0f && (now - lastCheck) < 3000)
        return cached;
    lastCheck = now;

    auto tryFile = [](const char* path) -> float {
        FILE* fp = nullptr;
#ifdef _MSC_VER
        if (fopen_s(&fp, path, "r") != 0 || !fp)
            return 0.0f;
#else
        fp = std::fopen(path, "r");
        if (!fp)
            return 0.0f;
#endif
        char line[256];
        float found = 0.0f;
        while (fgets(line, sizeof(line), fp))
        {
            if (strncmp(line, "gfx_field_of_view:", 18) == 0)
            {
                float f = (float)atof(line + 18);
                if (f >= 30.0f && f <= 130.0f)
                {
                    found = f;
                    break;
                }
            }
        }
        fclose(fp);
        return found;
    };

    float result = 0.0f;

    char appdata[MAX_PATH] = {};
    if (GetEnvironmentVariableA("APPDATA", appdata, MAX_PATH))
    {
        std::string base = std::string(appdata) + "\\.minecraft_bedrock\\installations";
        WIN32_FIND_DATAA fd;
        HANDLE hFind = FindFirstFileA((base + "\\*").c_str(), &fd);
        if (hFind != INVALID_HANDLE_VALUE)
        {
            do
            {
                if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.')
                {
                    std::string inst = base + "\\" + fd.cFileName;
                    WIN32_FIND_DATAA fd2;
                    HANDLE hFind2 = FindFirstFileA((inst + "\\*").c_str(), &fd2);
                    if (hFind2 != INVALID_HANDLE_VALUE)
                    {
                        do
                        {
                            if ((fd2.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd2.cFileName[0] != '.')
                            {
                                std::string optPath = inst + "\\" + fd2.cFileName +
                                                      "\\packageData\\minecraftpe\\options.txt";
                                result = tryFile(optPath.c_str());
                                if (result)
                                {
                                    FindClose(hFind2);
                                    FindClose(hFind);
                                    cached = result;
                                    return cached;
                                }
                            }
                        } while (FindNextFileA(hFind2, &fd2));
                        FindClose(hFind2);
                    }
                }
            } while (FindNextFileA(hFind, &fd));
            FindClose(hFind);
        }
    }

    char localAppData[MAX_PATH] = {};
    if (GetEnvironmentVariableA("LOCALAPPDATA", localAppData, MAX_PATH))
    {
        std::string uwpOpt = std::string(localAppData) +
                             "\\Packages\\Microsoft.MinecraftUWP_8wekyb3d8bbwe\\LocalState\\games\\com.mojang\\minecraftpe\\options.txt";
        result = tryFile(uwpOpt.c_str());
        if (result)
        {
            cached = result;
            return cached;
        }
    }

    return cached != 0.0f ? cached : fallback;
}

}
