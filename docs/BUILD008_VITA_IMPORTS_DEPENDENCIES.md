# Build 008 — Vita import tables and dependency inventory

## Implemented locally

- VitaElfLoader now parses function and variable export records from SCE export tables.
- Added typed records for exported functions, imported functions and imported variables, preserving library NID and symbol NID.
- Added a function-resolution callback mapping (library_nid, function_nid) to a registered host dispatcher ID.
- Import-table parsing validates descriptor size, version range, array bounds, mapped stub/slot ranges and unknown/TLS import counts. Current implementation supports the observed 0x34-byte descriptor format and deliberately rejects the newer 0x24-byte format rather than misreading it.
- Real MK9 package descriptors contain version fields 1, 2 and 5. The parser initially rejected versions 2/5; this was corrected to accept observed values 1–5. A synthetic regression fixture now includes versions 1, 2 and 5.
- The local Windows build succeeds and all five CTest contracts pass after the parser and regression-test changes.

## Real package inventory

The three original modules were inspected directly from the user's local package:

| Module | Export records (functions + variables) | Import symbols |
|---|---:|---:|
| libc.suprx | 1,438 | 43 |
| libult.suprx | 56 | 23 |
| libfios2.suprx | 153 | 80 |

- libc.suprx imports 11 Fios2 functions that are exported by libfios2.suprx, confirming a real inter-module dependency.
- libc.suprx also imports SceLibKernel, SceIofilemgr, SceProcessmgr, SceSysmem, SceThreadmgr and one SceLibcParam variable.
- libult.suprx imports SceFiber, SceLibKernel, SceThreadmgr and SceUlobjDbg.
- libfios2.suprx imports kernel, file-I/O, thread, RTC, debug and Fios2-kernel services. Those are external platform dependencies, not supplied by these three modules.
- This inventory shows why simply loading libc.suprx first is insufficient: the module set has a dependency cycle through Fios2, and the remaining Vita OS imports need HLE implementations.

## Verification and current limit

The local command:

    cmake --build build-local --config Release --parallel 4
    ctest --test-dir build-local -C Release --output-on-failure

passes all five tests.

The real MK9 probe was rerun after the parser correction:

- libc_loaded=1, 6,055 relocations, 589 exported variables.
- game_loaded=1, game_can_start=1.
- Ten of ten imported variable slots resolved; all 563 audited function stubs patched.
- The real game module_start enters Thumb code at 0x81003194, but still consumes the 100,000,000-tick budget in the polling loop around 0x81D8D650; the word remains zero.
- libc.suprx itself has not yet had its module_start executed. Its external imports and the module dependency cycle must be resolved first.

This is an import-loader milestone, not a playable MK9 build. No MK9.exe release is produced by this change.

## Next engineering steps

1. Implement a module registry keyed by library NID and symbol NID, preserving provider addresses and import slots.
2. Add interworking-safe guest-to-guest import trampolines (ARM/Thumb) so one loaded PRX can call exports in another loaded PRX.
3. Add the minimum kernel, thread, memory, I/O and Fios2 HLE needed to initialize the module graph without fake-success returns.
4. Resolve the real SceLibcParam data structure and execute libc.suprx module_start with a bounded trace.
5. Re-run the game module_start probe and trace the writer/initializer of 0x81D8D650.
6. Only after startup reaches a stable state, integrate the Vita graphics path with the D3D11 host renderer.

## References

- VitaSDK ELF specification, import/export table layout and stub behavior: https://github.com/vitasdk/vita-toolchain/blob/master/doc/specifications.pdf
- The specification documents the 0x34-byte import descriptor and separately identifies the newer 0x24-byte format; the parser intentionally does not reinterpret the latter.
