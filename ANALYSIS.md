# IDA MCP queries with `curl`

This note records the lightweight way used to query the local IDA MCP server for
the Minecraft 0.15.10.0 executable. It sends one JSON-RPC request at a time and
does not keep an SSE stream open while inspecting results.

## Connection

IDA is listening on `127.0.0.1:13337`.

The server exposes an SSE handshake at `/sse`; `curl.exe -i
http://127.0.0.1:13337/sse` returns an endpoint event with a session URL. For
short MCP queries, the working endpoint in this setup is the direct JSON-RPC
HTTP endpoint `/mcp`:

```powershell
$body = '{"jsonrpc":"2.0","id":1,"method":"tools/list","params":{}}'
curl.exe -sS --max-time 5 -X POST 'http://127.0.0.1:13337/mcp' `
  -H 'Content-Type: application/json' --data-raw $body
```

Use **`curl.exe`**, since PowerShell's `curl` alias may resolve to a different
command. Increment `id` for each request. MCP tool calls use this envelope:

```powershell
$body = '{"jsonrpc":"2.0","id":2,"method":"tools/call","params":{"name":"decompile","arguments":{"addr":"0x14032A000"}}}'
curl.exe -sS --max-time 8 -X POST 'http://127.0.0.1:13337/mcp' `
  -H 'Content-Type: application/json' --data-raw $body
```

For queries assembled as PowerShell objects, serialize compactly so the JSON
body remains valid:

```powershell
$request = @{
  jsonrpc = '2.0'; id = 3; method = 'tools/call'
  params = @{ name = 'get_bytes'; arguments = @{ regions = @{ addr = '0x140E67628'; size = 96 } } }
}
$body = $request | ConvertTo-Json -Depth 8 -Compress
curl.exe -sS --max-time 5 -X POST 'http://127.0.0.1:13337/mcp' `
  -H 'Content-Type: application/json' --data-raw $body
```

## IDA MCP tools observed

`tools/list` returned the following analysis/editing tool families in this IDA
MCP server. Use only the fields accepted by the live server's `inputSchema`;
these are the query shapes used for this investigation.

| Tool | Query shape | Purpose |
|---|---|---|
| `list_funcs`, `lookup_funcs` | `queries` | Find or resolve function names/addresses. `queries` accepts strings, objects or arrays in this server. |
| `list_globals` | `queries` | Find symbols such as RTTI and vtables. |
| `get_bytes` | `regions` (each has `addr`, `size`) | Read bounded byte ranges, including vtable entries. |
| `get_global_value`, `get_int`, `read_struct` | `queries` | Read global values, integers or IDA structure data. |
| `xrefs_to` | `addrs`, optional `limit` | Find references to symbols/addresses. |
| `xrefs_to_field` | `queries` | Find references to structure fields. |
| `find_regex` | `pattern`, optional `limit`, `offset` | Search strings in the database. |
| `find_bytes` | `patterns`, optional `limit`, `offset` | Search byte patterns. |
| `find` | `targets`, `type`, optional `limit`, `offset` | Search selected target types. |
| `disasm` | `addr`, optional `max_instructions`, `offset`, `include_total` | Inspect a function's ABI and instructions. |
| `decompile` | `addr` | Request Hex-Rays pseudocode. |
| `callees` | `addrs`, optional `limit` | List functions called by selected addresses. |
| `callgraph` | `roots` plus depth/node/edge limits | Explore a focused caller/callee graph. |
| `basic_blocks` | `addrs`, optional `max_blocks`, `offset` | Inspect control-flow blocks. |
| `imports` | optional `count`, `offset` | Inspect imported APIs. |
| `search_structs` | `filter` | Search IDA structure definitions. |
| `get_string` | `addrs` | Read strings at selected addresses. |
| `export_funcs` | `addrs`, `format` | Export selected function metadata. |
| `int_convert` | `inputs` | Convert integer/address representations. |
| `patch`, `patch_asm`, `put_int` | `patches`, `items` | Modify database bytes/values; not used here. |
| `set_comments`, `rename`, `set_type`, `declare_type`, `declare_stack`, `stack_frame`, `define_func`, `define_code`, `undefine`, `delete_stack` | `items`, `batch`, `edits`, `decls`, or `addrs` depending on tool | Edit IDA database metadata; not used here. |
| `debug_mode` | `enable` | Toggle IDA debugging mode. |
| `hexrays_diag` | no arguments | Query Hex-Rays diagnostics. |

If an argument shape is uncertain, request `tools/list` and inspect the selected
tool's `inputSchema` before calling it. Keep searches narrow: query a class
symbol, then its vtable, then only the relevant function(s), instead of dumping
all strings or functions into the response.

## Slot Easing finding (0.15.10.0)

The executable database showed:

- `VMinecraftUIRenderContext` vtable: `0x140E67628`.
- Vtable slot 10 (`vtable + 10 * 8`): `0x14032A000`, RVA `0x32A000`.
- The slot-10 method queues an image-draw command. Its arguments include a
  texture handle, screen position, image size, UV origin and UV size.
- The queued renderer (`sub_14032B4A0`) reads texture dimensions from the
  texture resource and normalizes the queued UV values using those dimensions.
- `hud_screen.json` binds `hotbar_slot_selected_image` to `gui/gui.png`, with
  logical atlas UV origin `(0,22)` and UV size `(24,22)` in a 256x256 atlas.

The previous `HotBarRenderer::render` hook did not produce usable bounds in
runtime logs. Slot Easing now hooks the draw-image function and identifies the
selected frame by its logical UV rectangle, with a normalized-UV fallback for
scaled atlases, then eases the image's X position. This removes the dependency
on `#collection_index` in the renderer callback and does not patch the game's
code. When enabled, it logs the first eight draw-image calls and logs a
`selected image matched` line when the target UV region is found.

