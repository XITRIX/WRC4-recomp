#!/usr/bin/env python3
"""Readonly-referenced exact padded E9 callbacks in a relocation-free PE32.

No vtable extent or RTTI assumptions: valid code bytes independently prove each
seed. Numeric/UTF16-looking pointers alone never seed ordinary code addresses.
"""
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
    image=module_smoke.pe_fixture();image.extend(b'\0'*0x200)
    for i in (5,9):struct.pack_into('<II',image,0x98+96+i*8,0,0)
    struct.pack_into('<I',image,0x98+56,0x3000);struct.pack_into('<H',image,0x86,3)
    struct.pack_into('<I',image,0x98+0xe0+40+36,0x40000040) # Readonly non-executable reference data.
    section=0x98+0xe0+80;image[section:section+8]=b'.write\0\0'
    for offset,value in ((8,0x200),(12,0x2000),(16,0x200),(20,0x1200),(36,0xc0000040)):struct.pack_into('<I',image,section+offset,value)
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    def stub(rva,target):put(rva,b'\xe9'+struct.pack('<i',target-rva-5)+b'\xcc'*11)
    put(0x1000,b'\xe8'+struct.pack('<i',0x1080-0x1005)+b'\xc3')
    put(0x1080,b'\xb8\x2b\0\0\0\xc3') # Independently discovered only through a direct CALL.
    stub(0x1600,0x1050) # Valid readonly reference, export-known target.
    stub(0x1620,0x1050);put(0x162f,b'\x90') # One incorrect padding byte.
    stub(0x1641,0x1050) # Unaligned entry.
    stub(0x1660,0x1050);put(0x1660,b'\x90') # Wrong opcode.
    stub(0x1680,0x1e00) # Non-executable destination.
    stub(0x16a0,0x1700);put(0x1700,b'\xb8\x63\0\0\0\xc3') # Unreferenced/unknown destination.
    stub(0x16c0,0x1050) # No reference.
    stub(0x16e0,0x1050);put(0x1580,struct.pack('<I',0x4016e0)) # Executable-only reference.
    stub(0x1740,0x1050);put(0x2000,struct.pack('<I',0x401740)) # Writable-only reference.
    stub(0x1760,0x1050);put(0x1d21,struct.pack('<I',0x401760)) # Unaligned readonly reference.
    stub(0x1780,0x1080) # Valid after ordinary direct-call discovery has run.
    for index,rva in enumerate((0x1600,0x1620,0x1641,0x1660,0x1680,0x16a0,0x1065,0x1780)):
        put(0x1d00+4*index,struct.pack('<I',0x400000+rva))
    return image

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdlib.h>
uint8_t* recomp_mem;
void f_00401600(X86*);void f_00401780(X86*);
void recomp_call(X86*c,uint32_t a){abort();}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
int main(void){recomp_mem=calloc(1,8u<<20);assert(recomp_mem);
 for(unsigned i=0;i<2;i++){X86 c={0};c.esp=0x700000;c.eflags=0xad7;push32(&c,0xdeadbeef);if(i)f_00401780(&c);else f_00401600(&c);assert(c.eax==42+i&&c.esp==0x700000&&(c.eflags&0x8d5)==0x8d5);}
 free(recomp_mem);return 0;}
'''


def entries(out):return {int(row['start'],16) for row in csv.DictReader((out/'functions.csv').open())}


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-thin-callbacks-') as temporary:
        root=Path(temporary);image=root/'synthetic.exe';data=fixture();image.write_bytes(data);out=root/'base'
        run(recomp,'lift',str(image),'--out',str(out),'--include-dead','--no-reloc-entries')
        found=entries(out);assert {0x401600,0x401780}<=found
        bad={0x401620,0x401641,0x401660,0x401680,0x4016a0,0x4016c0,0x4016e0,0x401700,0x401740,0x401760,0x401065}
        assert not(found&bad),found&bad
        assert '| &nbsp; referenced padded thin callbacks | 2 |' in (out/'analysis.md').read_text()
        mutable=bytearray(data);struct.pack_into('<I',mutable,0x98+0xe0+40+36,0xc0000040);mutable_image=root/'mutable.exe';mutable_image.write_bytes(mutable)
        run(recomp,'analyze',str(mutable_image),'--out',str(root/'mutable'),'--no-reloc-entries');assert not({0x401600,0x401780}&entries(root/'mutable'))
        one=root/'entries.txt';one.write_text('00401000\n');sparse=root/'sparse'
        run(recomp,'analyze',str(image),'--out',str(sparse),'--only-entries','--entries',str(one));assert not({0x401600,0x401780}&entries(sparse))
        harness=root/'test.c';harness.write_text(HARNESS);binary=root/'run';cc=shutil.which('clang') or shutil.which('cc');assert cc
        run(cc,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary));run(str(binary))
        print('PASS: exact readonly-referenced padded E9 callbacks, independently known destinations, flags/ESP; malformed bytes/refs/targets/numeric pointers/sparse seeding rejected')
if __name__=='__main__':main()
