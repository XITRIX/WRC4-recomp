#!/usr/bin/env python3
"""Selectively regenerate verified function regions while preserving cached chunks.

Configuration identifies true function entries and their original PE extents,
or cached bodies to emit from a complete fresh control-flow analysis.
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
    configuration=json.loads(config.read_text())
    regions=configuration.get('functions',[])
    regions=[(int(r['start'],0),int(r['end'],0)) for r in regions]
    if any(a>=b for a,b in regions):raise ValueError('replacement regions must be nonempty')
    regions.sort()
    if any(b>c for (_,b),(c,_) in zip(regions,regions[1:])):raise ValueError('replacement regions overlap')
    fresh_entries=set()
    if entry_file:=configuration.get('full_discovery_entries'):
        for line in (config.parent/entry_file).read_text().splitlines():
            if value:=line.split('#',1)[0].strip():fresh_entries.add(int(value,16))
        if not fresh_entries:raise ValueError('full-discovery emission entries must be nonempty')
    if not regions and not fresh_entries:raise ValueError('no replacement functions configured')
    if any(lo<=a<hi for a in fresh_entries for lo,hi in regions):raise ValueError('full-discovery entries overlap a manual replacement region')
    selected={a for a,_ in regions}|fresh_entries
    base=output/module_name;info=json.loads((base/'module.json').read_text())
    image=(runtime if module.get('directory')=='runtime' else game)/module['file']
    digest=hashlib.sha256(image.read_bytes()).hexdigest()
    if digest!=module['sha256'] or digest!=info['sha256']:raise ValueError('original/configuration/cached identity differs')
    original=read_table(base/'src/table.c')
    if selected-original.keys():raise ValueError('replacement must refer to a cached function entry')
    existing=dict(original)
    supplement=output/'supplements'/module_name
    record=supplement/'supplement.json'
    if record.exists() and (supplement/'merged_table.c').exists():
        extra=json.loads(record.read_text())
        if extra['base_table_sha256']==hashlib.sha256((base/'src/table.c').read_bytes()).hexdigest():
            existing.update(read_table(supplement/'merged_table.c'))
    directory=output/'replacements'/module_name;lift=directory/'lift'
    directory.mkdir(parents=True,exist_ok=True)
    bodies={}
    def collect(path:Path,requested:set[int],bounds:dict[int,int]|None=None)->None:
        discovered=read_table(path/'src/table.c')
        if set(discovered)!=requested:raise ValueError('replacement discovers a different function set; register dependencies before replacing')
        seen=set()
        for source in (path/'sources.txt').read_text().splitlines():
            if not source.startswith('src/gen_'):continue
            text=(path/source).read_text()
            matches=list(FUNCTION.finditer(text))
            for index,match in enumerate(matches):
                address=int(match.group(1)[2:10],16)
                if address not in requested:raise ValueError('unexpected generated replacement body')
                if address in seen:raise ValueError('duplicate generated replacement body')
                seen.add(address)
                body=text[match.start():matches[index+1].start() if index+1<len(matches) else len(text)]
                if bounds is not None:
                    addresses=[int(v,16) for v in re.findall(r'/\* ([0-9A-F]{8}):',body)]
                    if any(not address<=pc<bounds[address] for pc in addresses):raise ValueError(f'{match.group(1)} decoded instructions outside its verified region')
                bodies[match.group(1)]=body
        if seen!=requested:raise ValueError('requested generated replacement body is absent')
    if regions:
        entries=directory/'entries.txt';external=directory/'external-entries.txt'
        write_if_changed(entries,''.join(f'{a:08X}\n' for a,_ in regions))
        write_if_changed(external,''.join(f'{a:08X}\n' for a in sorted(existing) if not any(lo<=a<hi for lo,hi in regions)))
        command=[str(recomp),'lift',str(image),'--out',str(lift),'--module',module_name+'_replacement','--only-entries','--include-dead','--entries',str(entries),'--external-entries',str(external)]
        if 'image_base' in module:command+=['--image-base',module['image_base']]
        subprocess.run(command,check=True,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'))
        collect(lift,{a for a,_ in regions},dict(regions))
    if fresh_entries:
        fresh=directory/'full-discovery';emission=directory/'emit-entries.txt';links=directory/'link-entries.txt'
        write_if_changed(emission,''.join(f'{a:08X}\n' for a in sorted(fresh_entries)))
        write_if_changed(links,''.join(f'{a:08X}\n' for a in sorted(existing)))
        command=[str(recomp),'lift',str(image),'--out',str(fresh),'--module',module_name+'_selected','--include-dead','--emit-only',str(emission),'--link-entries',str(links)]
        extra=ROOT/'config'/module_name/'entries.txt'
        if extra.exists():command+=['--entries',str(extra)]
        if 'image_base' in module:command+=['--image-base',module['image_base']]
        # This is a whole-image analysis. Never inherit the bounded sparse-lift
        # environment, and never make cached starts external CFG boundaries.
        environment=dict(os.environ);environment.pop('RECOMP_NO_GAPSCAN',None)
        subprocess.run(command,check=True,env=environment)
        dependencies=set(json.loads((fresh/'selection.json').read_text())['external_callees'])
        if dependencies-existing.keys():raise ValueError('selected bodies require uncached direct callees; register them before replacing')
        collect(fresh,fresh_entries)
    chunks={};ordered=sorted(original);indices={a:i for i,a in enumerate(ordered)}
    for a in sorted(selected):
        name=f'f_{a:08X}';candidate=base/f'src/gen_{indices[a]//300:04}.c'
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
    header=(base/'src/funcs.h').read_text()
    for address in sorted(existing.keys()-original.keys()):
        header+=f'void f_{address:08X}(X86* c);\n'
    write_if_changed(directory/'src/funcs.h',header)
    write_if_changed(directory/'replacement.json',json.dumps({'schema_version':1,'module':module_name,'sha256':digest,'regions':[{'start':hex(a),'end':hex(b)} for a,b in regions],'full_discovery_functions':[hex(a) for a in sorted(fresh_entries)],'sources':mappings},indent=2)+'\n')
    if refresh:refresh_registry(output,modules)
    print(f'Replaced {len(selected)} function bodies in {len(chunks)} copied chunks; cached originals unchanged.')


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