## Custom Chat mouse/input findings (0.15.10.0)

Read-only IDA queries for the `VChatScreen` vtable (`0x140E4BB48`) showed:

- Slot 6 points to `sub_1400DCE70`, which sets
  `*(*(screen+0x28)+0x2B0)+0x17F` to `1` when the native chat screen activates.
- Slot 7 points to `sub_1400DCE10`, which calls `sub_1400DDF30` and clears that
  same byte on exit. These callbacks do not directly set the OS cursor or alter
  raw mouse movement/wheel state.
- The SDK's `Client::chatOpen()` identifies the native chat by checking the top
  entry of the screen stack at client offsets `+0x148/+0x150` against the
  `VChatScreen` vtable. Custom Chat does not need to patch or replace this
  screen to keep T from opening it.

The mouse lock was in Azyre's own overlay capture path: `CustomChat::openPanel`
set `menu::uiCapture(true)`, making `menu::uiOwnsInput()` true. `WheelHook` then
zeroed raw mouse buttons and relative movement while the overlay remained open;
the chat drew a software cursor while Bedrock kept ownership of the real cursor.
The new Custom Chat input path captures keyboard messages/raw keyboard only,
keeps `uiCapture` off, and removes the overlay cursor. That leaves raw mouse,
native cursor visibility, and wheel events under the game's normal UI lifecycle.

## NameTags, player equipment, and enchantments (0.15.10.0)

Read-only IDA queries through the local `/mcp` endpoint (`curl.exe`, port
13337) identified the native name-tag and equipment paths:

- `NameTagRenderer` vtable: `0x140E47AD0`; RTTI confirms the concrete class.
  Its render method is vtable slot 4, `sub_140094440` (RVA `0x94440`). The
  method resolves the `#playername` UI binding, measures the formatted text,
  computes the label rectangle, and submits the native text draw. This is a
  targeted candidate for suppressing vanilla player labels; the string
  `name_tag_renderer` alone is only a component registry key and is not a
  render callback.
- `VEntityRenderer` constructor `sub_1402C75E0` initializes render-layer
  properties named `name_tag` and `name_tag_depth_tested`. These are distinct
  from the `NameTagRenderer` UI component.
- Actor virtual offset `+0x520` (slot 164) returns the held `ItemStack*`.
  Actor virtual offset `+0x5F0` (slot 190) returns an armor `ItemStack*` for a
  slot index. `sub_14041B760` calls the armor virtual with indices `0=head`,
  `1=torso`, `2=legs`, and `3=feet`, and reads each stack's legacy item ID and
  auxiliary type. This provides a runtime route that does not assume the
  remote player's local inventory layout.
