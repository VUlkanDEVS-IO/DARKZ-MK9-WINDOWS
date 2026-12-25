# Build 003 — Windows platform adaptation foundation

Build 003 adds real Windows-side platform code, not a claim that the Vita game has already been recompiled.

## Implemented

- A renderer interface with a Windows Direct3D 11 implementation.
- D3D11 hardware device creation with feature levels 11_0, 10_1 and 10_0; WARP fallback for diagnostics.
- Window swap chain, back-buffer render target, resize, clear and present lifecycle.
- A portable asset range reader that streams only requested byte ranges from the original data directory.
- Asset path traversal protection and range-bound validation.
- Automated tests for the asset streaming contract.
- Windows x64 remains the only supported build architecture.

## Target hardware

The user's Intel HD Graphics 4600 supports Direct3D 11.1. The D3D11 path deliberately avoids requiring Vulkan 1.2 or Direct3D 12. Feature level 11_0 is the preferred target; lower levels are included as a compatibility fallback.

## Not yet implemented

The following work is still required before the actual game can boot:
- Vita ARM instruction translation/recompilation and import/NID resolution.
- SceGxm command, shader, texture and render-target translation into the D3D11 renderer.
- Reimplementation of the NextOS/Linux host services (filesystem, threading, input, audio, video, memory and process lifecycle).
- Porting/rebuilding the CPU vertex shader routines.
- Mapping all game asset formats and scene loading to the streaming interface.
- End-to-end validation with the user's supplied game data.

The existing archive remains the only game-data source. No alternate release or copyrighted game data is added to this repository. Build 003's D3D11 renderer is a platform foundation and does not yet render Mortal Kombat gameplay.
