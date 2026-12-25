#!/usr/bin/env python3
"""Measure the instruction mix of a Vita ARM/Thumb ELF using Capstone."""
import argparse,collections,json,struct
from pathlib import Path
from capstone import Cs,CS_ARCH_ARM,CS_MODE_ARM,CS_MODE_THUMB,CS_MODE_LITTLE_ENDIAN
from vita_import_audit import VitaElf

def s31(x):
 x &= 0x7fffffff
 return x-0x80000000 if x&0x40000000 else x

def main():
 ap=argparse.ArgumentParser();ap.add_argument("eboot",type=Path);ap.add_argument("-o","--output",type=Path,required=True);a=ap.parse_args()
 elf=VitaElf(a.eboot);base=elf.parse();d=elf.data;mi=int(base["module_info_file_offset"],16)
 top,end=struct.unpack_from("<2I",d,mi+0x4c);lo,hi=elf.resolve(top),elf.resolve(end);seg=elf.segments[0]
 funcs=[]
 for off in range(lo,hi,8):
  prel,uw=struct.unpack_from("<II",d,off);place=seg["vaddr"]+off-seg["offset"];raw=(place+s31(prel))&0xffffffff;va=raw&~1
  if va==int(base["module_info_va"],16):continue
  if seg["vaddr"]<=va<seg["vaddr"]+seg["filesz"]:funcs.append((va,bool(raw&1)))
 funcs=sorted(set(funcs))
 hist=collections.Counter();modes=collections.Counter();categories=collections.Counter()
 for i,(va,thumb) in enumerate(funcs):
  endva=funcs[i+1][0] if i+1<len(funcs) else seg["vaddr"]+seg["filesz"]
  off=seg["offset"]+va-seg["vaddr"];code=d[off:off+endva-va]
  md=Cs(CS_ARCH_ARM,(CS_MODE_THUMB if thumb else CS_MODE_ARM)|CS_MODE_LITTLE_ENDIAN)
  for ins in md.disasm(code,va):
   m=ins.mnemonic.lower();hist[m]+=1;modes["thumb" if thumb else "arm"]+=1
   if m.startswith("v"):categories["vfp_neon"]+=1
   if m.startswith("b") and m not in ("bic","bfi","bfc","bkpt"):categories["branch"]+=1
   if m in ("ldr","ldrb","ldrh","ldrsb","ldrsh","str","strb","strh","ldm","ldmia","ldmfd","stm","stmia","stmfd","push","pop"):categories["memory"]+=1
   if m in ("bl","blx"):categories["direct_call"]+=1
   if m in ("blx","bx"):categories["interworking_or_indirect"]+=1
   if m=="it" or m.startswith("itt") or m.startswith("ite"):categories["it_block"]+=1
   if m=="svc":categories["svc"]+=1
   if m in ("mcr","mrc","mcrr","mrrc"):categories["coprocessor"]+=1
   if m in ("ldrex","strex","ldrexb","strexb","ldrexh","strexh","clrex"):categories["exclusive_memory"]+=1
 out={"module":base["module"],"functions":len(funcs),"decoded_instructions":sum(hist.values()),"unique_mnemonics":len(hist),"categories":dict(categories),"top_mnemonics":[{"mnemonic":k,"count":v} for k,v in hist.most_common(150)],"all_mnemonics":dict(hist)}
 a.output.write_text(json.dumps(out,indent=2)+"\n",encoding="utf-8")
 print("FUNCTIONS",len(funcs),"INSTRUCTIONS",sum(hist.values()),"MNEMONICS",len(hist))
 print("CATEGORIES",dict(categories))
 print("TOP 50")
 for k,v in hist.most_common(50):print(k,v)
if __name__=="__main__":main()
