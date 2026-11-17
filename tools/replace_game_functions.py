#!/usr/bin/env python3
"""Selectively regenerate verified function regions while preserving cached chunks.

Configuration identifies true function entries and their original PE extents.
Internal cached entries are excluded as discovery boundaries so computed loops
remain within one native frame. New C bodies are grafted reproducibly into
copies of the affected chunks; original generated bodies/headers stay intact.
"""
from __future__ import annotations
import argparse
import hashlib
import json
from pathlib import Path
import re
import subprocess
import os
from supplement_game import ROOT,read_table,write_if_changed,refresh_registry
FUNCTION=re.compile(r'^void (f_[0-9A-F]{8}(?:_orig)?)\(X86\* c\) \{',re.M)


def span(source:str,name:str)->tuple[int,int]:
    functions=list(FUNCTION.finditer(source))
    for index,match in enumerate(functions):
        if match.group(1)==name:return match.start(),functions[index+1].start() if index+1<len(functions) else len(source)
    raise ValueError(f'function body {name} is absent')


def replace(game:Path,recomp:Path,output:Path,module_name:str,config:Path|None,runtime:Path,refresh:bool=True)->None:
    modules=json.loads((ROOT/'config/modules.json').read_text())['modules']
    module=next((m for m in modules if m['module']==module_name),None)
    if not module:raise ValueError(f'unknown module {module_name}')
    config=config or ROOT/'config'/module_name/'replacements.json'
    regions=json.loads(config.read_text())['functions']
    regions=[(int(r['start'],0),int(r['end'],0)) for r in regions]
    if not regions or any(a>=b for a,b in regions):raise ValueError('replacement regions must be nonempty')
    regions.sort()
    if any(b>c for (_,b),(c,_) in zip(regions,regions[1:])):raise ValueError('replacement regions overlap')
    base=output/module_name;info=json.loads((base/'module.json').read_text())
    image=(runtime if module.get('directory')=='runtime' else game)/module['file']
    digest=hashlib.sha256(image.read_bytes()).hexdigest()
    if digest!=module['sha256'] or digest!=info['sha256']:raise ValueError('original/configuration/cached identity differs')
    original=read_table(base/'src/table.c')
    if any(a not in original for a,_ in regions):raise ValueError('replacement must refer to a cached true function entry')
    existing=dict(original)
    supplement=output/'supplements'/module_name
    record=supplement/'supplement.json'
    if record.exists() and (supplement/'merged_table.c').exists():
        extra=json.loads(record.read_text())
        if extra['base_table_sha256']==hashlib.sha256((base/'src/table.c').read_bytes()).hexdigest():
            existing.update(read_table(supplement/'merged_table.c'))
    directory=output/'replacements'/module_name;lift=directory/'lift'
    directory.mkdir(parents=True,exist_ok=True)
    entries=directory/'entries.txt';external=directory/'external-entries.txt'
    write_if_changed(entries,''.join(f'{a:08X}\n' for a,_ in regions))
    write_if_changed(external,''.join(f'{a:08X}\n' for a in sorted(existing) if not any(lo<=a<hi for lo,hi in regions)))
    command=[str(recomp),'lift',str(image),'--out',str(lift),'--module',module_name+'_replacement','--only-entries','--include-dead','--entries',str(entries),'--external-entries',str(external)]
    if 'image_base' in module:command+=['--image-base',module['image_base']]
    subprocess.run(command,check=True,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'))
    discovered=read_table(lift/'src/table.c')
    if set(discovered)!={a for a,_ in regions}:raise ValueError('replacement discovers new function entries; register these dependencies before replacing')
    bodies={}
    for path in sorted((lift/'src').glob('gen_*.c')):
        text=path.read_text()
        for a,b in regions:
            name=f'f_{a:08X}'
            if not any(m.group(1)==name for m in FUNCTION.finditer(text)):continue
            lo,hi=span(text,name);body=text[lo:hi]
            addresses=[int(v,16) for v in re.findall(r'/\* ([0-9A-F]{8}):',body)]
            if any(not a<=address<b for address in addresses):raise ValueError(f'{name} decoded instructions outside its verified region')
            bodies[name]=body
    chunks={};ordered=sorted(original)
    for a,_ in regions:
        name=f'f_{a:08X}';candidate=base/f'src/gen_{ordered.index(a)//300:04}.c'
        candidates=[candidate] if candidate.exists() and any(m.group(1)==name for m in FUNCTION.finditer(candidate.read_text())) else sorted((base/'src').glob('gen_*.c'))
        for path in candidates:
            text=chunks.get(path,path.read_text())
            try:lo,hi=span(text,name)
            except ValueError:continue
            chunks[path]=text[:lo]+bodies[name]+text[hi:];break
        else:raise ValueError(f'cached source body {name} is absent')
    mappings=[]
    for path,text in chunks.items():
        target=directory/'src'/path.name
        write_if_changed(target,text)
        mappings.append({'original':f'{module_name}/src/{path.name}','replacement':f'replacements/{module_name}/src/{path.name}','sha256':hashlib.sha256(path.read_bytes()).hexdigest()})
    write_if_changed(directory/'src/funcs.h',(base/'src/funcs.h').read_text())
    write_if_changed(directory/'replacement.json',json.dumps({'schema_version':1,'module':module_name,'sha256':digest,'regions':[{'start':hex(a),'end':hex(b)} for a,b in regions],'sources':mappings},indent=2)+'\n')
    if refresh:refresh_registry(output,modules)
    print(f'Replaced {len(regions)} function bodies in {len(chunks)} copied chunks; cached originals unchanged.')


def main()->int:
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--module',default='main')
    parser.add_argument('--game',type=Path,default=ROOT/'WRC 4')
    parser.add_argument('--recomp',type=Path,default=ROOT/'build/host-analysis/tools/recomp/recomp')
    parser.add_argument('--out',type=Path,default=ROOT/'generated')
    parser.add_argument('--config',type=Path)
    parser.add_argument('--runtime-dir',type=Path,default=ROOT/'build/runtime-dlls')
    parser.add_argument('--no-registry',action='store_true',help='Prepare bodies for a coordinated full-lift registry refresh')
    args=parser.parse_args()
    try:
        output=args.out.resolve()
        if output!=ROOT/'generated' and not output.is_relative_to(ROOT/'build'):raise ValueError('--out must remain beneath ignored generated/ or build/')
        replace(args.game.resolve(),args.recomp.resolve(),output,args.module,args.config,args.runtime_dir.resolve(),not args.no_registry)
    except (OSError,ValueError,subprocess.CalledProcessError) as error:parser.exit(1,f'error: {error}\n')
    return 0
if __name__=='__main__':raise SystemExit(main())
