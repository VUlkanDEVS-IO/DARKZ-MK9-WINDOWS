#!/usr/bin/env python3
"""Read-only PS Vita VELF/ELF32 import auditor. No third-party dependencies."""
from __future__ import annotations

import argparse
import csv
import json
import struct
import sys
from pathlib import Path

ET_SCE_EXEC = 0xFE00
EM_ARM = 40
PT_LOAD = 1
IMPORT_SECTION_NAMES = {".sceLib.stub", ".sceLib.stubs", ".sceLib.stub.rodata"}


class ElfError(Exception):
    pass


class VitaElf:
    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        if len(self.data) < 52 or self.data[:4] != b"\x7fELF":
            raise ElfError("Input is not an ELF image. A SELF wrapper must be unpacked first.")
        ident = self.data[:16]
        if ident[4] != 1 or ident[5] != 1:
            raise ElfError("Expected ELF32 little-endian.")
        h = struct.unpack_from("<16sHHIIIIIHHHHHH", self.data, 0)
        (_, self.etype, self.machine, self.version, self.entry, phoff, shoff,
         self.flags, ehsize, phentsize, phnum, shentsize, shnum, shstrndx) = h
        if self.machine != EM_ARM:
            raise ElfError(f"Expected ARM (e_machine=40), got {self.machine}.")
        if ehsize < 52 or shentsize < 40:
            raise ElfError("Invalid ELF header/section header size.")
        self.phdrs = []
        for i in range(phnum):
            off = phoff + i * phentsize
            if off + 32 > len(self.data):
                raise ElfError("Program header table exceeds file bounds.")
            self.phdrs.append(struct.unpack_from("<IIIIIIII", self.data, off))
        raw_sections = []
        for i in range(shnum):
            off = shoff + i * shentsize
            if off + 40 > len(self.data):
                raise ElfError("Section header table exceeds file bounds.")
            raw_sections.append(struct.unpack_from("<IIIIIIIIII", self.data, off))
        if not (0 <= shstrndx < len(raw_sections)):
            raise ElfError("Invalid section-name string table index.")
        names_hdr = raw_sections[shstrndx]
        names = self._slice(names_hdr[4], names_hdr[5])
        self.sections = []
        for idx, s in enumerate(raw_sections):
            name = self._cstring(names, s[0])
            self.sections.append({
                "index": idx, "name": name, "type": s[1], "flags": s[2],
                "addr": s[3], "offset": s[4], "size": s[5], "link": s[6],
                "info": s[7], "align": s[8], "entsize": s[9],
            })

    def _slice(self, offset: int, size: int) -> bytes:
        if offset < 0 or size < 0 or offset + size > len(self.data):
            raise ElfError(f"File range out of bounds: 0x{offset:x}+0x{size:x}")
        return self.data[offset:offset + size]

    @staticmethod
    def _cstring(blob: bytes, offset: int) -> str:
        if offset < 0 or offset >= len(blob):
            return ""
        end = blob.find(b"\0", offset)
        if end < 0:
            end = len(blob)
        return blob[offset:end].decode("utf-8", "replace")

    def va_to_offset(self, address: int, size: int = 1) -> int | None:
        for p in self.phdrs:
            p_type, p_offset, p_vaddr, _, p_filesz, _, _, _ = p
            if p_type == PT_LOAD and p_vaddr <= address and address + size <= p_vaddr + p_filesz:
                return p_offset + address - p_vaddr
        for s in self.sections:
            if s["addr"] <= address and address + size <= s["addr"] + s["size"]:
                return s["offset"] + address - s["addr"]
        return None

    def read_va(self, address: int, size: int) -> bytes | None:
        off = self.va_to_offset(address, size)
        return self._slice(off, size) if off is not None else None

    def cstring_va(self, address: int) -> str:
        off = self.va_to_offset(address)
        if off is None:
            return ""
        end = self.data.find(b"\0", off, min(len(self.data), off + 4096))
        if end < 0:
            return ""
        return self.data[off:end].decode("utf-8", "replace")

    def imports(self):
        found = []
        for sec in self.sections:
            if sec["name"] not in IMPORT_SECTION_NAMES:
                continue
            start, end = sec["offset"], sec["offset"] + sec["size"]
            cursor = start
            while cursor + 4 <= end:
                size, version = struct.unpack_from("<HH", self.data, cursor)
                if size < 0x24 or size > 0x100 or cursor + size > end:
                    cursor += 4
                    continue
                if size < 0x34:
                    found.append({
                        "descriptor_offset": cursor, "descriptor_size": size,
                        "version": version, "warning": "Short import descriptor; layout not decoded",
                    })
                    cursor += size
                    continue
                fields = struct.unpack_from("<6H7I", self.data, cursor)
                (_, version, flags, nfunc, nvar, ntls, _reserved,
                 lib_nid, lib_name_ptr, _reserved2, fnid_ptr, fstub_ptr,
                 vnid_ptr, ventry_ptr) = fields[:14]
                # The 0x34-byte Vita import record carries six pointer fields after
                # the fixed header; the last two are TLS NID/entry pointers.
                tls_nid_ptr, tls_entry_ptr = fields[14:16] if len(fields) >= 16 else (0, 0)
                lib_name = self.cstring_va(lib_name_ptr)
                fnids = self._u32_array(fnid_ptr, nfunc)
                fstubs = self._u32_array(fstub_ptr, nfunc)
                vnids = self._u32_array(vnid_ptr, nvar)
                ventries = self._u32_array(ventry_ptr, nvar)
                functions = []
                for i in range(max(nfunc, len(fnids), len(fstubs))):
                    functions.append({
                        "index": i,
                        "nid": f"0x{fnids[i]:08x}" if i < len(fnids) else None,
                        "stub_va": f"0x{fstubs[i]:08x}" if i < len(fstubs) else None,
                    })
                variables = []
                for i in range(max(nvar, len(vnids), len(ventries))):
                    variables.append({
                        "index": i,
                        "nid": f"0x{vnids[i]:08x}" if i < len(vnids) else None,
                        "entry_va": f"0x{ventries[i]:08x}" if i < len(ventries) else None,
                    })
                found.append({
                    "descriptor_offset": f"0x{cursor:x}", "descriptor_size": size,
                    "version": version, "flags": flags,
                    "library_nid": f"0x{lib_nid:08x}", "library_name": lib_name,
                    "function_count": nfunc, "variable_count": nvar,
                    "tls_variable_count": ntls, "functions": functions,
                    "variables": variables,
                    "tls_nid_table_va": f"0x{tls_nid_ptr:08x}",
                    "tls_entry_table_va": f"0x{tls_entry_ptr:08x}",
                })
                cursor += size
        return found

    def _u32_array(self, address: int, count: int):
        if not address or not count or count > 65535:
            return []
        raw = self.read_va(address, count * 4)
        if raw is None:
            return []
        return list(struct.unpack("<" + "I" * count, raw))

    def report(self):
        return {
            "input": str(self.path),
            "file_size": len(self.data),
            "elf_class": "ELF32",
            "endianness": "little",
            "machine": "ARM",
            "e_type": f"0x{self.etype:04x}",
            "vita_et_sce_exec": self.etype == ET_SCE_EXEC,
            "entry_point": f"0x{self.entry:08x}",
            "program_headers": [
                {"type": p[0], "offset": f"0x{p[1]:x}", "vaddr": f"0x{p[2]:08x}",
                 "filesz": p[4], "memsz": p[5], "flags": p[6], "align": p[7]}
                for p in self.phdrs
            ],
            "sections": [
                {"name": s["name"], "type": s["type"], "addr": f"0x{s['addr']:08x}",
                 "offset": f"0x{s['offset']:x}", "size": s["size"]}
                for s in self.sections if s["name"]
            ],
            "imports": self.imports(),
            "notes": [
                "Import NIDs are identifiers, not function names.",
                "Name resolution requires a matching Vita NID database and library version.",
                "This is static metadata extraction, not ARM-to-x86 translation."
            ]
        }


