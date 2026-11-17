#!/usr/bin/env python3
"""Recover only packed exact known-IAT jump thunk entries from synthetic PE32."""
from pathlib import Path
import csv
import os
import shutil
import struct
import subprocess
import sys
import tempfile
import module_smoke
ROOT=Path(__file__).resolve().parents[3]


def run(*args):
    p=subprocess.run(args,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'),text=True,capture_output=True)
    if p.returncode:raise AssertionError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p


def fixture():
    image=module_smoke.pe_fixture()
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    def thunk(iat):return b'\xff\x25'+struct.pack('<I',iat)
    put(0x1600,thunk(0x401280)*2+thunk(0x401234)) # Two valid contiguous thunks; then a non-IAT address.
    put(0x1640,thunk(0x401280)) # Singleton, possibly a tail jump inside another body.
    put(0x1680,thunk(0x401280)+b'\x90'+thunk(0x401280)) # Separated singleton tails are insufficient.
    put(0x1c00,thunk(0x401280)*3) # Valid-looking data in a non-executable section.
    return image

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdlib.h>
uint8_t* recomp_mem;
void f_00401600(X86*);void f_00401606(X86*);void f_00401050(X86*);
static unsigned dispatches;
void recomp_call(X86*c,uint32_t target){assert(target==0x401050);++dispatches;f_00401050(c);}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
int main(void){recomp_mem=calloc(1,8u<<20);assert(recomp_mem);wr32(0x401280,0x401050);
 for(unsigned i=0;i<2;i++){X86 c={0};c.esp=0x700000;c.eflags=0xad7;push32(&c,0xdeadbeef);if(i)f_00401606(&c);else f_00401600(&c);assert(c.eax==42&&c.esp==0x700000&&(c.eflags&0x8d5)==0x8d5);}
 assert(dispatches==2);free(recomp_mem);return 0;}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-import-thunks-') as temporary:
        root=Path(temporary);image=root/'synthetic.exe';image.write_bytes(fixture());out=root/'base'
        run(recomp,'lift',str(image),'--out',str(out),'--include-dead')
        entries={int(row['start'],16) for row in csv.DictReader((out/'functions.csv').open())}
        assert {0x401600,0x401606}<=entries
        assert not({0x40160c,0x401640,0x401680,0x401687,0x401c00,0x401c06,0x401c0c}&entries)
        assert '| &nbsp; packed import-thunk entries | 2 |' in (out/'analysis.md').read_text()
        entry_file=root/'entries.txt';entry_file.write_text('00401000\n');sparse=root/'sparse'
        run(recomp,'analyze',str(image),'--out',str(sparse),'--only-entries','--entries',str(entry_file))
        sparse_entries={int(row['start'],16) for row in csv.DictReader((sparse/'functions.csv').open())}
        assert sparse_entries=={0x401000}
        harness=root/'test.c';harness.write_text(HARNESS);binary=root/'run';compiler=shutil.which('clang') or shutil.which('cc');assert compiler
        run(compiler,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary))
        run(str(binary))
        print('PASS: packed known-IAT thunk entries execute with flags/stack preserved; singleton/non-IAT/non-code candidates and sparse global seeding rejected')
if __name__=='__main__':main()
