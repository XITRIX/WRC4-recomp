#!/usr/bin/env python3
"""Selective real-function graft and computed-loop flags/constant host depth.

All PE/data/code are synthetic. Each loop executes one million iterations at
-O0 without runtime recursive dispatch. Cached neighboring C stays byte exact.
"""
from pathlib import Path
import hashlib
import importlib.util
import json
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import module_smoke
ROOT=Path(__file__).resolve().parents[3]
sys.path.insert(0,str(ROOT/'tools'))
import replace_game_functions as replace


def run(*args):
    p=subprocess.run(args,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'),text=True,capture_output=True)
    if p.returncode:raise AssertionError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p


def fixture():
    image=module_smoke.pe_fixture()
    for i in (0,1,5,9):struct.pack_into('<II',image,0x98+96+i*8,0,0)
    struct.pack_into('<I',image,0x98+16,0x1100)
    image[0x200:0xa00]=b'\xcc'*0x800
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    def jump(at,target):return b'\xe9'+struct.pack('<i',target-at-5)
    # State dispatch guarded initially by JA + identity LEA, then by JBE loopback.
    put(0x1100,b'\x31\xc0\x83\xf8\x01\x77\x59\x8d\x1b\xff\x24\x85'+struct.pack('<I',0x4011a0))
    put(0x1120,b'\x47\x49\x74\x3c\xb8\x01\0\0\0'+jump(0x1129,0x1180))
    put(0x1140,b'\x47\x49\x74\x1c\x31\xc0'+jump(0x1146,0x1180))
    put(0x1160,b'\x8b\xc7\xc3')
    put(0x1180,b'\x83\xf8\x01\x76'+struct.pack('<b',0x1109-0x1185)+b'\xb8\xef\xbe\xad\xde\xc3')
    put(0x11a0,struct.pack('<II',0x401120,0x401140))
    # Unrecognized register-jump loop: ADC consumes carry propagated across JMP.
    put(0x1700,b'\xba'+struct.pack('<I',0x401709)+b'\xeb\x02')
    put(0x1709,b'\x83\xd0\0\x49\x74\x11\xf9\xff\xe2')
    put(0x1720,b'\xc3')
    return image

HARNESS=r'''
#include "recomp/host.h"
#include "recomp/seh.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
uint8_t* recomp_mem;
extern "C" void f_00401100(X86*);extern "C" void f_00401700(X86*);
static unsigned runtime_dispatches;
extern "C" void recomp_call(X86*,uint32_t){++runtime_dispatches;abort();}
extern "C" void recomp_trap(X86*,uint32_t,const char*){abort();}
extern "C" void recomp_unimpl(X86*,uint32_t,const char*){abort();}
extern "C" void recomp_missing_import(X86*,const char*,const char*,uint16_t){abort();}
namespace rt {uint32_t current_teb(){return 0;}uint32_t invoke(X86*,uint32_t,std::initializer_list<uint32_t>,bool){abort();}[[noreturn]]void fatal(const char*,...){abort();}}
int main(){recomp_mem=(uint8_t*)calloc(1,8u<<20);assert(recomp_mem);wr32(0x4011a0,0x401120);wr32(0x4011a4,0x401140);
 constexpr uint32_t iterations=1000000;X86 c{};c.esp=0x700000;c.ecx=iterations;push32(&c,0xdeadbeef);f_00401100(&c);assert(c.eax==iterations&&c.ecx==0&&c.esp==0x700000);
 c={};c.esp=0x700000;c.ecx=iterations;push32(&c,0xdeadbeef);f_00401700(&c);assert(c.eax==iterations-1&&c.ecx==0&&c.esp==0x700000);assert(!runtime_dispatches);
 puts("PASS: 2 million computed loop iterations at -O0, preserved carry/stack, no recursive dispatch; selective graft preserves cached neighbor bytes");}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-replacement-loop-') as temporary:
        root=Path(temporary);game=root/'game';game.mkdir();image=game/'synthetic.exe';image.write_bytes(fixture());output=root/'build/generated';base=output/'main'
        config=root/'config/main';config.mkdir(parents=True)
        digest=hashlib.sha256(image.read_bytes()).hexdigest()
        (root/'config/modules.json').write_text(json.dumps({'modules':[{'module':'main','file':'synthetic.exe','sha256':digest}]}))
        (config/'replacements.json').write_text(json.dumps({'functions':[{'start':'0x00401100','end':'0x00401200'}]}))
        entries=root/'base-entries.txt';entries.write_text('00401100\n00401700\n')
        external=root/'false-split.txt';external.write_text('00401109\n')
        run(recomp,'lift',str(image),'--out',str(base),'--only-entries','--entries',str(entries),'--external-entries',str(external))
        old={p:hashlib.sha256(p.read_bytes()).digest() for p in base.rglob('*') if p.is_file()}
        cached=(base/'src/gen_0000.c').read_text();lo,hi=replace.span(cached,'f_00401700');neighbor=cached[lo:hi]
        replace.ROOT=root
        replace.replace(game,Path(recomp),output,'main',None,root/'runtime')
        for path,hashed in old.items():assert hashlib.sha256(path.read_bytes()).digest()==hashed
        graft=output/'replacements/main/src/gen_0000.c';new=graft.read_text();lo,hi=replace.span(new,'f_00401700');assert new[lo:hi]==neighbor
        assert 'replacements/main/src/gen_0000.c' in (output/'sources.txt').read_text().splitlines()
        assert 'main/src/gen_0000.c' not in (output/'sources.txt').read_text().splitlines()
        report=(output/'replacements/main/lift/analysis.md').read_text();assert '| Jump tables / entries | 1 / 2 |' in report
        # Exercise the actual full-lift orchestration with a reusable synthetic
        # cache. Old sparse records must be superseded, while configured true
        # function replacements are applied automatically before publishing.
        (root/'tools').mkdir()
        for tool in ('lift_game.py','supplement_game.py','replace_game_functions.py'):
            shutil.copyfile(ROOT/'tools'/tool,root/'tools'/tool)
        stale=output/'supplements/main';stale.mkdir(parents=True)
        (stale/'supplement.json').write_text('{"base_table_sha256":"superseded"}')
        (stale/'merged_table.c').write_text('const int old[]={{0x00401555u, f_00401555}};')
        run(sys.executable,str(root/'tools/lift_game.py'),'--game',str(game),'--out',str(output),
            '--recomp',recomp,'--reuse-lifts')
        for path,hashed in old.items():assert hashlib.sha256(path.read_bytes()).digest()==hashed
        assert '00401555' not in (output/'replacements/main/external-entries.txt').read_text()
        assert 'replacements/main/src/gen_0000.c' in (output/'sources.txt').read_text().splitlines()
        cc=shutil.which('clang') or shutil.which('cc');cxx=shutil.which('clang++') or shutil.which('c++');assert cc and cxx
        source_list=[graft,*[base/p for p in (base/'sources.txt').read_text().splitlines() if not p.startswith('src/gen_')]]
        objects=[]
        for index,source in enumerate(source_list):
            obj=root/f'{index}.o';run(cc,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),'-c',str(source),'-o',str(obj));objects.append(obj)
        harness=root/'harness.cpp';harness.write_text(HARNESS);binary=root/'test'
        run(cxx,'-std=c++17','-O0','-I',str(ROOT/'runtime/include'),str(harness),str(ROOT/'runtime/src/seh.cpp'),*map(str,objects),'-o',str(binary))
        print(run(str(binary)).stdout,end='')
if __name__=='__main__':main()
