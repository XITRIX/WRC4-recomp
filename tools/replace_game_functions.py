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
import tempfile
from supplement_game import ROOT,read_table,write_if_changed,refresh_registry
FUNCTION=re.compile(r'^void (f_[0-9A-F]{8}(?:_orig)?)\(X86\* c\) \{',re.M)
C_TOKEN=re.compile(r'/\*[\s\S]*?\*/|//[^\n]*|"(?:\\[\s\S]|[^"\\])*"|\'(?:\\[\s\S]|[^\'\\])*\'|[{}]')
X87_GROUP=re.compile(
    r'(^    #if !defined\(RECOMP_WATCH\) && !defined\(RECOMP_UNFUSED_X87_MEMORY\)\n'
    r'    \{ /\* x87 memory group [^\n]+ \*/\n.*?^    #else\n)(.*?)^    #endif\n',
    re.M|re.S)
INSTRUCTION_BLOCK=re.compile(r'^(    /\* [0-9A-F]{8}: [^\n]+ \*/\n)    \{\n.*?^    \}\n',re.M|re.S)


def body_end(source:str,match:re.Match)->int:
    depth=1
    for token in C_TOKEN.finditer(source,match.end()):
        value=token.group()
        if value=='{':depth+=1
        elif value=='}':
            depth-=1
            if not depth:return token.end()
    raise ValueError(f'unterminated function body {match.group(1)}')


def span(source:str,name:str)->tuple[int,int]:
    for match in FUNCTION.finditer(source):
        if match.group(1)!=name:continue
        # Do not attach the next hook's forward declaration/comment to this
        # definition. Braces inside generated comments and strings do not count.
        return match.start(),body_end(source,match)
    raise ValueError(f'function body {name} is absent')


def graft_x87_groups(cached:str,emitted:str)->str:
    """Use the fresh arithmetic groups without relifting surrounding x87 code."""
    blocks=list(INSTRUCTION_BLOCK.finditer(cached))
    edits=[]
    for group in X87_GROUP.finditer(emitted):
        original=group[2]
        shape=list(INSTRUCTION_BLOCK.finditer(original))
        if len(shape)!=3 or ''.join(m[0] for m in shape)!=original:
            raise ValueError('invalid emitted x87 memory group fallback')
        comments=[m[1] for m in shape]
        matches=[]
        for i in range(len(blocks)-2):
            candidate=blocks[i:i+3]
            if [m[1] for m in candidate]==comments and all(
                left.end()==right.start() for left,right in zip(candidate,candidate[1:])
            ):
                matches.append((candidate[0].start(),candidate[-1].end()))
        if len(matches)!=1:
            raise ValueError('x87 group must match one contiguous cached instruction sequence')
        lo,hi=matches[0]
        edits.append((lo,hi,group[1]+cached[lo:hi]+'    #endif\n'))
    if not edits:
        raise ValueError('selected function has no x87 memory groups')
    end=0
    pieces=[]
    for lo,hi,replacement in sorted(edits):
        if lo<end:
            raise ValueError('overlapping x87 group selections')
        pieces.extend((cached[end:lo],replacement))
        end=hi
    return ''.join(pieces)+cached[end:]


def addresses(path:Path)->set[int]:
    result=set()
    for number,line in enumerate(path.read_text().splitlines(),1):
        value=line.split('#',1)[0].strip()
        if not value:continue
        if not re.fullmatch(r'(?:0[xX])?[0-9A-Fa-f]{1,8}',value):
            raise ValueError(f'{path}:{number}: malformed address')
        result.add(int(value,16))
    return result


def sha(path:Path)->str:return hashlib.sha256(path.read_bytes()).hexdigest()


def definitions(source:str)->dict[int,tuple[str,str]]:
    result={}
    for match in FUNCTION.finditer(source):
        name=match.group(1);address=int(name[2:10],16)
        if address in result:raise ValueError(f'duplicate source body {name}')
        result[address]=(name,source[match.start():body_end(source,match)])
    return result


