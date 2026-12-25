# Build 004 — ARM/Thumb code inventory and Vita import cross-references

## Reproducible tooling

Two dependency-light analysis tools are now in the repository:

- `tools/vita_import_audit.py`: parses the sectionless Vita ELF, finds the
  `module_info` export, decodes the module-info record, imports, function NIDs,
  function stub addresses, and variable imports.
- `tools/vita_code_inventory.py`: uses Capstone to decode function ranges from
  ARM EXIDX and cross-reference direct BL/BLX calls to imported Vita stubs.

Run from the repository root:

```powershell
python tools/vita_import_audit.py path\to\eboot.bin -o imports.json
python -m pip install capstone
python tools/vita_code_inventory.py path\to\eboot.bin -o code_inventory.json
```

The source game executable is not included in the repository. The tools operate
on the user's own decrypted `eboot.bin`.

## Function inventory

| Metric | Result |
|---|---:|
| EXIDX entries | 53,272 |
| Unique code function starts | 53,271 |
| Thumb functions | 52,757 |
| ARM functions | 514 |
| Instructions decoded | 4,461,534 |
| Direct BL/BLX call instructions | 270,055 |
| Indirect register-call instructions | 101,576 |
| Function bytes not decoded | 0 |

The final EXIDX entry points to the module-info record and is excluded from the
code-function total. Function boundaries are taken from the recovered
`.ARM.exidx` range; this is a static boundary inventory, not a proof that all
functions are reachable in normal gameplay.

### Instruction mix

The 4,461,534 decoded instructions contain 290 distinct Capstone mnemonics.
The dominant forms are:

| Mnemonic | Count |
|---|---:|
| `ldr` | 539,705 |
| `adds` | 436,464 |
| `str` | 268,403 |
| `movw` | 267,724 |
| `movt` | 251,050 |
| `movs` | 211,879 |
| `ldr.w` | 197,019 |
| `cmp` | 189,023 |
| `bl` | 143,712 |
| `str.w` | 138,280 |
| `blx` | 126,343 |
| `mov` | 121,933 |
| `beq` | 105,055 |
| `add.w` | 91,024 |
| `b` | 87,276 |
| `bne` | 75,031 |
| `cbz` | 68,432 |
| `vldr` | 63,073 |
| `add` | 54,776 |
| `adds.w` | 53,251 |

Other measured groups: 898,187 memory instructions, 276,112 VFP/NEON-class
instructions, 8,693 IT-block instructions, 3,148 exclusive-memory instructions,
and 810 coprocessor instructions. The first translation milestone should cover
Thumb data processing, MOVW/MOVT, loads/stores, branches/calls, IT blocks, and
VFP loads/stores before attempting the less common instruction forms.
The full 290-mnemonic histogram is in
[`analysis/mk9_instruction_mix.json`](../analysis/mk9_instruction_mix.json).

## Imported-function cross-reference

- 563 function imports were recovered from 44 libraries.
- 530 distinct imported functions have at least one direct BL/BLX reference.
- 33 imports have no direct BL/BLX reference in this pass. They are **not**
  declared unused: indirect calls, address-taken function pointers, and
  dynamically selected entry points still need analysis.
- 101,576 register-indirect call instructions remain a separate data-flow and
  target-resolution problem.
- The companion file
  [`analysis/mk9_import_call_map.json`](../analysis/mk9_import_call_map.json)
  contains each imported NID, its stub VA, direct-call count, and up to eight
  sample callsites. Where the selected VitaSDK database resolves a name, the
  symbol name and database source are included.

### Highest direct-call totals by imported library

| Library | Direct calls |
|---|---:|
| `SceLibc` | 20,719 |
| `SceLibm` | 1,472 |
| `SceLibKernel` | 893 |
| `SceNet` | 412 |
| `SceGxm` | 242 |
| `SceLibstdcxx` | 187 |
| `SceRtcUser` | 139 |
| `SceThreadmgr` | 97 |
| `SceNgs` | 64 |
| `SceCommonDialog` | 51 |

### GXM impact

The executable imports 78 `SceGxm` functions; 75 have direct call references
in this pass, accounting for 242 direct calls. This provides a concrete first
surface for the D3D11 GXM compatibility layer. It does not mean only 75 GXM
functions matter: indirect references and callbacks are not fully resolved.

### Import stub behavior

The imported function entry addresses point to 12-byte ARM stubs. The sampled
stub bytes decode to the conventional placeholder sequence:

- `mvn r0, #0`
- `bx lr`
- `mov r0, r0`

These are unresolved import placeholders, not implementations of the Vita
APIs. The Windows runtime must bind each NID to a native compatibility function
or a deliberately handled unsupported result. It must not execute the
placeholder and treat its return value as success.

## Translation implications

The code inventory gives the next translator milestones:

1. Preserve ARMv7/Thumb execution mode at every function entry; most code is
   Thumb, but 514 ARM functions remain.
2. Implement a tested ARM/Thumb instruction-to-x64 IR layer with correct
   NZCV flags, PC-relative semantics, loads/stores, interworking, and
   AAPCS/VFP behavior.
3. Replace direct imported-stub calls with native dispatch keyed by
   `(library NID, function NID)`.
4. Resolve indirect calls and address-taken functions from register/data-flow
   analysis; 101,576 indirect register calls are the current unresolved pool.
5. Implement high-value host APIs first: libc, math, kernel/thread/memory,
   FIOS/file I/O, input/display, GXM, and audio.
6. Validate translated functions against original ARM execution traces or a
   trusted Vita runtime before attempting a complete boot.

## Status boundary

This is a successful static inventory and import-call mapping pass. It is not
yet an executable static recompilation, and it does not boot MK9 on Windows.
The next milestone is a small, testable instruction translator and native
import-dispatch ABI, beginning with basic ARM/Thumb blocks and the most-used
runtime imports.


## External recompiler reference and licensing decision

The SS-Delta project documents a proven Vita A32/Thumb-to-C++ static
recompilation pipeline, including Capstone-based inventory, per-instruction
semantics, function emission, and differential tests. Its shared
`vita-recomp-kit` source uses a custom `MIT + NO CLAUDE` license rather than a
standard permissive license. We will use its public technical documentation as
an architectural reference, but will not vendor or copy its implementation into
this repository. This keeps the DARKZ runtime and translator independently
implemented and avoids inheriting that custom license.

References:
- https://github.com/vita-recomps/ss-delta/blob/main/docs/05-recompiler.md
- https://github.com/vita-recomps/vita-recomp-kit/blob/main/LICENSE
