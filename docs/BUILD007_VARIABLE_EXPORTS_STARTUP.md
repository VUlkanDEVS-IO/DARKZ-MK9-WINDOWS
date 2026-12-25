# Build 007 — Vita data exports and controlled MK9 startup

## Real package modules

The local package already contains these PS Vita modules:

- `data/sce_module/libc.suprx`
- `data/sce_module/libfios2.suprx`
- `data/sce_module/libult.suprx`

No replacement game or system-module download was used. `libc.suprx` is an ELF32 ARM `ET_SCE_RELEXEC` module with two `PT_LOAD` segments and SCE relocation segments.

## Relocatable module loader

`VitaElfLoader` now accepts both fixed-address `ET_SCE_EXEC` and relocatable
`ET_SCE_RELEXEC` modules. The load bias is signed, so a module whose preferred
address is `0x81000000` can be placed at `0x71000000` without wrapping arithmetic.
The loader decodes the segment-indexed module-info offsets, parses SCE export tables,
and exposes exported variable NIDs and guest addresses.

SCE relocation support now includes `R_ARM_THM_MOVW_ABS_NC` and
`R_ARM_THM_MOVT_ABS` in addition to the previously supported absolute and
relative data relocations. A synthetic `ET_SCE_RELEXEC` test verifies signed rebasing,
export-table pointer relocation, variable NID/address extraction, and the complete
Thumb MOVW/MOVT immediate pair.

## Real `libc.suprx` export results

The local Windows probe loaded the original `libc.suprx` at
`0x71000000` and applied **6,055 SCE relocations**. It parsed 589 exported
variables across the module's export tables. The ten variable NIDs required by
`MK9Game_Retail` were found in the actual exports:

| Imported symbol | Provider address |
|---|---:|
| `_Touptab` | `0x71035AF4` |
| `_Ctype` | `0x71034FC8` |
| `_Stdout` | `0x7103D4B0` |
| `_Stdin` | `0x7103D3B0` |
| `_Tolotab` | `0x710358EC` |
| `_Stderr` | `0x7103D5B0` |
| `_ZTVN10__cxxabiv120__si_class_type_infoE` | `0x7103BF80` |
| `_ZTVN10__cxxabiv121__vmi_class_type_infoE` | `0x7103BF90` |
| `_ZSt7nothrow` | `0x7103F038` |
| `_ZTVN10__cxxabiv117__class_type_infoE` | `0x7103BF70` |

All ten provider addresses are inside mapped guest memory. The game loader then
resolved and wrote all ten variable import slots, and patched all 563 audited
function import stubs. `game_can_start=1` here means loader preconditions passed;
it does not mean all kernel services or dependencies are initialized.

## First controlled `module_start` call

The probe enters the actual `MK9Game_Retail` entry at `0x81003194` in Thumb
state, with a separate guest stack, null startup arguments, and a return sentinel.
The first missing HLE call was `SceThreadmgr::sceKernelDelayThread`
(NID `0x4B675D05`); a bounded single-thread delay handler was added and tested.

After that handler was registered, the guest ran for a **100,000,000 tick budget**
without another unhandled import. It did not return from `module_start`. The
last observed state was:

| Field | Value |
|---|---:|
| Stop reason | `budget_exhausted` |
| PC | `0x81409ABA` |
| R0 | `0x00000000` |
| Startup word | `0x81D8D650 = 0` |

Disassembly confirms this code repeatedly checks the startup word and calls
`sceKernelDelayThread(100)` before checking again. The exact producer of that
word is not yet identified. The game has entered its real startup routine, but
the routine is waiting for an initialization/lifecycle dependency that this
runtime has not supplied. This is a controlled, reproducible stop—not a
successful game boot.

## Validation

The local Windows build passes all five CTest contracts. The loader contract now
also covers synthetic `ET_SCE_RELEXEC` loading, signed load bias, exported
variable resolution, SCE pointer relocations, and Thumb MOVW/MOVT patching.
The local real-module probe independently confirms the ten exact imports.

## Next engineering gate

1. Load and initialize `libfios2.suprx` and `libult.suprx` in dependency order.
2. Parse and resolve their import/export tables, including the `SceLibcParam` variable
   imported by `libc.suprx`.
3. Implement the thread/fiber and synchronization lifecycle needed to produce
   the `0x81D8D650` startup state; trace the exact writer before adding a
   synthetic shortcut.
4. Re-run the same bounded `module_start` probe and continue from the next
   observed import or synchronization boundary.
5. Only after startup returns should GXM context creation, USSE shader translation,
   D3D11 rendering, audio, input, and gameplay be treated as runtime milestones.
