#!/usr/bin/env python3
"""Full-CFG selected emission merged with verified-region replacements.

Synthetic looping switch, whole-program SEH helper detection, external direct
calls and unchanged cached neighbors/table. Execute two million iterations at
-O0 through the exact published graft, including both replacement modes.
"""
from pathlib import Path
import hashlib
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import replacement_loop_smoke as loops
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import replace_game_functions as replace


def run(*args,ok=True):
    p=subprocess.run(args,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'),text=True,capture_output=True)
    if bool(p.returncode)==ok:raise AssertionError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-full-graft-') as temporary:
        root=Path(temporary);game=root/'game';game.mkdir();image=game/'synthetic.exe';data=loops.fixture()
        struct.pack_into('<I',data,0x98+16,0x10f0)
        def put(rva,code):data[rva-0x1000+0x200:rva-0x1000+0x200+len(code)]=code
        # One selected caller + nine unrelated callers identify an external
        # MSVC-style SEH helper. Looking only at emitted bodies misses it.
        put(0x10f0,b'\xe8'+struct.pack('<i',0x1600-0x10f5)+b'\xeb\x09')
        put(0x1400,b'\xe9'+struct.pack('<i',0x1610-0x1405))
        put(0x1610,b'\x83\xd0\0\xc3')
        put(0x1600,b'\x64\xa1\0\0\0\0\x64\xa3\0\0\0\0\xc3')
        for i in range(9):
            pc=0x1500+16*i;put(pc,b'\xe8'+struct.pack('<i',0x1600-pc-5)+b'\xc3')
        image.write_bytes(data);digest=hashlib.sha256(data).hexdigest()
        config=root/'config/main';config.mkdir(parents=True)
        (root/'config/modules.json').write_text(json.dumps({'modules':[{'module':'main','file':image.name,'sha256':digest}]}))
        entries=config/'entries.txt';entries.write_text('# '+'long comment '*40+'\n004010F0\n 00401400 # tail callback\n00401600\n00401610\n00401700\n'+''.join(f'{0x401500+16*i:08X}\n' for i in range(9)))
        (config/'selected.txt').write_text('# Full-discovery bodies, no extent suppression.\n004010F0\n00401400\n')
        settings=config/'replacements.json';settings.write_text(json.dumps({'functions':[{'start':'0x00401700','end':'0x00401730'}],'full_discovery_entries':'selected.txt'}))
        output=root/'build/generated';base=output/'main';false=root/'false.txt';false.write_text('00401109\n')
        baseline=run(recomp,'lift',str(image),'--out',str(base),'--include-dead','--only-entries','--entries',str(entries),'--external-entries',str(false))
        assert '14 extra entry points' in baseline.stdout
        old={p:hashlib.sha256(p.read_bytes()).digest() for p in base.rglob('*') if p.is_file()}
        original=(base/'src/gen_0000.c').read_text();lo,hi=replace.span(original,'f_00401600');neighbor=original[lo:hi]
        replace.ROOT=root
        replace.replace(game,Path(recomp),output,'main',None,root/'runtime')
        for p,digest in old.items():assert hashlib.sha256(p.read_bytes()).digest()==digest
        directory=output/'replacements/main';graft=directory/'src/gen_0000.c';source=graft.read_text()
        lo,hi=replace.span(source,'f_00401600');assert source[lo:hi]==neighbor
        lo,hi=replace.span(source,'f_004010F0');selected=source[lo:hi]
        assert 'recomp_frame_enter' in selected # Whole-program SEH summary survives emission filtering.
        assert 'f_00401600(c)' in selected # Existing direct call is retained.
        assert 'switch (' in selected and 'goto L_00401120' in selected
        assert 'L_00401140:' in selected and 'L_00401180:' in selected
        record=json.loads((directory/'replacement.json').read_text());assert record['full_discovery_functions']==['0x4010f0','0x401400'] and len(record['sources'])==1
        manifest=json.loads((directory/'full-discovery/selection.json').read_text());assert manifest['external_callees']==[0x401600,0x401610] and manifest['discovered_functions']>=12
        # Reject absent selected entries, incompatible sparse mode, malformed
        # files, and a newly discovered direct dependency absent from the cache.
        bad=root/'bad.txt';bad.write_text('00401111\n')
        run(recomp,'lift',str(image),'--out',str(root/'bad'),'--emit-only',str(bad),ok=False)
        run(recomp,'lift',str(image),'--out',str(root/'bad'),'--only-entries','--entries',str(entries),'--emit-only',str(bad),ok=False)
        run(recomp,'lift',str(image),'--out',str(root/'bad'),'--entries',str(root/'missing.txt'),ok=False)
        bad.write_text('004010F0 trailing\n');run(recomp,'lift',str(image),'--out',str(root/'bad'),'--emit-only',str(bad),ok=False)
        # Compile exact published graft plus unchanged metadata, not analysis C.
        cc=shutil.which('clang') or shutil.which('cc');cxx=shutil.which('clang++') or shutil.which('c++');assert cc and cxx
        harness=root/'harness.cpp';harness.write_text(loops.HARNESS.replace('f_00401100','f_004010F0').replace('extern \"C\" void f_00401700(X86*);','extern \"C\" void f_00401700(X86*);extern \"C\" void f_00401400(X86*);').replace(' puts(\"PASS:', ' c={};c.esp=0x700000;c.eax=41;c.eflags=1;push32(&c,0xdeadbeef);f_00401400(&c);assert(c.eax==42&&c.esp==0x700000);\n puts(\"PASS:'))
        for name,flags in (('debug',['-O0']),('optimized-tso-inline',['-O2','-DRECOMP_TSO=1','-DRECOMP_INLINE_GUEST_MEMORY=1'])):
            objects=[]
            for i,path in enumerate([graft,*[base/p for p in (base/'sources.txt').read_text().splitlines() if not p.startswith('src/gen_')]]):
                obj=root/f'{name}-{i}.o';run(cc,'-std=c11',*flags,'-I',str(ROOT/'runtime/include'),'-c',str(path),'-o',str(obj));objects.append(obj)
            binary=root/f'test-{name}'
            run(cxx,'-std=c++17',*flags,'-I',str(ROOT/'runtime/include'),str(harness),str(ROOT/'runtime/src/seh.cpp'),*map(str,objects),'-o',str(binary));run(str(binary))
        # Missing dependency must fail before publishing any replacement chunk.
        table=base/'src/table.c';table.write_text('\n'.join(line for line in table.read_text().splitlines() if '{0x00401610u,' not in line)+'\n')
        try:replace.replace(game,Path(recomp),output,'main',None,root/'runtime')
        except ValueError as error:assert 'uncached direct callees' in str(error)
        else:raise AssertionError('uncached dependency accepted')
        assert graft.read_text()==source
        print('PASS: full-CFG graft + manual regions, whole-program SEH, direct callees, 4 million local loop iterations at -O0 and -O2 with TSO/inline memory, immutable base/neighbor and dependency rejection')
if __name__=='__main__':main()
