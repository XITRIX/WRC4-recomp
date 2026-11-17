#!/usr/bin/env python3
"""Execute a sparse supplemental lift against immutable cached synthetic bodies."""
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
spec=importlib.util.spec_from_file_location('supplement_game',ROOT/'tools/supplement_game.py')
merge=importlib.util.module_from_spec(spec);spec.loader.exec_module(merge)


def run(*args,env=None):
    p=subprocess.run(args,text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE,env=env)
    if p.returncode:raise AssertionError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p


def fixture():
    image=module_smoke.pe_fixture()
    for index in (0,1,5,9):struct.pack_into('<II',image,0x98+96+index*8,0,0)
    image[0x200:0xa00]=b'\xcc'*0x800
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    def call(at,target):return b'\xe8'+struct.pack('<i',target-at-5)
    put(0x1000,call(0x1000,0x1050)+call(0x1005,0x1100)+b'\xc3')
    put(0x1050,b'\x3b\xca\xc3') # CMP ECX,EDX; RET: produces live flags.
    put(0x1100,b'\x03\xd8\xb8\x2a\0\0\0\xc3') # False start adds EBX; true entry1102.
    put(0x1600,call(0x1600,0x1050)+call(0x1605,0x1640)+b'\x0f\x94\xc0\x0f\xb6\xc0\xc3')
    put(0x1640,b'\xbf\x07\0\0\0\xc3') # New direct callee, preserves flags.
    put(0x1680,b'\x3b\xca\xe9'+struct.pack('<i',0x1050-0x1687)) # External tail.
    put(0x1700,b'\x3b\xca\x0f\x84'+struct.pack('<i',0x1790-0x1708)+b'\xff\xd6\xb8\0\0\0\0\xc3')
    put(0x1790,b'\xb8\x4d\0\0\0\xc3') # SEH resume continuation.
    return image

HARNESS=r'''
#include "recomp/host.h"
#include "recomp/seh.h"
#include <cassert>
#include <cstdlib>
#include <cstdio>
uint8_t* recomp_mem;
static recomp_fn find(uint32_t a){for(uint32_t i=0;i<recomp_fn_count;i++)if(recomp_fn_table[i].addr==a)return recomp_fn_table[i].fn;return nullptr;}
extern "C" void recomp_call(X86*c,uint32_t a){if(a==0xff000000){pop32(c);c->eflags=0x203;recomp_resume_at(0x401790);abort();}auto f=find(a);assert(f);f(c);}
extern "C" void recomp_trap(X86*,uint32_t,const char*){abort();}
extern "C" void recomp_unimpl(X86*,uint32_t,const char*){abort();}
extern "C" void recomp_missing_import(X86*,const char*,const char*,uint16_t){abort();}
namespace rt {uint32_t current_teb(){return 0;}uint32_t invoke(X86*,uint32_t,std::initializer_list<uint32_t>,bool){abort();}[[noreturn]]void fatal(const char*,...){abort();}}
static void invoke(X86&c,uint32_t a){push32(&c,0xdeadbeef);auto f=find(a);assert(f);f(&c);assert(c.esp==0x700000);}
int main(){recomp_mem=(uint8_t*)calloc(1,8u<<20);assert(recomp_mem);
 X86 c{};c.esp=0x700000;c.eax=99;c.ebx=13;invoke(c,0x401102);assert(c.eax==42&&c.ebx==13);
 for(unsigned equal=0;equal<2;equal++){c={};c.esp=0x700000;c.ecx=3;c.edx=equal?3:8;invoke(c,0x401600);assert(c.eax==equal&&c.edi==7);assert(bool(c.eflags&0x40)==bool(equal));
 c={};c.esp=0x700000;c.ecx=3;c.edx=equal?3:8;invoke(c,0x401680);assert(bool(c.eflags&0x40)==bool(equal));}
 c={};c.esp=0x700000;c.ecx=1;c.edx=2;c.esi=0xff000000;invoke(c,0x401700);assert(c.eax==77&&(c.eflags&1));
 puts("PASS: sparse real entry avoids false prefix; external call/tail flags, new callee and SEH continuation");
}
'''

def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-supplement-') as temporary:
        root=Path(temporary);image=root/'synthetic.exe';image.write_bytes(fixture());base=root/'base';extra=root/'extra'
        run(recomp,'lift',str(image),'--out',str(base),'--include-dead',env=dict(os.environ,RECOMP_NO_GAPSCAN='1'))
        old={p:hashlib.sha256(p.read_bytes()).digest() for p in base.rglob('*') if p.is_file()}
        addresses=merge.read_table(base/'src/table.c');assert set(addresses)=={0x401000,0x401050,0x401100}
        external=root/'external.txt';external.write_text(''.join(f'{a:08X}\n' for a in addresses))
        entries=root/'entries.txt';entries.write_text('00401102\n00401600\n00401680\n00401700\n')
        run(recomp,'lift',str(image),'--out',str(extra),'--module','extra','--only-entries','--entries',str(entries),'--external-entries',str(external))
        added=merge.read_table(extra/'src/table.c');assert set(added)=={0x401102,0x401600,0x401640,0x401680,0x401700}
        assert merge.merge_table(base/'src/table.c',extra/'src/table.c',root/'merged.c','main')==8
        for path,digest in old.items():assert hashlib.sha256(path.read_bytes()).digest()==digest
        harness=root/'harness.cpp';harness.write_text(HARNESS)
        cc=shutil.which('clang') or shutil.which('cc');cxx=shutil.which('clang++') or shutil.which('c++');assert cc and cxx
        sources=[*sorted((base/'src').glob('gen_*.c')),*sorted((extra/'src').glob('gen_*.c')),root/'merged.c']
        objects=[]
        for i,source in enumerate(sources):
            obj=root/f'{i}.o';run(cc,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),'-c',str(source),'-o',str(obj));objects.append(obj)
        binary=root/'run';run(cxx,'-std=c++17','-O0','-I',str(ROOT/'runtime/include'),str(harness),str(ROOT/'runtime/src/seh.cpp'),*map(str,objects),'-o',str(binary))
        print(run(str(binary)).stdout,end='')
if __name__=='__main__':main()
