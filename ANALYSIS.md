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
  `VChatScreen` vtable.

The chat and slash handlers at 0x2149C0 and 0x2148F0 check 0x04F470.
Their tail calls at 0x1C76F0 and 0x1C7A90 are the two callers of
0x1CED20 in this IDA database. The replacement intercepts these factories
before construction, preserving the native screen gate. Installation checks
both prologues and rolls back if either fails. The fallback uses the T key.

The shared user32 wheel hooks forward keyboard messages to KeyGate.
Custom Chat does not hook NtUserPeekMessage or NtUserGetMessage.
Only an open chat panel requests the shared software cursor. RAW relative
motion takes priority over the native fallback at 0x780AF0 (seven arguments
from 0x6BCDAA). The native mouse object is at 0xFDD470. Closed chat leaves
the mouse feed unchanged. The panel reads the ImGui wheel directly and
supports dragging the history scrollbar.

Standalone test: build tests/ChatRouting.cpp with ChatOpenHook.cpp and
KeyGateHook.cpp using /I src. It mocks the factories and verifies routing,
rollback and message filtering. Check T, slash, Escape, scrolling, hotbar
selection and returning to the native chat in a world.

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
- The same routine uses `Actor+0x224` (remaining hurt timer), `+0x228`
  (duration) and `+0x22C` (impact direction). The impact roll is a sine-table
  lookup of `pow(((timer - renderAlpha) / duration), 4)` multiplied by `-14`.
  `HurtEffects::cameraHurtAngles` mirrors that calculation for the SDK's
  fallback world-to-screen projection; therefore NoHurtCam's strength also
  controls ESP/NameTags when the native matrix is captured only as a pose.

## View Bobbing module (0.15.10.0)

Additional `/mcp` queries through `curl.exe` identified the native bobbing
split:

- `sub_140420970` serializes the byte at `Options+0xD0` as `bobView`; the
  adjacent `Options+0xD1` is `limitFramerate`. This is the active
  `Options::viewBobbing` flag used by the module's prerequisite check.
- `sub_140313E80` (RVA `0x313E80`) is called from the LevelRenderer camera
  pipeline (`sub_140313760`) and applies the camera's movement bob through
  MatrixStack translate/rotate calls. It is independent from the held-item
  chain in `sub_1402FB690`, whose first-person transforms begin at the calls
  around `0x2FBB82`–`0x2FBC3B`.
- Returning from `sub_140313E80` is unsafe because the routine also updates
  movement-bob state consumed by the hand renderer. View Bobbing therefore
  keeps the helper running and suppresses only its verified MatrixStack call
  sites (`0x313FD3`, `0x313FFE`, `0x314040`, `0x31405A`) on the camera stack
  (`qword_140FDD878 - 0x40`) when `Only hand bobbing` is enabled. The item
  stack remains untouched. If
  `Options::viewBobbing` is false, the module refuses activation and asks the
  user to enable the native option.

The addresses and layouts are centralized in `SDK/Engine/Memory/FunctionRvas.hpp`
and `SDK/Entity/ActorOffsets.hpp`; the modules contain no game RVAs or raw
actor offsets.

## First-person camera pose correction (0.15.10.0)

IDA decompilation of `sub_1403142C0` (RVA `0x3142C0`), called by the camera
pipeline, shows that first-person camera interpolation uses the actor's native
render frame rather than the AABB position used by the old overlay fallback:

- `Actor+0x0C/+0x10/+0x14` are interpolated against `+0x24/+0x28/+0x2C` with
  the `renderAlpha` argument.
- Camera pitch/yaw are interpolated from `Actor+0x3C/+0x40` against
  `Actor+0x44/+0x48` with the same alpha.
- The camera branch uses `Actor+0xE4` for the eye-height adjustment and applies
  the crouch drop before the matrix is finalized.
- `sub_1403140A0` computes the effective native FOV, including the option FOV
  and the renderer's movement/FOV interpolation.

The SDK now mirrors this native first-person pose stage for world-to-screen.
Third-person views continue using the captured native matrix pose/fallback
orbit path, while first person no longer uses `smooth::interp`, AABB feet, or
the non-interpolated `Actor::yaw()/pitch()` values.