- `VMobArmorEquipmentPacket` vtable is at RVA `0xE64558`. Its serializer
  `sub_140262F50` writes the actor runtime ID at `+0x10` followed by four
  `ItemStack`s at `+0x18`, `+0x38`, `+0x58`, and `+0x78`; each stack is `0x20`
  bytes. The four fields correspond to head, torso, legs, and feet.
- The executable contains entity armor texture keys `armor.diamond_1`,
  `armor.diamond_2`, `armor.gold_1`, `armor.gold_2`, `armor.chain_1`,
  `armor.chain_2`, `armor.iron_1`, `armor.iron_2`, `armor.leather_1`, and
  `armor.leather_2`. These are model armor layers; item icon names such as
  `iron_helmet`, `diamond_chestplate`, and `leather_boots` are separate keys
  in the item registry. The UI item atlas is resolved as `atlas.items`, so
  icon UVs must come from the active atlas rather than hard-coded pixels.
- `ItemStack::getEnchants` (`sub_14055DBE0`) checks the stack's extra-data
  compound for the `ench` list (NBT tag type 9), parses it with
  `sub_140542890`, and copies the resulting three-vector model to its output
  with `sub_140541A90`. `sub_140542070` formats that model into a
  `std::vector<std::string>` of localized enchantment names and levels using
  `enchantment.level.*`. This confirms the
  source is the actual equipped stack, not the enchanting-screen candidate
  list. The model owns three native vectors; each 24-byte vector header must
  be destroyed with `sub_14003ABF0`, and heap-backed formatted strings use
  the game's `sub_140031AF0` allocator release path. The string-vector caller
  path was confirmed in `sub_140552730`: it destroys the vector's strings with
  `sub_140034880(begin,end)` and frees its 0x20-byte elements with
  `sub_140031AF0(begin,count,0x20)`.
- `NameTagRenderer::render` (`sub_140094440`) takes five arguments
  `(renderer, uiContext, element, state, bounds)` and returns the result of the
  native UI submission (`sub_1400C2340`). Returning zero from its detour skips
  that label submission. The hook is intentionally left installed while the
  DLL runs; toggling the module only switches between suppressing the native
  call and forwarding to the saved original. Its enable path checks hook
  installation before setting suppression, avoiding a false success state.
- The item UI renderer builds the item key from legacy ID and auxiliary data
  (`sub_140092990`), chooses `atlas.items` for ordinary items (or
  `atlas.terrain` for blocks), and requests the active package resource.
  `sub_140092EB0` resolves the UV rectangle from the item atlas manager
  (`qword_140FDDBE0`); it does not contain fixed per-item pixels. Thus item
  atlas names and coordinates remain texture-pack aware. The native UI draw
  path queues these resources through its renderer. IDA did not establish a
  stable D3D11 SRV pointer in the resource wrapper for direct ImGui drawing, so
  NameTags does not cast a native `TexturePtr` to an SRV or hard-code atlas UVs.
  It instead maps the `ItemStack` legacy ID (and metadata for supported
  variants) to the corresponding standalone PNG filename, then looks for that
  file in active global packs listed by `minecraftpe/global_resource_packs.json`
  (matched by manifest UUID), with the installed build's vanilla resource pack
  as fallback. The 153 supported item keys were checked against the current
  vanilla pack's `images/items` inventory. Block items use the legacy block ID
  to resolve the carried texture from the vanilla `blocks.json` table, with
  explicit metadata mappings for common variant blocks, and load the matching
  `images/blocks` asset. The loader creates and caches a D3D11 SRV for ImGui, so
  NameTags can display held-item and armor icons above the label while keeping
  enchantment text below them. This uses pack-provided pixels directly and
  needs no atlas UV assumptions; active global packs can override matching
  filenames. Packs enabled only for an individual world are not currently
  enumerated, and items without a standalone PNG mapping do not get an icon yet.

## Third-person block pose and held item (0.15.10.0)

IDA queries via `/mcp` confirmed the render order in `sub_1402CDA40`:

