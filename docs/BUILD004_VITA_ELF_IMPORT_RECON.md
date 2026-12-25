# Build 004 — PS Vita ELF and import reconnaissance

## Scope and provenance

This report was produced by inspecting the user's existing local package:
`Mortal Kombat 9 ENG (BETA).7z`, specifically
`mortal-kombat-nextos/data/eboot.bin`. No replacement game package was downloaded
or substituted. The original archive and game assets were not modified.

## ELF identity

| Field | Observed value |
|---|---:|
| File size | 14,340,714 bytes |
| ELF class / endianness | ELF32 / little-endian |
| OS ABI | System V (0) |
| `e_type` | `0xFE00` — `ET_SCE_EXEC` |
| `e_machine` | `40` — ARM |
| Entry field | `0x00C1DAB8` |
| Program headers | 3 |
| Section headers | 0 (sectionless image) |

The executable is a Vita SCE ELF, not a Windows PE and not a generic Linux ARM
executable. The absence of section headers means tools that depend on
`.sceLib.stubs`, `.sceFNID.rodata`, or ordinary section names cannot be the
only analysis path.

### Program headers

| Index | Type | File offset | Virtual address | File size | Memory size | Flags |
|---:|---:|---:|---:|---:|---:|---:|
| 0 | `PT_LOAD` | `0x1000` | `0x81000000` | `0xD88BE8` | `0xD88D10` | `R-X` |
| 1 | `PT_LOAD` | `0xD8A000` | `0x81D89000` | `0x1F88C` | `0x2A11E4` | `RW-` |
| 2 | `PT_SCE_VERSION` | `0xDA9890` | `0` | `0x39DA` | `0` | `---` |

Important correction: program-header type `0x6FFFFF01` is `PT_SCE_VERSION`,
not `PT_SCE_RELA`. It must not be parsed as a relocation table. Vita SDK
documentation identifies `PT_SCE_RELA` as `0x60000000`.

The inspected program headers report `p_paddr = 0`, so the simple program-header
lookup does not locate module info in this image. The module-info record was later
recovered through the main export table: the `module_info` export NID `0x6C2224BA`
points to runtime address `0x81C1DAB8`, corresponding to file offset `0xC1EAB8`.
This is why the export table must be inspected when the p_paddr shortcut fails.

## Recovered Vita module/library name strings

The binary contains the following module names in a string table around file
offset `0xC1F43C`:

- `SceRtcUser`
- `SceFiber`
- `SceNpBasic`
- `SceNetCtl`
- `SceSsl`
- `SceHttp`
- `SceCommonDialog`
- `SceVoice`
- `SceSysmodule`
- `SceNpMessage`
- `SceAppMgrUser`
- `SceAppMgr`
- `SceNpTus`
- `SceAppUtil`
- `SceAudio`
- `SceAudioIn`
- `SceVideodecUser`
- `SceAudiodecUser`
- `SceCodecEngineUser`
- `SceMp4`
- `SceDisplayUser`
- `SceDisplay`
- `SceFios2`
- `SceGxm`
- `SceNet`
- `SceCtrl`
- `SceJpegUser`
- `SceNgs`
- `SceLibc`
- `SceLibm`
- `SceLibstdcxx`
- `SceLibKernel`
- `SceIofilemgr`
- `SceProcessmgr`
- `SceSysmem`
- `SceThreadmgr`
- `SceCamera`
- `SceNetAdhocMatching`
- `SceNpManager`
- `SceNpCommon`
- `SceNpUtility`
- `SceMotion`
- `SceTouch`
- `SceNpTrophy`

These are recovered names, not proof that every listed API is called at runtime.
The table is useful as a first-pass compatibility surface.

## Version-segment stub-library catalogue

The `PT_SCE_VERSION` payload contains 34 distinct ASCII library-stub names.
Occurrence counts below are raw string occurrences in that segment; they are
**not function counts** and must not be interpreted as API call totals.

| Raw occurrences | Stub library |
|---:|---|
| 80 | `libSceGxm_stub` |
| 80 | `libSceKernel_stub` |
| 79 | `libc_stub` |
| 40 | `libSceNet_stub` |
| 33 | `libSceCommonDialog_stub` |
| 31 | `libm_stub` |
| 27 | `libSceNgs_stub` |
| 25 | `libSceFios2_stub` |
| 16 | `libSceNetCtl_stub` |
| 13 | `libSceVoice_stub` |
| 12 | `libSceNpBasic_stub` |
| 12 | `libSceNetAdhocMatching_stub` |
| 11 | `libSceNpManager_stub` |
| 11 | `libSceNpUtility_stub` |
| 10 | `libSceRtc_stub` |
| 10 | `libSceNpTus_stub` |
| 10 | `libSceAppUtil_stub` |
| 9 | `libSceNpCommon_stub` |
| 8 | `libSceAppMgr_stub` |
| 8 | `libSceDisplay_stub` |
| 8 | `libSceJpeg_stub` |
| 8 | `libSceCamera_stub` |
| 8 | `libSceNpTrophy_stub` |
| 7 | `libSceNpMessage_stub` |
| 7 | `libSceAudio_stub` |
| 7 | `libSceAudiodec_stub` |
| 6 | `libSceFiber_stub` |
| 6 | `libSceMotion_stub` |
| 6 | `libSceTouch_stub` |
| 5 | `libSceSysmodule_stub` |
| 4 | `libSceSsl_stub` |
| 4 | `libSceHttp_stub` |
| 4 | `libSceCtrl_stub` |
| 3 | `libSceAudioIn_stub` |

The stub catalogue is evidence of linked Vita library surfaces, but it does not
recover function NIDs by itself.

## Initial Windows compatibility priority

1. **Runtime foundation:** ARMv7-A/Thumb-2, AAPCS, VFPv3/NEON, exceptions,
   TLS, thread scheduling, synchronization, memory allocation and file I/O.
2. **Input and display:** `SceCtrl`, `SceTouch`, `SceMotion`,
   `SceDisplay`, `SceDisplayUser`.
3. **Graphics:** `SceGxm` and its shader/program/texture/surface/command-list
   behavior. This is a renderer reimplementation project, not a DLL rename.
4. **Audio:** `SceAudio`, `SceAudioIn`, `SceNgs`, codec services.
5. **Game services:** FIOS, camera, JPEG/video, networking, NP, trophies and
   common dialogs. These need per-function triage; some may be safely stubbed
   only after proving the game does not require them for core gameplay.

## What is not yet recovered

- A complete ARM/Thumb function map, call graph and syscall inventory.
- The exact runtime subset reached during boot and gameplay.
- The remaining 234 function names outside the first 15 selected VitaSDK NID
  database files.
- Per-import stub-to-callsite cross-references and runtime reachability.

The module-info structure and import/export boundaries, plus all 563 function
NIDs and 10 variable imports, have since been decoded. See
[`BUILD004_DECODED_IMPORT_TABLES.md`](BUILD004_DECODED_IMPORT_TABLES.md) and
[`analysis/mk9_vita_import_map.json`](../analysis/mk9_vita_import_map.json).
Do not fabricate names for unresolved NIDs.

## Format references

- Vita SDK ELF specification: https://github.com/vitasdk/vita-toolchain
- Vita ELF import-table layout and NID tables: see sections 2.3.4–2.3.6 of the
  [Open SDK specification](https://raw.githubusercontent.com/vitasdk/vita-toolchain/master/doc/specifications.pdf).
