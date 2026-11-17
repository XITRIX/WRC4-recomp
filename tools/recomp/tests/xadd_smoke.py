#!/usr/bin/env python3
"""Lift and execute synthetic XADD cases, including contended LOCK operations.

Usage: python3 tools/recomp/tests/xadd_smoke.py build/host/tools/recomp/recomp
All PE inputs are generated here; no game files or CPU emulator are required.
"""
import json
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
MEM = 0x200100
SNAP = 0x210000
STACK = 0x600000
CASES = []


def case(name, bits, modrm, dstreg=0, dstshift=0, srcreg=1, srcshift=0, mem=0, tail=b'', lock=False):
    code = (b'\xf0' if lock else b'') + (b'\x66' if bits == 16 else b'')
    code += bytes((0x0F, 0xC0 if bits == 8 else 0xC1, modrm)) + tail
    CASES.append((name, bits, dstreg, dstshift, srcreg, srcshift, mem, code))


for bits in (8, 16, 32):
    case(f'reg{bits}', bits, 0xC8)
    case(f'same{bits}', bits, 0xC0, srcreg=0)
    case(f'mem{bits}', bits, 0x0D, mem=1, tail=struct.pack('<I', MEM))
    case(f'lock{bits}', bits, 0x0D, mem=1, tail=struct.pack('<I', MEM), lock=True)
case('ah_cl', 8, 0xCC, dstshift=8)
case('ah_al', 8, 0xC4, dstshift=8, srcreg=0)
case('al_ah', 8, 0xE0, srcreg=0, srcshift=8)
case('ah_ah', 8, 0xE4, dstshift=8, srcreg=0, srcshift=8)
case('esp_eax', 32, 0xC4, dstreg=4, srcreg=0)
case('eax_esp', 32, 0xE0, srcreg=4)
case('ea_alias_source', 32, 0x00, srcreg=0, mem=2)
case('esp_ea_alias_source', 32, 0x64, srcreg=4, mem=3, tail=b'\x24\x04')
case('unaligned16', 16, 0x0D, mem=4, tail=struct.pack('<I', MEM + 1))
case('unaligned32', 32, 0x0D, mem=4, tail=struct.pack('<I', MEM + 1))


def fixture():
    image = bytearray(0x3200)
    def u16(at, value): struct.pack_into('<H', image, at, value)
    def u32(at, value): struct.pack_into('<I', image, at, value)
    def put(rva, data):
        at = rva - 0x1000 + 0x200 if rva < 0x4000 else rva - 0x4000 + 0x2200
        image[at:at + len(data)] = data
    def r32(rva, value): put(rva, struct.pack('<I', value))
    u16(0, 0x5A4D); u32(0x3C, 0x80); image[0x80:0x84] = b'PE\0\0'
    u16(0x84, 0x14C); u16(0x86, 2); u16(0x94, 0xE0); u16(0x96, 0x102)
    opt = 0x98
    for off, val in [(16, 0x1000), (28, 0x400000), (32, 0x1000), (36, 0x200), (56, 0x5000), (60, 0x200), (92, 16), (96, 0x4000), (100, 0x1000)]:
        u32(opt + off, val)
    u16(opt, 0x10B)
    for i, (name, va, n, raw, flags) in enumerate([(b'.text', 0x1000, 0x2000, 0x200, 0x60000020), (b'.rdata', 0x4000, 0x1000, 0x2200, 0x40000040)]):
        s = opt + 0xE0 + i * 40
        image[s:s + 8] = name.ljust(8, b'\0')
        for off, val in [(8, n), (12, va), (16, n), (20, raw), (36, flags)]: u32(s + off, val)
    functions = []
    for i, item in enumerate(CASES):
        body = bytearray(item[-1])
        # Preserve every post-instruction register, including a changed ESP,
        # before resetting ESP so PUSHFD itself always has a valid guest stack.
        for r in range(8):
            body += bytes((0x89, 0x05 | (r << 3))) + struct.pack('<I', SNAP + r * 4)
        body += b'\xbc' + struct.pack('<I', STACK) + b'\x9c\x8f\x05' + struct.pack('<I', SNAP + 32) + b'\xc3'
        assert len(body) <= 0x80
        addr = 0x1000 + i * 0x80
        put(addr, body); functions.append((item[0], addr))
    # A minimal function for concurrent LOCK XADD, without shared snapshots.
    addr = 0x1000 + len(functions) * 0x80
    put(addr, b'\xf0\x0f\xc1\x05' + struct.pack('<I', MEM) + b'\xc3')
    functions.append(('concurrent', addr))
    # Deliberately unaligned lock operands must trap before modifying memory.
    for bits in (16, 32):
        addr = 0x1000 + len(functions) * 0x80
        put(addr, b'\xf0' + (b'\x66' if bits == 16 else b'') + b'\x0f\xc1\x08\xc3')
        functions.append((f'trap{bits}', addr))
    n = len(functions)
    for off, val in [(16, 1), (20, n), (24, n), (28, 0x4100), (32, 0x4200), (36, 0x4300)]: r32(0x4000 + off, val)
    text = 0x4400
    for i, (name, addr) in enumerate(functions):
        r32(0x4100 + 4 * i, addr); r32(0x4200 + 4 * i, text)
        put(0x4300 + 2 * i, struct.pack('<H', i))
        value = name.encode() + b'\0'; put(text, value); text += len(value)
    return image


