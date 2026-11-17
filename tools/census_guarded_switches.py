#!/usr/bin/env python3
"""Plan selected full-CFG grafts from fresh reports and cached unresolved jumps.

Read-only unless --out or --entries-out is supplied. This records metadata, not
original executable bytes or guest C. Use recomp analyze with normal entry
configuration to prepare functions.csv/switches.csv before running this tool.
"""
from __future__ import annotations
import argparse
import csv
import json
from pathlib import Path
import re
from supplement_game import read_table,write_if_changed
FUNCTION=re.compile(r'^void f_([0-9A-F]{8})(?:_orig)?\(X86\* c\) \{')
INDEXED_JUMP=re.compile(r'/\* ([0-9A-F]{8}): jmp \[[^\]]*(?:eax|ecx|edx|ebx|esp|ebp|esi|edi) 4[+\-\]]')


def census(cached:Path,report:Path,replacements:Path|None=None)->dict:
    entries=read_table(cached/'src/table.c');owners={};sites=set();old_owners={}
    for source in sorted((cached/'src').glob('gen_*.c')):
        owner=None
        with source.open() as stream:
            for line in stream:
                if match:=FUNCTION.match(line):owner=int(match[1],16)
                if owner is not None:
                    owners[owner]=source.name
                    if jump:=INDEXED_JUMP.search(line):
                        dispatch=int(jump[1],16);sites.add(dispatch);old_owners.setdefault(dispatch,set()).add(owner)
    missing=entries.keys()-owners.keys()
    if missing:raise ValueError(f'{len(missing)} cached table entries have no body')
    regions=[]
    if replacements:
        regions=[(int(item['start'],0),int(item['end'],0)) for item in json.loads(replacements.read_text()).get('functions',[])]
    inside=lambda a:any(lo<=a<hi for lo,hi in regions)
    functions={int(row['start'],16):row for row in csv.DictReader((report/'functions.csv').open())}
    matches={};matched_sites=set();absent=set();manual=set()
    for row in csv.DictReader((report/'switches.csv').open()):
        dispatch=int(row['dispatch'],16);owner=int(row['owner'],16)
        if dispatch not in sites:continue
        matched_sites.add(dispatch)
        if owner not in entries:absent.add(owner);continue
        if inside(owner):manual.add(owner);continue
        matches.setdefault(owner,[]).append({'dispatch':f'{dispatch:08X}','cases':int(row['cases']),'table':row['table']})
    selected=[{'address':f'{a:08X}','chunk':owners[a],'instructions':int(functions[a]['insns']),'switches':matches[a]} for a in sorted(matches)]
    chunks={row['chunk'] for row in selected}
    return {'cached_functions':len(entries),'cached_indexed_dispatches':len(sites),'matched_dispatches':len(matched_sites),
            'unmatched_dispatches':[f'{a:08X}' for a in sorted(sites-matched_sites)],
            'owners_absent_cached_base':[f'{a:08X}' for a in sorted(absent)],'owners_inside_manual_regions':len(manual),
            'selected_functions':len(selected),'selected_instructions':sum(row['instructions'] for row in selected),
            'affected_chunks':len(chunks),'affected_chunk_definitions':sum(chunk in chunks for chunk in owners.values()),'owners':selected}


def main()->int:
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--cached',type=Path,required=True,help='Cached module directory, e.g. generated/main')
    parser.add_argument('--report',type=Path,required=True,help='Fresh full-analysis report directory')
    parser.add_argument('--replacements',type=Path,help='Manual region configuration to exclude')
    parser.add_argument('--out',type=Path,help='Write detailed JSON census metadata')
    parser.add_argument('--entries-out',type=Path,help='Write selected emission-address file')
    args=parser.parse_args()
    try:
        result=census(args.cached,args.report,args.replacements)
        if args.out:write_if_changed(args.out,json.dumps(result,indent=2)+'\n')
        if args.entries_out:
            write_if_changed(args.entries_out,'# Full-discovery switch bodies; no range suppression.\n'+''.join(row['address']+'\n' for row in result['owners']))
        print(json.dumps({k:v for k,v in result.items() if k!='owners'},indent=2))
    except (OSError,ValueError,KeyError) as error:parser.exit(1,f'error: {error}\n')
    return 0
if __name__=='__main__':raise SystemExit(main())
