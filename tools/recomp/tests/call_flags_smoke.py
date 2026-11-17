#!/usr/bin/env python3
"""Execute lifted code across function/module boundaries to verify x86 EFLAGS.

Uses synthetic PE files only. Covers the CMP/CALL/JNE MSVC RTC convention,
callee-produced flags, flag-preserving functions, and direct/indirect/IAT tails.
"""
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile
import module_smoke

ROOT = Path(__file__).resolve().parents[3]


def fixture(external=False):
    image=module_smoke.pe_fixture()
    def put(rva,data):
        at=rva-0x1000+0x200
        image[at:at+len(data)]=data
    def u32(at,value):struct.pack_into('<I',image,at,value)
    def r32(rva,value):put(rva,struct.pack('<I',value))
    def call(at,target):return b'\xe8'+struct.pack('<i',target-(at+5))
    def jump(at,target):return b'\xe9'+struct.pack('<i',target-(at+5))
    opt=0x98;base=0x600000 if external else 0x400000
    u32(opt+28,base)
    # These fixtures deliberately have no relocations or static TLS.
    for directory in (5,9):u32(opt+96+directory*8,0);u32(opt+100+directory*8,0)
    put(0x1000,b'\x90'*0x200)
    put(0x1500,b'\x90'*0x300)
    check=b'\x75\x06\xb8\x01\0\0\0\xc3\xb8\0\0\0\0\xc3'
    put(0x1050,check)
    if external:
        u32(opt+16,0x1050)
        u32(opt+96+8,0);u32(opt+100+8,0)
        put(0x1100,b'\x83\xd0\0\xc3')  # adc eax,0; ret
        functions=[('GetAnswer',0x1050),('Carry',0x1100)]
    else:
        # CMP EBP,ESP; CALL a helper whose first instruction consumes ZF.
        put(0x1000,b'\x3b\xec'+call(0x1002,0x1050)+b'\xc3')
        # Callee changes flags; the caller must reload them after return.
        put(0x1080,call(0x1080,0x1100)+b'\x0f\x94\xc0\x0f\xb6\xc0\xc3')
        put(0x1100,b'\x3b\xca\xc3')  # cmp ecx,edx; ret
        put(0x1120,b'\x3b\xc3'+call(0x1122,0x1150)+b'\x0f\x94\xc0\x0f\xb6\xc0\xc3')
        put(0x1150,b'\xbf\xef\xcd\xab\0\xc3')  # MOV preserves all flags
        put(0x1500,b'\x3b\xca'+jump(0x1502,0x1050))
        put(0x1540,b'\x3b\xca\xff\xe6')  # jmp esi
        put(0x1580,b'\x3b\xca\xff\x15'+struct.pack('<I',base+0x1280)+b'\x0f\x94\xc0\x0f\xb6\xc0\xc3')
        put(0x15c0,b'\x3b\xca\xff\x25'+struct.pack('<I',base+0x1280))
        put(0x1600,b'\x3b\xca\xff\xd6\x0f\x94\xc0\x0f\xb6\xc0\xc3')
        put(0x1640,b'\xf9\xff\xd6\xc3')  # STC; CALL ESI; RET
        put(0x1680,b'\x3b\xca\x0f\x84'+struct.pack('<i',0x1050-(0x1682+6))+b'\xb8\0\0\0\0\xc3')
        put(0x17c0,b'\x3b\xca'+check)  # split fallthrough at exported helper
        functions=[('rtc',0x1000),('check',0x1050),('returned',0x1080),('compare',0x1100),('preserved',0x1120),('preserver',0x1150),('direct_tail',0x1500),('indirect_tail',0x1540),('import_call',0x1580),('import_tail',0x15c0),('indirect_call',0x1600),('carry_call',0x1640),('conditional_tail',0x1680),('split_fallthrough',0x17c0),('split_helper',0x17c2)]
    u32(opt+96,0x1800);u32(opt+100,0x600)
    put(0x1800,b'\0'*0x600)
    for off,val in [(16,1),(20,len(functions)),(24,len(functions)),(28,0x1840),(32,0x1880),(36,0x18c0)]:r32(0x1800+off,val)
    name_at=0x1900
    for i,(name,addr) in enumerate(functions):
        r32(0x1840+4*i,addr);r32(0x1880+4*i,name_at);put(0x18c0+2*i,struct.pack('<H',i))
        data=name.encode()+b'\0';put(name_at,data);name_at+=len(data)
    return image


