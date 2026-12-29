#pragma once

#include <cstddef>
#include <cstdint>

namespace mc::off {

// Client, camera, input and runtime utility layouts for the active game build.
namespace chain
{
    constexpr uintptr_t PlayerLevel = 0x90;
    constexpr uintptr_t LevelBlockSource = 0x198;
    constexpr uintptr_t LevelNetworkHandler = 0x1648;
    constexpr uintptr_t NetworkHandlerGameMode = 0x20;
    constexpr uintptr_t PlayerInventory = 0xF38;
    constexpr uintptr_t PlayerClient = 0x1020;
    constexpr uintptr_t PlayerMoveInput = 0x1178;
    constexpr uintptr_t PlayerBlockSourceAlt = 0x1F0;
    constexpr uintptr_t ClientLevelRenderer = 0xF0;
    // MinecraftClient constructor swaps its Options shared_ptr into +0x2C0.
    // The shared_ptr's first qword is the live options object.
    constexpr uintptr_t ClientOptions = 0x2C0;
    constexpr uintptr_t RendererDimension = 0x1E0;
    constexpr uintptr_t DimensionLevel = 0x48;
    // +0x2548 is the renderer camera state block (0x480 bytes), not a Vec4.
    // Keep the old name only for source compatibility; callers must not treat
    // it as a position/direction tuple.
    constexpr uintptr_t RendererCamera = 0x2548;
    constexpr uintptr_t RendererNativeFov = 0x1748;
    constexpr uintptr_t RendererFovModifier = 0x1758;
    constexpr uintptr_t RendererFovModifierPrev = 0x175C;
    constexpr uintptr_t RendererFovFinal = 0x1760;
    constexpr uintptr_t RendererFovFinalPrev = 0x1764;
    constexpr uintptr_t RendererThirdPersonDistance = 0x1768;
    constexpr uintptr_t RendererThirdPersonDistancePrev = 0x176C;
    constexpr uintptr_t RendererThirdPersonClippedDistance = 0x1788;
    constexpr uintptr_t RendererHurtCameraState = 0x217C;
    constexpr uintptr_t ClientChat = 0x2B0;
    // ChatHelper: DOS std::vector<Message> de 112 bytes (REA sub_1400C5C00:
    // los dos bucles de recorte dividen por 112LL y limitan a 0x1E / 0xA).
    //   +0x128: scrollback (30 mensajes)
    //   +0x140: lista que pinta el HUD (10 mensajes)
    // El HUD lee la segunda, asi que ocultar el chat nativo exige vaciar AMBAS.
    constexpr uintptr_t ChatMessages = 0x128;
    constexpr uintptr_t ChatHudMessages = 0x140;

