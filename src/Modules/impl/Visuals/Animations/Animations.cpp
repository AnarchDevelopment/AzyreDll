#include "Animations.hpp"

#include "SDK/Gameplay/HurtEffects.hpp"

#include "Framework/Hook.hpp"
#include "Framework/Log.hpp"
#include "Framework/Math.hpp"
#include "Framework/Memory.hpp"
#include "GUI/Widgets.hpp"
#include "SDK/Core/Game.hpp"
#include "SDK/Entity/LocalPlayer.hpp"
#include "SDK/Engine/Memory/Offsets.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <string>
#include <vector>
#include <windows.h>
#include <intrin.h>

namespace mc {
namespace {

// The native first person swing feeds three rotations of the Java 1.8 item
// transform:
//   Y <- sin(p*p*pi)   * -20   (call site 0x2FBBD2)
//   Z <- sin(sqrt(p)*pi) * -20  (call site 0x2FBBF9)
//   X <- sin(sqrt(p)*pi) * -80  (call site 0x2FBC21)
// so angle / -80 on the X call site recovers the envelope f2 and angle / -20 on
// the Y call site recovers the square term sin(p*p*pi) without rebuilding it.
constexpr float kNativeSwingAngle = -80.0f;
constexpr float kNativeSwingLiftAngle = -20.0f;

// Rise 6.9.5 "Block Animation" presets (module/impl/render/Animations.java).
//
// Rise handles the first person item by *replacing* the vanilla chain: every
// preset in Rise starts with itemrenderer.transformFirstPersonItem(equip, swing),
// then scale(d1), then its own transforms and ends with
// itemrenderer.doBlockTransformations(). This build already applies that base
// itself (translate(0.56, -0.52, -0.72) + rotate(45, Y), see the RVAs in
// FunctionRvas.hpp) and reaches the end of the chain through the scale call at
// 0x1402FBC3B, so:
//
//  * The presets are appended there, which is exactly Rise's position: after the
//    base transform, before the guard. transformFirstPersonItem and scale(d1)
//    are therefore NOT part of the tables (d1 is the user scale, 1 by default).
//  * The swing trio that the base carries is silenced for every preset whose
//    Java body passes swing = 0 (or 1, where both curves are zero), so the pose
//    replaces the swing arc like Java 1.7/1.8 does. Presets that pass f1 keep it.
//  * The pending native scale (0.4) shrinks the item and every translation
//    together, so the offsets stay in the same ratio to the item as in Rise: no
//    gain is applied to translations (compensating it made the poses fly out of
//    the view, which was the bug).
//  * GlStateManager.rotate normalizes its axis and sub_140088410 does not, so
//    the axis of every rotation is normalized here (Rise hands over axes such as
//    (0, 15, 200) or (-8, 0, 9)).
//
// doBlockTransformations() is reproduced as the Block op at the exact position
// Rise invokes it; Bedrock 0.15 has no sword-block pose of its own.
//
// Dynamic values keep their curves: f2 = sin(sqrt(p)*pi) (the envelope above),
// f4/f5/f7/f8 = sin(p*p*pi) (taken live from the native Y rotation), f3 = 0.8p -
// 0.8p*p and f12 = sin(p*p*pi - 3) with the progress p rebuilt from f2 as
// (asin(f2)/pi)^2.
enum PresetCurve : unsigned char { CurveStatic, CurveF2, CurveF3, CurveF4, CurveF12, CurveTime };

struct PresetOp
{
    enum Kind : unsigned char { Translate, Rotate, Scale, Block };

