# Build 004 — Vita executable and import mapping

## What this stage establishes

The audited `mortal-kombat-nextos/data/eboot.bin` was previously identified as a 32-bit little-endian ARM Vita executable (ELF machine 40, `e_type=0xFE00`, `ET_SCE_EXEC`). It is not a Windows PE and it is not the Linux ARM launcher found elsewhere in the package.

Vita executables add SCE-specific module metadata and import/export tables to the ELF format. Imported functions are identified by 32-bit NIDs grouped by library; the import records point to NID arrays and function stub tables. A NID is an identifier, not a readable function name.

## New tool

`tools/vita_elf_audit.py` is a dependency-free, read-only Python ELF32 auditor. It reports:

- ELF identity, entry point, program headers and named sections;
- Vita import descriptors found in section variants when section headers exist, or by validated structural scanning of loadable segments when section headers are stripped;
- imported library NIDs/names, function NIDs and corresponding stub virtual addresses;
- imported variable NIDs/entry addresses;
- optional function-name resolution from a caller-supplied CSV.
- stripped executables with no section-header table (the current game binary has three program segments and no section headers).

Run:

```powershell
python tools/vita_elf_audit.py path\to\eboot.bin -o vita-elf-audit.json
python tools/resolve_vita_nids.py vita-elf-audit.json --db-dir path\to\vita-headers\db --firmware 360 -o vita-import-map.json
python -m pip install -r requirements-analysis.txt
python tools/scan_vita_import_calls.py path\to\eboot.bin --audit vita-elf-audit.json --import-map vita-import-map.json --library SceGxm -o vita-gxm-call-sites.json
```

Optional CSV schema:

```csv
library_nid,function_nid,function_name
0x12345678,0x87654321,exampleFunction
```

The audit tool accepts `--nid-csv` for an exact library/function NID map. The resolver accepts `--extra-nid-csv data/extra_vita_nids.csv` for supplemental mappings. It never invents names for unresolved NIDs.

## Results against the supplied eboot.bin

The actual 14,340,714-byte executable was extracted from the user's existing archive and analyzed locally. The `sce_module_info` record identifies the module as `MK9Game_Retail` (module NID `0xab5e7564`) and exposes segment-relative import/export and ARM unwind-table ranges. The `module_start` offset is `0x3194`. The file is ELF32 little-endian ARM, `ET_SCE_EXEC (0xFE00)`, with three program headers and zero section headers. The first two segments are `PT_LOAD`; the third is `PT_SCE_VERSION (0x6fffff01)`, which the Vita toolchain specification marks unused. No `PT_SCE_RELA` relocation segment is present. The first `PT_LOAD` has `p_paddr=0`, so this executable does not use the usual ET_SCE_EXEC module-info location described by the toolchain specification. The 0x5C-byte `sce_module_info` record was recovered at file offset `0xc1eab8` using `e_entry + first_PT_LOAD.p_offset`; its import/export/unwind pointers are segment-relative. The auditor records this nonstandard location method and keeps a validated segment scan as fallback.

A structural scan of the loadable segments found **44 import libraries, 563 imported functions, and 10 imported variables**. The library NIDs were cross-checked against the official Vita headers 3.60 database:

- **43 of 44 libraries** match the 3.60 database by exact library NID.
- **543 of 544 functions** in those 43 libraries resolve to names. An additional 14 of the 19 `SceMp4` functions are cross-referenced from Vita3K's NID table, bringing the total to **557 of 563**.
- **10 of 10 imported variables** resolve.
- `SceGxm` matches exactly: **78/78 functions resolved**.
- Remaining unresolved surface: five `SceMp4` NIDs (`0x94e1305d`, `0xa870587f`, `0xcb91cebc`, `0xd2871f1c`, `0xefe299c9`) and one `SceThreadmgr` NID (`0x0c8a38e1`) not present in that library's 3.60 function list. Vita3K lists the latter under `SceThreadmgrCoredumpTime`, so it remains unresolved until the library identity is confirmed.

The `SceMp4` cross-reference identifies 14 APIs, including `sceMp4OpenFile`, `sceMp4GetNextUnit`, `sceMp4GetStreamInfo`, `sceMp4StartFileStreaming`, and `sceMp4CloseFile`; Vita3K currently marks these APIs unimplemented, so the names are useful for mapping but do not provide working semantics.

The `SceGxm` import set includes `sceGxmInitialize`, `sceGxmCreateContext`, `sceGxmShaderPatcherCreate`, `sceGxmBeginScene`, `sceGxmDraw`, and `sceGxmEndScene`.

The import entry table points to small ARM stubs, not the real Vita library implementations. Disassembly of a sample stub shows `mvn r0, #0; bx lr` (return `-1`), which is a loader-resolved placeholder. The Windows host must bind each import stub/NID to a native compatibility thunk; translating these placeholder instructions would not implement the API.

A Capstone-based call-site scanner was added at `tools/scan_vita_import_calls.py`. It uses the ARM exception index (`.ARM.exidx`) to recover function boundaries, honors the Thumb/ARM bit on each function start, and resolves direct branches plus common `movw/movt/blx-register` call sequences to imported stubs. The startup path already shows a call from the module initialization routine to `SceLibc!__cxa_set_dso_handle_main`. This proves the call-site scanner can recover a real imported call. The full GXM pass recovered 242 call sites across 75 of 78 imported GXM functions; the detailed caller map and first render-target parameters are documented in `docs/VITA_GXM_CALL_GRAPH.md`. The scan is conservative and does not yet resolve every function-pointer/table-based call. This is sufficient to define the first graphics-compatibility milestones, but not to implement them without analyzing argument structures, shader binaries, memory layouts, and call order.

The import library names show that the executable depends on more than rendering: app lifecycle/dialogs, networking, audio, video/audio decoding, filesystem, threads, trophies, controller, touch and motion APIs are also imported.

## Mapping plan

1. Extract and audit the actual Vita ELF image; confirm the section names and import record sizes found in this specific executable.
2. Resolve library and function NIDs against the matching Vita SDK NID database, preserving library/version context.
3. Classify imports into runtime groups: process/thread, memory, file I/O, controller/input, audio, display/GXM, networking and app lifecycle.
4. Trace the ARM call sites for the imports that gate startup, asset loading and rendering.
5. Implement Windows host services for supported APIs. Implement the GXM-facing compatibility layer against the existing D3D11 renderer only after the actual imported API surface and shader formats are known.

## Important limitations

- This tool extracts static metadata; it does not decrypt a protected SELF, emulate ARM, translate ARM instructions to x86-64, or execute the game.
- A SELF container must first be legitimately unpacked to its ELF image. This project does not include keys or bypass retail encryption.
- The Vita import descriptor parser currently decodes the standard 0x34-byte record. Short-form records are reported as undecoded rather than guessed.
- The NID CSV is an explicit input. The official Vita headers project maintains headers and NID databases, but the correct library/version match must be verified before using names.
- The existence of an import does not prove the game exercises it on the startup path.

## References

- Vita toolchain format and NID tooling: https://github.com/vitasdk/vita-toolchain
- Vita headers and NID database: https://github.com/vitasdk/vita-headers
- SceGxm public API header: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/gxm.h
- Vita module/import record overview: https://reverseengineering.wiki/index.php/Format:PS_Vita_module_info

No game executable or copyrighted game assets are added to this repository.
