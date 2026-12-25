#!/usr/bin/env python3
"""Build an ARM/Thumb function inventory and direct Vita-import call map."""
import argparse
import collections
import json
import struct
from pathlib import Path
from capstone import Cs, CS_ARCH_ARM, CS_MODE_ARM, CS_MODE_THUMB, CS_MODE_LITTLE_ENDIAN
from capstone.arm import ARM_OP_IMM
from vita_import_audit import VitaElf

def s31(x):
    x &= 0x7FFFFFFF
    return x - 0x80000000 if x & 0x40000000 else x

def main():
    ap=argparse.ArgumentParser(description=__doc__)
    ap.add_argument("eboot",type=Path)
    ap.add_argument("-o","--output",type=Path,required=True)
    args=ap.parse_args()
    elf=VitaElf(args.eboot); base=elf.parse(); data=elf.data
    mi=int(base["module_info_file_offset"],16)
    ex_top,ex_end=struct.unpack_from("<2I",data,mi+0x4C)
    ex_start=elf.resolve(ex_top); ex_stop=elf.resolve(ex_end)
    if ex_start is None or ex_stop is None or (ex_stop-ex_start)%8:
        raise SystemExit("invalid ARM EXIDX range")
    seg0=elf.segments[0]
    funcs=[]
    for off in range(ex_start,ex_stop,8):
        prel,unwind=struct.unpack_from("<II",data,off)
        place=seg0["vaddr"]+(off-seg0["offset"])
        raw=(place+s31(prel))&0xFFFFFFFF
        va=raw&~1
        if va==int(base["module_info_va"],16):
            continue
        if not (seg0["vaddr"]<=va<seg0["vaddr"]+seg0["filesz"]):
            continue
        funcs.append({"va":va,"thumb":bool(raw&1),"unwind":unwind,"exidx_off":off})
    funcs.sort(key=lambda x:x["va"])
    unique=[]
    for f in funcs:
        if unique and unique[-1]["va"]==f["va"]:
            unique[-1]["unwind_entries"]+=1
            continue
        f["unwind_entries"]=1
        unique.append(f)
    funcs=unique
    # Import stub VA -> owning library/NID
    stub_map={}
    for lib in base["imports"]:
        for item in lib["functions"]:
            stub=int(item["stub_va"],16)&~1
            stub_map[stub]={"library":lib["library"],"library_nid":lib["library_nid"],"nid":item["nid"]}
    calls=collections.Counter()
    callsites=collections.defaultdict(list)
    instruction_count=0
    call_count=0
    indirect_calls=0
    tail_import_calls=collections.Counter()
    invalid_bytes=0
    disasm_by_mode={
        True:Cs(CS_ARCH_ARM,CS_MODE_THUMB|CS_MODE_LITTLE_ENDIAN),
        False:Cs(CS_ARCH_ARM,CS_MODE_ARM|CS_MODE_LITTLE_ENDIAN),
    }
    for i,f in enumerate(funcs):
        start=f["va"]
        end=funcs[i+1]["va"] if i+1<len(funcs) else seg0["vaddr"]+seg0["filesz"]
        size=end-start
        fileoff=seg0["offset"]+(start-seg0["vaddr"])
        code=data[fileoff:fileoff+size]
        md=disasm_by_mode[f["thumb"]];md.detail=True
        decoded=0
        for ins in md.disasm(code,start):
            decoded+=1;instruction_count+=1
            m=ins.mnemonic.lower()
            if m in ("bl","blx","bl.w","blx.w"):
                call_count+=1
                if ins.operands and ins.operands[0].type==ARM_OP_IMM:
                    target=ins.operands[0].imm & 0xFFFFFFFF & ~1
                    if target in stub_map:
                        info=stub_map[target]; key=(info["library"],info["nid"])
                        calls[key]+=1
                        if len(callsites[key])<64:
                            callsites[key].append({"caller_va":f"0x{start:08X}","call_va":f"0x{ins.address:08X}","target_va":f"0x{target:08X}","mnemonic":m})
                elif m in ("blx","blx.w"):
                    indirect_calls+=1
            elif m in ("b","b.w") and ins.operands and ins.operands[0].type==ARM_OP_IMM:
                target=ins.operands[0].imm & 0xFFFFFFFF & ~1
                if target in stub_map:
                    info=stub_map[target]; key=(info["library"],info["nid"])
                    tail_import_calls[key]+=1
        if decoded==0:invalid_bytes+=size
        f["size"]=size
        f["instruction_count"]=decoded
    used=[]
    for lib in base["imports"]:
        for item in lib["functions"]:
            key=(lib["library"],item["nid"])
            used.append({"library":lib["library"],"nid":item["nid"],"stub_va":item["stub_va"],"name":item.get("name"),"direct_calls":calls[key],"callsites":callsites[key]})
    used.sort(key=lambda x:(-x["direct_calls"],x["library"],x["nid"]))
    out={
      "module":base["module"],"module_info_va":base["module_info_va"],
      "exidx_entries_total":(ex_stop-ex_start)//8,"functions_unique":len(funcs),
      "thumb_functions":sum(1 for f in funcs if f["thumb"]),
      "arm_functions":sum(1 for f in funcs if not f["thumb"]),
      "instructions_decoded":instruction_count,"call_instructions":call_count,
      "indirect_register_calls":indirect_calls,"tail_import_calls":sum(tail_import_calls.values()),"bytes_in_functions_without_decode":invalid_bytes,
      "import_functions":len(used),"imports_with_direct_call":sum(1 for x in used if x["direct_calls"]),
      "imports_without_direct_call":sum(1 for x in used if not x["direct_calls"]),
      "imports":used,
      "functions":[{"va":f"0x{x['va']:08X}","mode":"thumb" if x["thumb"] else "arm","size":x["size"],"instructions":x["instruction_count"],"unwind":f"0x{x['unwind']:08X}"} for x in funcs]
    }
    args.output.write_text(json.dumps(out,indent=2)+"\n",encoding="utf-8")
    print("FUNCTIONS",len(funcs),"THUMB",out["thumb_functions"],"ARM",out["arm_functions"])
    print("INSTRUCTIONS",instruction_count,"CALLS",call_count,"DIRECT_IMPORTS",out["imports_with_direct_call"],"/",len(used))
    print("TOP IMPORT CALLS")
    for x in used[:30]:
        if x["direct_calls"]:print(x["direct_calls"],x["library"],x["name"] or x["nid"],x["nid"])
if __name__=="__main__":main()
