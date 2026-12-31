#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace mc::off {

// Native function RVAs verified for the active game build.
namespace fn
{
    // LocalPlayer vtable +0x668. Applies the jump and sends the native jump action.
    constexpr uintptr_t PlayerJumpFromGround = 0x4FDAC0;
    constexpr uintptr_t MinecraftClientTick = 0x04B360;
    // StartMenuScreenController::tick (slot 7). Used to recognize the real
    // title screen without guessing from the absence of a LocalPlayer.
    constexpr uintptr_t StartMenuControllerTick = 0x14DED0;
    // PlayScreenController::tick (slot 7), the native world/server selector.
    constexpr uintptr_t PlayScreenControllerTick = 0x112530;
    // PlayScreenController's native item activation path. mode=0/submode=0
    // opens a local world at the selected collection index.
    constexpr uintptr_t PlayScreenSelectItem = 0x1A74B0;
    // PlayScreenController local-world edit route.
    constexpr uintptr_t PlayScreenEditLocalWorld = 0x1A7380;
    // PlayScreen native action closure call operators (create/edit/add server).
    constexpr uintptr_t PlayScreenCreateWorldAction = 0x116CE0;
    constexpr uintptr_t PlayScreenEditWorldAction = 0x116C20;
    constexpr uintptr_t PlayScreenAddServerAction = 0x116B40;

    // Native actor hurt overlay color resolver (sub_140322CF0).
    constexpr uintptr_t ActorHurtOverlayColor = 0x322CF0;
    // MatrixStack::rotate (sub_140088410), used by the camera hurt path.
    constexpr uintptr_t MatrixRotate = 0x088410;
    // Return address of ItemRenderer's dropped-item spin rotation in
    // sub_1402D27E0. Used to scope ItemPhysics to world item entities.
    constexpr uintptr_t ItemEntitySpinRotateReturn = 0x2D29F4;
    // Normal item models use a second orientation call in the same renderer
    // after resolving the item atlas/model. This is the non-block-item path.
    constexpr uintptr_t ItemEntityModelRotateReturn = 0x2D2F41;
    // Return addresses of the direction/impact rotations in
    // sub_140313CB0. The separate death tilt at RVA 0x313D98 stays vanilla.
    constexpr uintptr_t CameraHurtDirectionRotateReturn = 0x313DE2;
    constexpr uintptr_t CameraHurtImpactRotateReturn = 0x313E2B;
    constexpr uintptr_t CameraHurtRecoveryRotateReturn = 0x313E45;
    // Camera-bobbing MatrixStack call sites inside sub_140313E80. The helper
    // must continue running so the native movement state remains available to
    // ItemInHandRenderer; Only hand bobbing suppresses just these transforms.
    constexpr uintptr_t CameraBobbingTranslateReturn = 0x313FD3;
    constexpr uintptr_t CameraBobbingRotateReturn1 = 0x313FFE;
    constexpr uintptr_t CameraBobbingRotateReturn2 = 0x314040;
    constexpr uintptr_t CameraBobbingRotateReturn3 = 0x31405A;
    // LevelRenderer camera pipeline. CameraBuildView writes the final native
    // world-to-view matrix to its second argument after applying perspective,
    // crouch/eye height and the hurt-camera rotations.
    constexpr uintptr_t LevelRendererCameraUpdate = 0x313760;
    constexpr uintptr_t CameraBuildView = 0x3142C0;

    // MoveInputHandler::tick/update (sub_140225B30). It builds the normalized
    // movement vector via sub_140226050; detouring the return lets FreeLook
    // rotate that vector without changing keyboard state or camera yaw.
    constexpr uintptr_t MoveInputHandlerUpdate = 0x225B30;

    // VParticle slot-3 render overrides found in the active 0.15.10 image.
    // All entries share the ABI: void render(Particle*, ScreenContext*, float).
    // Kept in the SDK so feature modules never own build-specific addresses.
    inline constexpr std::array<uintptr_t, 16> ParticleRenderers{
        0x259720, 0x258030, 0x258660, 0x258960,
        0x25C3D0, 0x25C640, 0x257DF0, 0x25BD10,
        0x25C0F0, 0x25D150, 0x260770, 0x25B9E0,
        0x25AD30, 0x25B3F0, 0x261140, 0x261600,
    };