    Kind kind;
    PresetCurve curve;
    // Bits 0/1/2 mark axis components that ride the op curve, like Rise's
    // (-f2, 0, 9) axis.
    unsigned char dynamicAxis;
    // Translate: xyz. Rotate: degrees + axis. Scale: uniform.
    float a;
    float b;
    float c;
    float d;
};

constexpr PresetOp opT(float x, float y, float z)
{
    return {PresetOp::Translate, CurveStatic, 0, x, y, z, 0.0f};
}

constexpr PresetOp opTC(PresetCurve curve, float x, float y, float z)
{
    return {PresetOp::Translate, curve, 0, x, y, z, 0.0f};
}

constexpr PresetOp opR(float degrees, float x, float y, float z)
{
    return {PresetOp::Rotate, CurveStatic, 0, degrees, x, y, z};
}

constexpr PresetOp opRC(PresetCurve curve, float degrees, float x, float y, float z,
    unsigned char dynamicAxis = 0)
{
    return {PresetOp::Rotate, curve, dynamicAxis, degrees, x, y, z};
}

constexpr PresetOp opS(float uniform)
{
    return {PresetOp::Scale, CurveStatic, 0, uniform, uniform, uniform, 0.0f};
}

// ItemRenderer.doBlockTransformations() from Rise's bundled 1.8 renderer:
// translate(-0.5, 0.2, 0), then rotate(30,Y), rotate(-80,X), rotate(60,Y).
// Keep the Z translation at zero; a non-zero offset visibly changes the 1.7 pose.
constexpr PresetOp opB()
{
    return {PresetOp::Block, CurveStatic, 0, 0.0f, 0.0f, 0.0f, 0.0f};
}

// "Stab" spins on the wall clock in Rise: rotate(-(currentTimeMillis / 2 % 360), X).
constexpr PresetOp opRT()
{
    return {PresetOp::Rotate, CurveTime, 0, 0.0f, 1.0f, 0.0f, 0.0f};
}

// "None", "Sunny", and "1.7" use the vanilla guard transform. Rise's JX()
// call after the guard is not an extra matrix transform: in the bundled
// ItemRenderer bytecode it sets flag1, which makes renderItemInFirstPerson
// choose FIRST_PERSON/NONE item-camera transforms. Bedrock is already inside
// ItemInHandRenderer's first-person path here, so no extra rotate helper should
// be added (the actor-orientation helper is a separate native transform).
constexpr PresetOp kOpsBlockOnly[] = {opB()};

constexpr PresetOp kOpsAccurate[] = {
    opT(0.05f, -0.05f, -0.12f), opS(0.99f), opB(), opT(-0.5f, 0.2f, 0.0f)};

constexpr PresetOp kOpsLucid[] = {
    opT(0.0f, 0.03f, -0.05f), opRC(CurveF2, 15.0f, -1.0f, 0.0f, 9.0f, 0x1),
    opRC(CurveF2, 40.0f, 1.0f, -0.5f, 0.0f, 0x2), opB()};

// Astro builds its own anchor in Rise (translate(0.56, -0.52, -0.72) + rotate(45,
// Y)) which is exactly the base this build already applied, so those two steps
// are dropped and only the offset that comes before them survives.
constexpr PresetOp kOpsAstro[] = {
    opT(0.0f, 0.3f, 0.0f), opRC(CurveF3, -90.0f, 0.0f, 1.0f, 0.0f), opS(0.37f), opB()};

// The guard comes first here: Rise rotates the guard itself after it is applied.
constexpr PresetOp kOpsTap[] = {
    opB(), opRC(CurveF4, -20.0f, 0.0f, 1.0f, 0.0f),
    opRC(CurveF2, -20.0f, 0.0f, 0.0f, 1.0f), opRC(CurveF2, -80.0f, 1.0f, 0.0f, 0.0f)};

// The last translation depends on sneaking in Rise (-0.1 vs -0.2); the crouch
// value is kept so the pose never changes under the player's feet.
constexpr PresetOp kOpsDortware[] = {
    opT(0.0f, 0.3f, 0.0f), opRC(CurveF4, -27.5f, -8.0f, 0.0f, 9.0f),
    opRC(CurveF4, -45.0f, 1.0f, 0.5f, 0.0f, 0x2), opB(), opT(1.2f, 0.3f, 0.5f),
    opT(-1.0f, -0.2f, 0.2f)};

// XIV also re-anchors the item by hand (translate + rotate(45, Y) + its own trio
// + scale(0.4)); the anchor is the base again, so it starts at its own trio.
constexpr PresetOp kOpsXIV[] = {
    opRC(CurveF4, -20.0f, 0.0f, 1.0f, 0.0f), opRC(CurveF2, -20.0f, 0.0f, 0.0f, 1.0f),
    opRC(CurveF2, -40.0f, 1.0f, 0.0f, 0.0f), opS(0.4f), opB()};

// f9 = -2 * f2 in Rise, folded into the constants: f9 / 10 + 0.1 becomes a
// static 0.1 plus -0.2 * f2, f9 * 10 becomes -20 * f2 and -f9 * 20 becomes 40 * f2.
constexpr PresetOp kOpsAvatar[] = {
    opT(0.0f, 0.1f, 0.0f), opTC(CurveF2, 0.0f, -0.2f, 0.0f),
    opRC(CurveF2, -20.0f, 0.0f, 1.0f, 0.0f), opR(250.0f, 0.2f, 1.0f, -0.6f),
    opR(-10.0f, 1.0f, 0.5f, 1.0f), opRC(CurveF2, 40.0f, 1.0f, 0.5f, 1.0f)};

// "Smooth" is the wide spinning pose in Rise (6090/6085/6110 degrees).
constexpr PresetOp kOpsSmooth[] = {
    opT(0.6f, 0.3f, -0.6f), opTC(CurveF2, 0.0f, 0.0f, -0.7f), opR(6090.0f, 0.0f, 0.0f, 0.1f),
    opR(6085.0f, 0.0f, 0.1f, 0.0f), opR(6110.0f, 0.1f, 0.0f, 0.0f), opB()};

// "Stab" never calls the guard in Rise and keeps the wall-clock spin on X.
constexpr PresetOp kOpsStab[] = {
    opT(0.0f, 0.2f, -1.0f), opR(-59.0f, -1.0f, 0.0f, 3.0f), opRT(),
    opR(60.0f, 0.0f, 1.0f, 0.0f)};

constexpr PresetOp kOpsSpin[] = {
    opT(0.0f, -0.03f, -0.13f), opT(0.0f, 0.1f, 0.0f), opB(),
    opRC(CurveF2, 10.0f, 0.0f, 1.0f, 1.5f), opRC(CurveF2, -50.0f, 1.0f, 0.9f, 0.0f)};

constexpr PresetOp kOpsLeaked[] = {opT(0.0f, 0.1f, 0.0f), opB()};

constexpr PresetOp kOpsOld[] = {
    opT(0.0f, -0.05f, 0.0f), opT(0.0f, 0.3f, 0.0f),
    opRC(CurveF2, -31.0f, 1.0f, 0.0f, 2.0f),
    opRC(CurveF2, -33.0f, 1.5f, 0.909f, 0.0f, 0x2), opB()};

constexpr PresetOp kOpsExhibition[] = {
    opT(0.0f, -0.05f, 0.0f), opT(-0.04f, 0.13f, 0.0f),
    opRC(CurveF2, -20.0f, 0.5f, 1.0f, 4.0f, 0x1),
    opRC(CurveF2, -30.0f, 1.0f, 0.333f, 0.0f, 0x2), opB()};

constexpr PresetOp kOpsExhibitionOld[] = {
    opT(0.0f, -0.04f, -0.01f), opT(0.0f, 0.3f, 0.0f),
    opRC(CurveF2, -30.0f, 1.0f, 0.0f, 2.0f),
    opRC(CurveF2, -44.0f, 1.5f, 0.833f, 0.0f, 0x2), opB()};

constexpr PresetOp kOpsExhibitionNew[] = {
    opT(0.0f, 0.1f, -0.05f), opRC(CurveF2, 30.0f, -1.0f, 0.0f, 9.0f, 0x1),
    opRC(CurveF2, 40.0f, 1.0f, -1.0f, 0.0f, 0x2), opB()};

constexpr PresetOp kOpsSwong[] = {
    opT(-0.5f, 0.4f, -0.2f), opR(30.0f, 0.0f, 1.0f, 0.0f), opR(-70.0f, 1.0f, 0.0f, 0.0f),
    opR(40.0f, 0.0f, 1.0f, 0.0f)};

constexpr PresetOp kOpsStella[] = {
    opT(0.0f, 0.1f, -0.05f), opB(), opT(-0.05f, 0.2f, 0.0f),
    opRC(CurveF2, -35.0f, -8.0f, 0.0f, 9.0f), opRC(CurveF2, -70.0f, 1.0f, -0.4f, 0.0f)};

// The second rotation uses ConstantManager.J, which is not recoverable from the
// decompiled Java, so the 70 degree default is kept.
constexpr PresetOp kOpsFlup[] = {
    opB(), opT(-0.05f, 0.3f, 0.3f), opRC(CurveF2, -140.0f, 8.0f, 0.0f, 8.0f),
    opRC(CurveF2, 70.0f, 8.0f, 0.0f, 8.0f)};

// "Noov" calls transformFirstPersonItem(-0.25F, 1 + f2/10) in Rise: the equip
// argument is a constant -0.25, so the anchor sits +0.75 above the native one
// (handled by BlockPreset::anchorY) and only its own X rotation is left.
constexpr PresetOp kOpsNoov[] = {opRC(CurveF2, -25.0f, 1.0f, 0.0f, 0.0f), opB()};

constexpr PresetOp kOpsKomorebi[] = {
    opT(0.41f, -0.25f, -0.5556f), opR(35.0f, 0.0f, 1.5f, 0.0f),
    opRC(CurveF2, -12.0f, 0.0f, 0.0f, 1.0f), opRC(CurveF2, -65.0f, 1.0f, 0.0f, 0.0f), opB()};

// "Rhys": transformFirstPersonItem(f, f1), scale, two translates, guard.
constexpr PresetOp kOpsRhys[] = {
    opT(-0.35f, 0.1f, 0.0f), opT(-0.05f, -0.1f, 0.1f), opB()};

// "Swing": the guard first, then the item is pulled back by (-0.3, -0.1, 0).
constexpr PresetOp kOpsSwing[] = {opB(), opT(-0.3f, -0.1f, 0.0f)};

// "?" closes on sin(f1*f1*pi - 3), which is the F12 curve reconstructed from
// the recovered progress.
constexpr PresetOp kOpsQuestion[] = {
    opRC(CurveF2, -10.0f, 0.0f, 15.0f, 200.0f),
    opRC(CurveF2, -10.0f, 300.0f, 0.5f, 1.0f, 0x2), opB(), opT(2.4f, 0.3f, 0.5f),
    opT(-2.1f, -0.2f, 0.1f), opRC(CurveF12, 13.0f, -10.0f, -1.4f, -10.0f)};

// "Beta" and "Dortware" share the same body in Rise.
constexpr PresetOp kOpsBeta[] = {
    opT(0.0f, 0.3f, 0.0f), opRC(CurveF4, -27.5f, -8.0f, 0.0f, 9.0f),
    opRC(CurveF4, -45.0f, 1.0f, 0.5f, 0.0f, 0x2), opB(), opT(1.2f, 0.3f, 0.5f),
    opT(-1.0f, -0.2f, 0.2f)};

struct BlockPreset
{
    const char* name;
    const PresetOp* ops;
    unsigned count;
    // true when the Java body calls transformFirstPersonItem(equip, f1), i.e.
    // the preset keeps the swing arc (rebuilt as the Java 1.8 one while block
    // mode is active); false when it passes 0 (or 1,
    // where both curves are zero) and the pose therefore replaces the arc.
    bool keepSwing;
    // Rise sometimes hands a modified equippedProgress to
    // transformFirstPersonItem. That progress is the -0.6 term of the anchor
    // translate, and the native chain already applied it untouched, so this is
    // the residual offset ((equip - 1) * -0.6) the pose has to restore.
    float anchorY;
};

constexpr BlockPreset kBlockPresets[] = {
    // "Custom" is the module's own triple of sliders, not a Rise mode.
    {"Custom", nullptr, 0, false, 0.0f},
    // transformFirstPersonItem(f, 0) + guard: the item just sits in the guard.
    {"None", kOpsBlockOnly, 1, false, 0.0f},
    {"1.7", kOpsBlockOnly, 1, true, 0.0f},
    {"1.7 Accurate", kOpsAccurate, 4, true, -0.09f},
    {"Sunny", kOpsBlockOnly, 1, true, 0.06f},
    {"Lucid", kOpsLucid, 4, true, 0.30f},
    {"Astro", kOpsAstro, 4, false, 0.60f},
    {"Tap", kOpsTap, 4, false, 0.0f},
    {"Beta", kOpsBeta, 6, false, 0.30f},
    {"XIV", kOpsXIV, 5, false, 0.66f},
    {"Avatar", kOpsAvatar, 6, false, 0.0f},
    {"Smooth", kOpsSmooth, 6, false, 0.60f},
    {"Stab", kOpsStab, 4, false, 0.0f},
    {"Spin", kOpsSpin, 5, false, 0.40f},
    {"Leaked", kOpsLeaked, 2, true, 0.42f},
    {"Old", kOpsOld, 5, false, 0.30f},
    {"Exhibition", kOpsExhibition, 5, false, 0.36f},
    {"Exhibition Old", kOpsExhibitionOld, 5, false, 0.30f},
    {"Exhibition New", kOpsExhibitionNew, 4, true, 0.30f},
    {"Swong", kOpsSwong, 4, true, 0.0f},
    {"Stella", kOpsStella, 5, false, 0.0f},
    {"Flup", kOpsFlup, 4, false, 0.20f},
    {"Noov", kOpsNoov, 2, false, 0.75f},
    {"Komorebi", kOpsKomorebi, 5, false, 0.0f},
    {"Rhys", kOpsRhys, 3, true, 0.0f},
    {"Swing", kOpsSwing, 2, true, 0.0f},
    {"?", kOpsQuestion, 6, false, 0.0f},
    {"Dortware", kOpsDortware, 6, false, 0.30f},
};

constexpr int kBlockPresetCount =
    static_cast<int>(sizeof(kBlockPresets) / sizeof(kBlockPresets[0]));

constexpr const char* kRiseBlockAnimationNames[] = {
    "None", "1.7", "1.7 Accurate", "Sunny", "Lucid", "Astro", "Smooth",
    "Spin", "Leaked", "Old", "Exhibition", "Exhibition Old", "Exhibition New",
    "Swong", "Stella", "Flup", "Noov", "Komorebi", "Rhys", "Swing", "?",
    "Stab", "Beta", "Dortware", "Avatar", "Tap", "XIV",
};
constexpr int kRiseBlockPresetIndices[] = {
    1, 2, 3, 4, 5, 6, 11, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24,
    25, 26, 12, 8, 27, 10, 7, 9,
};
constexpr int kRiseBlockAnimationCount = static_cast<int>(
    sizeof(kRiseBlockAnimationNames) / sizeof(kRiseBlockAnimationNames[0]));


using SwingDurationFn = int(__fastcall*)(void* actor);
using MatrixTranslateFn = void(__fastcall*)(void* matrix, float x, float y, float z);
using MatrixRotateFn = void(__fastcall*)(void* matrix, float angleDegrees,
    float axisX, float axisY, float axisZ);
using MatrixScaleFn = void(__fastcall*)(void* matrix, float x, float y, float z);

SwingDurationFn g_originalSwingDuration = nullptr;
MatrixTranslateFn g_originalMatrixTranslate = nullptr;
MatrixTranslateFn g_matrixTranslate = nullptr;
MatrixRotateFn g_originalMatrixRotate = nullptr;
MatrixScaleFn g_originalMatrixScale = nullptr;

void* g_swingDurationTarget = nullptr;
void* g_matrixTranslateTarget = nullptr;
void* g_swingRotateTarget = nullptr;
void* g_swingScaleTarget = nullptr;

// The matrix helpers are shared by multiple render paths, so every override is
// scoped to verified first-person item-renderer call sites.
uintptr_t g_swingLiftReturn = 0;
uintptr_t g_swingTwistReturn = 0;
uintptr_t g_swingRotateReturn = 0;
uintptr_t g_swingScaleReturn = 0;
uintptr_t g_itemBaseTranslateReturn = 0;

std::atomic<bool> g_blockPoseActive{false};
std::atomic<bool> g_updatePositionOnlyWhenBlocking{true};
std::atomic<bool> g_alwaysShow{false};
std::atomic<float> g_itemScale{1.0f};
std::atomic<float> g_itemOffset[3]{0.0f, 0.0f, 0.0f};
std::atomic<int> g_blockPreset{1}; // kBlockPresets[1] is Rise's default "None"
std::atomic<int> g_swingAnimation{0}; // Rise: None, Punch, Shove, Smooth, 1.9+
std::atomic<int> g_swingSpeedPercent{1};
std::atomic<float> g_equippedProgress{0.0f};
// Live factors of the native swing, read from the three rotate call sites:
//   g_swingEnvelope     = sin(sqrt(p)*pi)  (f2, from the -80 X rotation)
//   g_swingSquareFactor = sin(p*p*pi)      (f4/f7, from the -20 Y rotation)
// The stamp tells the item scale (which runs later in the same frame) whether a
// swing is being rendered at all.
std::atomic<float> g_swingEnvelope{0.0f};
std::atomic<float> g_swingSquareFactor{0.0f};
std::atomic<uint64_t> g_swingEnvelopeStamp{0};
std::atomic<bool> g_itemPhysicsEnabled{false};
std::atomic<float> g_itemPhysicsTilt{90.0f};
std::atomic<float> g_itemPhysicsSpin{1.0f};
std::atomic<bool> g_cameraBobbingSuppressed{false};
uintptr_t g_itemPhysicsRotateReturn = 0;
uintptr_t g_itemPhysicsModelReturn = 0;

bool isCameraBobbingMatrix(void* matrix)
{
    if (!matrix)
        return false;

    const uintptr_t global = mem::resolve(off::render::CameraMatrixStackGlobal);
    if (!global || !mem::isReadable(global, sizeof(uintptr_t)))
        return false;

    const uintptr_t storage = mem::read<uintptr_t>(global);
    if (storage < 0x40 || !mem::isReadable(storage - 0x40, sizeof(uintptr_t)))
        return false;
    return reinterpret_cast<uintptr_t>(matrix) == storage - 0x40;
}

// One-shot diagnostic for the Rise first-person pose.
std::atomic<bool> g_blockPresetLogged{false};

bool isBlockingSword()
{
    const uintptr_t actor = Game::get().localAddr();
    if (!actor)
        return false;
    if ((GetAsyncKeyState(VK_RBUTTON) & 0x8000) == 0)
        return false;

    const ItemInstance held = LocalPlayer(actor).heldItem();
    const uintptr_t item = held.valid() ? held.item() : 0;
    if (!item || !mem::isReadable(item, sizeof(uintptr_t)))
        return false;

    // EnumAction.BLOCK in Rise corresponds to swords in this Bedrock build.
    // Use the verified legacy item IDs; a generic held-item check also treated
    // right-clicking food/tools as a sword block pose.
    switch (held.itemId())
    {
    case 267: // iron sword
    case 268: // wooden sword
    case 272: // stone sword
    case 276: // diamond sword
    case 283: // golden sword
        return true;
    default:
        return false;
    }
}

// Swing duration getter (sub_1404DA4A0). sub_1404DA590 divides the swing tick
// counter by this value to build the progress the model consumes, and
// ActorSwing uses half of it as the restart threshold, so overriding it retimes
// both the animation and the client swing cadence.
int __fastcall swingDurationDetour(void* actor)
{
    const auto original = g_originalSwingDuration;
    if (!original)
        return 6;

    const int native = original(actor);
    if (!g_blockPoseActive.load(std::memory_order_relaxed) || !actor)
        return native;
    if (reinterpret_cast<uintptr_t>(actor) != Game::get().localAddr())
        return native;
    const float factor = 1.0f - static_cast<float>(
        g_swingSpeedPercent.load(std::memory_order_relaxed)) / 100.0f;
    return std::max(1, static_cast<int>(native * factor));
}

// Rise presets that pass f1 to transformFirstPersonItem keep its swing arc;
// presets that pass 0 replace it with a static pose. IDA confirmed Bedrock's
// first-person chain uses the same Y=sine(p^2*pi), Z=sine(sqrt(p)*pi),
// X=sine(sqrt(p)*pi) curves and axes, so preserve those native calls instead
// of sampling and rebuilding them. Only suppress the chain for static poses.
enum BlockSwingMode : unsigned char { BlockSwingNative, BlockSwingNone };

BlockSwingMode blockSwingMode(bool& blockingOut)
{
    blockingOut = false;
    if (!g_blockPoseActive.load(std::memory_order_relaxed))
        return BlockSwingNative;

    const int presetIndex = g_blockPreset.load(std::memory_order_relaxed);
    if (presetIndex <= 0 || presetIndex >= kBlockPresetCount)
        return BlockSwingNative;

    blockingOut = isBlockingSword();
    if (!blockingOut)
        return BlockSwingNative;

    // transformFirstPersonItem(equip, f1) keeps the arc; (equip, 0) replaces it.
    const bool keepSwing = kBlockPresets[presetIndex].keepSwing;

    return keepSwing ? BlockSwingNative : BlockSwingNone;
}

void __fastcall matrixRotateDetour(void* matrix, float angleDegrees,
    float axisX, float axisY, float axisZ)
{
    const auto original = g_originalMatrixRotate;
    if (!original)
        return;

    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());