def apply_nid_csv(report, csv_path: Path):
    lookup = {}
    with csv_path.open("r", encoding="utf-8-sig", newline="") as f:
        for row in csv.DictReader(f):
            try:
                lib = int(row["library_nid"], 0)
                fn = int(row["function_nid"], 0)
                lookup[(lib, fn)] = row.get("function_name", "")
            except (KeyError, ValueError):
                continue
    for lib in report["imports"]:
        try:
            lib_nid = int(lib["library_nid"], 0)
        except (KeyError, ValueError):
            continue
        for fn in lib.get("functions", []):
            if fn.get("nid"):
                fn["resolved_name"] = lookup.get((lib_nid, int(fn["nid"], 0)), "")


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("eboot", type=Path)
    ap.add_argument("-o", "--output", type=Path, default=Path("vita-elf-audit.json"))
    ap.add_argument("--nid-csv", type=Path, help="CSV: library_nid,function_nid,function_name")
    args = ap.parse_args()
    try:
        elf = VitaElf(args.eboot)
        report = elf.report()
        if args.nid_csv:
            apply_nid_csv(report, args.nid_csv)
        args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
        imports = report["imports"]
        funcs = sum(x.get("function_count", 0) for x in imports)
        print(f"ELF: {report['elf_class']} {report['machine']} e_type={report['e_type']}")
        print(f"Sections: {len(report['sections'])}; import descriptors: {len(imports)}; functions: {funcs}")
        print(f"JSON report: {args.output}")
    except (OSError, ElfError, struct.error) as exc:
        print(f"ERROR: {exc}", file=sys.stderr)
        return 2
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
