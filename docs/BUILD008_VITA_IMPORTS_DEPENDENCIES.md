# Build 008 - Vita module registry and kernel runtime

## Implemented

- \`VitaModuleRegistry\` indexes exported functions and variables by the 64-bit pair \`(library_nid, symbol_nid)\`.
- The registry links imports against exports from all loaded PRXs, then against native HLE handlers registered by NID. Import stubs are patched only after a target is known.
- Guest-to-guest calls use the ARM import SVC bridge. The dispatcher switches the guest PC and CPSR T bit from the export address, preserving ARM/Thumb interworking instead of treating a Thumb function as ARM code.
- The ELF loader parses the observed 0x34-byte Vita import descriptor versions 1, 2 and 5, records imported functions/variables and validates table bounds. The newer 0x24-byte format remains explicitly unsupported.
- \`VitaKernelRuntime\` now provides bounded guest memory blocks, TLS slots, thread create/start/exit/delete, delay/yield and time services, lightweight mutexes/conditions, event flags, semaphores, module-info lookup, and file open/read/write/seek/stat/close under a canonicalized asset root.
- Platform compatibility includes explicit offline network/NP lifecycle, neutral motion/touch state and dialog shims. Unsupported online services are not represented as live PSN/network functionality.
- Added an initial GXM HLE surface for import registration/state handling; this is not yet a complete GXM renderer or a proven D3D11 frame path.
- Added \`darkz_vita_runtime_probe.exe\`, which loads the original game and PRX modules, links exports/imports, executes bounded module-start probes and prints the remaining unresolved imports/state.

## Local verification

On the Windows development machine:

    cmake -S . -B build-local -DBUILD_TESTING=ON
    cmake --build build-local --config Release --parallel 4
    ctest --test-dir build-local -C Release --output-on-failure

Result: **7/7 tests passed**.

The seven contracts cover architecture, asset streaming, ARM JIT/import dispatch, Vita import HLE, ELF loader/ABI, NID module registry and kernel/memory/file/thread services.

## Real package probe

The original local \`eboot.bin\`, \`libc.suprx\`, \`libfios2.suprx\` and \`libult.suprx\` were loaded. The probe links all four module export tables before resolving imports.

Observed import resolution:

| Module | Functions resolved | Functions unresolved | Variables resolved |
|---|---:|---:|---:|
| \`libfios2.suprx\` | 31 | 49 | 0 |
| \`libult.suprx\` | 9 | 14 | 0 |
| \`libc.suprx\` | 42 | 0 | 1 |
| \`eboot.bin\` (MK9) | 251 | 312 | 10 |

- \`libc_can_start=1\`; its Thumb \`module_start\` at \`0x710005E4\` was entered. The bounded run ended through the thread-exit path at \`0x7102DC28\` and emitted \`openStdio : failed\`. This is not counted as a clean libc initialization.
- \`game_can_start=0\`: the game still has 312 unresolved function imports. Its Thumb \`module_start\` at \`0x81003194\` was entered for the bounded probe.
- The MK9 probe stopped on its tick budget at \`PC=0x814092BC\`, with \`R0=0xD\`. The startup-state word at \`0x81D8D650\` now contains \`0x81F4C7A8\`; the previous zero-only wait diagnosis is therefore no longer sufficient. The next trace must follow the object/pointer and identify the actual producer/consumer.
- Fios2 and Ult still have unresolved external Vita OS imports. Their complete initialization and dependency lifecycle are not yet proven.

## GitHub Actions output

The Windows x64 workflow now installs the Boost \`variant\` and \`icl\` modules required by the pinned Dynarmic revision, runs CTest, and uploads the Build 008 engineering executables/tests as \`darkz-mk9-build008-windows-x64\`.

**Important:** \`darkz_vita_runtime_probe.exe\` and the other \`.exe\` files in this artifact are engineering probes/tests, not a playable Mortal Kombat 9 game executable. No game video, playable menu or gameplay has been validated yet. The Windows D3D11 host backend is not yet connected to a complete Vita GXM/GXP rendering pipeline.

## Next work

1. Trace and fix \`openStdio\`/app0 file setup for the libc initialization path.
2. Resolve the remaining Fios2 and Ult imports with correct semantics; implement missing external Vita kernel/thread services rather than fake-success stubs.
3. Trace the object referenced by \`0x81D8D650\` and identify the real startup synchronization/initializer.
4. Reduce the game's 312 unresolved function imports, prioritizing startup, memory, threading, Fios2 and GXM.
5. Complete GXM command/context/surface and GXP shader translation to HLSL, then connect it to D3D11.
6. Integrate audio, controller input, window lifecycle and game asset mounting; validate a rendered frame before attempting gameplay.