    // VLevelRenderer shadow draw passes: front/back shadows and overlay.
    constexpr uintptr_t LevelRendererShadowPass = 0x30B400;
    constexpr uintptr_t LevelRendererShadowOverlay = 0x30B8B0;

    // Weather precipitation predicate. The return address identifies the call
    // made by the rain/snow drawing loop, so NoRender can suppress only that
    // visual query while allowing the renderer's per-frame simulation to run.
    constexpr uintptr_t WeatherPrecipitationAllowed = 0x68F720;
    constexpr uintptr_t WeatherRendererPrecipitationCheckReturn = 0x313174;

    // LevelRenderer's cloud pass resolves the sky.clouds resource and draws it.
    constexpr uintptr_t LevelRendererRenderClouds = 0x30D1A0;

    constexpr uintptr_t ActorHurt = 0x4D5730;
    constexpr uintptr_t ActorActuallyHurt = 0x267DB0;
    // Actor animation entry that emits the normal AnimatePacket (action 1).
    // Confirmed in the current Minecraft.Win10.DX11.exe build via REA.
    constexpr uintptr_t ActorSwing = 0x268420;
    // Called by ActorSwing with the Actor* and used as the current swing
    // duration (the caller compares swing progress against return_value / 2).
    // This is based on the current executable's ActorSwing decompile.
    constexpr uintptr_t ActorGetSwingDuration = 0x4DA4A0;
    // Actor::startUsingItem (sub_1404FD2D0). Copies the active ItemStack into
    // the actor and initializes the native use counter at Actor + 0xF78.
    constexpr uintptr_t ActorStartUsingItem = 0x4FD2D0;


    constexpr uintptr_t BlockItemUseOn = 0x5201F0;

    constexpr uintptr_t GameModeUseItemOnWrapper = 0x5113F0;
    // Cadena de rotura de bloques de GameMode (vtable 0xE8A1A0): slot 1 arranca
    // la rotura y envia el PlayerActionPacket, slot 3 acumula el progreso
    // (dt * destroySpeed * 20) y llama al slot 2 al llegar a 1.0, slot 2 aplica
    // la rotura local + paquete. Confirmado por disasm REA en este build.
    constexpr uintptr_t GameModeStartDestroy = 0x510450;
    constexpr uintptr_t GameModeDestroyBlock = 0x510680;
    constexpr uintptr_t GameModeContinueDestroy = 0x510BE0;
    constexpr uintptr_t InputWrapper1 = 0x5111F0;
    constexpr uintptr_t InputWrapper2 = 0x511270;
    // ItemStack::useOn dispatcher (sub_14055D960): forwards the stack,
    // player, support block, face and relative click to Item::useOn.
    constexpr uintptr_t ItemStackUseOn = 0x55D960;
    // ItemStack copy constructor used by LocalPlayer's native
    // MobEquipmentPacket synchronization path.
    constexpr uintptr_t ItemStackCopy = 0x55D350;
    // Extracts the localized enchantment-list model from an ItemStack's `ench`
    // compound tag (sub_14055DBE0); adjacent formatter sub_140542070 turns it
    // into the game-localized display string.
    constexpr uintptr_t ItemStackEnchantments = 0x55DBE0;
    constexpr uintptr_t FormatEnchantments = 0x542070;
    constexpr uintptr_t VectorPointerDestructor = 0x03ABF0;
    // Destroys the std::string elements in [begin,end) for the game's
    // std::vector<std::string> enchantment formatter output.
    constexpr uintptr_t EnchantmentStringVectorDestructor = 0x034880;
    constexpr uintptr_t StringBufferFree = 0x031AF0;
    // NameTagRenderer::render, confirmed by its class vtable and #playername
    // layout/draw call in the active executable.
    constexpr uintptr_t NameTagRendererRender = 0x094440;

    constexpr uintptr_t BlockSourceGetBlock = 0x5E73F0;
    constexpr uintptr_t BlockSourceMayPlace = 0x5E8120;
    constexpr uintptr_t Vec3ToBlockPos = 0x5E6A70;
    constexpr uintptr_t BlockSourceHelper = 0x5E8B50;
    constexpr uintptr_t BlockSourceDestructor = 0x5E6C20;
    constexpr uintptr_t BlockSourceConstructor = 0x5E6B20;