- It calls `sub_140227940(model + 0x638, matrix)` for the right arm.
- It then calls the native matrix translate at RVA `0x2CDEA9` on that same
  matrix and sends the held stack to `sub_1402FA2F0`.
- `sub_140227940` consumes the arm part's stored XYZ rotations and applies its
  transforms to the matrix. The held item's later matrix operations therefore
  inherit the right arm pose and swing before adding item-specific offsets.

Animations must write the blocking/swing pose to the rightArm model part and
leave the third-person held-item matrix alone. Applying another pivot rotation
at the item anchor compounds the same arm rotation a second time, making the
item diverge during a swing. The custom item-anchor hook was removed; the
native layer now carries the arm pose into the item renderer itself.

The body renderer and held-item layer are separate render entries, so changing
the arm from the body's `ModelPart::render` hook alone does not guarantee the
item layer receives that updated model state. Azyre also hooks
`sub_1402CDA40` with its verified four-argument ABI and applies the same pose to
its `model + 0x638` rightArm immediately before the native arm transform and
held-item draw. This keeps the item on the engine's own shared matrix path
without adding a second rotation.

Solstice's `Animations::onBoneRenderEvent` confirms the third-person pose state:
when a sword is in hand, it targets rightArm at `(-30°, 0°)` while the integer
swing counter is active and `(-65°, -17°)` while idle, preserving the configured
Z rotation. Both transitions use `animate(target, current, deltaTime * 3)`. Its
`BobHurtEvent` transforms are first-person only; its third-person held sword is
carried by the arm's native bone/matrix transform. Azyre now follows that same
active-counter transition and identifies the five vanilla sword legacy IDs.

Since the screenshot still showed no item movement, the pose is now also
written at the actual `sub_140227940(part, matrix)` consumption point. That
hook is scoped to `model + 0x638` while `sub_1402CDA40` is active for
LocalPlayer. A one-shot `[Animations] held-item layer consumed rightArm pose`
log confirms whether the item layer reached this exact transform.

The arm rotations are now saved before the temporary block pose and restored
immediately after each native arm transform returns. This prevents a prior
block pose from leaking into the held-item layer's later normal swings, while
the matrix still captures the blocking rotation for the sword draw.

## Native menu smooth scrolling (0.15.10.0)

The queries used the direct IDA MCP JSON-RPC endpoint at
`http://127.0.0.1:13337/mcp` via `curl.exe`, following the connection format
documented above. Native menus share `ScrollViewComponent` (RTTI/vtable at RVA
`0xE47FC8`):

- `sub_1400995E0` (RVA `0x995E0`) handles wheel events. It multiplies the wheel
  amount by `scroll_speed` at component offset `+0x68`, adds the result to the
  scroll offset at `+0x70`, and calls `sub_14009A400`.
- `sub_14009A400` (RVA `0x9A400`) clamps the requested offset against content
  and viewport extents, writes the clamped value to `+0x70` and `+0x8C`, and
  refreshes child layout. Its second argument is a two-float `Vec2`; horizontal
  lists use element 0 and vertical lists use element 1. Passing a scalar causes
  the vertical path to read unrelated stack data and clamp incorrectly.
- `sub_140099CF0` (RVA `0x99CF0`) is the per-frame callback: it runs the
  scrollbar animation step and then applies the current offset to child views
  through `sub_140099D20`. RTTI identifies the callback as
  `ScrollViewComponent::onAnimationStep`.
- `sub_140099B00` is the scrollbar drag path. It also reaches the clamping
  setter, but the SDK easing hook is gated to wheel-handler calls so direct
  scrollbar dragging remains immediate.

The implementation tracks a pending wheel destination per native scroll view,
lets the game clamp it, restores the displayed offset, and eases that offset
from `onAnimationStep`. New wheel events add to the pending destination. This
targets native game scroll views and leaves the Azyre ImGui menu and gameplay
wheel path untouched. This feature is considered unstable because it can
interfere with native menu scrolling; Azyre now ships it disabled by default.

## FreeLook camera perspective (0.15.10.0)

Read-only IDA `/mcp` queries via `curl.exe` confirmed the native perspective
setting path:

