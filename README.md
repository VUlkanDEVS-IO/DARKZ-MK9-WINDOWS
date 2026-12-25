# DARKZ-MK9-WINDOWS

Windows port engineering for the user's existing Mortal Kombat 9 PortVerse package.

> **Build 003 is a Windows platform-adaptation foundation, not a playable game.**
> It adds a Direct3D 11 renderer lifecycle and bounded on-demand asset streaming.
> Vita CPU translation, system imports, full graphics translation and game boot
> are still pending.

## Build 003

- Windows x64 C++20 project.
- Direct3D 11 renderer: hardware device, feature-level fallback, swap chain,
  resize, clear and present.
- WARP fallback for diagnostics on systems without a usable hardware device.
- Asset range streaming from the original data directory; no full-archive preload.
- Path traversal and out-of-range read checks.
- Automated architecture and asset-streaming tests.
- GitHub Actions Windows build/test workflow.

## Target and size goals

The primary graphics target is Direct3D 11, suitable for the user's Intel HD
Graphics 4600. Vulkan 1.2 and Direct3D 12 are not required.

The complete Windows distribution must remain at or below **4 GB**, with a
smaller result preferred. The current supplied archive remains the only game
data source; no alternate release is downloaded or mixed in. Linux/R36S-only
runtime components may be excluded only after proving they are not game data
or required compatibility inputs.

## Build locally

Requirements: Windows 10/11 x64, CMake 3.24+, and Visual Studio 2022 C++ Build
Tools.

```powershell
cmake -S . -B build -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

## Remaining work before the real game boots

- Translate/recompile the Vita ARM game code for Windows x64.
- Resolve Vita imports/NIDs and implement the required system services.
- Translate SceGxm commands, shaders, textures and render targets to D3D11.
- Rebuild the CPU vertex/shader routines.
- Port input, audio, video, filesystem, threading and save services.
- Integrate the supplied game data and validate actual gameplay.

See [Build 003 implementation notes](docs/BUILD003_IMPLEMENTATION.md) and
[the technical audit](docs/BUILD002_TECHNICAL_AUDIT.md).

## Legal and technical boundary

This repository contains original engineering code and documentation only.
It does not distribute game assets, firmware, keys, or third-party proprietary
binaries. Use only game data and components the user is authorized to use.
