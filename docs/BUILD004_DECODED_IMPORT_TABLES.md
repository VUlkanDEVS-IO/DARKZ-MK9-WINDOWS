# Build 004 — Decoded Vita import tables

## Confirmed module metadata

The main SCE module is **`MK9Game_Retail`**, module version `0x0101`, module NID
`0xAB5E7564`. Its `sce_module_info` is at file offset `0xC1EAB8` (runtime
address `0x81C1DAB8`). The module's import table spans encoded offsets
`0xC1DB34–0xC1E424`; the export table is `0xC1DB14–0xC1DB34`.

The module-info pointer was recovered through the executable's main export
records: NID `0x6C2224BA` (`module_info`) points to `0x81C1DAB8`;
NID `0x935CD196` (`module_start`) points to `0x81003195`; and
NID `0x70FBA1E7` (`SCE_PROC_PARAMS`) points to `0x81D89670`.
The ELF program headers' `p_paddr` fields are zero, so using `p_paddr` alone
would miss the module-info structure in this particular image.

## Decoded import inventory

<badge color="success">Recovered from eboot.bin</badge>

- **44 imported libraries**
- **563 imported functions**
- **10 imported variables**
- **573 total imported symbols**

The full per-library table, function NIDs, variable counts, and resolved names
are in [`analysis/mk9_vita_import_map.json`](../analysis/mk9_vita_import_map.json).

### High-priority imports for the Windows runtime

| Library | Function imports | Porting responsibility |
|---|---:|---|
| `SceGxm` | 78 | GPU command lists, shaders, textures, surfaces, render targets, sync |
| `SceLibc` | 71 | C runtime, allocation, memory/string routines, TLS |
| `SceLibKernel` | 42 | kernel primitives, synchronization, thread/process/time |
| `SceNet` | 38 | sockets and network configuration |
| `SceNgs` | 25 | Vita audio graph/mixer |
| `SceFios2` | 23 | game file/asset I/O |
| `SceThreadmgr` | 19 | thread lifecycle, waits, mutexes, events |
| `SceNetCtl` | 14 | connection state and network events |
| `SceVoice` | 11 | voice subsystem |
| `SceAudiodecUser` | 11 | audio decoding |
| `SceNpBasic` | 10 | network identity/presence |
| `SceNetAdhocMatching` | 10 | peer matching |
| `SceVideodecUser` | 9 | video decoding |
| `SceNpManager` | 9 | online service manager |

The table is based on the import descriptors, not on runtime call frequency.
An import can be present but never reached during the normal boot/gameplay path.

## NID name resolution

The companion JSON contains all 563 function NIDs. Names were cross-checked
against the selected public VitaSDK 3.60 NID database files. This first pass
resolves **329 / 563** unique function NIDs. Unresolved
entries remain explicitly null; they are not guessed. Some kernel NIDs have
documented user/kernel aliases, retained as aliases in the JSON.

The database source is MIT-licensed:
https://github.com/vitasdk/vita-headers/tree/master/db

## Translation strategy now grounded by the imports

1. Implement the CPU/runtime foundation for ARMv7-A + Thumb-2 and the Vita
   calling convention. Imports are the OS boundary; they are not CPU opcodes.
2. Implement high-value HLE shims for `SceLibc`, `SceLibKernel`,
   `SceThreadmgr`, `SceSysmem`, `SceIofilemgr` and `SceFios2`.
3. Build an input/display bridge for `SceCtrl`, `SceTouch`,
   `SceMotion`, `SceDisplay`.
4. Implement a D3D11-backed GXM compatibility layer for the 78 imported
   `SceGxm` functions. The function names and prototypes should be taken from
   VitaSDK headers where available; binary signatures and actual call sites
   must still be validated.
5. Add audio services through `SceNgs`, `SceAudio`, codec imports.
6. Triage online/NP/voice/dialog APIs separately. Do not make these fake-success
   stubs; return documented errors or implement only behavior that is safe and
   sufficient for offline/local gameplay.

## Important limits

This is an import map, not a working static recompiler. It does not yet provide
ARM/Thumb translation, code relocation, a full call graph, or a runnable game.
The next engineering milestone is an instruction decoder plus import-stub
cross-reference, followed by executable function translation and tested HLE
implementations.