    if (g_cameraBobbingSuppressed.load(std::memory_order_relaxed) &&
        isCameraBobbingMatrix(matrix) &&
        (returnAddress == mem::resolve(off::fn::CameraBobbingRotateReturn1) ||
         returnAddress == mem::resolve(off::fn::CameraBobbingRotateReturn2) ||
         returnAddress == mem::resolve(off::fn::CameraBobbingRotateReturn3)))
    {
        return;
    }

    const bool itemPhysicsSpinSite = returnAddress == g_itemPhysicsRotateReturn;
    const bool itemPhysicsModelSite = returnAddress == g_itemPhysicsModelReturn;
    if (g_itemPhysicsEnabled.load(std::memory_order_relaxed) &&
        (itemPhysicsSpinSite || itemPhysicsModelSite))
    {
        // The block-item path supplies the continuous yaw spin. The normal
        // item-model path supplies a camera/model orientation instead, so do
        // not scale that angle. Both paths then receive the physical tilt.
        const float spin = g_itemPhysicsSpin.load(std::memory_order_relaxed);
        const float tilt = g_itemPhysicsTilt.load(std::memory_order_relaxed);
        original(matrix, itemPhysicsSpinSite ? angleDegrees * spin : angleDegrees,
                 axisX, axisY, axisZ);
        if (std::fabs(tilt) > 0.001f)
            original(matrix, tilt, 1.0f, 0.0f, 0.0f);
        return;
    }