- `MinecraftClient` initialization (`sub_140047520`, callsite RVA `0x47706`)
  constructs an `Options` object and stores its `shared_ptr` at
  `MinecraftClient+0x2C0`; the first qword is the object pointer.
- The object is `0x2A8` bytes (`sub_140059E20`). `Options::load`
  (`sub_140250510`) and `Options::save` (`sub_140251880`) map the key
  `game_thirdperson` to the 32-bit field `Options+0x148` (decimal 328).
- The native keybind UI identifies the perspective-cycle action as
  `button.third_person_view` (`sub_140219680` / `sub_140219B90`).

SDK offsets live in `SDK/Client/ClientOffsets.hpp`; `Client` exposes a validated
perspective accessor. FreeLook saves the current perspective, forces value 1
(rear third-person, following the Rise/Solstice behavior), and restores the
saved value on release.

## FreeLook movement direction (0.15.10.0)

Focused IDA queries via `/mcp` established where to compensate movement while
the camera yaw is free:

- `MoveInputHandler` vtable is `0x140E618E8`; slot 1 is
  `sub_140225B30` (RVA `0x225B30`), called with the input handler and actor.
  It calls `sub_140226050` to calculate the movement vector.
- `sub_140226050` reads raw axes at `MoveInputHandler+0x70/+0x74`, combines
  them with directional button flags at `+0x65..+0x6A`, normalizes the result,
  and stores its components at `+0x08/+0x0C`. Constructor `sub_140225510`
  maps `button.up` to `+0x65`, `button.left` to `+0x67`, and `button.right` to
  `+0x68`, confirming the output basis is `(left/right, forward/back)` with
  forward and left positive.
- FreeLook detours `sub_140225B30` and rotates only the resulting vector by the
  inverse difference between current camera yaw and captured body yaw. This
  preserves world-space WASD direction while leaving native input flags,
  camera movement, and actor position untouched. The hook is inactive when
  FreeLook is disabled and is removed during module shutdown.

## Actor hit color and hurt camera (0.15.10.0)

Focused `/mcp` queries through `curl.exe` established the actor overlay and
camera shake paths:

- `sub_140322CF0` (RVA `0x322CF0`) resolves an actor's overlay color. It checks
  the actor type flags, then when the native hurt time at `Actor+0x224` or
  death time at `Actor+0x234` is positive, copies the 16-byte color at
  `Actor+0x1C0` to the output. The alternate special-effect branch returns
  before this copy. Hit Color calls the original resolver and only replaces
  that output when it exactly matches the actor's native damage color, so
  unrelated overlays remain native.
- The hurt camera routine is `sub_140313CB0` (RVA `0x313CB0`), called by
  `sub_140313760`. It reads the local actor's hurt timer and performs the
  directional/impact rotations through `sub_140088410` (matrix rotate).
  Return RVAs `0x313DE2`, `0x313E2B`, and `0x313E45` correspond to the hurt
  rotations; the separate death tilt at `0x313D98` is intentionally excluded.
  NoHurtCam scales only those three rotation angles from 0% (suppressed) to
  100% (native strength) inside Animations' shared matrix-rotate detour. The
  hook is shared because MinHook permits only one detour per target function.

The addresses and layouts are centralized in `SDK/Engine/Memory/FunctionRvas.hpp`
and `SDK/Entity/ActorOffsets.hpp`; the modules contain no game RVAs or raw
actor offsets.

## Start menu and PlayScreen collections (0.15.10.0)

Read-only IDA queries sent through `curl.exe` to `/mcp` confirmed these paths:

- `StartMenuScreenController` vtable RVA `0xE56FA0`, tick RVA `0x14DED0`;
  its captured play/options/skin action closures preserve the normal screen
  stack. Options and the skin picker therefore remain native screens.
- `PlayScreenController` vtable RVA `0xE51520`, tick RVA `0x112530`. The
  controller stores its PlayScreen data object at `+0x350`.
- `sub_1401A7730(model, mode, group)` returns collection counts. For mode 0,
  local worlds use vector begin/end at model `+0x50/+0x58`, with `0x108`-byte
  entries. The local-world name string is at entry `+0x48`. The click route
  `sub_140116C80` obtains the collection index and calls
  `sub_1401A74B0(model,index,0,0)` to open it.
