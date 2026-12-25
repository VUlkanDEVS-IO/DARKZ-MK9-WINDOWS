# DARKZ-MK9-WINDOWS

Windows port engineering for the user's existing Mortal Kombat 9 PortVerse package.

> **Build 007 reaches the real MK9 `module_start`, but is not a playable game yet.**
> All ten imported variables are resolved from the original `libc.suprx` exports. The bounded Thumb-state startup probe enters the game's real entry point, then waits on an unresolved runtime initialization state at `0x81D8D650`.

## Current engineering results

- The original `eboot.bin` is ELF32 little-endian ARM, `ET_SCE_EXEC`; its module metadata identifies `MK9Game_Retail`.
- The full import table contains **44 libraries, 563 imported functions and 10 variables**.
- **557 of 563 function names** are resolved through Vita headers 3.60 plus a supplemental Vita3K SceMp4 NID cross-reference. Six function names remain unresolved.
- All **78 SceGxm imports** are named; static analysis found **242 GXM call sites across 53,271 ARM/Thumb functions**.
- The GXM initialization path configures a **960×544** ABGR8 color surface with a 1024-pixel stride and S8D24 depth/stencil.
- The Windows host graphics backend is Direct3D 11; Vulkan 1.2 and Direct3D 12 are not required.

## Build 008 - Vita import tables and dependency inventory

- Parses SCE function/variable exports and 0x34-byte function/variable import descriptors; validates observed descriptor versions 1, 2 and 5, table bounds and unresolved imports.
- Audited original module dependencies: libc.suprx (43 imports), libult.suprx (23), libfios2.suprx (80). libc imports 11 Fios2 exports from libfios2; the remaining modules depend on external Vita OS services.
- Five local CTest contracts pass after adding a regression fixture for import descriptor versions 1/2/5.
- The real MK9 boot probe still reaches the game's Thumb module_start and waits on 0x81D8D650. libc.suprx module_start has not yet been executed; this is not a playable build and no MK9.exe release is produced yet.

See [Build 008 Vita imports and dependency inventory](docs/BUILD008_VITA_IMPORTS_DEPENDENCIES.md).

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

1. Load and initialize the packaged `libfios2.suprx` and `libult.suprx` dependencies.
2. Resolve the imports of those modules and `SceLibcParam` used by `libc.suprx`.
3. Identify and implement the thread/fiber/synchronization producer of `0x81D8D650`, then resume `module_start`.
4. Implement GXM context, ring buffers, surfaces and draw submission on D3D11.
5. Reverse-engineer GXP/USC shader assets and build a real shader translation path to HLSL.
6. Port audio, video, filesystem, networking, input, saves and the remaining Vita services.
7. Validate startup, menu, rendering and actual gameplay.

See [Build 007 variable exports and startup trace](docs/BUILD007_VARIABLE_EXPORTS_STARTUP.md), [Build 006 ELF loader and ABI](docs/BUILD006_ELF_LOADER_ABI.md), [Build 005 ARM JIT runtime](docs/BUILD005_ARM_JIT_RUNTIME.md), [GXM call graph](docs/VITA_GXM_CALL_GRAPH.md), [Vita import map](docs/VITA_IMPORT_MAP_3.60.md), [Build 004 audit](docs/BUILD004_VITA_IMPORT_AUDIT.md), [Build 003 implementation notes](docs/BUILD003_IMPLEMENTATION.md), and [Build 002 technical audit](docs/BUILD002_TECHNICAL_AUDIT.md).

## Legal and technical boundary

This repository contains original engineering code and documentation only. It does not distribute game assets, firmware, keys, or third-party proprietary binaries. Use only game data and components the user is authorized to use.
