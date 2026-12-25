# Build 005 — Vita import ID patching and initial libc HLE

## Stable import IDs

The generated header `src/cpu/generated_imports.hpp` contains 563 function
imports extracted from the user's `MK9Game_Retail` module. Each entry records:

- a stable local SVC ID (1–563),
- the 16-byte import stub virtual address,
- the Vita library NID,
- the function NID,
- the library and resolved symbol name when available.

The header also contains the 10 imported-variable records. The header can be
recreated with:

```powershell
python tools/generate_import_header.py analysis/mk9_vita_import_map.json
```

## Stub patching

The original import function slots are 16 bytes apart. The sampled original
12-byte body is the unresolved placeholder sequence `mvn r0, #0; bx lr; mov r0, r0`,
followed by a 4-byte slot tail.

`PatchAuditedImports(GuestMemory&)` now patches every audited function slot to:

1. `SVC #import_id`
2. `BX LR`
3. `NOP`
4. `NOP`

This routes each Vita import through the existing Dynarmic A32 SVC callback and
the existing `ImportDispatcher`. The IDs are local runtime IDs; they are not
claimed to be Vita NIDs.

## Initial host implementations

`RegisterCoreLibcImports` registers 12 NID-verified handlers:

- `memcpy`, `memmove`, `memset`
- `strlen`, `strcmp`, `strcasecmp`, `strncpy`
- `sceClibMemcpy`, `sceClibMemset`, `sceClibMemcmp`
- `sceClibStrncasecmp`, `sceClibStrrchr`

The handlers use the guest memory abstraction, validate copy lengths, and
return results in guest R0. Unknown or unimplemented imports still cause
`UnhandledImport`; they are not silently reported as successful.

## Tests and validation

`tests/import_dispatch_tests.cpp` verifies:

- core libc/string behavior on mapped guest memory,
- overlapping `memmove`,
- registration through the exact imported library/function NIDs,
- patch encoding for all 563 function stubs, including SVC ID, BX LR and NOPs.

The test was compiled with MinGW GCC 16.2 and executed successfully on the
developer PC. For this isolated import-layer test only, a temporary minimal
Dynarmic configuration header supplied the page-table constants needed by
`GuestMemory`; this did **not** substitute for or test the Dynarmic JIT itself.

CMake configuration for the full Windows runtime also completed after supplying
Boost 1.87.0 headers. The full Dynarmic build and complete CTest run must still
be treated as separate validation gates until their results are recorded.

## Remaining runtime work

- Register the remaining Vita imports by NID and correct prototypes.
- Implement kernel/thread/mutex/semaphore/event, memory, FIOS/file I/O and
  process services.
- Resolve the 10 imported variables and bind their data addresses.
- Load the original ELF segments and relocations into `GuestMemory`.
- Patch the import stubs only after all guest segments are mapped.
- Validate a minimal module entry path before attempting game initialization.
