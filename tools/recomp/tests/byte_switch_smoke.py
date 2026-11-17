#!/usr/bin/env python3
"""Guarded immutable byte-index maps feeding finite code-pointer switches.

Synthetic original-style .text tables; execute all mappings/defaults with same
and different input/output index registers. Reject mutable, bypassed, truncated
or mismatched maps and pointer tables. No original game data is used.
"""
from pathlib import Path
import os
import re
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


def fixture(kind):
    image=module_smoke.pe_fixture()
    for i in (0,1,5,9):struct.pack_into('<II',image,0x98+96+i*8,0,0)
    struct.pack_into('<I',image,0x98+16,0x1100);image[0x200:0xa00]=b'\xcc'*0x800
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    wide=kind=='wide';source=0 if wide else 2;destination=2 if kind=='same' else 1
    bound=66 if wide else 28;values=[(i*3+1)%2 if wide else (i*5+2)%6 for i in range(bound)]
    table=0x1e00 if kind=='mutable-pointers' else 0x1180
    byte_map=0x1d00 if kind=='mutable-map' else 0x17f0 if kind=='truncated-map' else 0x11a0
    code=bytearray()
    if kind in ('bypass-map','bypass-jump'):code+=b'\x85\xdb\x74\0'
    code+=bytes([0x83,0xf8+source,bound-1,0x7f if kind=='signed' else 0x77,0])
    guard=len(code)-2;map_address=0x1100+len(code)
    base=3 if kind=='wrong-index' else source
    code+=bytes([0x0f,0xb6,0x80|(destination<<3)|base])+struct.pack('<I',0x400000+byte_map)
    dispatch=0x1100+len(code)
    if kind=='clobbered-output':code+=bytes([0x40+destination])
    code+=bytes([0xff,0x24,0x85|(destination<<3)])+struct.pack('<I',0x400000+table)
    code[guard+1]=0x1160-(0x1100+guard+2)
    if kind=='bypass-map':code[3]=map_address-0x1104
    if kind=='bypass-jump':code[3]=dispatch-0x1104
    put(0x1100,code)
    targets=[0x1130,0x1138] if wide else [0x1130,0x1138,0x1140,0x1148,0x1150,0x1160]
    for i in range(5):put(0x1130+8*i,b'\xb8'+struct.pack('<I',10+i)+b'\xc3')
    put(0x1160,b'\x31\xc0\xc3')
    if kind=='bad-map-output':values[7]=255
    for i,target in enumerate(targets):put(table+4*i,struct.pack('<I',0x400000+target))
    put(table+4*len(targets),struct.pack('<I',0x401220)) # Exact inferred bound must not overscan this valid code pointer.
    put(0x1220,b'\xb8\x63\0\0\0\xc3');put(byte_map,bytes(values))
    return image,source,destination,values,targets,table,byte_map

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdlib.h>
uint8_t* recomp_mem;
void f_00401100(X86*);
void recomp_call(X86*c,uint32_t a){abort();}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
int main(void){recomp_mem=calloc(1,8u<<20);assert(recomp_mem);
 const unsigned char map[]={@MAP@};const unsigned targets[]={@TARGETS@};
 for(unsigned i=0;i<sizeof(map);i++)wr8(@BYTE_MAP@+i,map[i]);
 for(unsigned i=0;i<sizeof(targets)/sizeof(*targets);i++)wr32(@TABLE@+4*i,targets[i]);
 for(unsigned i=0;i<sizeof(map)+3;i++){const uint32_t value=i==sizeof(map)+2?0xffffffff:i;X86 c={0};c.esp=0x700000;if(@SOURCE@==0)c.eax=value;else c.edx=value;push32(&c,0xdeadbeef);f_00401100(&c);assert(c.esp==0x700000);const unsigned mapped=value<sizeof(map)?map[value]:99;assert(c.eax==(mapped<5?10+mapped:0));if(@SOURCE@==2&&@DEST@!=2)assert(c.edx==value);}
 free(recomp_mem);return 0;}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-byte-switch-') as temporary:
        root=Path(temporary)
        for kind in ('same','distinct','wide','mutable-map','mutable-pointers','truncated-map','wrong-index','clobbered-output','bypass-map','bypass-jump','signed','bad-map-output'):
            data,source,destination,values,targets,table,byte_map=fixture(kind);image=root/f'{kind}.exe';image.write_bytes(data);out=root/kind
            run(recomp,'lift',str(image),'--out',str(out),'--include-dead');positive=kind in ('same','distinct','wide');report=(out/'analysis.md').read_text()
            expected=f'1 / {len(targets)}' if positive else '0 / 0';assert f'| Jump tables / entries | {expected} |' in report,(kind,report)
            if not positive:continue
            c=HARNESS
            replacements={'MAP':','.join(map(str,values)),'TARGETS':','.join(f'0x{0x400000+t:x}u' for t in targets),'BYTE_MAP':hex(0x400000+byte_map),'TABLE':hex(0x400000+table),'SOURCE':str(source),'DEST':str(destination)}
            for name,value in replacements.items():c=c.replace('@'+name+'@',value)
            harness=root/f'{kind}.c';harness.write_text(c);binary=root/f'run-{kind}';cc=shutil.which('clang') or shutil.which('cc');assert cc
            run(cc,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary));run(str(binary))
        print('PASS: readonly byte-map switches, same/distinct index registers, 28/66 inputs and defaults; 9 mutable/bypass/malformed cases rejected')
if __name__=='__main__':main()