    // (this, NetworkIdentifier*, Packet*)
    constexpr uintptr_t SendToServer = 0x38B940;

    // Thunk de _purecall. Ocupa TODAS las ranuras virtuales de la vtable
    // abstracta PacketSender (0xE699D0): verificarlo exige que la clase no
    // implemente send, y despachar contra ella es un fast-fail de MSVC que
    // __try/__except NO captura (termina el proceso). Confirmado por REA.
    constexpr uintptr_t PureCall = 0x981B06;

    // ChatCtrl::addMessage(this, const std::string&, const std::string&, int, char)
    constexpr uintptr_t ChatAddMessage = 0x0C5C00;

    // Handler que abre el ChatScreen nativo (la tecla de chat). Confirmado por
    // REA: sub_1402149C0 toma el cliente desde el controller, valida que no
    // haya pantalla bloqueando (sub_14004F470) y crea el ChatScreen con la
    // factoria sub_1401CED20 -> push de pantalla sub_1401CD550. Es ranura de
    // vtable (tabla 0xC96510), asi que el hook cubre el dispatch virtual.
    // Devuelve 0 = "no se abrio nada"; el llamador no usa el valor.
    constexpr uintptr_t OpenChatScreen = 0x2149C0;

    // Hermano de OpenChatScreen para el chat con prefijo "/" (comando).
    constexpr uintptr_t OpenCommandChatScreen = 0x2148F0;

    // Gate que usa el propio juego antes de abrir el chat: "no hay ninguna
    // pantalla bloqueando". Confirmado por decompile de sub_14004F470: lee el
    // tope del stack de pantallas (+0x150) y el segundo stack (+0x3B0/+0x3B8),
    // y pregunta a cada pantalla su vslot 35 == 0. El argumento es el
    // MinecraftClient (mismos offsets que SDK/Client/Client.hpp).
    constexpr uintptr_t ClientUiIdle = 0x04F470;

    // ScreenStack::pushScreen(this, const std::shared_ptr<Screen>&, char).
    // Confirmado por REA en este build: sub_14004A9B0 es el UNICO punto que
    // inserta en el vector del stack (a1+0x328..0x336 via sub_140055E50) y
    // solo tiene dos callers de codigo (sub_1401CD650, que es el helper que
    // usan ~70 pantallas — inventario incluido, y sub_1400525C0, el flush de
    // pantallas pendientes). Bloquearlo con el chat abierto impide que el
    // inventario (E), la pausa (ESC), el crafting o los cofres se apilen
    // encima del panel, sin tocar el input del juego.
    constexpr uintptr_t ScreenPush = 0x04A9B0;

    // Handler de la tecla de inventario (sub_1401C8D60): (MinecraftClient*,
    // unsigned mode). Confirmado por decompile en este build: elige entre el
    // inventario creativo ("crafting.creative_inventory_screen") y el de
    // supervivencia ("crafting.survival_inventory_screen"), llama a la factoria
    // sub_1401D0D60/sub_1401D1020/sub_1401D10D0 y empuja con sub_1401CD550.
    // Es el target de los DOS keybinds de inventario (sub_140216030 y
    // sub_140045570, ambos ranuras de vtable). Devolver 0 sin llamar al
    // original evita construir y apilar la pantalla, y no deja estado a medias
    // porque todas las escrituras de esa funcion ocurren despues de este punto.
    constexpr uintptr_t OpenInventory = 0x1C8D60;

    // Render que recibe el ScreenContext* como segundo arg (firma completa
    // desconocida: el thunk de SDK/Gameplay/Effects.cpp solo roba rdx sin tocar el
    // resto). Es el mismo que usa el prototipo de potion_hud.py.
    constexpr uintptr_t RenderWithScreenContext = 0x090B60;

    // VMinecraftUIRenderContext vtable slot 10 (vtable 0x140E67628) queues
    // drawImage commands. Slot Easing intercepts its position/UV arguments so
    // it animates the native selected-slot atlas image instead of relying on
    // HotBarRenderer's unrelated/empty output bounds.
    constexpr uintptr_t MinecraftUIRenderContextDrawImage = 0x32A000;

