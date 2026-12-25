#!/usr/bin/env python3
"""Resolve Vita import NIDs using a local vitasdk/vita-headers db/<firmware> tree."""
from __future__ import annotations

import argparse
import csv
import json
import re
from pathlib import Path


def parse_library_yaml(path: Path, library_name: str):
    lines = path.read_text(encoding="utf-8").splitlines()
    target_indent = None
    start = None
    for i, line in enumerate(lines):
        m = re.match(r"^(\s*)([^:#][^:]*):\s*$", line)
        if m and m.group(2).strip() == library_name and len(m.group(1)) >= 4:
            target_indent = len(m.group(1))
            start = i + 1
            break
    if start is None:
        return None, {}, {}
    block = []
    for line in lines[start:]:
        if line.strip():
            indent = len(line) - len(line.lstrip())
            if indent <= target_indent:
                break
        block.append(line)

    library_nid = None
    functions, variables = {}, {}
    section = None
    for line in block:
        stripped = line.strip()
        if stripped == "functions:":
            section = "functions"
            continue
        if stripped == "variables:":
            section = "variables"
            continue
        m = re.match(r"^([A-Za-z_.$][A-Za-z0-9_.$@]*):\s*(0x[0-9A-Fa-f]+)\s*$", stripped)
        if m and section:
            target = functions if section == "functions" else variables
            target[int(m.group(2), 16)] = m.group(1)
        elif re.match(r"^[A-Za-z_][A-Za-z0-9_]*:\s*$", stripped):
            section = None
        elif stripped.startswith("nid:"):
            m = re.search(r"0x([0-9A-Fa-f]+)", stripped)
            if m and library_nid is None:
                library_nid = int(m.group(1), 16)
    return library_nid, functions, variables


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("audit_json", type=Path)
    ap.add_argument("--db-dir", type=Path, required=True, help="Path to vita-headers/db")
    ap.add_argument("--firmware", default="360", help="NID database folder, e.g. 360")
    ap.add_argument("--extra-nid-csv", type=Path, help="Additional exact library/function NID mappings")
    ap.add_argument("-o", "--output", type=Path, default=Path("vita-import-map.json"))
    args = ap.parse_args()

    report = json.loads(args.audit_json.read_text(encoding="utf-8"))
    db = args.db_dir / args.firmware
    if not db.is_dir():
        raise SystemExit(f"NID database folder not found: {db}")

    extra_nids = {}
    if args.extra_nid_csv:
        with args.extra_nid_csv.open("r", encoding="utf-8-sig", newline="") as f:
            for row in csv.DictReader(f):
                try:
                    key = (int(row["library_nid"], 0), int(row["function_nid"], 0))
                    extra_nids[key] = row["function_name"]
                except (KeyError, ValueError):
                    continue

    summary = []
    total_functions = total_resolved = total_variables = variables_resolved = 0
    for lib in report.get("imports", []):
        name = lib.get("library_name", "")
        functions = lib.get("functions", [])
        variables = lib.get("variables", [])
        total_functions += len(functions)
        total_variables += len(variables)
        if not name:
            lib["nid_database"] = "not_found"
            continue
        try:
            import_nid = int(lib["library_nid"], 16)
        except (KeyError, ValueError):
            import_nid = None
        candidates = [db / f"{name}.yml"] + [p for p in sorted(db.glob("*.yml")) if p.name != f"{name}.yml"]
        match = None
        for candidate in candidates:
            if not candidate.is_file():
                continue
            db_nid, fn_map, var_map = parse_library_yaml(candidate, name)
            if db_nid == import_nid and db_nid is not None:
                match = (candidate, db_nid, fn_map, var_map)
                break
        if match is None:
            lib["nid_database"] = "not_found"
            lib["nid_warning"] = "No library with this name and NID was found in the selected firmware database."
            for fn in functions:
                try:
                    extra_name = extra_nids.get((import_nid, int(fn["nid"], 16)))
                except (KeyError, ValueError):
                    extra_name = None
                if extra_name:
                    fn["resolved_name"] = extra_name
                    fn["resolution_source"] = "extra_nid_csv"
                    total_resolved += 1
            continue
        path, db_nid, fn_map, var_map = match
        lib["nid_database"] = str(args.firmware)
        lib["nid_database_file"] = path.name
        lib["database_library_nid"] = f"0x{db_nid:08x}"
        lib["library_nid_matches_database"] = True

        for fn in functions:
            if fn.get("nid"):
                try:
                    fn_nid = int(fn["nid"], 16)
                except ValueError:
                    fn_nid = None
                resolved = fn_map.get(fn_nid) if fn_nid is not None else None
                source = "vita_headers"
                if not resolved and fn_nid is not None:
                    resolved = extra_nids.get((import_nid, fn_nid))
                    source = "extra_nid_csv"
                if resolved:
                    fn["resolved_name"] = resolved
                    fn["resolution_source"] = source
                    total_resolved += 1
        for var in variables:
            if var.get("nid"):
                resolved = var_map.get(int(var["nid"], 16))
                if resolved:
                    var["resolved_name"] = resolved
                    variables_resolved += 1
        summary.append({
            "library": name,
            "library_nid": lib.get("library_nid"),
            "library_nid_matches_database": db_nid == import_nid,
            "functions_in_binary": lib.get("function_count", 0),
            "functions_resolved": sum(bool(x.get("resolved_name")) for x in lib.get("functions", [])),
            "database_functions": len(fn_map),
        })

    report["nid_database"] = f"vita-headers/db/{args.firmware}"
    if args.extra_nid_csv:
        report["extra_nid_csv"] = str(args.extra_nid_csv)
    report["nid_resolution_summary"] = {
        "libraries_with_database": len(summary),
        "functions_total": total_functions,
        "functions_resolved": total_resolved,
        "variables_total": total_variables,
        "variables_resolved": variables_resolved,
        "libraries": summary,
    }
    args.output.write_text(json.dumps(report, indent=2), encoding="utf-8")
    print(f"Libraries with matching DB: {len(summary)}")
    print(f"Function NIDs resolved: {total_resolved}/{total_functions}")
    print(f"Variable NIDs resolved: {variables_resolved}/{total_variables}")
    print(f"JSON report: {args.output}")


if __name__ == "__main__":
    main()
