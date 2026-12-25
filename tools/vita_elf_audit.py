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
        if ehsize < 52 or phentsize < 32:
            raise ElfError("Invalid ELF header/program header size.")
        self.phdrs = []
        for i in range(phnum):
            off = phoff + i * phentsize
            if off + 32 > len(self.data):
                raise ElfError("Program header table exceeds file bounds.")
            self.phdrs.append(struct.unpack_from("<IIIIIIII", self.data, off))
        if shnum == 0:
            self.sections = []
            self.module_info = self._find_module_info()
            return
        if shentsize < 40:
            raise ElfError("Invalid section header entry size.")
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
        self.module_info = self._find_module_info()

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

    def _decode_module_info_at(self, file_offset: int, virtual_address: int | None = None,
                               segment_file_offset: int | None = None,
                               segment_filesz: int | None = None):
        if file_offset < 0 or file_offset + 0x5C > len(self.data):
            return None
        attrs, version = struct.unpack_from("<HH", self.data, file_offset)
        if version != 0x0101:
            return None
        name_raw = self.data[file_offset + 4:file_offset + 31]
        name = name_raw.split(b"\0", 1)[0]
        module_type = self.data[file_offset + 31]
        if not name or any(ch < 0x20 or ch > 0x7e for ch in name) or module_type not in (0, 6):
            return None
        values = struct.unpack_from("<15I", self.data, file_offset + 32)
        (gp, export_top, export_end, import_top, import_end, module_nid,
         tls_start, tls_filesz, tls_memsz, module_start, module_stop,
         exidx_top, exidx_end, extab_top, extab_end) = values
        if import_end < import_top or export_end < export_top:
            return None
        if import_end - import_top > 0x1000000 or export_end - export_top > 0x1000000:
            return None
        def pointer_kind(top, end):
            if top == 0 and end == 0:
                return "empty"
            if segment_file_offset is not None and segment_filesz is not None and 0 <= top <= end <= segment_filesz:
                return "segment_offset"
            if 0 <= top <= end <= len(self.data):
                return "file_offset"
            if end > top and self.va_to_offset(top, end - top) is not None:
                return "virtual_address"
            return "invalid"
        import_kind = pointer_kind(import_top, import_end)
        export_kind = pointer_kind(export_top, export_end)
        if import_kind == "invalid" or export_kind == "invalid":
            return None
        return {
            "file_offset": f"0x{file_offset:x}",
            "virtual_address": f"0x{virtual_address:08x}" if virtual_address is not None else None,
            "segment_file_offset": f"0x{segment_file_offset:x}" if segment_file_offset is not None else None,
            "segment_filesz": f"0x{segment_filesz:x}" if segment_filesz is not None else None,
            "attributes": attrs, "version": version,
            "name": name.decode("ascii", "replace"), "type": module_type,
            "module_nid": f"0x{module_nid:08x}",
            "export_range": [f"0x{export_top:08x}", f"0x{export_end:08x}"],
            "export_pointer_kind": export_kind,
            "import_range": [f"0x{import_top:08x}", f"0x{import_end:08x}"],
            "import_pointer_kind": import_kind,
            "module_start": f"0x{module_start:08x}",
            "module_stop": f"0x{module_stop:08x}",
            "exidx_range": [f"0x{exidx_top:08x}", f"0x{exidx_end:08x}"],
            "extab_range": [f"0x{extab_top:08x}", f"0x{extab_end:08x}"],
        }

    def _find_module_info(self):
        # For ET_SCE_EXEC, the module record is associated with the first
        # load segment. This build stores e_entry as a segment-relative file
        # offset, so test p_offset + e_entry before a bounded fallback scan.
        for p in self.phdrs:
            p_type, p_offset, p_vaddr, p_paddr, p_filesz, _, _, _ = p
            if p_type != PT_LOAD:
                continue
            candidates = []
            if 0 <= self.entry < p_filesz:
                candidates.append((p_offset + self.entry, p_vaddr + self.entry))
            if p_vaddr <= self.entry < p_vaddr + p_filesz:
                candidates.append((p_offset + self.entry - p_vaddr, self.entry))
            if 0 <= p_paddr < len(self.data):
                candidates.append((p_paddr, None))
            for file_offset, va in candidates:
                record = self._decode_module_info_at(file_offset, va, p_offset, p_filesz)
                if record:
                    record["location_method"] = "e_entry + first PT_LOAD p_offset" if file_offset == p_offset + self.entry else "p_paddr/file-offset candidate"
                    return record
        for p in self.phdrs:
            p_type, p_offset, p_vaddr, _, p_filesz, _, _, _ = p
            if p_type != PT_LOAD or p_filesz < 0x5C:
                continue
            segment = self._slice(p_offset, p_filesz)
            for rel in range(0, p_filesz - 0x5C + 1, 4):
                if segment[rel + 2:rel + 4] != b"\x01\x01":
                    continue
                record = self._decode_module_info_at(p_offset + rel, p_vaddr + rel, p_offset, p_filesz)
                if record:
                    record["location_method"] = "validated PT_LOAD scan fallback"
                    return record
        return None

    def _imports_from_module_info(self):
        if not self.module_info:
            return []
        start, end = (int(x, 16) for x in self.module_info["import_range"])
        if not start or end <= start:
            return []
        if self.module_info.get("import_pointer_kind") == "segment_offset":
            segment_base = int(self.module_info["segment_file_offset"], 16)
            off = segment_base + start if segment_base + end <= len(self.data) else None
        elif self.module_info.get("import_pointer_kind") == "file_offset":
            off = start if end <= len(self.data) else None
        else:
            off = self.va_to_offset(start, end - start)
        if off is None:
            return []
        found = []
        cursor, limit = off, off + (end - start)
        while cursor + 4 <= limit:
            size, version = struct.unpack_from("<HH", self.data, cursor)
            if size < 0x24 or size > 0x100 or cursor + size > limit:
                cursor += 4
                continue
            if size < 0x34:
                found.append({
                    "descriptor_offset": f"0x{cursor:x}", "descriptor_size": size,
                    "version": version, "warning": "Short import descriptor; layout not decoded",
                })
                cursor += size
                continue
            fields = struct.unpack_from("<6H10I", self.data, cursor)
            (_, version, flags, nfunc, nvar, ntls, _reserved,
             lib_nid, lib_name_ptr, _reserved2, fnid_ptr, fstub_ptr,
             vnid_ptr, ventry_ptr, tls_nid_ptr, tls_entry_ptr) = fields
            fnids, fstubs = self._u32_array(fnid_ptr, nfunc), self._u32_array(fstub_ptr, nfunc)
            vnids, ventries = self._u32_array(vnid_ptr, nvar), self._u32_array(ventry_ptr, nvar)
            found.append({
                "descriptor_offset": f"0x{cursor:x}", "descriptor_size": size,
                "version": version, "flags": flags,
                "library_nid": f"0x{lib_nid:08x}", "library_name": self.cstring_va(lib_name_ptr),
                "function_count": nfunc, "variable_count": nvar, "tls_variable_count": ntls,
                "functions": [{"index": i, "nid": f"0x{fnids[i]:08x}" if i < len(fnids) else None,
                               "stub_va": f"0x{fstubs[i]:08x}" if i < len(fstubs) else None}
                              for i in range(max(nfunc, len(fnids), len(fstubs)))],
                "variables": [{"index": i, "nid": f"0x{vnids[i]:08x}" if i < len(vnids) else None,
                               "entry_va": f"0x{ventries[i]:08x}" if i < len(ventries) else None}
                              for i in range(max(nvar, len(vnids), len(ventries)))],
                "tls_nid_table_va": f"0x{tls_nid_ptr:08x}",
                "tls_entry_table_va": f"0x{tls_entry_ptr:08x}",
            })
            cursor += size
        return found

    def _scan_import_descriptors(self):
        # Section headers and module-info records are absent in some stripped
        # game ELFs. Import records remain in PT_LOAD data; identify only
        # structurally valid 0x34-byte descriptors with mapped NID/stub tables.
        found, seen = [], set()
        for p in self.phdrs:
            p_type, p_offset, _, _, p_filesz, _, _, _ = p
            if p_type != PT_LOAD:
                continue
            limit = p_offset + p_filesz
            for cursor in range(p_offset, limit - 0x34 + 1, 4):
                size, version = struct.unpack_from("<HH", self.data, cursor)
                if size != 0x34 or version != 1:
                    continue
                fields = struct.unpack_from("<6H10I", self.data, cursor)
                (_, version, flags, nfunc, nvar, ntls, _reserved,
                 lib_nid, lib_name_ptr, _reserved2, fnid_ptr, fstub_ptr,
                 vnid_ptr, ventry_ptr, tls_nid_ptr, tls_entry_ptr) = fields
                if nfunc > 4096 or nvar > 4096 or ntls > 4096:
                    continue
                lib_name = self.cstring_va(lib_name_ptr)
                if not lib_name or not all(0x20 <= ord(ch) <= 0x7e for ch in lib_name):
                    continue
                if nfunc and (not self.va_to_offset(fnid_ptr, nfunc * 4) or
                              not self.va_to_offset(fstub_ptr, nfunc * 4)):
                    continue
                if nvar and (not self.va_to_offset(vnid_ptr, nvar * 4) or
                             not self.va_to_offset(ventry_ptr, nvar * 4)):
                    continue
                if cursor in seen:
                    continue
                seen.add(cursor)
                fnids, fstubs = self._u32_array(fnid_ptr, nfunc), self._u32_array(fstub_ptr, nfunc)
                vnids, ventries = self._u32_array(vnid_ptr, nvar), self._u32_array(ventry_ptr, nvar)
                found.append({
                    "descriptor_offset": f"0x{cursor:x}", "descriptor_size": size,
                    "version": version, "flags": flags,
                    "library_nid": f"0x{lib_nid:08x}", "library_name": lib_name,
                    "function_count": nfunc, "variable_count": nvar, "tls_variable_count": ntls,
                    "functions": [{"index": i, "nid": f"0x{fnids[i]:08x}" if i < len(fnids) else None,
                                   "stub_va": f"0x{fstubs[i]:08x}" if i < len(fstubs) else None}
                                  for i in range(max(nfunc, len(fnids), len(fstubs)))],
                    "variables": [{"index": i, "nid": f"0x{vnids[i]:08x}" if i < len(vnids) else None,
                                   "entry_va": f"0x{ventries[i]:08x}" if i < len(ventries) else None}
                                  for i in range(max(nvar, len(vnids), len(ventries)))],
                    "tls_nid_table_va": f"0x{tls_nid_ptr:08x}",
                    "tls_entry_table_va": f"0x{tls_entry_ptr:08x}",
                })
        return found

    def imports(self):
        module_imports = self._imports_from_module_info()
        if module_imports:
            return module_imports
        scanned_imports = self._scan_import_descriptors()
        if scanned_imports:
            return scanned_imports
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
                fields = struct.unpack_from("<6H10I", self.data, cursor)
                (_, version, flags, nfunc, nvar, ntls, _reserved,
                 lib_nid, lib_name_ptr, _reserved2, fnid_ptr, fstub_ptr,
                 vnid_ptr, ventry_ptr, tls_nid_ptr, tls_entry_ptr) = fields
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
            "module_info": self.module_info,
            "section_table_stripped": len(self.sections) == 0,
            "program_headers": [
                {"type": p[0], "offset": f"0x{p[1]:x}", "vaddr": f"0x{p[2]:08x}",
                 "paddr": f"0x{p[3]:08x}", "filesz": p[4], "memsz": p[5], "flags": p[6], "align": p[7]}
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