def run(*args):
    p=subprocess.run(args,text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    if p.returncode:raise AssertionError(f'{args}: {p.returncode}\n{p.stdout}\n{p.stderr}')
    return p


HARNESS=r'''
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "recomp/runtime.h"
uint8_t* recomp_mem;
extern const RecompFnEntry flags_recomp_fn_table[],external_recomp_fn_table[];
extern const uint32_t flags_recomp_fn_count,external_recomp_fn_count;
static recomp_fn lookup(uint32_t a){
 for(uint32_t i=0;i<flags_recomp_fn_count;i++)if(flags_recomp_fn_table[i].addr==a)return flags_recomp_fn_table[i].fn;
 for(uint32_t i=0;i<external_recomp_fn_count;i++)if(external_recomp_fn_table[i].addr==a)return external_recomp_fn_table[i].fn;
 fprintf(stderr,"unknown%08x\n",a);abort();
}
void recomp_call(X86*c,uint32_t target){lookup(target)(c);}
void recomp_unimpl(X86*c,uint32_t a,const char*w){fprintf(stderr,"unimpl%s\n",w);abort();}
void recomp_trap(X86*c,uint32_t a,const char*w){fprintf(stderr,"trap%s\n",w);abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
static uint32_t sub_flags(uint32_t a,uint32_t b){uint32_t r=a-b;return (a<b)|(!__builtin_parity(r&255)<<2)|((a^b^r)&16)|((r==0)<<6)|((r>>31)<<7)|((((a^b)&(a^r))>>31)<<11);}
static void invoke(X86*c,uint32_t a){push32(c,0xDEADBEEF);lookup(a)(c);assert(c->esp==0x700000);}
int main(void){
 recomp_mem=calloc(1,8u<<20);assert(recomp_mem);wr32(0x401280,0x601050);
 for(unsigned equal=0;equal<2;equal++){
   X86 c={0};c.esp=0x700000;c.ebp=equal?0x6ffffc:0x6ffff8;c.eflags=equal?0:0x8d5;
   uint32_t f=sub_flags(c.ebp,c.esp-4);invoke(&c,0x401000);assert(c.eax==equal);assert((c.eflags&0x8d5)==f);
   c=(X86){0};c.esp=0x700000;c.ecx=0x80000000;c.edx=equal?c.ecx:1;c.eflags=equal?0:0x8d5;
   f=sub_flags(c.ecx,c.edx);invoke(&c,0x401080);assert(c.eax==equal);assert((c.eflags&0x8d5)==f);
   c=(X86){0};c.esp=0x700000;c.eax=0x1234;c.ebx=equal?c.eax:0x9999;c.eflags=equal?0:0x8d5;
   f=sub_flags(c.eax,c.ebx);invoke(&c,0x401120);assert(c.eax==equal&&c.edi==0xabcdef);assert((c.eflags&0x8d5)==f);
   const uint32_t tests[]={0x401500,0x401540,0x401580,0x4015c0,0x401600,0x401680,0x4017c0};
   for(unsigned i=0;i<sizeof tests/sizeof tests[0];i++){
      c=(X86){0};c.esp=0x700000;c.ecx=0x80000000;c.edx=equal?c.ecx:1;c.eflags=equal?0:0x8d5;c.esi=(i==1)?0x401050:0x601050;
      f=sub_flags(c.ecx,c.edx);invoke(&c,tests[i]);if(c.eax!=equal){fprintf(stderr,"case%x expected%d got%d\n",tests[i],equal,c.eax);abort();}assert((c.eflags&0x8d5)==f);
   }
 }
 X86 c={0};c.esp=0x700000;c.eax=41;c.esi=0x601100;c.eflags=0;invoke(&c,0x401640);assert(c.eax==42&&!(c.eflags&1));
 /* A function containing only MOV and RET must preserve incoming flags. */
 for(uint32_t f=0;f<0x1000;f++){
   c=(X86){0};c.esp=0x700000;c.eflags=f;invoke(&c,0x401150);assert((c.eflags&0x8d5)==(f&0x8d5));
 }
 free(recomp_mem);puts("CALL flags smoke passed: RTC CMP/CALL/JNE, callee output flags, preserving calls/returns, direct/indirect/IAT/module/split tails, ADC carry-in, 4,096 incoming states");return 0;
}
'''


def main():
    recomp=str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-call-flags-') as directory:
        temp=Path(directory);sources=[]
        for name,external in [('flags',False),('external',True)]:
            pe=temp/(name+'.dll');pe.write_bytes(fixture(external));out=temp/name
            run(recomp,'lift',str(pe),'--module',name,'--out',str(out))
            sources += [out/x for x in (out/'sources.txt').read_text().splitlines()]
        harness=temp/'harness.c';harness.write_text(HARNESS)
        compiler=shutil.which('clang') or shutil.which('cc');assert compiler
        exe=temp/'smoke';run(compiler,'-std=c11','-O2','-I',str(ROOT/'runtime/include'),str(harness),*map(str,sources),'-o',str(exe))
        print(run(str(exe)).stdout.strip())


if __name__=='__main__':main()