    // PlayerRenderer model setup (sub_1402D93F0), verified in the current
    // build to interpolate Actor body/head yaw pairs into model state.
    constexpr uintptr_t PlayerRendererModelSetup = 0x2D93F0;

    // Renderer animation helper (sub_140321D00): (renderer/context, actor,
    // partialTick). It does NOT receive VHumanoidModel directly; its caller
    // sub_1402C0420 keeps the model separately and passes the renderer here.
    // Verified by REA in the current build.
    constexpr uintptr_t HumanoidModelAnimationSetup = 0x321D00;

    // VHumanoidModel::setupAnim (sub_140239940): model in rcx, two floats in
    // xmm2/xmm3 and four floats on the stack. It has no Actor argument and
    // writes rightArm rotations at model+0x650/+0x654/+0x658 (radians).
    constexpr uintptr_t HumanoidModelSetupAnim = 0x239940;

    // First person item rendering (sub_1402FB690). The item chain it builds is
    // the Java 1.8 transformFirstPersonItem:
    //   translate(0.56, -0.52 - equip*0.6, -0.72)   -> call 0x140067630 @ 0x2FBB82
    //   rotate(45, Y)                                -> call 0x140088410 @ 0x2FBBAA
    //   rotate(sin(p*p*pi) * -20, Y)                 -> call 0x140088410 @ 0x2FBBD2
    //   rotate(sin(sqrt(p)*pi) * -20, Z)             -> call 0x140088410 @ 0x2FBBF9
    //   rotate(sin(sqrt(p)*pi) * -80, X)             -> call 0x140088410 @ 0x2FBC21
    //   scale(0.4)                                   -> call 0x140067800 @ 0x2FBC3B
    // Constants verified in this build: 0xB52658=0.56, 0xB52F48=-0.52,
    // 0xB52678=0.6, 0xB52F78=-0.72, 0xB52BF8=45, 0xB530A4=-20, 0xB530E4=-80,
    // 0xB525DC=0.4. The three rotate call sites are the ones that carry the
    // swing, so they are also the ones a replacement arc has to silence.
    constexpr uintptr_t ItemInHandRender = 0x2FB690;
    // First-person held-item actor-orientation transform called from
    // ItemInHandRender. It derives two rotations from the actor state and
    // applies them to the current matrix.
    constexpr uintptr_t ItemInHandActorRotationTransform = 0x2FC5A0;
    // Call return and matrix-rotate return sites used by the helper above.
    constexpr uintptr_t ItemInHandActorRotationCallReturn = 0x2FB955;
    constexpr uintptr_t ItemInHandActorYawRotationReturn = 0x2FC6DB;
    constexpr uintptr_t ItemInHandActorRollRotationReturn = 0x2FC6F3;
    // Return address of the initial first-person item translate call. Rise uses
    // this point to alter equipped progress and prepend item/swing offsets.
    constexpr uintptr_t ItemInHandBaseTranslateReturn = 0x2FBB87;
    constexpr uintptr_t ItemInHandSwingLiftReturn = 0x2FBBD7;   // sin(p^2*pi)*-20 on Y
    constexpr uintptr_t ItemInHandSwingTwistReturn = 0x2FBBFE;  // sin(sqrt(p)*pi)*-20 on Z
    constexpr uintptr_t ItemInHandSwingRotateReturn = 0x2FBC26; // sin(sqrt(p)*pi)*-80 on X
    constexpr uintptr_t ItemInHandSwingScaleReturn = 0x2FBC40;
    // Native item-use pose rotations/translation run after transformFirstPersonItem.
    // Rise replaces these when it draws its own block pose, while keeping the
    // swing trio above. Confirmed in sub_1402FB690's RVA 0x2FBC40..0x2FBCE2 path.
    constexpr uintptr_t ItemInHandUsePoseRotate1Return = 0x2FBC80;
    constexpr uintptr_t ItemInHandUsePoseRotate2Return = 0x2FBCA3;
    constexpr uintptr_t ItemInHandUsePoseRotate3Return = 0x2FBCC6;
    constexpr uintptr_t ItemInHandUsePoseTranslateReturn = 0x2FBCE2;

