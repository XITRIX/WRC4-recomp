#!/usr/bin/env python3
"""Decoded MOV/PUSH registration of exact padded callbacks without readonly refs."""
from pathlib import Path
import shutil
import struct
import sys
import tempfile
import thin_callbacks_smoke as thin
ROOT=Path(__file__).resolve().parents[3]

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdlib.h>
uint8_t* recomp_mem;
void f_00401000(X86*);void f_00401610(X86*);void f_00401630(X86*);void f_00401650(X86*);
void recomp_call(X86*c,uint32_t a){abort();}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
int main(void){recomp_mem=calloc(1,8u<<20);assert(recomp_mem);X86 c={0};c.esp=0x700000;push32(&c,0xdeadbeef);f_00401000(&c);assert(c.eax==43&&c.esp==0x700000&&rd32(0x402000)==0x401630);
 for(unsigned i=0;i<3;i++){c=(X86){0};c.esp=0x700000;c.eflags=0xad7;push32(&c,0xdeadbeef);if(i==0)f_00401610(&c);else if(i==1)f_00401630(&c);else f_00401650(&c);assert(c.eax==42&&c.esp==0x700000&&(c.eflags&0x8d5)==0x8d5);}
 free(recomp_mem);return 0;}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-immediate-callbacks-') as temporary:
        root=Path(temporary);data=thin.fixture()
        def put(rva,code):data[rva-0x1000+0x200:rva-0x1000+0x200+len(code)]=code
        for rva in (0x1610,0x1630,0x1650):put(rva,b'\xe9'+struct.pack('<i',0x1050-rva-5)+b'\xcc'*11)
        code=bytearray(b'\xb8'+struct.pack('<I',0x401610)) # MOV register, callback
        code+=b'\xc7\x05'+struct.pack('<II',0x402000,0x401630) # MOV memory, callback
        code+=b'\x68'+struct.pack('<I',0x401650)+b'\x83\xc4\x04' # PUSH callback
        for bad in (0x401620,0x401641,0x401660,0x401680,0x4016a0,0x401065):code+=b'\xb8'+struct.pack('<I',bad)
        code+=b'\xe8'+struct.pack('<i',0x1080-(0x1000+len(code)+5))+b'\xc3';assert len(code)<0x50;put(0x1000,code)
        put(0x1580,b'\xb8'+struct.pack('<I',0x4016e0)+b'\xc3') # Undecoded bytes are not registration evidence.
        image=root/'synthetic.exe';image.write_bytes(data);out=root/'full';thin.run(recomp,'lift',str(image),'--out',str(out),'--include-dead','--no-reloc-entries')
        found=thin.entries(out);assert {0x401610,0x401630,0x401650}<=found
        assert not found&{0x401620,0x401641,0x401660,0x401680,0x4016a0,0x401065,0x4016e0,0x401700,0x401740,0x401760}
        one=root/'entries.txt';one.write_text('00401000\n');thin.run(recomp,'analyze',str(image),'--out',str(root/'sparse'),'--only-entries','--entries',str(one));assert not {0x401610,0x401630,0x401650}&thin.entries(root/'sparse')
        harness=root/'harness.c';harness.write_text(HARNESS);cc=shutil.which('clang') or shutil.which('cc');assert cc
        for mode,flags in (('debug',['-O0']),('tso-inline',['-O2','-DRECOMP_TSO=1','-DRECOMP_INLINE_GUEST_MEMORY=1'])):
            binary=root/mode;thin.run(cc,'-std=c11',*flags,'-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary));thin.run(str(binary))
        print('PASS: decoded MOV register/memory and PUSH callback registrations execute at -O0/-O2+TSO+inline; malformed/unknown/unreachable refs and sparse seeding rejected')
if __name__=='__main__':main()