- For mode 1, `sub_1401A7730` maps group 1 to `+0x80/+0x88` (LAN), group 2 to
  `+0x98/+0xA0` (friends), and group 3 to `+0x68/+0x70` (saved servers); each
  record is `0x2F0` bytes. The row action calls
  `sub_1401A74B0(model,index,1,group)`. A previous Azyre enum had the saved and
  friends group ids swapped; the SDK mapping now matches the native dispatcher.
- The network binding callbacks read the server entry's name at `+0x48`,
  version at `+0x88`, details/MOTD at `+0x28`, and player-count string at
  `+0x08`. The header formats the name and version as `%s - v%s`.
- Native PlayScreen action closures use the `{vtable, PlayScreenController*}`
  layout. The create-world closure vtable is RVA `0xE509F8`, add-external-server
  is `0xE50758`; the local edit callback is `sub_1401A7380` (RVA `0x1A7380`).
  The native edit screen owns the destructive delete flow, preserving the
  game's confirmation and storage handling.

The custom selectors read validated local and network records through
`PlayScreenData`. Create world, edit/delete, add server, world launch, and
network connection are delegated to their native callbacks; no world files or
server records are modified directly by the overlay. While the custom screen
owns input, SDK detours gate the native PlayScreen row/create/edit/add callbacks
to prevent clicks from reaching the obscured controls. Custom actions call the
same native routes through a thread-local allow flag.

## First-person item actor-orientation transform (0.15.10.0)

IDA decompilation of `ItemInHandRenderer::render` (`sub_1402FB690`, RVA
`0x2FB690`) showed a separate helper call at `0x2FB950` to
`sub_1402FC5A0` (RVA `0x2FC5A0`). The helper reads actor orientation/interpolation
state, computes two bounded angles, and applies them to the active item matrix:
one Y-axis rotation (rotate return RVA `0x2FC6DB`) and one Z-axis rotation
(return RVA `0x2FC6F3`). Its caller return RVA is `0x2FB955`.

The function RVA and all three call/rotation return RVAs are registered in
`SDK/Engine/Memory/FunctionRvas.hpp` as `ItemInHandActorRotationTransform`,
`ItemInHandActorRotationCallReturn`, `ItemInHandActorYawRotationReturn`, and
`ItemInHandActorRollRotationReturn`. This is a native first-person item
transform candidate for Animations. IDA confirms its call and matrix effects;
it does not by itself prove this helper is Rise's obfuscated `ItemRenderer.JX()`
method, so that equivalence must be validated before invoking or replacing it.

## Rise-style sword swing while blocking (0.15.10.0)

Focused IDA disassembly of `ItemInHandRenderer::render` (`sub_1402FB690`)
confirmed that the native swing transform is the same Java 1.8 arc used by
Rise's `1.7` block preset: Y=`sin(p*p*pi)*-20`, Z=`sin(sqrt(p)*pi)*-20`,
X=`sin(sqrt(p)*pi)*-80`, followed by scale `0.4`. Rise then applies
`doBlockTransformations()` and cancels the native item render.

The Bedrock function has a second, item-use-specific transform branch after
that swing and scale. When its item action is `4`, it applies three more matrix
rotations (call returns `0x2FBC80`, `0x2FBCA3`, `0x2FBCC6`) and a translation
(`0x2FBCE2`) before calling the held-item renderer. Those transforms are not
part of Rise's custom `1.7` pose; leaving them active stacks Bedrock's use pose
over Rise's block pose, most visibly while the swing is in progress. Animations
now skips only these four calls while a custom sword-block pose is active. The
native swing trio remains untouched. RVAs are centralized in
`FunctionRvas.hpp`.

## Local-player cape layer (0.15.10.0)

IDA queries via `curl.exe` confirmed the player cape geometry path:

- `sub_14023D990` constructs `VPlayerModel` and creates a model part named
  `cape`. The player renderer's feature model is built from both
  `geometry.cape` and `geometry.humanoid.custom` in `sub_1402C27D0`.
