# Build 006 — ELF loader, C++ ABI and Vita import resolution

## Real executable load test

The loader was run on the exact local package member
`mortal-kombat-nextos/data/eboot.bin` from the user's existing
`Mortal Kombat 9 ENG (BETA).7z`. No replacement game data was used.

Observed output:

| Field | Result |
|---|---:|
| ELF type | `ET_SCE_EXEC (0xFE00)` |
| ARM machine | `EM_ARM (40)` |
| Load base | `0x81000000` |
| PT_LOAD segments mapped | 2 |
| Module info | `0x81C1DAB8` |
| Module start | `0x81003194` |
| Function import slots patched | 563 |
| SCE relocation entries | 0 |
| Imported variable slots unresolved | 10 |

The third program header is `PT_SCE_VERSION`, not `PT_SCE_RELA`.
It is intentionally not treated as a relocation table. The executable is a fixed
address `ET_SCE_EXEC` image. The loader does not pretend it is an
`ET_SCE_RELEXEC` module; segment-indexed module-info handling for that
format remains unsupported.

The real ELF was mapped successfully and every one of its 563 audited function
stubs was patched to `SVC #local_id; BX LR; NOP; NOP`. The probe
returns success for the load operation, but reports `can_start=0` because
the ten imported variable addresses have not been bound. It does **not** invoke
`module_start`.

## Loader behavior

`VitaElfLoader` validates ELF32 little-endian ARM headers and program
header ranges, maps every `PT_LOAD` segment at its fixed VA (or with an
explicit test load bias), copies file bytes, and zero-fills the memory tail (BSS).
It applies packed Sony `PT_SCE_RELA` entries in both formats:

- 12-byte long entries with one relocation;
- 8-byte short entries with packed offset and addend.

Implemented relocation codes are `R_ARM_NONE`, `R_ARM_V4BX`,
`R_ARM_ABS32`, `R_ARM_TARGET1`,
`R_ARM_REL32`, `R_ARM_TARGET2` and
`R_ARM_PREL31`. Unsupported codes and long entries containing a
secondary relocation fail explicitly rather than being silently misapplied.
Failed segment mapping and relocation paths roll back mapped regions.

Function imports are patched after segments and relocations are ready. Variable
imports are resolved separately through a caller-supplied NID resolver; unresolved
entries are reported by library/function NID and prevent `can_start`.

## C++ ABI HLE

Implemented and registered against the exact Vita NIDs present in MK9:

- `__cxa_guard_acquire` and `__cxa_guard_release`;
- `__cxa_guard_abort` registration when the module imports it (MK9 does not);
- `__cxa_atexit` and `__aeabi_atexit` destructor records;
- `__cxa_set_dso_handle_main`.

Guard state is stored in guest memory using the Itanium ABI low bits. The
destructor registration queue preserves function/object/DSO tuples. Running
guest destructors at finalization, thread-safe guard waiting, and TLS teardown
are not implemented yet.

## Kernel HLE and import catalog

The initial deterministic kernel HLE implements `sceKernelGetThreadId`
for the synthetic main thread and the imported process-time functions. It does
not claim to implement guest thread scheduling, mutexes, semaphores, condition
variables, or event flags.

The generated registry resolves kernel imports by library/function NID and
catalogs all 78 `SceGxm` imports with names and operation groups
(initialization/context, shader/program, surfaces, scene/draw, pipeline state,
texture, memory mapping and synchronization). The catalog is a dispatch map,
not a completed graphics implementation: D3D11 GXM handlers, USC/GXP shader
translation, render-target compatibility and GPU synchronization remain work.

## Imported variables still blocking startup

Six libc variables have names resolved from the Vita 3.60 database:
`_Touptab`, `_Ctype`, `_Stdout`, `_Stdin`, `_Tolotab`, `_Stderr`.
Four libstdc++ variables are RTTI/vtable or ABI objects:
`_ZTVN10__cxxabiv120__si_class_type_infoE`, `_ZTVN10__cxxabiv121__vmi_class_type_infoE`, `_ZSt7nothrow`, `_ZTVN10__cxxabiv117__class_type_infoE`.
Their names are identified, but the guest-side object layouts and function
targets have not been implemented. They are deliberately left unresolved.

## Tests

The Windows MinGW build compiled the Dynarmic runtime and the probe. Five CTest
contracts pass, including synthetic ELF loading, long/short SCE relocations,
BSS zero-fill, module-info/module-start translation, C++ ABI guards/destructor
registration, kernel import resolution, and the 78-entry GXM catalog.

A passing synthetic loader test and a successful mapping of the real executable
are not equivalent to successful game startup. The next gate is a valid guest
runtime for the ten variable imports and the kernel/thread services required by
the module's startup path, followed by the first controlled `module_start` call.
