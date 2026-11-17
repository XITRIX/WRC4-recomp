#!/usr/bin/env python3
"""Guard-proven finite switch recovery in PE32 images with no relocations.

Uses synthetic code/data only. Executes every case, defaults and shared
unregistered epilogue; rejects unguarded, mismatched, bypassed and malformed
pointer tables. An adjacent valid code pointer must never extend the bound.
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


def fixture(kind='ja'):
    image=module_smoke.pe_fixture()
    for i in (0,1,5,9):struct.pack_into('<II',image,0x98+96+i*8,0,0)
    struct.pack_into('<I',image,0x98+16,0x1100)
    image[0x200:0xa00]=b'\xcc'*0x800
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    code=bytearray(b'\x56\x8b\xf1') # PUSH ESI; MOV ESI,ECX
    if kind in ('bypass','branch-bypass'):code+=b'\x85\xd2\x74\0' # TEST EDX; JZ dispatch without bounds.
    compare=b'\x3d'+struct.pack('<I',8 if kind=='jae' else 4097 if kind=='huge' else 7)
    if kind=='missing':compare=b'\x90'*len(compare)
    if kind=='mismatch':compare=b'\x81\xf9'+struct.pack('<I',7) # CMP ECX,7 vs EAX index.
    code+=compare
    if kind=='flags-clobbered':code+=b'\x42' # INC EDX destroys CMP flags.
    branch=len(code);code+=bytes([0x73 if kind=='jae' else 0x7f if kind=='signed' else 0x77,0])
    if kind=='nop':code+=b'\x90'
    if kind=='index-clobbered':code+=b'\x40' # INC EAX between check and table.
    dispatch=0x1100+len(code)
    table=0x1ff4 if kind=='truncated' else 0x1183
    code+=b'\xff\x24\x85'+struct.pack('<I',0x400000+table)
    code[branch+1]=0x1160-(0x1100+branch+2)
    if kind=='bypass':code[6]=dispatch-(0x1100+7)
    if kind=='branch-bypass':code[6]=branch-7
    put(0x1100,code)
    targets=[]
    for i in range(6):
        at=0x1130+i*7;targets.append(at)
        case=b'\xbe'+struct.pack('<I',11+i)+b'\xeb'+bytes([0x1160-(at+7)])
        if i==0 and kind=='case-bypass':case=b'\x83\xc0\x7f\xeb'+struct.pack('<b',dispatch-(at+5))
        put(at,case)
    targets += [0x1160,0x1160]
    put(0x1160,b'\x8b\xc6\x5e\xc3') # Shared epilogue is not an independent entry.
    if kind=='bad-target':targets[3]=0x1fff
    if kind=='table-target':targets[3]=table
    if kind=='zero-target':targets[3]=-0x400000
    # Don't grow the physical file for the deliberately truncated table.
    for i,target in enumerate(targets):
        if table+4*i+4<=0x2000:put(table+4*i,struct.pack('<I',0x400000+target))
    if table==0x1183:put(table+32,struct.pack('<I',0x4011b0))
    put(0x11b0,b'\xb8\xe7\x03\0\0\xc3') # Decoy adjacent to the exact eight-slot table.
    return image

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
 const uint32_t targets[]={0x401130,0x401137,0x40113e,0x401145,0x40114c,0x401153,0x401160,0x401160};
 for(unsigned i=0;i<8;i++)wr32(0x401183+4*i,targets[i]);
 const uint32_t values[]={0,1,2,3,4,5,6,7,8,9,0xffffffff};
 for(unsigned i=0;i<sizeof(values)/sizeof(*values);i++){X86 c={0};c.esp=0x700000;c.eax=values[i];c.ecx=100;c.esi=77;push32(&c,0xdeadbeef);f_00401100(&c);assert(c.esp==0x700000&&c.esi==77);assert(c.eax==(values[i]<6?11+values[i]:100));}
 free(recomp_mem);return 0;
}
'''

def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-stripped-switch-') as temp:
        root=Path(temp)
        for kind in ('ja','jae','nop','missing','mismatch','signed','huge','flags-clobbered','index-clobbered','bad-target','table-target','zero-target','truncated','bypass','branch-bypass','case-bypass'):
            image=root/f'{kind}.exe';image.write_bytes(fixture(kind));out=root/kind
            result=run(recomp,'lift',str(image),'--out',str(out),'--include-dead')
            assert '0 relocations' in result.stdout
            report=(out/'analysis.md').read_text();positive=kind in ('ja','jae','nop')
            assert re.search(r'\| Jump tables / entries \| '+('1 / 8' if positive else '0 / 0')+r' \|',report),(kind,report)
            if positive:
                source='\n'.join(p.read_text() for p in (out/'src').glob('gen_*.c'))
                assert 'case 0x401160u: goto L_00401160' in source and 'L_004011B0' not in source
                harness=root/'test.c';harness.write_text(HARNESS)
                binary=root/f'run-{kind}';compiler=shutil.which('clang') or shutil.which('cc');assert compiler
                run(compiler,'-std=c11','-O0','-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary))
                run(str(binary))
        print('PASS: stripped PE JA/JAE finite tables, every case/shared epilogue/default; 13 malformed/unguarded/bypass cases rejected')
if __name__=='__main__':main()