def run(*args):
    proc = subprocess.run(args, text=True, stdout=subprocess.PIPE, stderr=subprocess.PIPE)
    if proc.returncode:
        raise AssertionError(f'{args}: {proc.returncode}\n{proc.stdout}\n{proc.stderr}')
    return proc


HARNESS = r'''
#include <assert.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "recomp/runtime.h"
uint8_t* recomp_mem;
extern const RecompFnEntry xadd_recomp_fn_table[];
extern const uint32_t xadd_recomp_fn_count;
static int trapped;
void recomp_call(X86* c, uint32_t target) { abort(); }
void recomp_unimpl(X86* c, uint32_t addr, const char* what) { fprintf(stderr,"unimpl %s\n",what); abort(); }
void recomp_trap(X86* c, uint32_t addr, const char* what) { assert(!strcmp(what,"unaligned lock xadd")); trapped = 1; }
void recomp_missing_import(X86* c, const char* d, const char* n, uint16_t o) { abort(); }
static recomp_fn lookup(uint32_t address) {
    for (uint32_t i=0;i<xadd_recomp_fn_count;i++) if(xadd_recomp_fn_table[i].addr==address) return xadd_recomp_fn_table[i].fn;
    abort();
}
static uint32_t mask(unsigned bits) { return bits==32 ? UINT32_MAX : (1u<<bits)-1; }
static uint32_t get(const uint32_t* regs,unsigned r,unsigned shift,unsigned bits) {return (regs[r]>>shift)&mask(bits);}
static void set(uint32_t* regs,unsigned r,unsigned shift,unsigned bits,uint32_t v) {
    uint32_t m=mask(bits); regs[r]=(regs[r]&~(m<<shift))|((v&m)<<shift);
}
static uint32_t rng_state=0x57267656;
static uint32_t rnd(void) {rng_state^=rng_state<<13; rng_state^=rng_state>>17; rng_state^=rng_state<<5;return rng_state;}
static uint32_t edge(unsigned bits,unsigned k) {
    uint32_t m=mask(bits),sign=1u<<(bits-1);
    switch(k%6) {case 0:return 0;case 1:return m;case 2:return sign-1;case 3:return sign;case 4:return 1;default:return rnd()&m;}
}
static uint32_t flags(uint32_t a,uint32_t b,uint32_t r,unsigned bits) {
    return ((uint64_t)a+b>mask(bits))|(!__builtin_parity(r&255)<<2)|(((a^b^r)&16))|
           ((r==0)<<6)|(((r>>(bits-1))&1)<<7)|((((~(a^b)&(a^r))>>(bits-1))&1)<<11);
}
struct Case {const char* name;unsigned bits,dr,ds,sr,ss,mem;};
static const struct Case cases[]={CASE_DATA};
static void* worker(void* pointer) {
    uint64_t* sum=pointer;
    X86 c={0}; recomp_fn fn=lookup(CONCURRENT_ADDR);
    for(unsigned i=0;i<50000;i++){c.eax=1;c.esp=0x600000;fn(&c);*sum+=c.eax;}
    return NULL;
}
int main(void) {
    recomp_mem=calloc(1,8u<<20);assert(recomp_mem);
    for(unsigned k=0;k<sizeof(cases)/sizeof(cases[0]);k++) {
        const struct Case* t=&cases[k];recomp_fn fn=lookup(0x401000+k*0x80);
        for(unsigned j=0;j<512;j++) {
            X86 c={0};uint32_t original[8],expected[8];
            for(unsigned r=0;r<8;r++)original[r]=rnd();
            set(original,t->sr,t->ss,t->bits,edge(t->bits,j));
            if(!t->mem)set(original,t->dr,t->ds,t->bits,edge(t->bits,j/6));
            uint32_t ma=t->mem==3?0x600004:t->mem==4?0x200101:0x200100;
            if(t->mem==2)original[0]=ma;
            if(t->mem==3)original[4]=0x600000;
            uint32_t a=t->mem?edge(t->bits,j/6):get(original,t->dr,t->ds,t->bits);
            uint32_t b=get(original,t->sr,t->ss,t->bits),r=(a+b)&mask(t->bits);
            if(t->mem)memcpy(RECOMP_MEM(ma),&a,t->bits/8);
            memcpy(expected,original,sizeof expected);set(expected,t->sr,t->ss,t->bits,a);
            if(!t->mem)set(expected,t->dr,t->ds,t->bits,r);
            memcpy(c.gpr,original,sizeof original); c.eflags=0x202; fn(&c);
            for(unsigned q=0;q<8;q++) if(rd32(0x210000+q*4)!=expected[q]) {
                fprintf(stderr,"%s seed%u reg%u got%x expected%x\n",t->name,j,q,rd32(0x210000+q*4),expected[q]);abort();
            }
            if(t->mem){uint32_t actual=0;memcpy(&actual,RECOMP_MEM(ma),t->bits/8);assert(actual==r);}
            uint32_t actual_flags=rd32(0x210020)&0x8D5,expected_flags=flags(a,b,r,t->bits);
            if(actual_flags!=expected_flags){fprintf(stderr,"%s flags got%x expected%x a%x b%x r%x\n",t->name,actual_flags,expected_flags,a,b,r);abort();}
        }
    }
    for(unsigned i=0;i<2;i++) {
        X86 c={0};c.eax=0x200101;c.ecx=1;c.esp=0x600000;
        wr32(0x200100,0x55667788);trapped=0;lookup(TRAP_ADDR+i*0x80)(&c);
        assert(trapped&&rd32(0x200100)==0x55667788&&c.ecx==1);
    }
    pthread_t threads[4];uint64_t sums[4]={0};wr32(0x200100,0);
    for(unsigned i=0;i<4;i++)assert(!pthread_create(&threads[i],NULL,worker,&sums[i]));
    uint64_t total=0;for(unsigned i=0;i<4;i++){assert(!pthread_join(threads[i],NULL));total+=sums[i];}
    assert(rd32(0x200100)==200000&&total==((uint64_t)200000*199999)/2);
    free(recomp_mem);
    puts("XADD smoke passed: 11,264 edge/random cases, register/EA aliases, all arithmetic flags, unaligned trap, 200,000 contended atomic increments");
    return 0;
}
'''


