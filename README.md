# DARKZ-MK9-WINDOWS

Windows port engineering for the Mortal Kombat 9 PortVerse package.

> **Build 001 is an engineering foundation, not a playable game build.** It
> establishes a Windows x64 C++20 build, an architecture diagnostic, and CI
> checks. No copyrighted game data or proprietary PortVerse binaries are
> included.

## Build 001

- CMake + C++20 project targeting Windows x64.
- Host architecture diagnostic: `darkz_host_probe.exe`.
- CTest architecture contract.
- GitHub Actions workflow for Windows build and tests.
- Initial PortVerse-to-Windows technical status report.

## Build locally

Requirements: Windows 10/11 x64, CMake 3.24+, and Visual Studio 2022 C++
Build Tools.

```powershell
cmake -S . -B build -A x64 -DBUILD_TESTING=ON
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
.\build\Release\darkz_host_probe.exe
```

## Porting status

See [docs/PORTING_STATUS.md](docs/PORTING_STATUS.md) for the audited Linux
binary facts, architecture discrepancy, and the remaining compatibility work.

## Legal and technical boundary

This repository contains only original engineering tools and documentation.
It does not distribute the game, game assets, firmware, keys, or third-party
proprietary binaries. A native Windows port requires authorized source/code
and a documented license path for each component.