    // Matrix helpers are shared by the item renderer and the model part
    // renderer, so overrides must be scoped by return address.
    //   translate(matrix, x, y, z)
    //   rotate(matrix, angleDegrees, axisX, axisY, axisZ)
    //   scale(matrix, x, y, z)
    constexpr uintptr_t RenderMatrixTranslate = 0x067630;
    constexpr uintptr_t RenderMatrixRotate = 0x088410;
    constexpr uintptr_t RenderMatrixScale = 0x067800;

    // ModelPart transform (sub_140227660): (part, model, scale). Reads the part
    // rotation triple at +0x18/+0x1C/+0x20 (radians), applies translate/rotate
    // and recurses into the children. Verified in this build.
    constexpr uintptr_t ModelPartRender = 0x227660;

    // ModelPart::translateAndRotate (sub_140227940): (part, matrix). Applies
    // the part's offset and XYZ rotation triple to the supplied matrix. The
    // held-item layer calls this directly for model+0x638 before drawing hand.
    constexpr uintptr_t ModelPartTransform = 0x227940;

    // Humanoid model render (sub_140239630, vtable slot 9 of VHumanoidModel
    // 0xE61E88). Full ABI recovered from the callee and its three direct
    // callers: (model, actor, float a3, float a4, float a5, float a6, float a7,
    // float a8). a3/a4 arrive in xmm2/xmm3; a5..a8 are stack floats. The
    // function calls setupAnim before drawing rightArm, so a typed detour can
    // safely forward every argument and scope the exact model/actor pair.
    constexpr uintptr_t HumanoidModelRender = 0x239630;

    // Third-person held-item layer (sub_1402CDA40): (renderer, model, actor,
    // partialTick). It transforms model+0x638 (rightArm) on the same matrix
    // stack before drawing the held ItemStack; confirmed by IDA decompile.
    constexpr uintptr_t HumanoidHeldItemLayerRender = 0x2CDA40;
    // Native CapeRenderer::render(renderer, actor, partialTick). This routine
    // reads the cape identifier from SkinInfo+0x30, resolves the Minecon cape
    // resource, animates VPlayerModel::cape (+0xF00), and draws that part.
    constexpr uintptr_t PlayerCapeRender = 0x2DEC80;

    // MSVC std::string assign helper used by the game; (dest, src, length).
    // Used only to temporarily select a built-in Minecon cape ID for rendering.
    constexpr uintptr_t GameStringAssign = 0x34E40;

    // MouseDevice::feed(this, actionButtonId, buttonData, x, y, dx, dy,
    // forceMotionlessPointer): la entrada universal de input del juego.
    // actionButtonId 4 = wheel (0x78/0x7F arriba, 0x88/0x80 abajo).
    // RVA pendiente desde IDA (firma de Solstice no matchea este build).
    constexpr uintptr_t MouseDeviceFeed = 0;

    // Native UI ScrollViewComponent. IDA confirms the wheel handler routes
    // through ScrollViewComponent::setScrollPosition, while the per-frame
    // animation callback applies its current offset to the child views.
    constexpr uintptr_t ScrollViewWheelEvent = 0x0995E0;
    // ScrollViewComponent::setScrollPosition(this, Vec2 const&).
    constexpr uintptr_t ScrollViewSetPosition = 0x09A400;
    constexpr uintptr_t ScrollViewAnimationStep = 0x099CF0;

    // Actor::moveTo (sub_1404D4FB0, slot 15 de la vtable, +120): el store
    // del target de red (+0xD08 pos, +0xD14 rot, +0xD1C flags) que escriben
    // los handlers de MoveEntityPacket/MovePlayerPacket. Firma:
    //   void moveTo(this, const Vec3& pos, const Vec2& rot, int flags)
    // Confirmado por decompilacion (IDA) en el build actual.
    constexpr uintptr_t ActorMoveTo = 0x4D4FB0;

    // GameMode::buildBlock(BlockPos const& baseCell, uchar blockSide, bool):
    // LA entrada real de colocacion del cliente (arquitectura Solstice):
    // lee el HitResult del crosshair, aplica local y arma+envia el
    // UseItemPacket. Hallar con xrefs a los ctors inline de UseItemPacket
    // (0x5100F0 / 0x510270): el caller que construye el paquete ES
    // buildBlock. RVA pendiente del IDA.
    constexpr uintptr_t GameModeBuildBlock = 0;
}

}
