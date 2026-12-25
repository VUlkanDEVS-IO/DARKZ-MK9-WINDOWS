# Build 002 — PortVerse/Vita Windows technical audit

## Scope and preservation rule

This work targets only the user's existing `Mortal Kombat 9 ENG (BETA).7z` package. Do not download, substitute, or mix another game release. Keep the original game data as the source of truth; all experiments happen in a separate audit/build directory.

Archive measured on the user's PC:
- Compressed archive: 2,831,630,088 bytes (~2.83 GB).
- 7-Zip reports 3,439,453,103 bytes across 5,898 files and 38 folders when unpacked.
- This is the current package size, not the game's RAM requirement.

## Confirmed binary layout

### Vita game payload

`mortal-kombat-nextos/data/eboot.bin`:
- 14,340,714 bytes.
- ELF32, little-endian, ARM machine (e_machine 40), type 0xFE00.
- Contains Vita-specific `SceGxm` references and Unreal Engine shader/class strings.
- This is a PS Vita/SCE-format ARM executable, not a Windows PE and not a Linux ARM executable.

### NextOS/Linux host

`mortal-kombat-nextos/bin/mortal-kombat-nextos`:
- 3,457,232 bytes.
- ELF32 ARM hard-float Linux PIE.
- The prior dynamic dependency audit found Linux ARM dependencies including SDL2, FFmpeg 63/61, EGL, GLESv2, OpenSSL 3, glibc, plus the custom NextOS libraries.
- It cannot run as a Windows process and cannot be converted by renaming or wrapping it in a .exe.

### Graphics and CPU support libraries

- `lib/libmk-nextos-gl.so.0` is ELF32 ARM. Its exported/string-visible API includes legacy OpenGL calls such as `glBegin/glEnd`, matrix stack operations, immediate-mode vertex/color/texture calls, and a GLES2 shader/VBO implementation. This is a compatibility shim, not a Windows renderer.
- `lib/libmk-cpu-vertex.so` is ELF32 ARM and contains generated C++ shader/vertex routines and a registry of required CPU-vertex variants. It is not reusable as a Windows DLL; its behavior/source interface must be reconstructed or reimplemented.
- The package includes shader metadata (`shaders/index.json`, `shaders/manifest.json`) and per-shader files. Preserve these until each required shader and variant is mapped.
- R36S-only pieces include Mali-G31 driver binaries, ARM32 Linux libraries, and a launcher configured for Linux device nodes, governors, GLES2/Mali quirks and RK3326-specific behavior. These must not be loaded by the Windows build.

### Metadata inconsistency

- `nxport.json` labels the port `aarch64`.
- `port.json` says the payload is ARMHF 32-bit/GLES2/Mali-G31, but also labels its architecture as aarch64 and minimum glibc 2.44.
- `port.json` currently records `source: Unknown` and `status: Broken`.
- The actual inspected game host and custom .so files are ELF32 ARM. Treat metadata as unreliable until all executables and runtime components are audited.

## User PC graphics target

The connected PC reports:
- Windows 10 Pro x64.
- Intel HD Graphics 4600, driver 20.19.15.4531.
- 16 GB system RAM.

Intel's API table lists HD Graphics 4600 as DirectX 11.1, OpenGL 4.3 and Vulkan N/A. Therefore Vulkan 1.2 and a D3D12/Shader Model 6-only renderer are not viable requirements for this PC.

Recommended Windows graphics target:
1. Primary backend: Direct3D 11, feature level 11_0.
2. Compatibility path: OpenGL 3.3/4.3 if required for initial parity testing.
3. If the engine-facing API must remain GLES2, evaluate ANGLE backed by D3D11; do not ship the Mali/Linux GLES shim.
4. Keep the renderer modular so later GPUs can use a newer backend without breaking the HD4600 fallback.

The original Vita renderer uses SceGxm concepts; the current NextOS layer exposes a legacy GL-like interface over GLES2. A Windows port must map the actual calls, shaders, texture formats, depth/stencil behavior, render targets, and presentation semantics. Merely swapping a DLL name is not enough.

## Native Windows recompilation path

The archive contains the Vita executable and a Linux ARM compatibility host, but no corresponding complete Windows source tree was found in the inspected package. A true native x64 build therefore needs these stages:

1. Finish inventory of all launchers, imports, Vita modules, shader files and asset dependencies.
2. Establish whether the Vita executable/modules are encrypted, relocatable, and statically translatable; map imports and NIDs to the services the NextOS host currently supplies.
3. Obtain/derive the exact CPU-side implementation contract. The Linux ARM host is a reference binary only unless its source and license are supplied.
4. Build a Windows x64 host/runtime and replace Linux-specific process, filesystem, threading, input, audio, video and memory interfaces.
5. Implement a Windows graphics backend, starting with D3D11 on HD4600; port/translate the shader set and preserve the CPU-vertex fallback where required.
6. Reuse the existing game assets in place. Build a manifest-driven asset loader with streaming, bounded texture/audio/video caches and no full-game preloading.
7. Validate boot, menus, character selection, training/fights, story cinematics, audio, saves and controller input against the same supplied data.

A Vita-to-x64 static recompiler is only one component: it does not automatically implement SceGxm, Vita system imports, memory semantics, shader translation, or the game-specific runtime. If a complete native recompile proves infeasible, Vita3K can be evaluated as a separate Windows execution route using the same Vita data, but that would be emulation rather than a native recompilation and must not be represented as the requested native port.

## Lightweight target

Keep the Windows runtime separate from the original data. Exclude R36S Mali drivers, ARM32 Linux libraries, Linux launch scripts and unused NextOS runtime pieces from the Windows package only after dependency tracing confirms they are not game data. Preserve all original assets and shader inputs.

For a 2 GB RAM budget, use 64-bit process architecture with streaming, lazy asset loading, capped caches, lower-resolution render targets and asynchronous media decode. Do not equate the 2.83 GB compressed archive or 3.44 GB unpacked package with RAM usage. The exact 2 GB budget (RAM ceiling vs installer size) still needs user confirmation.

## Current status

- Hardware and package metadata audited.
- Vita executable and host executable formats confirmed.
- Graphics API direction selected for the user's HD4600: D3D11 first, not Vulkan.
- No native Windows game executable exists yet.
- No claim of successful boot/gameplay or completed recompilation is made.
