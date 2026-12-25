# PortVerse to Windows: engineering status

## Build 001 scope

Build 001 establishes a reproducible Windows x64 C++20 toolchain and a host
architecture diagnostic. It is **not** a playable Mortal Kombat executable.

## Known source-package findings

The supplied PortVerse archive contains a Linux ARM executable and Linux
runtime dependencies. The audited main executable was identified as:

- ELF32, little-endian, ARM machine (EABI hard-float)
- Dynamic loader: /lib/ld-linux-armhf.so.3
- Graphics interfaces: EGL and OpenGL ES
- Platform/runtime dependencies include SDL2, FFmpeg, OpenSSL, libstdc++
- Port-specific libraries observed: libmk-cpu-vertex.so and libmk-nextos-gl.so.0

The package metadata reportedly labels the port AArch64. This conflicts with
the inspected main executable's ELF32 ARM identity. Other package components
must be inspected independently before drawing conclusions about the complete
runtime architecture.

## Windows porting work still required

1. Inventory every executable and shared library in the archive.
2. Identify the source and license of PortVerse/NextOS components.
3. Trace the game entry point, Vita-derived compatibility layer, and asset
   loading path.
4. Map EGL/GLES rendering calls to a viable Windows backend (for example,
   ANGLE or a native renderer), based on actual API usage.
5. Replace Linux process, filesystem, threading, audio, and input assumptions.
6. Establish a legally distributable workflow that does not package copyrighted
   game data, firmware, keys, or proprietary binaries without authorization.

## Important distinction

A Windows PE executable cannot be produced by renaming a Linux ELF binary.
The current probe only reports the host toolchain's target architecture. It
does not emulate, translate, or launch the PortVerse game.