def main():
    recomp = str(Path(sys.argv[1]).resolve())
    with tempfile.TemporaryDirectory(prefix='wrc4-xadd-smoke-') as directory:
        temp = Path(directory); pe = temp/'xadd.dll'; pe.write_bytes(fixture())
        out = temp/'generated'; run(recomp,'lift',str(pe),'--module','xadd','--out',str(out))
        assert json.loads((out/'module.json').read_text())['unimplemented_sites']==0
        rows = ',\n'.join(json.dumps(name) + ',' + ','.join(map(str,(bits,dr,ds,sr,ss,mem))) for name,bits,dr,ds,sr,ss,mem,_ in CASES)
        rows = ',\n'.join('{'+row+'}' for row in rows.split(',\n'))
        harness = HARNESS.replace('CASE_DATA',rows).replace('CONCURRENT_ADDR',hex(0x401000+len(CASES)*0x80)).replace('TRAP_ADDR',hex(0x401000+(len(CASES)+1)*0x80))
        # X86's public layout exposes registers as named fields, not an array.
        harness=harness.replace('memcpy(c.gpr,original,sizeof original);','memcpy(&c.eax,original,sizeof original);')
        file=temp/'harness.c';file.write_text(harness)
        sources=[out/x for x in (out/'sources.txt').read_text().splitlines()]
        compiler=shutil.which('clang') or shutil.which('cc');assert compiler
        exe=temp/'smoke'
        run(compiler,'-std=c11','-O2','-DRECOMP_TSO=1','-pthread','-I',str(ROOT/'runtime/include'),str(file),*map(str,sources),'-o',str(exe))
        print(run(str(exe)).stdout.strip())


if __name__=='__main__': main()
