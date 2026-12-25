#!/usr/bin/env python3
"""Find static call sites that target PS Vita import stubs using ARM/Thumb unwind metadata."""
from __future__ import annotations

import argparse
import json
import struct
from collections import Counter
from pathlib import Path

try:
    from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, CS_MODE_LITTLE_ENDIAN
    from capstone.arm import ARM_OP_IMM, ARM_OP_REG, ARM_OP_MEM, ARM_REG_PC
except ImportError as exc:
    raise SystemExit("Install the analysis dependency first: python -m pip install capstone==5.0.9") from exc


def sign_extend_31(value: int) -> int:
    value &= 0x7FFFFFFF
    return value - 0x80000000 if value & 0x40000000 else value


class ImportCallScanner:
    def __init__(self, eboot: Path, audit: Path, import_map: Path):
        self.data = eboot.read_bytes()
        self.audit = json.loads(audit.read_text(encoding="utf-8"))
        self.import_map = json.loads(import_map.read_text(encoding="utf-8"))
        self.module = self.audit["module_info"]
        if not self.module:
            raise ValueError("The ELF audit did not recover sce_module_info.")
        self.load = next(p for p in self.audit["program_headers"] if p["type"] == 1 and (p["flags"] & 1))
        self.file_base = int(self.load["offset"], 16)
        self.va_base = int(self.load["vaddr"], 16)
        self.file_size = int(self.load["filesz"])
        self.module_va = int(self.module["virtual_address"], 16)
        self.stub_map = {}
        for lib in self.import_map.get("imports", []):
            for fn in lib.get("functions", []):
                if not fn.get("stub_va"):
                    continue
                stub = int(fn["stub_va"], 16) & ~1
                self.stub_map[stub] = {
                    "library": lib.get("library_name", ""),
                    "library_nid": lib.get("library_nid", ""),
                    "nid": fn.get("nid", ""),
                    "name": fn.get("resolved_name", ""),
                    "stub_va": f"0x{stub:08x}",
                }

    def va_to_offset(self, va: int, size: int = 4):
        if self.va_base <= va and va + size <= self.va_base + self.file_size:
            return self.file_base + va - self.va_base
        return None

    def function_ranges(self):
        top, end = (int(x, 16) for x in self.module["exidx_range"])
        seg_file_base = int(self.module["segment_file_offset"], 16)
        exidx_file = seg_file_base + top
        count = (end - top) // 8
        raw_starts = []
        for i in range(count):
            entry_off = exidx_file + i * 8
            if entry_off + 8 > len(self.data):
                break
            word, _unwind = struct.unpack_from("<II", self.data, entry_off)
            entry_va = self.va_base + top + i * 8
            raw_start = entry_va + sign_extend_31(word)
            start = raw_start & ~1
            if self.va_base <= start < self.va_base + self.file_size:
                raw_starts.append((start, raw_start & 1))
        raw_starts.sort(key=lambda item: item[0])
        unique = []
        seen = set()
        for start, thumb in raw_starts:
            if start not in seen:
                unique.append((start, thumb))
                seen.add(start)
        ranges = []
        for i, (start, thumb) in enumerate(unique[:-1]):
            end_va = unique[i + 1][0]
            if start >= self.module_va:
                break
            if end_va <= start or end_va > self.module_va:
                continue
            off = self.va_to_offset(start, end_va - start)
            if off is None:
                continue
            ranges.append((start, end_va, off, thumb))
        return ranges

    @staticmethod
    def _imm(insn, index):
        if index < len(insn.operands) and insn.operands[index].type == ARM_OP_IMM:
            return insn.operands[index].imm & 0xFFFFFFFF
        return None

    def _literal_load(self, insn, thumb: bool):
        if len(insn.operands) < 2 or insn.operands[1].type != ARM_OP_MEM:
            return None
        mem = insn.operands[1].mem
        if mem.base != ARM_REG_PC:
            return None
        pc = ((insn.address + 4) & ~3) if thumb else (insn.address + 8)
        literal_va = (pc + mem.disp) & 0xFFFFFFFF
        off = self.va_to_offset(literal_va)
        if off is None:
            return None
        return struct.unpack_from("<I", self.data, off)[0]

    def _scan_function(self, start, end, file_off, thumb):
        mode = CS_MODE_THUMB if thumb else CS_MODE_ARM
        md = Cs(CS_ARCH_ARM, mode | CS_MODE_LITTLE_ENDIAN)
        md.detail = True
        code = self.data[file_off:file_off + (end - start)]
        state = {}
        calls = []
        for insn in md.disasm(code, start):
            # Resolve direct branches and BLX register calls before applying writes.
            if insn.mnemonic in ("bl", "blx") and insn.operands:
                op = insn.operands[0]
                target = None
                kind = "direct"
                if op.type == ARM_OP_IMM:
                    target = op.imm & 0xFFFFFFFF
                elif op.type == ARM_OP_REG:
                    reg = insn.reg_name(op.reg)
                    target = state.get(reg)
                    kind = "register_constant"
                if target is not None:
                    normalized = target & ~1
                    imported = self.stub_map.get(normalized)
                    if imported:
                        calls.append({
                            "caller_va": f"0x{start:08x}",
                            "callsite_va": f"0x{insn.address:08x}",
                            "target_va": f"0x{normalized:08x}",
                            "call_kind": kind,
                            **imported,
                        })

            old_state = dict(state)
            try:
                _reads, writes = insn.regs_access()
            except Exception:
                writes = []
            for reg_id in writes:
                state.pop(insn.reg_name(reg_id), None)

            ops = insn.operands
            if insn.mnemonic in ("movw", "movt") and len(ops) >= 2 and ops[0].type == ARM_OP_REG and ops[1].type == ARM_OP_IMM:
                reg = insn.reg_name(ops[0].reg)
                imm = ops[1].imm & 0xFFFF
                if insn.mnemonic == "movw":
                    state[reg] = imm
                else:
                    state[reg] = ((imm << 16) | (old_state.get(reg, 0) & 0xFFFF)) & 0xFFFFFFFF
            elif insn.mnemonic == "mov" and len(ops) >= 2 and ops[0].type == ARM_OP_REG and ops[1].type == ARM_OP_REG:
                src = insn.reg_name(ops[1].reg)
                if src in old_state:
                    state[insn.reg_name(ops[0].reg)] = old_state[src]
            elif insn.mnemonic in ("ldr", "ldr.w") and len(ops) >= 2 and ops[0].type == ARM_OP_REG:
                value = self._literal_load(insn, thumb)
                if value is not None:
                    state[insn.reg_name(ops[0].reg)] = value
            elif insn.mnemonic == "adr" and len(ops) >= 2 and ops[0].type == ARM_OP_REG:
                value = self._imm(insn, 1)
                if value is not None:
                    state[insn.reg_name(ops[0].reg)] = value
            elif insn.mnemonic == "add" and len(ops) >= 3 and ops[0].type == ARM_OP_REG and ops[1].type == ARM_OP_REG and ops[2].type == ARM_OP_IMM:
                src = insn.reg_name(ops[1].reg)
                if src in old_state:
                    state[insn.reg_name(ops[0].reg)] = (old_state[src] + ops[2].imm) & 0xFFFFFFFF
        return calls

    def scan(self, max_functions: int | None = None, library_filter: str | None = None):
        if library_filter:
            self.stub_map = {k: v for k, v in self.stub_map.items() if v["library"].lower() == library_filter.lower()}
        ranges = self.function_ranges()
        if max_functions:
            ranges = ranges[:max_functions]
        calls = []
        for start, end, off, thumb in ranges:
            calls.extend(self._scan_function(start, end, off, thumb))
        return {
            "functions_scanned": len(ranges),
            "imports_considered": len(self.stub_map),
            "call_sites": calls,
            "summary_by_library": dict(Counter(x["library"] for x in calls)),
            "summary_by_function": dict(Counter(f'{x["library"]}!{x["name"] or x["nid"]}' for x in calls)),
        }


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("eboot", type=Path)
    ap.add_argument("--audit", type=Path, required=True)
    ap.add_argument("--import-map", type=Path, required=True)
    ap.add_argument("--library", help="Only inspect calls to one imported library, e.g. SceGxm")
    ap.add_argument("--max-functions", type=int)
    ap.add_argument("-o", "--output", type=Path, default=Path("vita-import-calls.json"))
    args = ap.parse_args()
    scanner = ImportCallScanner(args.eboot, args.audit, args.import_map)
    result = scanner.scan(args.max_functions, args.library)
    args.output.write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(f"Functions scanned: {result['functions_scanned']}")
    print(f"Import stubs considered: {result['imports_considered']}")
    print(f"Call sites found: {len(result['call_sites'])}")
    for lib, count in sorted(result["summary_by_library"].items()):
        print(f"  {lib}: {count}")
    print(f"JSON report: {args.output}")


if __name__ == "__main__":
    main()
