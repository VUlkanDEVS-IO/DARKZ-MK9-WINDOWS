# Build 004 — Vita executable and import mapping

## What this stage establishes

The audited `mortal-kombat-nextos/data/eboot.bin` was previously identified as a 32-bit little-endian ARM Vita executable (ELF machine 40, `e_type=0xFE00`, `ET_SCE_EXEC`). It is not a Windows PE and it is not the Linux ARM launcher found elsewhere in the package.

Vita executables add SCE-specific module metadata and import/export tables to the ELF format. Imported functions are identified by 32-bit NIDs grouped by library; the import records point to NID arrays and function stub tables. A NID is an identifier, not a readable function name.

## New tool

`tools/vita_elf_audit.py` is a dependency-free, read-only Python ELF32 auditor. It reports:

- ELF identity, entry point, program headers and named sections;
- Vita import descriptors found in `.sceLib.stub` section variants;
- imported library NIDs/names, function NIDs and corresponding stub virtual addresses;
- imported variable NIDs/entry addresses;
- optional function-name resolution from a caller-supplied CSV.

Run:

```powershell
python tools/vita_elf_audit.py path\to\eboot.bin -o vita-elf-audit.json
```

Optional CSV schema:

```csv
library_nid,function_nid,function_name
0x12345678,0x87654321,exampleFunction
```

Then pass `--nid-csv vita-nids.csv`. The tool deliberately does not invent names when a NID is absent from the supplied database.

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