    const bool nativeUsePoseSite =
        returnAddress == mem::resolve(off::fn::ItemInHandUsePoseRotate1Return) ||
        returnAddress == mem::resolve(off::fn::ItemInHandUsePoseRotate2Return) ||
        returnAddress == mem::resolve(off::fn::ItemInHandUsePoseRotate3Return);
    if (nativeUsePoseSite && g_blockPoseActive.load(std::memory_order_relaxed) &&
        g_blockPreset.load(std::memory_order_relaxed) > 0 && isBlockingSword())
    {
        // Rise replaces Bedrock's later item-use pose with its custom guard
        // transform. Preserve the native swing trio, but don't stack the
        // game's separate use-animation rotations on top of it.
        return;
    }

    angleDegrees = hurteffects::scaleCameraShakeAngle(returnAddress,
                                                       angleDegrees);
    const bool liftSite = returnAddress == g_swingLiftReturn;
    const bool twistSite = returnAddress == g_swingTwistReturn;
    const bool swingSite = returnAddress == g_swingRotateReturn;
    if (!liftSite && !twistSite && !swingSite)
    {
        original(matrix, angleDegrees, axisX, axisY, axisZ);
        return;
    }

    if (liftSite)
        g_swingSquareFactor.store(
            clampf(angleDegrees / kNativeSwingLiftAngle, -1.0f, 1.0f),
            std::memory_order_relaxed);