The native MatrixStack is intentionally not used directly by the normal overlay
projection: its depth convention changes across camera branches and could put
all ESP/NameTags behind the clip plane at specific view angles. The SDK extracts
the native position, rotation and roll, then rebuilds a stable view matrix. The
direct MatrixStack path remains available only through the explicit
`g_useNativeWorldToView` compatibility switch.

The same IDA function (`sub_1403140A0`) computes the final FOV as the option FOV
multiplied by the interpolated renderer modifier (`+0x1758/+0x175C`), plus the
interpolated final-FOV offset (`+0x1760/+0x1764`). The overlay now mirrors this
formula instead of reading the unrelated renderer field at `+0x1748`. First
person also consumes the captured native MatrixStack when its depth convention
passes the forward/behind validation, with an automatic Z-sign conversion for
the GLM projection.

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

## AutoGapple and FastEat use timer (0.15.10.0)

Focused read-only IDA queries were sent through the documented `curl.exe` JSON-RPC
endpoint at `http://127.0.0.1:13337/mcp`.

- `GameMode::useItem` is `sub_140511700` (vtable slot 11). It invokes the held
  `ItemStack` use virtual at `Item* + 0xF0` and, in network mode, serializes the
  use packet through the active sender. Its boolean result reports a stack change,
  not whether a food-use animation started.
- The food-use path reaches `sub_1404FD2D0` (RVA `0x4FD2D0`) with
  `(Actor*, ItemStack*, duration)`. It copies the active stack into the actor's
  use state and writes the duration to `Actor + 0xF78`.
- The duration passed by the food caller is read from `Item* + 0x60` in
  `sub_140544E10`.
- The actor tick in `sub_140264650` decrements `Actor + 0xF78` each tick. When the
  value reaches zero it performs the native completion path: offline it calls the
  actor completion virtual; online it sends `VEntityEventPacket` event `9`, then
  clears the use state through `sub_1404FD390`.

The AutoGapple bug was therefore local state cancellation: it called the correct
`GameMode::useItem` route but immediately restored the visible hotbar slot. On the
next actor tick the active stack no longer matched the stack saved at `Actor +
0xF58`, so the native use cycle was aborted. The fix keeps both slot fields on the
apple until completion and restores the original slot afterward; a manual hotbar
change is respected and synchronized instead.

FastEat uses only the confirmed `Actor + 0xF78` counter. It reduces the counter for
food IDs and lets the native tick perform completion, item consumption and the
server event. It does not construct a duplicate use packet or call the completion
routine directly.

### AutoGapple packet sender correction

The in-game AutoGapple test reached the apple path but reported
`MobEquipment packet could not be sent`. IDA's actor-tick decompile
(`sub_140264650`) shows that the native `MobEquipmentPacket` is dispatched
through `Actor + 0xF80` (`a1 + 3968`), using the actor's own sender slot 2. The
manual helper was using the client connector sender instead, which can resolve
to an unavailable or abstract sender in this build. The runtime trace then
showed a more serious issue: the `GameMode` object's
`this + 0x08` sender is `-1` in the server session, and `sub_140511700` crashes
at its send call (`RVA 0x5117BA`). AutoGapple therefore does not call
`GameMode::useItem` on this path. It builds the confirmed no-block
`UseItemPacket` with `sub_140510270`, sends it through the working gameplay
sender, and starts the local native use state with `sub_1404FD2D0`. This keeps
the server packet and vanilla completion path without dereferencing the invalid
GameMode sender.

## Sprint / OmniSprint (0.15.10.0)

The Sprint module was renamed from AutoSprint. The native routine used by the
module is `sub_140225B30` (RVA `0x225B30`), the MoveInputHandler update path.
IDA confirmed the existing sprint-state read at `0x140225B44`:

```asm
movzx eax, byte ptr [rcx+63h]
mov   [rcx+41h], al
```

The module keeps forcing that state to `6`. The same routine normalizes the
movement vector at `+0x70/+0x74`, computes its dot product with the view basis,
and rejects sprint when the result is below `0.5`:

```asm
comiss xmm1, flt_140B5261C
jb     loc_140225D0B
```

The conditional branch is at `0x140225CAE`, `0x16A` bytes after the signature.
That branch is not the final sprint output: the routine clears
`MoveInputHandler + 0x47` at entry and writes it to `1` only after all of these
checks. The previous OmniSprint implementation changed that `JB` to `JMP`, but
the native routine could still leave the final output cleared.

The fixed implementation hooks the return of `sub_140225B30` and, only in Omni
mode, sets `MoveInputHandler + 0x47 = 1` when the native movement vector is
non-zero and the native sneak/flying-down flags are clear. This acts on the
actual sprint result consumed by the local-player movement path, while Legit
leaves the native forward-direction gate untouched.

The sprint-state cave also reconstructs the original `LocalPlayer` vtable load
that occupied the bytes overwritten by the old patch; this avoids leaving the
native routine's `RBP` comparison value uninitialized.

## UnlockFPS and FPSHud (0.15.10.0, DX11 x64)

Static results from local IDA MCP via curl, using `disasm`, `xrefs_to` and
`get_bytes` with image base `0x140000000`.

- `sub_1407A1EA0` reads the pointer at `0x140EBBEF8` at `0x1407A1F23`.
  When byte `+0x30` equals one, `0x1407A1F3E` calls vtable offset `0x40`
  with sync 1 and flags 0. Otherwise `0x1407A1F7F` calls offset `0xB0`
  with sync 0, flags 0 or 0x200 and a DXGI_PRESENT_PARAMETERS pointer.
  `0x140048D0A` tests the same byte for the FPS debug label.
  This is separate from the serialized option `Options+0xD1`.
- The Windows SDK header `dxgi1_2.h` confirms Present at slot 8 and
  Present1 at slot 22. Slot 28 is GetRotation. The test in
  `tests/FrameStats.cpp` checks the Present1 offset against the SDK.
- `sub_1406E3BC0` binds `sub_1406E4AA0` at `0x1406E41DB` and calls the
  CompositionTarget registration helper `sub_1406E6AE0` at `0x1406E4210`.
  The callback checks `[self+0xF8]->+0x20` and jumps to `sub_1406B7D10`,
  which locks the render state around `sub_1406B8330`. Extra XAML frames
  reuse that callback synchronously, only in a foreground world when the
  preceding call produced one successful presentation on the same thread.
  The scheduler reserves time for the dispatcher and stops on a failed frame.

For runtime verification, compare FPSHud in the same scene with UnlockFPS
off, on, and on with Extra XAML frames disabled. Check `[UnlockFPS]` for
the API, sync interval, flags, result and any extra XAML frame accepted.
Check input, tick speed, alt-tab and switching worlds. FPSHud reports
successful DXGI submissions over a half-second window. The compositor may
display fewer frames. Static inspection alone cannot establish the actual
frame rate on a given system.

The 2026-12-29 session at 10:14-10:17 confirmed native vsync=1 on entry,
Present1 with sync=0 and result S_OK while enabled, and an extra accepted
frame at a 16.82 ms callback interval. Most in-world samples were 76-90 FPS
versus 60 FPS at re-enable. The initial 14 ms budget required a first frame
under 7 ms to start the second. FrameBudget now smooths the callback period
and estimates additional work from the measured cost of extra renders.
During extra renders only, the HUD can reuse a filtered backdrop younger
than 17 ms. Menu transitions, motion blur and the proxy bypass this cache.
The log fields `overlay` and `present` report average elapsed CPU time
including any waits in those paths. They are not GPU timestamps. Compare
`extra` against `samples` over the same interval to evaluate scheduling.

### Rise HUD blur with MotionBlur enabled

At 10:22:29 the previous build reported 871 submissions over roughly ten
seconds, 2.22 ms in the overlay and 5.22 ms in Present. The next interval,
which included the native UI, reported 1390 submissions, 1.86 ms and
2.31 ms. The log showed no readable backdrop source while the native UI
was open. Rise had been using two 25-sample full-resolution passes during
gameplay, even for small widgets. MotionBlur also prevented backdrop reuse.