def skeleton(source:str)->str:
    # A lifter hook prelude is declaration-only. Normalize it independently of
    # body spans, so adding a hook never changes the preceding function's bytes.
    source=re.sub(r'^void (f_[0-9A-F]{8})_orig\(X86\* c\);\n/\* Host hook: \1 is defined by the host\. \*/\n','',source,flags=re.M)
    parts=[];end=0
    for match in FUNCTION.finditer(source):
        parts.extend((source[end:match.start()],f'BODY_{match.group(1)[2:10]}'))
        end=body_end(source,match)
    return ''.join(parts)+source[end:]


def _prepare(game:Path,recomp:Path,output:Path,module_name:str,config:Path|None,runtime:Path,directory:Path,
             only_replace:Path|None,previous_replacements:Path|None)->tuple[int,int]:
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
    configured_x87={int(a,0) for a in configuration.get('x87_memory_fusion',[])}
    if configured_x87-fresh_entries:
        raise ValueError('x87 memory fusion requires full-discovery replacement entries')
    # A module's normal hooks file may name many cached functions. Only the
    # selected definitions are regenerated here; unselected bodies stay exact.
    hooks=set()
    hooks_file=ROOT/'config'/module_name/'hooks.txt'
    if hooks_file.exists():hooks=addresses(hooks_file)
    configured_hooks=hooks&selected
    if configured_x87&configured_hooks:
        raise ValueError('x87 memory fusion does not replace whole routines or their ABI')
    configured_regions=list(regions);configured_fresh=set(fresh_entries)
    requested=addresses(only_replace) if only_replace else selected
    if not requested or requested-selected:raise ValueError('--only-replace must name nonempty configured replacement entries')
    if previous_replacements and not only_replace:raise ValueError('--previous-replacements requires --only-replace')
    selected_hooks=hooks&requested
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
    published=output/'replacements'/module_name
    prior_mappings={};prior_sources={};prior_header=None
    if only_replace:
        previous=previous_replacements or published
        prior=json.loads((previous/'replacement.json').read_text())
        if prior.get('module')!=module_name or prior.get('sha256')!=digest:
            raise ValueError('previous replacement manifest input identity differs')
        old_regions=[(int(r['start'],0),int(r['end'],0)) for r in prior['regions']]
        old_fresh={int(a,0) for a in prior['full_discovery_functions']}
        old_selected={a for a,_ in old_regions}|old_fresh
        old_x87={int(a,0) for a in prior.get('x87_memory_fusion',[])}
        if (old_x87^configured_x87)-requested:
            raise ValueError('unrequested x87 memory fusion configuration changed')
        if len({a for a,_ in old_regions})!=len(old_regions) or old_fresh&{a for a,_ in old_regions}:
            raise ValueError('previous replacement region metadata is inconsistent')
        if any(r not in regions for r in old_regions) or not old_fresh<=fresh_entries:
            raise ValueError('previous replacement configuration changed; full regeneration is required')
        if selected-old_selected-requested:
            raise ValueError('new configured replacements must all be explicitly refreshed')
        # Old manifests did not fingerprint the generated copies. Their first
        # incremental refresh requires an explicitly selected, trusted snapshot.
        if prior.get('schema_version')!=2 and not previous_replacements:
            raise ValueError('legacy manifest requires --previous-replacements with the trusted restored snapshot')
        if (published/'replacement.json').read_bytes()!=(previous/'replacement.json').read_bytes():
            raise ValueError('published replacement manifest differs from trusted previous snapshot; restore it first')
        if prior.get('schema_version')==2:
            if prior.get('base_table_sha256')!=sha(base/'src/table.c') or prior.get('base_header_sha256')!=sha(base/'src/funcs.h'):
                raise ValueError('previous cached table/header identity differs')
            if prior.get('replacement_header_sha256')!=sha(previous/'src/funcs.h'):
                raise ValueError('previous replacement header changed')
        prior_header=(previous/'src/funcs.h').read_text()
        if (published/'src/funcs.h').read_text()!=prior_header:
            raise ValueError('published replacement header differs from previous snapshot; restore it first')
        base_header=(base/'src/funcs.h').read_text()
        if not prior_header.startswith(base_header):raise ValueError('previous replacement header does not preserve cached header')
        suffix=prior_header[len(base_header):]
        if any(not re.fullmatch(r'void f_[0-9A-F]{8}\(X86\* c\);',line) or int(line[7:15],16) not in existing for line in suffix.splitlines()):
            raise ValueError('previous replacement header has unregistered declarations')
        covered=set();old_hooks=set()
        for mapping in prior['sources']:
            relative=mapping['original'];target=mapping['replacement']
            if not re.fullmatch(re.escape(module_name)+r'/src/gen_\d+\.c',relative) or target!='replacements/'+relative:
                raise ValueError('invalid previous replacement source mapping')
            if relative in prior_mappings:raise ValueError('duplicate previous replacement source mapping')
            original_path=output/relative;source_path=previous/'src'/Path(relative).name
            if mapping['sha256']!=sha(original_path):raise ValueError('previous cached replacement chunk changed')
            if prior.get('schema_version')==2 and mapping.get('replacement_sha256')!=sha(source_path):
                raise ValueError('previous replacement chunk changed')
            text=source_path.read_text()
            if (published/'src'/Path(relative).name).read_text()!=text:
                raise ValueError('published replacement chunk differs from previous snapshot; restore it first')
            original_text=original_path.read_text();old_bodies=definitions(text);base_bodies=definitions(original_text)
            if old_bodies.keys()!=base_bodies.keys() or skeleton(text)!=skeleton(original_text):
                raise ValueError('previous replacement chunk changed outside configured bodies')
            in_chunk=old_selected&old_bodies.keys()
            if not in_chunk:raise ValueError('previous replacement mapping has no configured body')
            covered|=in_chunk
            for address,(name,body) in old_bodies.items():
                if address not in old_selected and (name,body)!=base_bodies[address]:
                    raise ValueError(f'previous unselected cached body f_{address:08X} changed')
                if address in old_selected and name.endswith('_orig'):old_hooks.add(address)
            prior_mappings[relative]=dict(mapping,replacement_sha256=sha(source_path))
            prior_sources[original_path]=text
        if covered!=old_selected:raise ValueError('previous replacement sources do not cover configured entries')
        if 'hooks' in prior and old_hooks!={int(a,0) for a in prior['hooks']}:
            raise ValueError('previous replacement hook metadata differs from bodies')
        if (old_hooks^configured_hooks)&(old_selected-requested):
            raise ValueError('unrequested replacement hook configuration changed')
        regions=[r for r in regions if r[0] in requested]
        fresh_entries&=requested
    lift=directory/'lift'
    directory.mkdir(parents=True,exist_ok=True)
    emission_arguments=[]
    if selected_hooks:
        selected_hooks_file=directory/'hooks.txt'
        write_if_changed(selected_hooks_file,''.join(f'{a:08X}\n' for a in sorted(selected_hooks)))
        emission_arguments+=['--hooks',str(selected_hooks_file)]
    if fused:=configured_x87&requested:
        x87_file=directory/'x87-memory-fusion.txt'
        write_if_changed(x87_file,''.join(f'{a:08X}\n' for a in sorted(fused)))
        emission_arguments+=['--fuse-x87-memory',str(x87_file)]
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
                expected=f'f_{address:08X}'+('_orig' if address in selected_hooks else '')
                if match.group(1)!=expected:raise ValueError(f'generated replacement hook name differs: expected {expected}')
                seen.add(address)
                lo,hi=span(text,match.group(1));body=text[lo:hi]
                if bounds is not None:
                    addresses=[int(v,16) for v in re.findall(r'/\* ([0-9A-F]{8}):',body)]
                    if any(not address<=pc<bounds[address] for pc in addresses):raise ValueError(f'{match.group(1)} decoded instructions outside its verified region')
                bodies[address]=body
        if seen!=requested:raise ValueError('requested generated replacement body is absent')
    if regions:
        entries=directory/'entries.txt';external=directory/'external-entries.txt'
        write_if_changed(entries,''.join(f'{a:08X}\n' for a,_ in regions))
        write_if_changed(external,''.join(f'{a:08X}\n' for a in sorted(existing) if not any(lo<=a<hi for lo,hi in regions)))
        command=[str(recomp),'lift',str(image),'--out',str(lift),'--module',module_name+'_replacement','--only-entries','--include-dead','--entries',str(entries),'--external-entries',str(external)]
        command+=emission_arguments
        if 'image_base' in module:command+=['--image-base',module['image_base']]
        subprocess.run(command,check=True,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'))
        collect(lift,{a for a,_ in regions},dict(regions))
    if fresh_entries:
        fresh=directory/'full-discovery';emission=directory/'emit-entries.txt';links=directory/'link-entries.txt'
        write_if_changed(emission,''.join(f'{a:08X}\n' for a in sorted(fresh_entries)))
        write_if_changed(links,''.join(f'{a:08X}\n' for a in sorted(existing)))
        command=[str(recomp),'lift',str(image),'--out',str(fresh),'--module',module_name+'_selected','--include-dead','--emit-only',str(emission),'--link-entries',str(links)]
        command+=emission_arguments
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
    for a in sorted(requested):
        name=f'f_{a:08X}';candidate=base/f'src/gen_{indices[a]//300:04}.c'
        names={name,name+'_orig'}
        candidates=[candidate] if candidate.exists() and any(m.group(1) in names for m in FUNCTION.finditer(candidate.read_text())) else sorted((base/'src').glob('gen_*.c'))
        for path in candidates:
            text=chunks.get(path,prior_sources.get(path,path.read_text()))
            matches=[m.group(1) for m in FUNCTION.finditer(text) if m.group(1) in names]
            if not matches:continue
            if len(matches)!=1:raise ValueError(f'cached source has duplicate definitions for {name}')
            lo,hi=span(text,matches[0])
            body=bodies[a]
            if a in configured_x87:
                cached=path.read_text()
                start,end=span(cached,name)
                body=graft_x87_groups(cached[start:end],body)
            chunks[path]=text[:lo]+body+text[hi:];break
        else:raise ValueError(f'cached source body {name} is absent')
    mappings=dict(prior_mappings)
    for path,text in chunks.items():
        target=directory/'src'/path.name
        write_if_changed(target,text)
        relative=f'{module_name}/src/{path.name}'
        mappings[relative]={'original':relative,'replacement':f'replacements/{relative}','sha256':sha(path),'replacement_sha256':sha(target)}
    header=prior_header if prior_header is not None else (base/'src/funcs.h').read_text()
    if prior_header is None:
        for address in sorted(existing.keys()-original.keys()):
            declaration=f'void f_{address:08X}(X86* c);\n'
            if declaration not in header:header+=declaration
    else:
        # Preserve this shared copied-chunk header exactly. New unrelated
        # supplements must not invalidate every previously compiled chunk.
        callees={name for body in bodies.values() for name in re.findall(r'\b(f_[0-9A-F]{8})\(c\)',body)}
        if any(f'void {name}(X86* c);' not in header for name in callees):
            raise ValueError('incremental bodies require declarations absent from the preserved header; coordinated header refresh required')
    write_if_changed(directory/'src/funcs.h',header)
    write_if_changed(directory/'replacement.json',json.dumps({'schema_version':2,'module':module_name,'sha256':digest,
        'base_table_sha256':sha(base/'src/table.c'),'base_header_sha256':sha(base/'src/funcs.h'),
        'replacement_header_sha256':sha(directory/'src/funcs.h'),
        'regions':[{'start':hex(a),'end':hex(b)} for a,b in configured_regions],
        'full_discovery_functions':[hex(a) for a in sorted(configured_fresh)],
        'hooks':[hex(a) for a in sorted(configured_hooks)],
        **({'x87_memory_fusion':[hex(a) for a in sorted(configured_x87)]} if configured_x87 else {}),
        'sources':[mappings[k] for k in sorted(mappings)]},indent=2)+'\n')
    return len(requested),len(chunks)


def atomic_write(path:Path,data:bytes)->None:
    if path.exists() and path.read_bytes()==data:return
    path.parent.mkdir(parents=True,exist_ok=True)
    with tempfile.NamedTemporaryFile(dir=path.parent,prefix='.'+path.name+'.',delete=False) as stream:
        temporary=Path(stream.name)
        try:
            stream.write(data);stream.close();os.replace(temporary,path)
        finally:
            temporary.unlink(missing_ok=True)


def replace(game:Path,recomp:Path,output:Path,module_name:str,config:Path|None,runtime:Path,refresh:bool=True,
            only_replace:Path|None=None,previous_replacements:Path|None=None)->None:
    parent=output/'replacements';parent.mkdir(parents=True,exist_ok=True)
    destination=parent/module_name
    with tempfile.TemporaryDirectory(prefix='.'+module_name+'-prepare-',dir=parent) as temporary:
        stage=Path(temporary)
        count,chunks=_prepare(game,recomp,output,module_name,config,runtime,stage,only_replace,previous_replacements)
        files={destination/path.relative_to(stage):path.read_bytes() for path in stage.rglob('*') if path.is_file()}
        # Publishing is serialized by the caller. Preserve the previous source
        # set and registry on any validation/refresh/write failure; each file
        # replacement is atomic. This is not a concurrent-builder snapshot API.
        registry=[output/name for name in ('modules.c','modules.json','sources.txt')]
        modules=json.loads((ROOT/'config/modules.json').read_text())['modules']
        registry += [output/'supplements'/m['module']/'merged_table.c' for m in modules]
        before={path:path.read_bytes() if path.exists() else None for path in [*files,*registry]}
        try:
            for path,data in files.items():atomic_write(path,data)
            if refresh:refresh_registry(output,modules)
        except BaseException:
            for path,data in before.items():
                if data is None:path.unlink(missing_ok=True)
                else:atomic_write(path,data)
            raise
    print(f'Replaced {count} function bodies in {chunks} copied chunks; cached originals unchanged.')


def main()->int:
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--module',default='main')
    parser.add_argument('--game',type=Path,default=ROOT/'WRC 4')
    parser.add_argument('--recomp',type=Path,default=ROOT/'build/host-analysis/tools/recomp/recomp')
    parser.add_argument('--out',type=Path,default=ROOT/'generated')
    parser.add_argument('--config',type=Path)
    parser.add_argument('--runtime-dir',type=Path,default=ROOT/'build/runtime-dlls')
    parser.add_argument('--no-registry',action='store_true',help='Prepare bodies for a coordinated full-lift registry refresh')
    parser.add_argument('--only-replace',type=Path,help='Refresh only these configured entries, carrying forward validated existing replacements')
    parser.add_argument('--previous-replacements',type=Path,help='Trusted restored replacement snapshot, required to upgrade legacy manifests')
    args=parser.parse_args()
    try:
        output=args.out.resolve()
        if output!=ROOT/'generated' and not output.is_relative_to(ROOT/'build'):raise ValueError('--out must remain beneath ignored generated/ or build/')
        replace(args.game.resolve(),args.recomp.resolve(),output,args.module,args.config,args.runtime_dir.resolve(),not args.no_registry,args.only_replace,args.previous_replacements)
    except (OSError,ValueError,subprocess.CalledProcessError) as error:parser.exit(1,f'error: {error}\n')
    return 0
if __name__=='__main__':raise SystemExit(main())