- `sub_1402DE610` and `sub_1402DE730` (RVAs `0x2DE610` and `0x2DE730`) are
  first-person arm and skin-overlay callbacks: they draw the right arm and
  sleeve. `ItemInHandRenderer::render` calls the regular one at `0x2FC377`.
  They are not the native cape renderer, so drawing the cape part there puts
  it in the hand camera transform.
- The actual cape routine is `sub_1402DEC80` (RVA `0x2DEC80`), with signature
  `(renderer, actor, partialTick)`. It reads the cape identifier from
  `actor->skinInfo + 0x30`; an empty ID returns without rendering. With an ID,
  it resolves the cape resource, gets the cached `VPlayerModel` through
  `sub_1402DDF80`, updates the cape animation, and calls
  `sub_140227660(model + 0xF00, model)` for the native cape part.
- The Minecon catalog initializer `sub_14026CCC0` registers IDs including
  `MineconSteveCape2011` and `MineconAlexCape2011`, mapped to
  `skins/Minecon/Minecon2011Cape.png`. `sub_140034E40` (RVA `0x34E40`) is the
  game's `std::string` assign helper `(destination, source, length)`.
- The address `0xE63A90` is the `VClientSkinInfoData` vtable. Its first entries
  are destruction/copy/data access, not a cape render method. `VPlayerRenderer`
  has a separate RTTI-identified vtable at `0xE66530`.

For the local actor only, the SDK temporarily assigns the built-in Minecon ID
to the cape-ID string while calling the native cape renderer, then restores the
original string. The model-part hook recognizes `model + 0xF00`; during only
that native part render, D3D11 `PSSetShaderResources` substitutes the SRV from
embedded `resources/Skin/cape.png`. The previous SRV is restored afterward.
Remote actors and the first-person arm retain the native path. The scale
argument to `sub_140227660` is in `xmm2` and is forwarded unchanged.
Resource ID 151 is declared in `resource.h` and `resource.rc`.

## Reach ray (0.15.10.0) — correction pending

`off::misc::Reach = 0xB52A70` is the shared `3.0f` literal-pool constant, not
a dedicated mutable reach field. Its references include unrelated movement,
damage, and visual calculations. Per the user's direction, Reach now overrides
this float only while enabled and restores the captured value when disabled.
This can affect every code path that shares the literal; it does not prove that
the player's target-selection range changes.

The earlier attribution of `sub_1404A9A70` (RVA `0x4A9A70`) as the player's
reach ray is **disproven**. Its ABI is `(Actor*, Vec3 const& direction, float
reach, Vec3* hitPosition)`, but the only direct code xrefs in IDA are from
`sub_1404A7F20` and `sub_1404A81A0`, actor behavior routines. The `3.0f` and
`5.0f` values seen at those call sites are not evidence of the player's attack
range. The `ReachOverride` float write does not establish or provide a verified
player-reach override. The actual client target-picking path and any server-side
attack-distance validation still need to be identified before claiming that
Reach extends player attacks.

Additional IDA trace:

- `sub_140045570` (RVA `0x45570`) is the native mouse-attack dispatch callback,
  not the target picker. It resolves `MinecraftClient+0x290` as `LocalPlayer`,
  reads the selected actor from `LocalPlayer+0x160`, validates it through
  actor virtual calls, then emits `VInteractPacket` using the actor runtime ID
  at `+0x198`. The function is reached through a 13-byte callback thunk at
  `sub_1402160B0`.
- A raw IDA scan for stores to displacement `+0x160` found constructors,
  copy/move helpers, and one temporary save/restore in `sub_1402B5AD0`; it did
  not identify a runtime writer for the LocalPlayer target pointer. The attack
  callback proves where the chosen target is consumed, but not how the game
  chooses it.
- The voxel cast `sub_1405EAE30` has callers for block selection, camera/render
  work, fishing, and actor behavior. Its `200` argument is the maximum cell
  traversal count, not a block reach value. None of the reviewed call sites
  establishes the player's entity attack range.

Do not revive the old `ActorPick` RVA or patch the `+0x160` consumer as though
it were the picker. The current implementation uses the requested shared-float
fallback; its effect on player attack range still requires in-game validation.
