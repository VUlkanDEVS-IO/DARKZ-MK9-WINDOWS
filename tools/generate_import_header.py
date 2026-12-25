#!/usr/bin/env python3
"""Generate the C++ Vita import/stub table from analysis/mk9_vita_import_map.json."""
import argparse, json
from pathlib import Path

def main():
    ap=argparse.ArgumentParser()
    ap.add_argument("input",type=Path,nargs="?",default=Path("analysis/mk9_vita_import_map.json"))
    ap.add_argument("-o","--output",type=Path,default=Path("src/cpu/generated_imports.hpp"))
    args=ap.parse_args()
    data=json.loads(args.input.read_text(encoding="utf-8"))
    symbols=[];variables=[];next_id=1
    for lib in data["imports"]:
        for fn in lib["functions"]:
            symbols.append((next_id,int(fn["stub_va"],16),int(lib["library_nid"],16),int(fn["nid"],16),lib["library"],fn.get("name") or ""))
            next_id+=1
        for var in lib.get("variables",[]):
            variables.append((int(lib["library_nid"],16),int(var["nid"],16),int(var["entry_va"],16),lib["library"]))
    lines=[
        "#pragma once","","#include <array>","#include <cstdint>","#include <string_view>","",
        "namespace darkz::cpu {","",
        "struct ImportSymbol { std::uint32_t id; std::uint32_t stub_va; std::uint32_t library_nid; std::uint32_t function_nid; std::string_view library; std::string_view name; };",
        f"inline constexpr std::array<ImportSymbol, {len(symbols)}> kImportSymbols{{{{"
    ]
    for ident,stub,libnid,nid,lib,name in symbols:
        lines.append(f'    {{{ident}u, 0x{stub:08X}u, 0x{libnid:08X}u, 0x{nid:08X}u, {json.dumps(lib)}, {json.dumps(name)}}},')
    lines += ["}};","",
        "struct ImportVariable { std::uint32_t library_nid; std::uint32_t variable_nid; std::uint32_t entry_va; std::string_view library; };",
        f"inline constexpr std::array<ImportVariable, {len(variables)}> kImportVariables{{{{"
    ]
    for libnid,nid,entry,lib in variables:
        lines.append(f'    {{0x{libnid:08X}u, 0x{nid:08X}u, 0x{entry:08X}u, {json.dumps(lib)}}},')
    lines += ["}};","",
        "inline constexpr std::uint32_t FindImportId(std::uint32_t library_nid, std::uint32_t function_nid) noexcept {",
        "    for (const auto& symbol : kImportSymbols)",
        "        if (symbol.library_nid == library_nid && symbol.function_nid == function_nid) return symbol.id;",
        "    return 0;","}",
        "",
        "inline constexpr const ImportSymbol* FindImportById(std::uint32_t id) noexcept {",
        "    for (const auto& symbol : kImportSymbols) if (symbol.id == id) return &symbol;",
        "    return nullptr;","}",
        "",
        "} // namespace darkz::cpu",""
    ]
    args.output.parent.mkdir(parents=True,exist_ok=True)
    args.output.write_text("\n".join(lines),encoding="utf-8")
    print(f"Generated {args.output}: {len(symbols)} function stubs, {len(variables)} variables")
if __name__=="__main__":main()
