#!/usr/bin/env python3
"""Extract PS Vita SCE module imports from a sectionless ELF32 image.

No third-party packages are required. The tool reports raw NIDs and stub
addresses; symbol names can be joined against a VitaSDK NID database.
"""
from __future__ import annotations
import argparse
import json
import struct
from pathlib import Path

MODULE_INFO_NID = 0x6C2224BA
MODULE_INFO_VERSION = 0x0101
U32 = struct.Struct("<I")

def u16(data: bytes, off: int) -> int:
    return struct.unpack_from("<H", data, off)[0]

def u32(data: bytes, off: int) -> int:
    return U32.unpack_from(data, off)[0]

def cstring(data: bytes, off: int, limit: int = 256) -> str:
    end = data.find(bytes([0]), off, min(len(data), off + limit))
    if end < 0:
        end = min(len(data), off + limit)
    return data[off:end].decode("ascii", "replace")

class VitaElf:
    def __init__(self, path: Path):
        self.path = path
        self.data = path.read_bytes()
        d = self.data
        if len(d) < 52 or d[:4] != b"\x7fELF":
            raise ValueError("not an ELF file")
        if d[4] != 1 or d[5] != 1:
            raise ValueError("expected ELF32 little-endian")
        self.etype = u16(d, 16)
        self.machine = u16(d, 18)
        self.entry = u32(d, 24)
        phoff, = struct.unpack_from("<I", d, 28)
        phentsize, phnum = u16(d, 42), u16(d, 44)
        if phentsize < 32 or phoff + phentsize * phnum > len(d):
            raise ValueError("invalid program-header table")
        self.segments = []
        for i in range(phnum):
            p = struct.unpack_from("<IIIIIIII", d, phoff + i * phentsize)
            typ, off, va, pa, filesz, memsz, flags, align = p
            if off + filesz > len(d):
                raise ValueError(f"segment {i} exceeds file bounds")
            self.segments.append({
                "index": i, "type": typ, "offset": off, "vaddr": va,
                "paddr": pa, "filesz": filesz, "memsz": memsz,
                "flags": flags, "align": align,
            })

    def resolve(self, value: int) -> int | None:
        """Resolve either a runtime VA or a Vita segment-relative offset."""
        if value == 0:
            return None
        for seg in self.segments:
            start, end = seg["vaddr"], seg["vaddr"] + seg["filesz"]
            if start <= value < end:
                return seg["offset"] + value - start
        seg_index = (value >> 30) & 3
        offset = value & 0x3FFFFFFF
        if seg_index < len(self.segments):
            seg = self.segments[seg_index]
            if offset < seg["filesz"]:
                return seg["offset"] + offset
        return None

    def find_module_info(self) -> tuple[int, int]:
        needle = U32.pack(MODULE_INFO_NID)
        pos = 0
        candidates = []
        while True:
            hit = self.data.find(needle, pos)
            if hit < 0:
                break
            pos = hit + 1
            if hit + 8 > len(self.data):
                continue
            # The main export stores NIDs and entry pointers in separate arrays.
            # In this ELF the module_info entry is the second export pointer,
            # 12 bytes after the NID word. Probe the compact export pointer
            # array following the NID instead of assuming hit+4.
            for delta in range(4, 0x84, 4):
                if hit + delta + 4 > len(self.data):
                    break
                ptr = u32(self.data, hit + delta)
                off = self.resolve(ptr)
                if off is None or off + 0x5C > len(self.data):
                    continue
                version = u16(self.data, off + 2)
                name_raw = self.data[off + 4:off + 31].split(bytes([0]), 1)[0]
                module_type = self.data[off + 31]
                if version == MODULE_INFO_VERSION and name_raw and module_type in (0, 6):
                    if all(32 <= b < 127 for b in name_raw):
                        candidates.append((off, ptr))
        if len(candidates) != 1:
            raise ValueError(f"expected one module_info export, found {len(candidates)}")
        return candidates[0]

    def parse(self) -> dict:
        mi_off, mi_va = self.find_module_info()
        d = self.data
        name = cstring(d, mi_off + 4, 27)
        module_type = d[mi_off + 31]
        labels = [
            "gp", "export_top", "export_end", "import_top", "import_end",
            "module_nid", "field38", "field3c", "field40", "module_start",
            "module_stop", "exidx_top", "exidx_end", "extab_top", "extab_end",
        ]
        vals = struct.unpack_from("<15I", d, mi_off + 0x20)
        fields = dict(zip(labels, vals))
        exp_start = self.resolve(fields["export_top"])
        exp_end = self.resolve(fields["export_end"])
        imp_start = self.resolve(fields["import_top"])
        imp_end = self.resolve(fields["import_end"])
        if None in (exp_start, exp_end, imp_start, imp_end):
            raise ValueError("could not resolve module export/import ranges")
        if not (0 <= exp_start <= exp_end <= len(d) and 0 <= imp_start <= imp_end <= len(d)):
            raise ValueError("module table range is outside file")

        imports = []
        cur = imp_start
        while cur < imp_end:
            if cur + 4 > imp_end:
                raise ValueError("truncated import descriptor")
            size, version, flags, nfunc = struct.unpack_from("<4H", d, cur)
            if size == 0x34:
                nvar = u16(d, cur + 8)
                lib_nid, name_ptr = struct.unpack_from("<2I", d, cur + 16)
                fnid_ptr, stub_ptr, vnid_ptr, vstub_ptr = struct.unpack_from("<4I", d, cur + 28)
            elif size == 0x24:
                nvar = 0
                lib_nid, name_ptr = struct.unpack_from("<2I", d, cur + 12)
                fnid_ptr, stub_ptr = struct.unpack_from("<2I", d, cur + 20)
                vnid_ptr = vstub_ptr = 0
            else:
                raise ValueError(f"unsupported import descriptor size 0x{size:X} at 0x{cur:X}")
            if cur + size > imp_end:
                raise ValueError(f"invalid import descriptor at 0x{cur:X}")
            name_off = self.resolve(name_ptr)
            lib_name = cstring(d, name_off) if name_off is not None else None
            fnid_off, stub_off = self.resolve(fnid_ptr), self.resolve(stub_ptr)
            if nfunc and (fnid_off is None or stub_off is None):
                raise ValueError(f"unresolved function arrays for {lib_name}")
            funcs = []
            for i in range(nfunc):
                nid = u32(d, fnid_off + i * 4)
                stub_va = u32(d, stub_off + i * 4)
                stub_file = self.resolve(stub_va)
                funcs.append({
                    "nid": f"{nid:08X}",
                    "stub_va": f"0x{stub_va:08X}",
                    "stub_file_offset": f"0x{stub_file:X}" if stub_file is not None else None,
                })
            vars_out = []
            if nvar:
                vnid_off, vstub_off = self.resolve(vnid_ptr), self.resolve(vstub_ptr)
                if vnid_off is None or vstub_off is None:
                    raise ValueError(f"unresolved variable arrays for {lib_name}")
                for i in range(nvar):
                    nid = u32(d, vnid_off + i * 4)
                    entry_va = u32(d, vstub_off + i * 4)
                    vars_out.append({"nid": f"{nid:08X}", "entry_va": f"0x{entry_va:08X}"})
            imports.append({
                "library": lib_name, "library_nid": f"{lib_nid:08X}",
                "descriptor_file_offset": f"0x{cur:X}",
                "function_count": nfunc, "variable_count": nvar,
                "functions": funcs, "variables": vars_out,
            })
            cur += size
        return {
            "file": str(self.path), "file_size": len(d),
            "elf_type": f"0x{self.etype:04X}", "machine": self.machine,
            "entry": f"0x{self.entry:08X}",
            "module": name, "module_type": module_type,
            "module_info_file_offset": f"0x{mi_off:X}",
            "module_info_va": f"0x{mi_va:08X}",
            "module_nid": f"{fields['module_nid']:08X}",
            "export_range_file": [f"0x{exp_start:X}", f"0x{exp_end:X}"],
            "import_range_file": [f"0x{imp_start:X}", f"0x{imp_end:X}"],
            "libraries": len(imports),
            "function_imports": sum(x["function_count"] for x in imports),
            "variable_imports": sum(x["variable_count"] for x in imports),
            "imports": imports,
        }

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("eboot", type=Path, help="decrypted PS Vita ELF32 eboot.bin")
    ap.add_argument("-o", "--output", type=Path, help="write JSON to this path")
    args = ap.parse_args()
    result = VitaElf(args.eboot).parse()
    encoded = json.dumps(result, indent=2)
    if args.output:
        args.output.write_text(encoded + "\n", encoding="utf-8")
    else:
        print(encoded)
    print(f"\nParsed {result['module']}: {result['libraries']} libraries, "
          f"{result['function_imports']} function imports, "
          f"{result['variable_imports']} variable imports.")

if __name__ == "__main__":
    main()