    const float envelope = clampf(angleDegrees / kNativeSwingAngle, 0.0f, 1.0f);
    if (swingSite)
    {
        g_swingEnvelope.store(envelope, std::memory_order_relaxed);
        g_swingEnvelopeStamp.store(GetTickCount64(), std::memory_order_relaxed);
    }

    bool blocking = false;
    const BlockSwingMode blockMode = blockSwingMode(blocking);
    if (blocking && blockMode == BlockSwingNone)
    {
        // Rise passes swing=0 for static block poses, so omit the whole native
        // swing trio while preserving the separate guard transform at scale.
        return;
    }

    // Rise's Shove mode calls transformFirstPersonItem(equip, equip).
    if (g_blockPoseActive.load(std::memory_order_relaxed) &&
        g_swingAnimation.load(std::memory_order_relaxed) == 2)
    {
        const float progress = std::clamp(
            g_equippedProgress.load(std::memory_order_relaxed), 0.0f, 1.0f);
        const float root = std::sqrt(progress);
        if (liftSite)
            original(matrix, std::sin(progress * progress * kPi) * kNativeSwingLiftAngle,
                axisX, axisY, axisZ);
        else if (twistSite)
            original(matrix, std::sin(root * kPi) * kNativeSwingLiftAngle,
                axisX, axisY, axisZ);
        else
            original(matrix, std::sin(root * kPi) * kNativeSwingAngle,
                axisX, axisY, axisZ);
        return;
    }

