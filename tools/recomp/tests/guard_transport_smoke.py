#!/usr/bin/env python3
"""Finite range transport, bounded register constants and private stack reloads.

All PE bytes are synthetic. Execute every case/default of accepted shapes and
reject partial/implicit writes, calls, bypasses and mutable stack/map paths.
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
POSITIVE=('push','sse','register','push-pop','stack','mapped')
NEGATIVE=('partial-index','implicit-index','partial-constant','constant-call','constant-bypass','stack-store','stack-base','stack-wrong-slot','stack-global','stack-bypass','push-overwrite','push-sp-clobber','transfer-bypass','push16')


def run(*args):
    p=subprocess.run(args,env=dict(os.environ,RECOMP_NO_GAPSCAN='1'),text=True,capture_output=True)
    if p.returncode:raise AssertionError(f'{args}\n{p.stdout}\n{p.stderr}')
    return p


def fixture(kind):
    data=module_smoke.pe_fixture()
    for i in (0,1,5,9):struct.pack_into('<II',data,0x98+96+i*8,0,0)
    struct.pack_into('<I',data,0x98+16,0x1100);data[0x200:0xa00]=b'\xcc'*0x800
    def put(rva,code):data[rva-0x1000+0x200:rva-0x1000+0x200+len(code)]=code
    def jump(pc,target):return b'\xe9'+struct.pack('<i',target-pc-5)
    code=bytearray(b'\x55\x8b\xec\x83\xec\x08')
    bypass=None
    if kind in ('constant-bypass','stack-bypass','transfer-bypass','push16'):
        code+=b'\x85\xf6\x0f\x84'+b'\0'*4;bypass=len(code)-4
    register=kind in ('register','partial-constant','constant-call','constant-bypass')
    push_pop=kind in ('push-pop','push-overwrite','push-sp-clobber','push16')
    stack=kind.startswith('stack')
    if register:
        code+=b'\xbb\x07\0\0\0\x89\x45\xfc\x8b\xf1'
        if kind=='partial-constant':code+=b'\xfe\xc3'
        if kind=='constant-call':code+=b'\xe8'+struct.pack('<i',0x1600-(0x1100+len(code)+5))
    if push_pop:
        code+=(b'\x66' if kind=='push16' else b'')+b'\x6a\x07\xc1\xfb\x04'
        if kind=='push-overwrite':code+=b'\xc7\x04\x24\x08\0\0\0'
        if kind=='push-sp-clobber':code+=b'\x83\xc4\x04'
        code+=b'\x5a'
    if stack:code+=b'\x89\x45\xfc'
    compare=0x1100+len(code)
    if stack:code+=b'\x83\x7d\xfc\x07' if kind!='stack-global' else b'\x83\x3d'+struct.pack('<I',0x401d00)+b'\x07'
    else:code+=b'\x3b\xc3' if register else b'\x3b\xc2' if push_pop else b'\x83\xf8\x07'
    branch=0x1100+len(code);code+=b'\x0f\x87'+struct.pack('<i',0x1340-branch-6)
    transfer=0x1100+len(code)
    if kind=='stack-store':code+=b'\xc7\x45\xfc\x63\0\0\0'
    if kind=='stack-base':code+=b'\x83\xc5\x04'
    if stack:code+=b'\x8b\x4d'+(b'\xf8' if kind=='stack-wrong-slot' else b'\xfc')
    if kind=='mapped':code+=b'\x0f\xb6\x88'+struct.pack('<I',0x4017c0)
    if kind in ('push','mapped'):code+=b'\x53\x5b\x31\xd2'
    if kind=='sse':code+=b'\xf2\x0f\x10\x0d'+struct.pack('<I',0x4017e0)
    if kind=='partial-index':code+=b'\xb4\0' # AH writes EAX despite matching low byte.
    if kind=='implicit-index':code+=b'\xf7\xe1' # MUL ECX implicitly writes EAX/EDX.
    dispatch=0x1100+len(code);index=1 if stack or kind=='mapped' else 0
    code+=bytes([0xff,0x24,0x85|(index<<3)])+struct.pack('<I',0x401400)
    if bypass is not None:
        target=compare if kind=='constant-bypass' else transfer if kind=='stack-bypass' else dispatch
        struct.pack_into('<i',code,bypass,target-(0x1100+bypass+4))
    put(0x1100,code)
    for i in range(8):
        pc=0x1280+8*i;put(pc,b'\xb8'+struct.pack('<I',100+i)+b'\xeb'+struct.pack('<b',0x12f0-pc-7))
    put(0x12f0,b'\x8b\xe5\x5d\xc3');put(0x1340,b'\xb8\xe7\x03\0\0'+jump(0x1345,0x12f0));put(0x1600,b'\xc3')
    put(0x1400,b''.join(struct.pack('<I',0x401280+8*i) for i in range(8)))
    put(0x1420,struct.pack('<I',0x401600)) # Exact bound excludes this neighboring code pointer.
    put(0x17c0,bytes((i*3+1)%8 for i in range(8)))
    return data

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
 for(unsigned i=0;i<8;i++){wr32(0x401400+4*i,0x401280+8*i);wr8(0x4017c0+i,(i*3+1)%8);}
 const uint32_t values[]={0,1,2,3,4,5,6,7,8,9,0xffffffff};
 for(unsigned i=0;i<sizeof(values)/sizeof(*values);i++){X86 c={0};c.esp=0x700000;c.eax=values[i];c.ecx=100;c.ebp=123;push32(&c,0xdeadbeef);f_00401100(&c);assert(c.esp==0x700000&&c.ebp==123);const uint32_t expected=values[i]<8?100+(@MAPPED@?(values[i]*3+1)%8:values[i]):999;assert(c.eax==expected);}
 free(recomp_mem);return 0;}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-guard-transport-') as temporary:
        root=Path(temporary)
        for kind in (*POSITIVE,*NEGATIVE):
            image=root/f'{kind}.exe';image.write_bytes(fixture(kind));out=root/kind
            run(recomp,'lift',str(image),'--out',str(out),'--include-dead')
            report=(out/'analysis.md').read_text();assert f'| Jump tables / entries | {"1 / 8" if kind in POSITIVE else "0 / 0"} |' in report,(kind,report)
            if kind not in POSITIVE:continue
            source='\n'.join(p.read_text() for p in (out/'src').glob('gen_*.c'));assert 'case 0x4012B8u: goto L_004012B8' in source and 'case 0x401600u:' not in source
            harness=root/'test.c';harness.write_text(HARNESS.replace('@MAPPED@','1' if kind=='mapped' else '0'))
            cc=shutil.which('clang') or shutil.which('cc');assert cc
            for mode,flags in (('debug',['-O0']),('tso-inline',['-O2','-DRECOMP_TSO=1','-DRECOMP_INLINE_GUEST_MEMORY=1'])):
                binary=root/f'run-{kind}-{mode}';run(cc,'-std=c11',*flags,'-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary));run(str(binary))
        print('PASS: 6 finite switch proof shapes at -O0/-O2+TSO+inline, every case/default; 14 partial/implicit-write, call, mutable-stack and bypass cases rejected')
if __name__=='__main__':main()
