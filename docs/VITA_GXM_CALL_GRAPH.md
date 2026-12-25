# GXM call graph and first Windows translation targets

## Static call-site results

The Capstone scanner walked **53,271 ARM/Thumb functions** using the executable's `.ARM.exidx` range. It considered all 78 `SceGxm` import stubs and found **242 call sites across 75 distinct imported GXM functions**.

Three imports had no direct call site in this pass:
- `sceGxmSyncObjectDestroy`
- `sceGxmTerminate`
- `sceGxmShaderPatcherDestroy`

This does not prove they are dead; they may be reached through indirect function pointers, callbacks, or shutdown paths not recognized by the current scanner.

Most frequent observed GXM calls:

| Function | Call sites |
|---|---:|
| sceGxmDraw | 12 |
| sceGxmSetVertexStream | 12 |
| sceGxmProgramFindParameterByName | 11 |
| sceGxmFinish | 10 |
| sceGxmNotificationWait | 9 |
| sceGxmSetUniformDataF | 9 |
| sceGxmShaderPatcherRegisterProgram | 9 |
| sceGxmShaderPatcherUnregisterProgram | 9 |
| sceGxmShaderPatcherGetProgramFromId | 8 |
| sceGxmProgramParameterGetResourceIndex | 6 |
| sceGxmReserveVertexDefaultUniformBuffer | 6 |
| sceGxmSetFragmentProgram | 6 |
| sceGxmSetVertexProgram | 6 |

## Recovered initialization path

The principal initialization routine is at VA `0x8123cfe0`. The recovered direct call sequence includes:

| Call-site VA | Imported function |
|---|---|
| `0x8123d012` | sceGxmInitialize |
| `0x8123d0d2` | sceGxmCreateContext |
| `0x8123d16c` | sceGxmShaderPatcherCreate |
| `0x8123d230` | sceGxmColorSurfaceInit |
| `0x8123d284` | sceGxmDepthStencilSurfaceInit |
| `0x812383a2` | sceGxmDisplayQueueAddEntry |

The module metadata identifies `MK9Game_Retail`; its `module_start` offset is `0x3194`. The initialization routine is part of the startup path rather than an isolated test function.

## Actual GXM structures recovered from call arguments

The values below were recovered from the ARM call-site register/stack arguments and cross-checked against the public Vita header.

### `SceGxmInitializeParams` — 0x14 bytes

The game initializes the structure with:
- flags: `0`
- display queue maximum pending count: `1`
- display queue callback: VA `0x8123ef81`
- callback data size: `0x0c`
- parameter buffer size: `0x01000000` (16 MiB)

### `SceGxmContextParams` — 0x2C bytes

The initialization code allocates and assigns these context buffers:

| Field | Size |
|---|---:|
| host memory | `0x800` |
| VDM ring buffer | `0x20000` |
| vertex ring buffer | `0x300000` |
| fragment ring buffer | `0x80000` |
| fragment USSE ring buffer | `0x4000` |

The fragment USSE offset is initialized separately. These are Vita-side allocation requirements; the Windows implementation should preserve the API contract but back them with host allocations and tracked D3D11 resources rather than trying to reproduce Vita GPU addresses.

### Render surfaces

The color surface call at `0x8123d230` passes:
- color format `0`: `SCE_GXM_COLOR_FORMAT_U8U8U8U8_ABGR` (32-bit ABGR);
- surface type `0`: linear;
- scale mode `0`: no MSAA downscale;
- output register size `1`: 64-bit;
- width: **960**;
- height: **544**;
- stride: **1024 pixels**;
- data pointer: the allocated color buffer.

The depth/stencil initialization uses format `0x01266000`, which is `SCE_GXM_DEPTH_STENCIL_FORMAT_S8D24`.

This is strong evidence that the executable's native render target is 960×544, not 640×480. The Windows swap chain can scale that render target to the desktop/window size while preserving the original aspect ratio.

## Proposed D3D11 translation layers

| Vita operation | Windows/D3D11 responsibility |
|---|---|
| GXM initialize/context | Own a GXM device/context object; validate ring-buffer and callback parameters |
| GXM memory/USSE mapping | Track guest memory ranges and host allocations; preserve offsets and lifetimes |
| Shader patcher/register/create program | Parse GXP metadata, map uniforms/attributes, translate or recompile USC shaders |
| Color/depth surfaces | Create DXGI textures, RTV/DSV views, and format conversion paths |
| Set vertex stream/program | Create input layouts, vertex buffers, and bind translated VS |
| Set fragment program/texture | Bind translated PS, SRVs, samplers, and constant buffers |
| BeginScene/Draw/EndScene | Track render pass state and issue D3D11 Draw/DrawIndexed calls |
| DisplayQueueAddEntry/Finish | Synchronize the guest frame queue with DXGI Present and D3D11 fences/events |

**Critical blocker:** GXM shader binaries are Vita USC/GXP assets, not DXBC. The D3D11 backend cannot render the game until the shader format and translation path are understood. Do not replace shader programs with placeholder shaders and call that a port.

## Local generated evidence

- `vita-elf-audit.json`: ELF segments, module metadata and 44 import descriptors.
- `vita-import-map.json`: 563 function imports, resolved names and NIDs.
- `vita-gxm-call-sites.json`: 242 GXM call sites and caller addresses.

These files remain local under `Downloads\\DARKZ-MK9-WINDOWS\\reverse\\vita`; game binaries and assets are not committed.

## References

- Vita GXM API and structure definitions: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/gxm.h
- Vita 3.60 NID database: https://github.com/vitasdk/vita-headers/tree/master/db/360
- Vita3K NID cross-reference for SceMp4: https://github.com/Vita3K/Vita3K/blob/master/vita3k/nids/include/nids/nids.inc