    original(matrix, angleDegrees, axisX, axisY, axisZ);
}

// Rise drives its dynamic values from the swing progress (f1) through a handful
// of curves. This build exposes two of them live from the native chain
// (f2 = sin(sqrt(f1)*pi) from the X rotation and f4 = sin(f1*f1*pi) from the Y
// rotation); the rest are evaluated on a rebuilt progress
// f1 = (asin(f2)/pi)^2.
float presetCurveValue(PresetCurve curve, float f2)
{
    if (curve == CurveStatic)
        return 1.0f;
    if (curve == CurveF2)
        return f2;
    if (curve == CurveF4)
        // sin(f1*f1*pi) is measured directly on the native Y rotation, so the
        // presets that use it (Tap, Beta, Dortware, XIV) get the exact value
        // even while the native rotation is suppressed.
        return g_swingSquareFactor.load(std::memory_order_relaxed);
    if (curve == CurveTime)
        return 1.0f;

    const float clamped = clampf(f2, 0.0f, 1.0f);
    const float sqrtProgress = std::asin(clamped) / 3.14159265f;
    const float progress = sqrtProgress * sqrtProgress;
    switch (curve)
    {
    case CurveF3:
        return 0.8f * progress - 0.8f * progress * progress;
    case CurveF12:
        return std::sin(progress * progress * 3.14159265f - 3.0f);
    default:
        return 1.0f;
    }
}

// Recover the native progress from both independent swing curves. The X
// envelope alone is ambiguous after p=0.25 because sin(sqrt(p) * pi) starts
// descending; the Y curve disambiguates the two possible phases.
float recoverSwingProgress(float envelope, float squareFactor)
{
    constexpr float kPi = 3.14159265f;
    const float q = std::asin(clampf(envelope, 0.0f, 1.0f)) / kPi;
    const float candidateA = q * q;
    const float otherQ = 1.0f - q;
    const float candidateB = otherQ * otherQ;
    const float observedSquare = clampf(squareFactor, 0.0f, 1.0f);
    const float predictedA = std::sin(candidateA * candidateA * kPi);
    const float predictedB = std::sin(candidateB * candidateB * kPi);
    return std::fabs(predictedA - observedSquare) <=
                   std::fabs(predictedB - observedSquare)
               ? candidateA
               : candidateB;
}

// Rise's doItemUsedTransformations(f1): the small travel of the item that makes
// the swing look like the hand is pushing it instead of pivoting it.
void applyItemUsedTransformations(void* matrix, float progress)
{
    if (!g_matrixTranslate)
        return;
    progress = std::clamp(progress, 0.0f, 1.0f);
    const float root = std::sqrt(progress);
    const float envelope = std::sin(root * kPi);
    g_matrixTranslate(matrix,
        -0.4f * envelope,
        0.2f * std::sin(2.0f * kPi * root),
        -0.2f * std::sin(kPi * progress));
}

float localSwingProgress()
{
    float progress = 0.0f;
    const uintptr_t actor = Game::get().localAddr();
    if (actor)
        mem::rawRead(&progress, actor + off::player::SwingProgress, sizeof(progress));
    return std::isfinite(progress) ? std::clamp(progress, 0.0f, 1.0f) : 0.0f;
}

void applyFluxDip(void* matrix, float envelope, float squareFactor)
{
    if (!g_matrixTranslate)
        return;
    const float e = clampf(envelope, 0.0f, 1.0f);
    if (e <= 0.0f)
        return;
    applyItemUsedTransformations(matrix, recoverSwingProgress(e, squareFactor));
}

// Composes one Rise preset onto the item matrix, in the same order the Java
// client applies it. No gain is applied to the translations: the native 0.4
// item scale that follows this call site shrinks the item and its offsets by
// the same factor, which is exactly the ratio Rise has (it draws the item at
// scale 1 with the same offsets). Feeding 1/0.4 was the bug that pushed the
// poses out of the view.
void applyPresetOps(void* matrix, const PresetOp* ops, unsigned count, float envelope)
{
    const auto rotate = g_originalMatrixRotate;
    const auto scale = g_originalMatrixScale;
    if (!rotate || !scale || !ops)
        return;

    for (unsigned i = 0; i < count; ++i)
    {
        const PresetOp& op = ops[i];
        const float k = presetCurveValue(op.curve, envelope);
        switch (op.kind)
        {
        case PresetOp::Translate:
            if (g_matrixTranslate && k != 0.0f &&
                (op.a != 0.0f || op.b != 0.0f || op.c != 0.0f))
            {
                g_matrixTranslate(matrix, op.a * k, op.b * k, op.c * k);
            }
            break;
        case PresetOp::Rotate:
        {
            // "Stab" spins on the wall clock in Rise, not on the swing progress.
            const float degrees = op.curve == CurveTime
                ? -static_cast<float>(GetTickCount64() / 2 % 360)
                : op.a * k;
            float ax = (op.dynamicAxis & 0x1) ? op.b * k : op.b;
            float ay = (op.dynamicAxis & 0x2) ? op.c * k : op.c;
            float az = (op.dynamicAxis & 0x4) ? op.d * k : op.d;
            const float length = std::sqrt(ax * ax + ay * ay + az * az);
            // GlStateManager.rotate normalizes the axis; sub_140088410 feeds it
            // straight into the axis-angle matrix, so an off-unit axis would
            // distort the rotation.
            if (std::fabs(degrees) < 0.0005f || length < 0.0005f)
                break;
            rotate(matrix, degrees, ax / length, ay / length, az / length);
            break;
        }
        case PresetOp::Scale:
            scale(matrix, op.a, op.b, op.c);
            break;
        case PresetOp::Block:
            // doBlockTransformations(): translate(-0.5, 0.2, 0), rotate(30,
            // Y), rotate(-80, X), rotate(60, Y).
            if (g_matrixTranslate)
                g_matrixTranslate(matrix, -0.5f, 0.2f, 0.0f);
            rotate(matrix, 30.0f, 0.0f, 1.0f, 0.0f);
            rotate(matrix, -80.0f, 1.0f, 0.0f, 0.0f);
            rotate(matrix, 60.0f, 0.0f, 1.0f, 0.0f);
            break;
        }
    }
}

void __fastcall matrixTranslateDetour(void* matrix, float x, float y, float z)
{
    const auto original = g_originalMatrixTranslate;
    if (!original)
        return;

    const uintptr_t returnAddress = reinterpret_cast<uintptr_t>(_ReturnAddress());
    if (g_cameraBobbingSuppressed.load(std::memory_order_relaxed) &&
        isCameraBobbingMatrix(matrix) &&
        returnAddress == mem::resolve(off::fn::CameraBobbingTranslateReturn))
    {
        return;
    }

    if (returnAddress == mem::resolve(off::fn::ItemInHandUsePoseTranslateReturn) &&
        g_blockPoseActive.load(std::memory_order_relaxed) &&
        g_blockPreset.load(std::memory_order_relaxed) > 0 && isBlockingSword())
    {
        return;
    }

    if (returnAddress != g_itemBaseTranslateReturn ||
        !g_blockPoseActive.load(std::memory_order_relaxed))
    {
        original(matrix, x, y, z);
        return;
    }

    const bool blocking = isBlockingSword();
    const float equipped = std::clamp((-0.52f - y) / 0.6f, 0.0f, 1.0f);
    g_equippedProgress.store(equipped, std::memory_order_relaxed);

    // Rise's position controls precede transformFirstPersonItem. They apply on
    // every item when the toggle is off, otherwise only while blocking.
    if (!g_updatePositionOnlyWhenBlocking.load(std::memory_order_relaxed) || blocking)
    {
        original(matrix,
            g_itemOffset[0].load(std::memory_order_relaxed),
            g_itemOffset[1].load(std::memory_order_relaxed),
            g_itemOffset[2].load(std::memory_order_relaxed));
    }

    const int swingMode = g_swingAnimation.load(std::memory_order_relaxed);
    if (!blocking && (swingMode == 0 || swingMode == 4))
        applyItemUsedTransformations(matrix, localSwingProgress());

    if (blocking && g_alwaysShow.load(std::memory_order_relaxed))
        y = -0.52f;
    original(matrix, x, y, z);
}

void __fastcall matrixScaleDetour(void* matrix, float x, float y, float z)
{
    const auto original = g_originalMatrixScale;
    if (!original)
        return;

    if (reinterpret_cast<uintptr_t>(_ReturnAddress()) != g_swingScaleReturn)
    {
        original(matrix, x, y, z);
        return;
    }

    // The native 0.4 scale closes transformFirstPersonItem. Rise applies its
    // user scale and block operations after that base transform.
    original(matrix, x, y, z);
    if (!g_blockPoseActive.load(std::memory_order_relaxed))
        return;

    const bool blocking = isBlockingSword();
    const bool applyScale = blocking ||
        !g_updatePositionOnlyWhenBlocking.load(std::memory_order_relaxed);
    const float itemScale = g_itemScale.load(std::memory_order_relaxed);
    if (applyScale && g_originalMatrixScale && itemScale != 1.0f)
        g_originalMatrixScale(matrix, itemScale, itemScale, itemScale);

    if (blocking)
    {
        const int presetIndex = g_blockPreset.load(std::memory_order_relaxed);
        if (presetIndex > 0 && presetIndex < kBlockPresetCount)
        {
            const BlockPreset& preset = kBlockPresets[presetIndex];
            if (preset.anchorY != 0.0f && g_matrixTranslate)
                g_matrixTranslate(matrix, 0.0f, preset.anchorY, 0.0f);
            const uint64_t stamp = g_swingEnvelopeStamp.load(std::memory_order_relaxed);
            const float envelope = stamp && GetTickCount64() - stamp <= 100
                ? g_swingEnvelope.load(std::memory_order_relaxed) : 0.0f;
            applyPresetOps(matrix, preset.ops, preset.count, envelope);
            bool expected = false;
            if (g_blockPresetLogged.compare_exchange_strong(expected, true))
                MC_LOG("[Animations] Rise block animation '%s' applied", preset.name);
        }
    }
    else if (applyScale)
    {
        const int swingMode = g_swingAnimation.load(std::memory_order_relaxed);
        if (swingMode == 1)
        {
            const uint64_t stamp = g_swingEnvelopeStamp.load(std::memory_order_relaxed);
            if (stamp && GetTickCount64() - stamp <= 100)
                applyFluxDip(matrix, g_swingEnvelope.load(std::memory_order_relaxed),
                    g_swingSquareFactor.load(std::memory_order_relaxed));
        }
        else if (swingMode == 3)
        {
            applyItemUsedTransformations(matrix,
                g_equippedProgress.load(std::memory_order_relaxed));
        }
    }
}

bool installSwingDurationHook()
{
    if (g_swingDurationTarget)
        return true;

    const uintptr_t address = mem::resolve(off::fn::ActorGetSwingDuration);
    if (!address || !mem::isReadable(address, 16))
    {
        MC_LOG_ERROR("[Animations] Swing duration function is not readable");
        return false;
    }

    void* target = reinterpret_cast<void*>(address);
    if (!hook::create(target, reinterpret_cast<void*>(&swingDurationDetour),
            reinterpret_cast<void**>(&g_originalSwingDuration)))
    {
        MC_LOG_ERROR("[Animations] Failed to install swing duration hook");
        return false;
    }

    g_swingDurationTarget = target;
    MC_LOG("[Animations] swing duration hook installed @ %p", target);
    return true;
}

bool installMatrixTranslateHook()
{
    if (g_matrixTranslateTarget)
        return true;

    const uintptr_t address = mem::resolve(off::fn::RenderMatrixTranslate);
    const uintptr_t callSite = mem::resolve(off::fn::ItemInHandBaseTranslateReturn);
    if (!address || !callSite || !mem::isReadable(address, 16))
    {
        MC_LOG_ERROR("[Animations] Matrix translate helper is unavailable");
        return false;
    }

    void* target = reinterpret_cast<void*>(address);
    if (!hook::create(target, reinterpret_cast<void*>(&matrixTranslateDetour),
            reinterpret_cast<void**>(&g_originalMatrixTranslate)))
    {
        MC_LOG_ERROR("[Animations] Failed to install matrix translate hook");
        return false;
    }

    g_itemBaseTranslateReturn = callSite;
    g_matrixTranslate = g_originalMatrixTranslate;
    g_matrixTranslateTarget = target;
    MC_LOG("[Animations] matrix translate hook installed @ %p (base call %p)",
        target, reinterpret_cast<void*>(callSite));
    return true;
}

bool installMatrixRotateHook()
{
    if (g_swingRotateTarget)
        return true;

    const uintptr_t address = mem::resolve(off::fn::RenderMatrixRotate);
    const uintptr_t swingCallSite = mem::resolve(off::fn::ItemInHandSwingRotateReturn);
    const uintptr_t liftCallSite = mem::resolve(off::fn::ItemInHandSwingLiftReturn);
    const uintptr_t twistCallSite = mem::resolve(off::fn::ItemInHandSwingTwistReturn);
    if (!address || !swingCallSite || !liftCallSite || !twistCallSite ||
        !mem::isReadable(address, 16))
    {
        MC_LOG_ERROR("[Animations] Matrix rotate helper is unavailable");
        return false;
    }

    void* target = reinterpret_cast<void*>(address);
    if (!hook::create(target, reinterpret_cast<void*>(&matrixRotateDetour),
            reinterpret_cast<void**>(&g_originalMatrixRotate)))
    {
        MC_LOG_ERROR("[Animations] Failed to install matrix rotate hook");
        return false;
    }

    g_swingRotateReturn = swingCallSite;
    g_swingLiftReturn = liftCallSite;
    g_swingTwistReturn = twistCallSite;
    g_swingRotateTarget = target;
    MC_LOG("[Animations] matrix rotate hook installed @ %p (call sites X %p, Y %p, Z %p)",
        target, reinterpret_cast<void*>(swingCallSite),
        reinterpret_cast<void*>(liftCallSite),
        reinterpret_cast<void*>(twistCallSite));
    return true;
}

bool installMatrixScaleHook()
{
    if (g_swingScaleTarget)
        return true;

    const uintptr_t address = mem::resolve(off::fn::RenderMatrixScale);
    const uintptr_t callSite = mem::resolve(off::fn::ItemInHandSwingScaleReturn);
    if (!address || !callSite || !mem::isReadable(address, 16))
    {
        MC_LOG_ERROR("[Animations] Matrix scale helper is unavailable");
        return false;
    }

    void* target = reinterpret_cast<void*>(address);
    if (!hook::create(target, reinterpret_cast<void*>(&matrixScaleDetour),
            reinterpret_cast<void**>(&g_originalMatrixScale)))
    {
        MC_LOG_ERROR("[Animations] Failed to install matrix scale hook");
        return false;
    }

    g_swingScaleReturn = callSite;
    g_swingScaleTarget = target;

    MC_LOG("[Animations] matrix scale hook installed @ %p (call site %p)",
        target, reinterpret_cast<void*>(callSite));
    return true;
}

void publishRiseSettings(bool moduleEnabled, int blockAnimation, int swingAnimation,
    int swingSpeed, bool updatePositionOnlyWhenBlocking, float x, float y, float z,
    float scale, bool alwaysShow)
{
    const int mode = std::clamp(blockAnimation, 0, kRiseBlockAnimationCount - 1);
    const int preset = kRiseBlockPresetIndices[mode];
    g_blockPoseActive.store(moduleEnabled && g_swingScaleTarget &&
        g_matrixTranslateTarget, std::memory_order_relaxed);
    g_blockPreset.store(preset, std::memory_order_relaxed);
    g_swingAnimation.store(std::clamp(swingAnimation, 0, 4), std::memory_order_relaxed);
    g_swingSpeedPercent.store(std::clamp(swingSpeed, -200, 50), std::memory_order_relaxed);
    g_updatePositionOnlyWhenBlocking.store(updatePositionOnlyWhenBlocking,
        std::memory_order_relaxed);
    g_itemOffset[0].store(x, std::memory_order_relaxed);
    g_itemOffset[1].store(y, std::memory_order_relaxed);
    g_itemOffset[2].store(z, std::memory_order_relaxed);
    g_itemScale.store(std::clamp(scale, 0.1f, 2.0f), std::memory_order_relaxed);
    g_alwaysShow.store(alwaysShow, std::memory_order_relaxed);
}

}

