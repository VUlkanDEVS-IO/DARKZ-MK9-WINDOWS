# Build 005 — ARMv7 dynamic translation runtime

## Chosen execution model

The package contains no source code for the retail game engine. Rewriting tens of thousands of ARM functions by hand is not a practical first implementation. The Windows host therefore uses a **dynamic binary translation (JIT)** model:

- guest instruction set: ARMv7-A, ARM and Thumb-2;
- host: Windows x64;
- translator: Dynarmic A32, pinned to commit `a41c380246d3d9f9874f0f792d234dc0cc17c180`;
- graphics host: the existing D3D11 renderer;
- imported Vita APIs: NID-based host handlers.

This produces a native Windows executable containing a JIT runtime; it does not claim that the original ARM code has been statically recompiled into a standalone x64 object file.

## Import-stub dispatch

The audited import function pointers lead to small ARM-state placeholder stubs. A representative stub disassembles as:

```asm
mvn r0, #0
bx  lr
```

That body returns `-1`; it is not the implementation of the Vita API. The Vita loader normally resolves imports. The Windows runtime will instead patch each guest stub before execution:

```asm
svc  #import_id
bx   lr
```

Dynarmic's A32 `CallSVC` callback traps to the host dispatcher. The dispatcher invokes the registered C++ handler using the ARM AAPCS register/stack state, writes the return value to guest registers, and resumes the JIT. The immediate is a 24-bit ID, sufficient for the 563 imported functions discovered in this executable.

The implementation keeps this patching isolated in `PatchArmImportStub`; no retail executable is modified on disk.

## Guest memory model

`GuestMemory` reserves a 32-bit guest page table and maps guest pages to host backing allocations. The first implementation uses 4 KiB pages and Dynarmic's page-table fast path. It maps the two `PT_LOAD` segments from the ELF loader once that loader is added. The third `PT_SCE_VERSION` segment is metadata, not a loadable memory region.

The current guest-memory class supports:
- page-aligned region mapping with zero-filled BSS;
- little-endian 8/16/32/64-bit reads and writes;
- exclusive-write callback contracts;
- ARM import-stub patching.

## Build and test

Windows x64 CI uses vcpkg for the Boost headers required by Dynarmic, and Dynarmic's bundled fmt/mcl/robin-map/xbyak/Zydis dependencies.

The new `darkz_arm_jit_tests` test maps a synthetic ARM program, patches an import stub to `SVC #0x123`, dispatches a host handler that writes guest R0, returns through `BX LR`, and verifies that the next unregistered import is reported rather than silently ignored.

## Current boundary

Build 005 is an execution-engine foundation, not a playable game build. It does **not yet**:
- load the retail ELF into guest memory;
- apply any SCE relocations or initialize Vita TLS/process state;
- implement the 557 resolved imports;
- schedule Vita threads or emulate kernel objects;
- translate Vita GXP/USC shaders into HLSL;
- boot the game to its menu.

The next integration stage is to load the actual two `PT_LOAD` segments, honor the recovered `MK9Game_Retail` module metadata, patch all 563 import stubs, and add HLE handlers incrementally from the observed startup call graph. The first graphics target is the verified 960×544 GXM surface configuration.

## References

- Dynarmic (0BSD): https://github.com/lioncash/dynarmic
- Dynarmic A32 public interface: https://github.com/lioncash/dynarmic/tree/master/src/dynarmic/interface/A32
- Vita3K's ARMv7/Dynarmic integration reference: https://github.com/Vita3K/Vita3K/tree/master/vita3k/cpu
- Vita GXM public API: https://github.com/vitasdk/vita-headers/blob/master/include/psp2/gxm.h
