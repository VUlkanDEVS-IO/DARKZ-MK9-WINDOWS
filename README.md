# DARKZ-MK9-WINDOWS

Windows port engineering for the user's existing Mortal Kombat 9 PortVerse package.

> **Build 005 is an ARMv7 execution-runtime foundation, not a playable game.**
> It adds a Dynarmic A32 JIT runtime, a 32-bit guest-memory page table, and SVC-based Vita import dispatch. The ELF loader, Vita HLE services, shader translation and game boot remain pending.

## Current engineering results

- The original \`eboot.bin\` is ELF32 little-endian ARM, \`ET_SCE_EXEC\`; its module metadata identifies \`MK9Game_Retail\`.
- The full import table contains **44 libraries, 563 imported functions and 10 variables**.
- **557 of 563 function names** are resolved through Vita headers 3.60 plus a supplemental Vita3K SceMp4 NID cross-reference. Six function names remain unresolved.
- All **78 SceGxm imports** are named; static analysis found **242 GXM call sites across 53,271 ARM/Thumb functions**.
- The GXM initialization path configures a **960×544** ABGR8 color surface with a 1024-pixel stride and S8D24 depth/stencil.
- The Windows host graphics backend is Direct3D 11; Vulkan 1.2 and Direct3D 12 are not required.

## Build 005

- Windows x64 C++20 project.
- Dynarmic A32 JIT, pinned to a specific upstream commit, for ARMv7-A and Thumb-2 guest code translated to x86-64 at runtime.
- 32-bit guest memory mapped through Dynarmic's page table.
- Import stub patching: ARM \`SVC #id; BX LR\` dispatches into registered native C++ handlers.
- Synthetic ARM JIT test verifies SVC dispatch, host return-value propagation and unhandled-import reporting.
- Direct3D 11 renderer lifecycle and bounded on-demand asset streaming remain in the project.
- GitHub Actions Windows build/test workflow uses vcpkg for Dynarmic's Boost header dependency.

## Build locally

Requirements: Windows 10/11 x64, CMake 3.25+, Visual Studio 2022 C++ Build Tools, Git and vcpkg.

\`\`\`powershell
vcpkg install --triplet x64-windows
cmake -S . -B build -A x64 -DBUILD_TESTING=ON \`
  -DCMAKE_TOOLCHAIN_FILE="$env:VCPKG_ROOT/scripts/buildsystems/vcpkg.cmake" \`
  -DVCPKG_TARGET_TRIPLET=x64-windows
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
\`\`\`

## Next work before the real game boots

1. Load the two ELF \`PT_LOAD\` segments and honor the recovered module metadata and segment-relative offsets.
2. Patch all 563 Vita import stubs and implement startup HLE services (C runtime, kernel, memory, process and thread services).
3. Recreate the Vita runtime lifecycle and thread scheduling.
4. Implement GXM context, ring buffers, surfaces and draw submission on D3D11.
5. Reverse-engineer GXP/USC shader assets and build a real shader translation path to HLSL.
6. Port audio, video, filesystem, networking, input, saves and the remaining Vita services.
7. Validate startup, menu, rendering and actual gameplay.

See [Build 005 ARM JIT runtime](docs/BUILD005_ARM_JIT_RUNTIME.md), [GXM call graph](docs/VITA_GXM_CALL_GRAPH.md), [Vita import map](docs/VITA_IMPORT_MAP_3.60.md), [Build 004 audit](docs/BUILD004_VITA_IMPORT_AUDIT.md), [Build 003 implementation notes](docs/BUILD003_IMPLEMENTATION.md), and [Build 002 technical audit](docs/BUILD002_TECHNICAL_AUDIT.md).

## Legal and technical boundary

This repository contains original engineering code and documentation only. It does not distribute game assets, firmware, keys, or third-party proprietary binaries. Use only game data and components the user is authorized to use.