namespace animations {
bool ensureMatrixTranslateHook()
{
    return installMatrixTranslateHook();
}

bool ensureMatrixRotateHook()
{
    return installMatrixRotateHook();
}

void setCameraBobbingSuppressed(bool suppressed)
{
    g_cameraBobbingSuppressed.store(suppressed, std::memory_order_release);
}

bool setItemPhysicsTransform(bool enabled, float tiltDegrees, float spinSpeed)
{
    if (enabled && !installMatrixRotateHook())
        return false;

    if (enabled)
    {
        g_itemPhysicsRotateReturn = mem::resolve(off::fn::ItemEntitySpinRotateReturn);
        g_itemPhysicsModelReturn = mem::resolve(off::fn::ItemEntityModelRotateReturn);
        if (!g_itemPhysicsRotateReturn || !g_itemPhysicsModelReturn)
            return false;
    }

    g_itemPhysicsTilt.store(std::clamp(tiltDegrees, -180.0f, 180.0f),
                            std::memory_order_relaxed);
    g_itemPhysicsSpin.store(std::clamp(spinSpeed, 0.0f, 3.0f),
                            std::memory_order_relaxed);
    g_itemPhysicsEnabled.store(enabled, std::memory_order_relaxed);
    return true;
}
}

Animations::Animations()
    : Module("Animations", "First-person item animations based on Rise 6.9.5",
             Category::Visuals, 0)
{
    markHasSettings();
}

