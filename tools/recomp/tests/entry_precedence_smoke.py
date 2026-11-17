#!/usr/bin/env python3
"""Authoritative function entries survive overlapping inferred byte-map data.

Synthetic dual-use executable bytes form a valid compressed map and a callable
function. Verify config, image entry, export and TLS seeds plus real execution.
"""
from pathlib import Path
import csv
import shutil
import struct
import sys
import tempfile
import module_smoke
ROOT=Path(__file__).resolve().parents[3]


def fixture(mode):
    data=module_smoke.pe_fixture();data.extend(b'\0'*0x1000)
    for i in (0,1,5,9):struct.pack_into('<II',data,0x98+96+i*8,0,0)
    sec=0x98+0xe0
    struct.pack_into('<II',data,sec+8,0x1800,0x1000);struct.pack_into('<I',data,sec+16,0x1800)
    struct.pack_into('<II',data,sec+40+8,0x800,0x2800);struct.pack_into('<I',data,sec+40+20,0x1a00)
    struct.pack_into('<I',data,0x98+56,0x3000);struct.pack_into('<I',data,0x98+16,0x1210 if mode=='entry' else 0x1100)
    data[0x200:0x1a00]=b'\xcc'*0x1800
    def put(rva,code):data[rva-0x1000+0x200:rva-0x1000+0x200+len(code)]=code
    # All 32 map inputs are immutable; embedded B8/2A/00/00/00/C3 bytes
    # select valid slots of the 196-entry pointer table. Dual use is legal.
    put(0x1100,b'\x83\xf8\x1f\x77\x10\x0f\xb6\x80'+struct.pack('<I',0x401200)+b'\xff\x24\x85'+struct.pack('<I',0x401800)+b'\xcc\xcc\xb8\x07\0\0\0\xc3')
    put(0x1200,b'\0'*32);put(0x1210,b'\xb8\x2a\0\0\0\xc3');put(0x1400,b'\xb8\x63\0\0\0\xc3')
    put(0x1800,struct.pack('<I',0x401400)*196)
    if mode=='export':
        struct.pack_into('<II',data,0x98+96,0x2000,0x100)
        put(0x2000,b'\0'*40)
        for offset,value in ((16,1),(20,1),(24,0),(28,0x2040)):
            put(0x2000+offset,struct.pack('<I',value))
        put(0x2040,struct.pack('<I',0x1210))
    if mode=='tls':
        struct.pack_into('<II',data,0x98+96+9*8,0x2300,24)
        put(0x2300,struct.pack('<IIIIII',0x402800,0x402804,0x402810,0x402400,0,0))
        put(0x2400,struct.pack('<II',0x401210,0))
    return data

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdlib.h>
uint8_t* recomp_mem;
void f_00401210(X86*);
void recomp_call(X86*c,uint32_t a){abort();}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
int main(void){recomp_mem=calloc(1,8u<<20);X86 c={0};c.esp=0x700000;push32(&c,0xdeadbeef);f_00401210(&c);assert(c.eax==42&&c.esp==0x700000);free(recomp_mem);return 0;}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-entry-precedence-') as temporary:
        root=Path(temporary)
        for mode in ('config','entry','export','tls'):
            image=root/f'{mode}.exe';image.write_bytes(fixture(mode));out=root/mode;command=[recomp,'lift',str(image),'--out',str(out),'--include-dead']
            if mode in ('config','entry'):
                entries=root/f'{mode}-entries.txt';entries.write_text('00401100\n' if mode=='entry' else '00401210\n');command+=['--entries',str(entries)]
            module_smoke.run(*command)
            found={int(row['start'],16) for row in csv.DictReader((out/'functions.csv').open())};assert {0x401100,0x401210}<=found,(mode,found)
            assert '| Jump tables / entries | 1 / 196 |' in (out/'analysis.md').read_text()
            harness=root/'harness.c';harness.write_text(HARNESS);cc=shutil.which('clang') or shutil.which('cc');assert cc
            binary=root/f'run-{mode}';module_smoke.run(cc,'-std=c11','-O2','-DRECOMP_TSO=1','-DRECOMP_INLINE_GUEST_MEMORY=1','-I',str(ROOT/'runtime/include'),str(harness),*[str(out/p) for p in (out/'sources.txt').read_text().splitlines()],'-o',str(binary));module_smoke.run(str(binary))
        print('PASS: explicit config, PE entry, export and TLS callback survive overlapping valid byte-map inference and execute original synthetic bytes')
if __name__=='__main__':main()
