# DARKZ-MK9-WINDOWS

Windows port engineering for the user's existing Mortal Kombat 9 PortVerse package.

> **Build 008 is a Windows x64 Vita runtime engineering milestone, not a playable MK9 release.**
> Seven local tests pass. The runtime loads the original game/PRX modules and executes bounded libc/MK9 startup probes, but MK9 still has unresolved imports and no validated rendered frame.

## Current engineering results

- The original `eboot.bin` is ELF32 little-endian ARM, `ET_SCE_EXEC`; its module metadata identifies `MK9Game_Retail`.
- The full import table contains **44 libraries, 563 imported functions and 10 variables**.
- **557 of 563 function names** are resolved through Vita headers 3.60 plus a supplemental Vita3K SceMp4 NID cross-reference. Six function names remain unresolved.
- All **78 SceGxm imports** are named; static analysis found **242 GXM call sites across 53,271 ARM/Thumb functions**.
- The GXM initialization path configures a **960×544** ABGR8 color surface with a 1024-pixel stride and S8D24 depth/stencil.
- The Windows host graphics backend is Direct3D 11; Vulkan 1.2 and Direct3D 12 are not required.

## Build 008 - Vita module registry and kernel runtime

- Module exports are indexed by (library_nid, symbol_nid) and imports are linked against loaded PRXs or native HLE handlers.
- Guest function calls pass through the ARM SVC dispatcher, which updates PC and CPSR T state to support ARM/Thumb interworking.
- Kernel HLE now covers memory blocks/TLS, thread lifecycle and delay, lightweight mutexes/conditions, event flags, semaphores, module-info lookup and bounded file I/O/stat operations.
- Added offline platform shims and an initial GXM HLE registration/state layer; this is not a complete GXM renderer.
- Local Windows build and all **7/7 CTest contracts** pass.
- Real package probe: libc resolves 42 functions and one variable with no unresolved imports; Fios2 resolves 31/80, Ult 9/23, and MK9 251 functions plus all ten variables. MK9 still has **312 unresolved function imports**.
- libc module_start was entered but emitted "openStdio : failed" and ended through the thread-exit path. MK9 module_start was entered but exhausted its tick budget at 0x814092BC. No successful game boot or rendered frame has been verified.
- GitHub Actions packages engineering probes and tests as darkz-mk9-build008-windows-x64; it does not package a playable MK9 executable.

See [Build 008 Vita module registry and kernel runtime](docs/BUILD008_VITA_IMPORTS_DEPENDENCIES.md).

## Build 007

- The loader now supports `ET_SCE_RELEXEC`, signed load bias, SCE export-table parsing, and ARM Thumb MOVW/MOVT relocations.
- Loaded the original local `libc.suprx` at `0x71000000`; applied 6,055 relocations and parsed 589 exported variables.
- Resolved all ten `MK9Game_Retail` variable imports from real `SceLibc` / `SceLibstdcxx` exports; no placeholder data objects.
- Added `sceKernelDelayThread` HLE and a bounded Thumb-state `module_start` probe.
- The real `module_start` entered and ran for 100,000,000 guest ticks, then stopped in a polling loop on `0x81D8D650` (still zero). No unhandled import remained after the delay-thread handler, but startup has not returned and the game is not booting yet.
- Five local CTest contracts pass, including synthetic relocatable-module exports and Thumb relocation coverage.

## Build 006

- `VitaElfLoader` maps the real fixed-address `ET_SCE_EXEC` segments, zeroes BSS, handles supported packed SCE relocations, and validates module metadata.
- Real local `eboot.bin` probe: two segments mapped at `0x81000000`, module info `0x81C1DAB8`, module start `0x81003194`, 563 function stubs patched, zero relocation entries, ten variable imports unresolved.
- C++ ABI HLE: guard acquire/release, optional abort, `__cxa_atexit`, `__aeabi_atexit`, and DSO handle registration.
- Initial kernel HLE: synthetic main-thread ID and process-time calls; full scheduler and synchronization services remain pending.
- NID resolver/catalog: all 78 GXM imports are named and grouped for the future D3D11 backend; this is not yet a renderer implementation.
- Five local CTest contracts pass on Windows.

## Build 005

- Windows x64 C++20 project.
- Dynarmic A32 JIT, pinned to a specific upstream commit, for ARMv7-A and Thumb-2 guest code translated to x86-64 at runtime.
- 32-bit guest memory mapped through Dynarmic's page table.
- Import stub patching: ARM `SVC #id; BX LR` dispatches into registered native C++ handlers.
- Synthetic ARM JIT test verifies SVC dispatch, host return-value propagation and unhandled-import reporting.
- Direct3D 11 renderer lifecycle and bounded on-demand asset streaming remain in the project.
- GitHub Actions Windows build/test workflow uses vcpkg for Dynarmic's Boost header dependency.

## Build locally

Requirements: Windows 10/11 x64, CMake 3.25+, Visual Studio 2022 C++ Build Tools, Git and vcpkg.

```powershell
vcpkg install --triplet x64-windows
cmake -S . -B build -A x64 -DBUILD_TESTING=ON `
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" `
  -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Next work before the real game boots

1. Fix openStdio and app0 asset-root setup so libc startup can initialize cleanly.
2. Resolve the remaining Fios2/Ult imports with correct kernel, thread, memory and file-service semantics.
3. Trace the object currently referenced by 0x81D8D650 and identify the real startup synchronization producer/consumer.
4. Reduce the 312 unresolved MK9 function imports, prioritizing startup, memory, threading, Fios2 and GXM.
5. Complete GXM command/context/surface handling and GXP shader translation to HLSL, then connect it to D3D11.
6. Integrate audio, controller input, window lifecycle and asset mounting; validate a rendered frame before gameplay.

See [Build 007 variable exports and startup trace](docs/BUILD007_VARIABLE_EXPORTS_STARTUP.md), [Build 006 ELF loader and ABI](docs/BUILD006_ELF_LOADER_ABI.md), [Build 005 ARM JIT runtime](docs/BUILD005_ARM_JIT_RUNTIME.md), [GXM call graph](docs/VITA_GXM_CALL_GRAPH.md), [Vita import map](docs/VITA_IMPORT_MAP_3.60.md), [Build 004 audit](docs/BUILD004_VITA_IMPORT_AUDIT.md), [Build 003 implementation notes](docs/BUILD003_IMPLEMENTATION.md), and [Build 002 technical audit](docs/BUILD002_TECHNICAL_AUDIT.md).

## Legal and technical boundary

This repository contains original engineering code and documentation only. It does not distribute game assets, firmware, keys, or third-party proprietary binaries. Use only game data and components the user is authorized to use.
