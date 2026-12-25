# Vita import map — firmware 3.60 NID cross-reference

Generated from the supplied `mortal-kombat-nextos/data/eboot.bin` by the local read-only audit tools. No game binary or assets are included here.

## Coverage

| Measure | Result |
|---|---:|
| Import libraries discovered | 44 |
| Libraries matched by exact library NID in Vita headers 3.60 | 43 |
| Imported functions | 563 |
| Function names resolved | 557 |
| Imported variables | 10 |
| Variable names resolved | 10 |
| SceGxm functions resolved | 78 / 78 |

A library match requires both the library name and exact library NID. The module metadata identifies this executable as `MK9Game_Retail` (`module NID 0xab5e7564`); its `module_start` offset is `0x3194`. Function NIDs are not resolved across unrelated libraries merely because the 32-bit value happens to appear elsewhere.

## Import libraries

| Library | Functions |
|---|---:|
| SceAppMgr | 2 |
| SceAppMgrUser | 2 |
| SceAppUtil | 8 |
| SceAudio | 5 |
| SceAudioIn | 1 |
| SceAudiodecUser | 11 |
| SceCamera | 6 |
| SceCodecEngineUser | 4 |
| SceCommonDialog | 31 |
| SceCtrl | 2 |
| SceDisplay | 3 |
| SceDisplayUser | 1 |
| SceFiber | 4 |
| SceFios2 | 23 |
| SceGxm | 78 |
| SceHttp | 2 |
| SceIofilemgr | 5 |
| SceJpegUser | 6 |
| SceLibKernel | 42 |
| SceLibc | 71 |
| SceLibm | 29 |
| SceLibstdcxx | 3 |
| SceMotion | 4 |
| SceMp4 | 19 |
| SceNet | 38 |
| SceNetAdhocMatching | 10 |
| SceNetCtl | 14 |
| SceNgs | 25 |
| SceNpBasic | 10 |
| SceNpCommon | 7 |
| SceNpManager | 9 |
| SceNpMessage | 5 |
| SceNpTrophy | 6 |
| SceProcessmgr | 1 |
| SceNpTus | 8 |
| SceNpUtility | 9 |
| SceRtcUser | 8 |
| SceSsl | 2 |
| SceSysmem | 3 |
| SceSysmodule | 3 |
| SceThreadmgr | 19 |
| SceTouch | 4 |
| SceVideodecUser | 9 |
| SceVoice | 11 |

## Graphics API surface

All 78 imported `SceGxm` functions match the official 3.60 NID database. The imported surface includes:

- lifecycle/context: `sceGxmInitialize`, `sceGxmTerminate`, `sceGxmCreateContext`, `sceGxmDestroyContext`;
- shader patcher: `sceGxmShaderPatcherCreate`, `sceGxmShaderPatcherRegisterProgram`, `sceGxmShaderPatcherCreateVertexProgram`, `sceGxmShaderPatcherCreateFragmentProgram`;
- program/state: `sceGxmSetVertexProgram`, `sceGxmSetFragmentProgram`, `sceGxmSetVertexStream`, `sceGxmSetVertexUniformBuffer`, `sceGxmSetFragmentUniformBuffer`;
- render targets/surfaces: `sceGxmCreateRenderTarget`, `sceGxmColorSurfaceInit`, `sceGxmDepthStencilSurfaceInit`;
- scene/draw: `sceGxmBeginScene`, `sceGxmDraw`, `sceGxmFinish`, `sceGxmEndScene`;
- GPU memory: `sceGxmMapMemory`, `sceGxmMapVertexUsseMemory`, `sceGxmMapFragmentUsseMemory`.

This defines the first D3D11 compatibility work: resource and memory translation, GXM context/state tracking, shader patching/conversion, surface setup, command submission and synchronization.

## Remaining unresolved identifiers

- `SceMp4` (library NID `0x8feacabd`): 14 of 19 function names are cross-referenced from Vita3K's NID table. Five NIDs remain unknown: `0x94e1305d`, `0xa870587f`, `0xcb91cebc`, `0xd2871f1c`, `0xefe299c9`.
- `SceThreadmgr`: one function NID `0x0c8a38e1` is not present in the matching `SceThreadmgr` library table. Vita3K lists this NID under `SceThreadmgrCoredumpTime`, a different library; it is intentionally left unresolved pending verification.

## Reproduction

1. Run `tools/vita_elf_audit.py` against the extracted ELF image.
2. Place the official Vita headers YAML files under `nid-db/360`.
3. Run `tools/resolve_vita_nids.py vita-elf-audit.json --db-dir nid-db --firmware 360 --extra-nid-csv data/extra_vita_nids.csv -o vita-import-map.json`.

The complete table contains 44 import descriptors. Fourteen SceMp4 function names are cross-referenced from Vita3K's NID table; this supplemental source is kept separate from the exact Vita headers library-NID matching. The local full JSON report is generated under `Downloads\\DARKZ-MK9-WINDOWS\\reverse\\vita\\vita-import-map.json`. It retains each import NID, stub address, resolved function name (where available), and database match information.