UnlockFPS now offers `Optimize HUD blur`. Only the Rise backdrop is filtered
at quarter width and height, with the same nominal 36-pixel radius. The
client menu keeps the full-size path. A recent filtered backdrop can be
reused independently of the fresh MotionBlur source. Current and Adaptive
rotate their history textures instead of copying the result into history.
Use `[UnlockFPS] GPU` to compare valid asynchronous GPU timing samples for
the same screen and extra-frame state. The effects span includes the
backdrop and motion processing. The draw span includes overlay composition.

Standalone test from the project root in a Visual Studio developer shell:

```powershell
cl.exe /nologo /std:c++20 /EHsc /O2 /DNOMINMAX /I src /Fo:build/ /Fe:build/RiseBlurTiming.exe tests/RiseBlurTiming.cpp src/Render/BlurHelper/BlurShaders.cpp src/Render/BlurHelper/BlurPasses.cpp d3d11.lib d3dcompiler.lib
& ./build/RiseBlurTiming.exe
```

At 1920x980, three runs of 60 iterations per path measured mean completion
times of 7.22 ms vs 0.76 ms for the isolated Rise passes. This uses an
offscreen pattern and a completion event per batch. It excludes the game,
MotionBlur and Present. Verify the actual FPS in the same world and view.

### Click timing and native input

In the 10:50:21–10:50:31 interval, the previous build reported 1186
submissions, including 587 extra frames. The following ten seconds had
1189 submissions and 590 extra frames despite much less pointer activity.
Ten-second totals cannot identify a single delayed click.

With UnlockFPS active, hidden-cursor gameplay skips UI pointer hit testing
and ImGui button events. The SDK still samples mouse buttons, configured
binds, held keys and movement keys every frame. Native input is unchanged.
The XAML scheduler can start a borderline frame with at most 2 ms of
predicted overrun, backing off after a missed callback. A slow frame may
take longer than predicted.

Compare `gameplay=click` with `gameplay=other` on primary frames and
`extra-click` with `extra-other` separately.
The mean and peak fields are intervals between successful presentations.
The overlay field measures CPU time inside Azyre. A click sample indicates
a press observed since the previous poll, not an exact input latency.
Multiple presses in one interval are counted as a single affected frame.
Run `tests/FrameReads.cpp` under /O2 to check held-button transitions and
rapid presses. `tests/FrameStats.cpp` covers frame scheduling and recovery.

Read-only IDA disassembly via curl on 2026-12-29 showed the following.

* 0x1406BCA23 drains sub_1406BCBB0 until false before calling the WinRT
  device poll at 0x1403EF4A0. The queue forwards mouse items at 0x1406BCDAA
  to 0x140780AF0. 0x1403ED2B0 supplies relative movement.
* 0x1400491D4 invokes 0x140781DB0 before the client tick. Its input sources
  use slots 3 and 4. Mouse source 0x14078B1F0 maps button edges at
  0x14078B4D1 and relative motion at 0x14078B416. 0x14078B510 clears
  the queue. This does not prove duplicate deltas or a sensitivity formula.
* UnlockFPS now leaves configured effects active. Only extra gameplay
  frames with a confirmed empty drain and no earlier event in that frame
  can skip polling and dispatch. The native tick still runs. On controller
  this can limit polling to the primary cadence. Check inputReuse at startup,
  then compare inputReused and yawChangedOnReuse over 1024 extra frames.
  Yaw may also change from server corrections or other modules.
* The 11:02:58 sample mixed primary and extra frames. The 9.56 ms click
  and 4.34 ms other means include dispatcher gaps. Use the split counters
  above for future tests. Check identical mouse sweeps with Extra XAML
  frames on and off, including while alternating quick button presses.

### FPS-dependent mouse compensation and fog

Read-only IDA disassembly and byte checks through curl against 0.15.10.0.