    // Level -> HitResult del crosshair (forja estilo Solstice placeBlock).
    // Si HITRESULT_IS_POINTER es 1 el campo es un HitResult* (mov); si 0
    // la struct vive embedida en el Level (lea) y el offset apunta directo.
    // Layout (Solstice 1.21, clase estable):
    //   +0x00 vec3 mStartPos, +0x0C vec3 mRayDir, +0x18 int mType,
    //   +0x1C uchar mFacing, +0x20 ivec3 mBlockPos, +0x2C vec3 mPos,
    //   +0x6C bool mIndirectHit.
    // Pendiente del decompile de buildBlock (como lee el hit).
    constexpr uintptr_t LevelHitResult = 0;
    constexpr int LevelHitResultIsPointer = 1;
}

namespace options
{
    // ctrl_sensitivity and the nonlinear gain computed by sub_140254570.
    constexpr uintptr_t Sensitivity = 0xBC;
    constexpr uintptr_t SensitivityGain = 0xC0;
    // Options::save/load emits this byte as `bobView`; it is the native
    // Options::viewBobbing flag in this build. The next byte (+0xD1) is
    // limitFramerate.
    constexpr uintptr_t ViewBobbing = 0xD0;
    // Options::load/save maps `limitFramerate` to this byte in build
    // 0.15.10.0 (IDA/cURL: sub_140420970 reads a2 + 0xD1).
    constexpr uintptr_t LimitFramerate = 0xD1;
    // Options::load/save map this 32-bit field to the `game_thirdperson`
    // setting. Values 0/1/2 are the native perspective modes.
    constexpr uintptr_t Perspective = 0x148;
    // Options::fov() reads this generic option field in the active build.
    constexpr uintptr_t FieldOfView = 0x1A4;
    constexpr int FirstPerson = 0;
    constexpr int ThirdPersonBack = 1;
    constexpr int ThirdPersonFront = 2;
}

namespace chat
{
    constexpr uintptr_t MessageSize = 112;
    constexpr uintptr_t MsgType = 0x00;
    // sub_1400C90B0 copies the body, then the sender, then builds <sender> body.
    constexpr uintptr_t MsgVariant = 0x08;
    constexpr uintptr_t MsgSourceName = 0x28;
    constexpr uintptr_t MsgText = 0x48;
}

namespace effects
{
    constexpr uintptr_t CtxOwner = 0x290;
    constexpr uintptr_t RendererContext = 0xD0;
    constexpr uintptr_t RenderContextActor = 0x290;
    constexpr uintptr_t VectorBegin = 0xCB8;
    constexpr uintptr_t VectorEnd = 0xCC0;
}

namespace input
{
    constexpr uintptr_t InnerHandler = 0x10;
    constexpr uintptr_t InnerClickCooldown = 0x278;
    constexpr uintptr_t InnerClickCounter = 0x274;
    // MoveInputHandler movement vector. IDA: sub_140226050 reads raw axes at
    // +0x70/+0x74 and writes the normalized movement vector at +0x08/+0x0C.
    constexpr uintptr_t MoveVectorX = 0x08; // left/right axis (left is positive)
    constexpr uintptr_t MoveVectorZ = 0x0C; // forward/back axis (forward is positive)
    constexpr uintptr_t RawAxisX = 0x70;
    constexpr uintptr_t RawAxisZ = 0x74;
}

namespace model
{
    // VHumanoidModel constructor (sub_1402391E0) creates rightArm at
    // model+0x638. ModelPart rotation is at part+0x18 and is stored in radians,
    // confirmed by sub_140239940 before its ModelPart is rendered.
    constexpr uintptr_t HumanoidRightArm = 0x638;
    constexpr uintptr_t ModelPartRotation = 0x18;
    constexpr uintptr_t HumanoidLeftArm = 0x730;
    // ModelPart layout (stride 0xF8): +0/+4/+8 offset in pixels,
    // +0x18/+0x1C/+0x20 rotation X/Y/Z in radians (sub_140239940 converts
    // its degree inputs by multiplying them by 0.017453292).
    constexpr uintptr_t ModelPartOffsetX = 0x00;
    constexpr uintptr_t ModelPartOffsetY = 0x04;
    constexpr uintptr_t ModelPartSizeZ = 0x14;
    constexpr uintptr_t ModelPartRotationX = 0x18;
    constexpr uintptr_t ModelPartRotationY = 0x1C;
    constexpr uintptr_t ModelPartRotationZ = 0x20;
    constexpr uintptr_t ModelPartVisible = 0x25;
    constexpr uintptr_t ModelPartHidden = 0x70;
}

namespace gameconst
{
    constexpr int Tps = 20;
    constexpr int TickDurationMs = 50;
    constexpr float BlockSize = 1.0f;
    constexpr float PlayerHeight = 1.8f;
    constexpr float PlayerWidth = 0.6f;
    constexpr float EyeHeight = 1.62f;
    constexpr float Gravity = 0.08f;
    constexpr float TerminalVelocity = 3.92f;
    constexpr float JumpVelocity = 0.42f;
    constexpr float WalkSpeedBlocksPerSec = 4.317f;
    constexpr float SprintSpeedBlocksPerSec = 5.612f;
}

namespace misc
{
    constexpr uintptr_t HitboxExpand = 0x4B57B0;
    constexpr uintptr_t GlideFallback = 0x4D740B;
    // Shared float literal used as the vanilla 3.0 reach value in this build.
    // Reach temporarily overrides it while enabled and restores the captured value.
    constexpr uintptr_t Reach = 0xB52A70;
}

namespace render
{
    // Global MatrixStack usada por el item renderer (xmmword_140FDD850).
    constexpr uintptr_t MatrixStack = 0xFDD850;
    // Camera pipeline matrix stack pointer: sub_140313760 reads
    // qword_140FDD878 and passes (value - 0x40) to sub_140313E80.
    constexpr uintptr_t CameraMatrixStackGlobal = 0xFDD878;
}

}