void Animations::onEnable()
{
    installSwingDurationHook();
    installMatrixTranslateHook();
    installMatrixRotateHook();
    installMatrixScaleHook();
    publishRiseSettings(true, blockAnimation_, swingAnimation_, swingSpeed_,
        updatePositionOnlyWhenBlocking_, x_, y_, z_, scale_, alwaysShow_);
    g_blockPresetLogged.store(false, std::memory_order_relaxed);
}

void Animations::onDisable()
{
    publishRiseSettings(false, blockAnimation_, swingAnimation_, swingSpeed_,
        updatePositionOnlyWhenBlocking_, x_, y_, z_, scale_, alwaysShow_);
    g_swingEnvelope.store(0.0f, std::memory_order_relaxed);
    g_swingSquareFactor.store(0.0f, std::memory_order_relaxed);
    g_swingEnvelopeStamp.store(0, std::memory_order_relaxed);
}

void Animations::onShutdown()
{
    onDisable();
    g_cameraBobbingSuppressed.store(false, std::memory_order_release);
    g_itemPhysicsEnabled.store(false, std::memory_order_relaxed);
    if (g_swingDurationTarget)
    {
        hook::remove(g_swingDurationTarget);
        g_swingDurationTarget = nullptr;
        g_originalSwingDuration = nullptr;
    }
    if (g_matrixTranslateTarget)
    {
        hook::remove(g_matrixTranslateTarget);
        g_matrixTranslateTarget = nullptr;
        g_originalMatrixTranslate = nullptr;
        g_matrixTranslate = nullptr;
    }
    if (g_swingRotateTarget)
    {
        hook::remove(g_swingRotateTarget);
        g_swingRotateTarget = nullptr;
        g_originalMatrixRotate = nullptr;
    }
    if (g_swingScaleTarget)
    {
        hook::remove(g_swingScaleTarget);
        g_swingScaleTarget = nullptr;
        g_originalMatrixScale = nullptr;
    }
}

void Animations::drawSettings()
{
    static const std::vector<std::string> blockNames = [] {
        std::vector<std::string> names;
        names.reserve(kRiseBlockAnimationCount);
        for (const char* name : kRiseBlockAnimationNames)
            names.emplace_back(name);
        return names;
    }();
    static const std::vector<std::string> swingNames = {
        "None", "Punch", "Shove", "Smooth", "1.9+"};

    bool changed = false;
    changed |= widgets::CCombo("Block Animation##anim", &blockAnimation_, blockNames);
    changed |= widgets::CCombo("Swing Animation##anim", &swingAnimation_, swingNames);
    changed |= widgets::Checkbox("Update Position Only When Blocking##anim",
        &updatePositionOnlyWhenBlocking_);
    changed |= widgets::CSlider("Swing Speed##anim", &swingSpeed_, -200, 50, "%d%%");
    changed |= widgets::CSlider("X##anim", &x_, -2.0f, 2.0f, "%.2f");
    changed |= widgets::CSlider("Y##anim", &y_, -2.0f, 2.0f, "%.2f");
    changed |= widgets::CSlider("Z##anim", &z_, -2.0f, 2.0f, "%.2f");
    changed |= widgets::CSlider("Scale##anim", &scale_, 0.1f, 2.0f, "%.1f");
    changed |= widgets::Checkbox("Always Show##anim", &alwaysShow_);
    if (changed)
        publishRiseSettings(enabled(), blockAnimation_, swingAnimation_, swingSpeed_,
            updatePositionOnlyWhenBlocking_, x_, y_, z_, scale_, alwaysShow_);
}

std::string Animations::suffix() const
{
    const int mode = std::clamp(blockAnimation_, 0, kRiseBlockAnimationCount - 1);
    return kRiseBlockAnimationNames[mode];
}

nlohmann::json Animations::saveSettings() const
{
    return nlohmann::json{
        {"blockAnimation", blockAnimation_},
        {"swingAnimation", swingAnimation_},
        {"swingSpeed", swingSpeed_},
        {"updatePositionOnlyWhenBlocking", updatePositionOnlyWhenBlocking_},
        {"x", x_}, {"y", y_}, {"z", z_}, {"scale", scale_},
        {"alwaysShow", alwaysShow_},
    };
}

void Animations::loadSettings(const nlohmann::json& j)
{
    blockAnimation_ = std::clamp(j.value("blockAnimation", blockAnimation_),
        0, kRiseBlockAnimationCount - 1);
    swingAnimation_ = std::clamp(j.value("swingAnimation", swingAnimation_), 0, 4);
    swingSpeed_ = std::clamp(j.value("swingSpeed", swingSpeed_), -200, 50);
    updatePositionOnlyWhenBlocking_ = j.value("updatePositionOnlyWhenBlocking",
        updatePositionOnlyWhenBlocking_);
    x_ = std::clamp(j.value("x", x_), -2.0f, 2.0f);
    y_ = std::clamp(j.value("y", y_), -2.0f, 2.0f);
    z_ = std::clamp(j.value("z", z_), -2.0f, 2.0f);
    scale_ = std::clamp(j.value("scale", scale_), 0.1f, 2.0f);
    alwaysShow_ = j.value("alwaysShow", alwaysShow_);
    if (enabled())
        publishRiseSettings(true, blockAnimation_, swingAnimation_, swingSpeed_,
            updatePositionOnlyWhenBlocking_, x_, y_, z_, scale_, alwaysShow_);
}

MC_REGISTER_MODULE(Animations);

}