* The string ctrl_sensitivity at 0x140B32958 initializes the key at
  0x140FD1758. The save path reads Options+0xBC at 0x140251B78.
  Load writes it at 0x140250850 and calls 0x140254570, which computes
  gain = 0.3 + 0.42 * pow(1.1 * slider, 1.3) at +0xC0.
* UnlockFPS leaves both values intact. During native input dispatch it
  scales relative mouse events at 0x140789410 only for axis 1 coming
  from 0x14078B416. The effective gain is multiplied by min(1, 60/FPS).
  This is an empirical compensation policy, not a proven engine law.
  Verify a fixed physical sweep with the same slider and DPI at 60, 120
  and 180 FPS. The log reports mouseScale and the original gain.
* 0x14079C1A0 initializes PerFrameConstants at +0x228. 0x14079ED23
  binds FOG_CONTROL at +0x28 within it. 0x140304960 computes normalized
  distances at renderer+0x2424 and +0x2428, copied via +0x250 at
  0x14030B0BD. NoRender optionally replaces that pair with 2 and 3 after
  calculation, outside the usual visible range. The next native calculation
  restores it when the setting is off. Test surface fog at chunk boundaries.

MouseResponse now uses successful present counts over >=160 ms windows
and a 0.7 s exponential filter, independent of FPSHud. The 60/FPS ratio
is a target. During movement, ordinary fluctuations leave the applied
factor locked until 150 ms of idle. Large changes (22% error) transition
gradually and converge to within 0.8%. Only the multiplier is filtered,
never the raw mouse deltas. FrameStats tests cover alternating 120/240
FPS, sustained 60 and 240 FPS, and resuming after a pause.

### Custom Chat message source and Rise timing

IDA disassembly of 0x1400C5C00 shows the scrollback insertions at
0x1400C5D6E and 0x1400C5DBE. Each path passes the same source message
to 0x1400C61C0 with the HUD list at +0x140. The overlay reads the rows
at +0x128 in chronological order and drains the HUD without importing
its formatted rows. Genuine repeated scrollback rows still reach the
optional stack counter.

The local Rise Chat.java uses 500 ms exponential arrival movement,
850 ms elastic opening with reduced overshoot, 300 ms closing and 400 ms
opacity timing. TextBox.java moves the caret using a 19:1 weighted mean
per millisecond and varies opacity sinusoidally. Azyre uses the equivalent
elapsed-time expression with the ImGui IME position to follow UTF-8 edits.
Run tests/ChatPresentation.cpp for standalone source and timing checks.

### Chat sender fields and native key input

IDA disassembly of sub_1400C90B0 (0.15.10.0) shows R8 copied to +0x08
(raw body), RDX to +0x28 (sender), and the composed display text at +0x48.
Custom Chat formats the first two fields once. Using the body as a name
and prefixing the display text caused the extra <i> in the screenshot.

The game queue drain calls 0x1406B8720 at 0x1406BCD33 with the key byte
in CL and state in EDX. The consumer tests state == 1 at 0x14078C186.
Custom Chat filters native presses during opening and keyboard capture,
including the existing close grace. Releases still reach the game.
tests/ChatRouting.cpp checks the field mapping and simulated key routes.

### UnlockFPS mouse revision (supersedes 60/FPS and dispatch reuse)

The same sensitivity setting (0.710) produced mouseScale values from 0.351
to 0.286 in the log. Removed this feedback and restored native input
dispatch on every frame. Only device polling can be skipped on empty extras.

IDA 0x140179250 applies the Options gain and consumes +0x1A4/+0x1A8.
The default path at 0x1401794DD calls 0x140179570. Its additive branch
accumulates pitch/yaw at +0x1EC/+0x1F0 and passes the result to
0x1402666C0. The caller clears the pair conditionally at 0x140179522.
UnlockFPS clears residual values before that call for mouse mode 1.
The earlier zero-axis event and FPS multiplier have been removed.

Runtime validation pending. Compare fixed-distance sweeps at different
frame loads. Check turnIdle, idleResets and yawChangedOnIdle over 1024
extras with other camera modifiers inactive. turnIdle counts zero incoming
turn deltas at the default turn handler, after the native sensitivity curve.
