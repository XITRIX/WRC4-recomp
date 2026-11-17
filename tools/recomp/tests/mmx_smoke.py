#!/usr/bin/env python3
"""Lift synthetic MMX code and execute it as C, without original game bytes.

Usage: python3 tools/recomp/tests/mmx_smoke.py build/host-analysis/tools/recomp/recomp
Independent Python integer references cover classic MMX and SSE integer additions;
AMD 3DNow is deliberately outside this suite and remains CPUID-disabled.
Physical alias/TOP/tag expectations follow Intel SDM Vol.3A section13.2/table13-2:
https://cdrdv2-public.intel.com/812386/253668-sdm-vol-3a.pdf
The runtime keeps its existing binary64 x87 arithmetic approximation; this is
not an extended-precision or unmasked floating-point exception emulator.
"""
import json
from pathlib import Path
import random
import shutil
import struct
import subprocess
import sys
import tempfile

ROOT = Path(__file__).resolve().parents[3]
MEM, OUT, GUARD = 0x200100, 0x200200, 0x7FBFFC
OPS = dict(paddb=0xfc,paddw=0xfd,paddd=0xfe,paddq=0xd4,
 psubb=0xf8,psubw=0xf9,psubd=0xfa,psubq=0xfb,paddsb=0xec,paddsw=0xed,
 paddusb=0xdc,paddusw=0xdd,psubsb=0xe8,psubsw=0xe9,psubusb=0xd8,psubusw=0xd9,
 pand=0xdb,pandn=0xdf,por=0xeb,pxor=0xef,pcmpeqb=0x74,pcmpeqw=0x75,pcmpeqd=0x76,
 pcmpgtb=0x64,pcmpgtw=0x65,pcmpgtd=0x66,pmullw=0xd5,pmulhw=0xe5,pmulhuw=0xe4,
 pmaddwd=0xf5,pmuludq=0xf4,pavgb=0xe0,pavgw=0xe3,pminub=0xda,pmaxub=0xde,
 pminsw=0xea,pmaxsw=0xee,psadbw=0xf6,packsswb=0x63,packuswb=0x67,packssdw=0x6b,
 punpcklbw=0x60,punpckhbw=0x68,punpcklwd=0x61,punpckhwd=0x69,punpckldq=0x62,punpckhdq=0x6a,
 psllw=0xf1,pslld=0xf2,psllq=0xf3,psrlw=0xd1,psrld=0xd2,psrlq=0xd3,psraw=0xe1,psrad=0xe2)
FUNCTIONS = [(name,bytes((0x0f,op,0xc1))) for name,op in OPS.items()]
def add(name, code): FUNCTIONS.append((name,code))
def address(v): return struct.pack('<I',v)
add('emms',b'\x0f\x77')
add('loadq',b'\x0f\x6f\x05'+address(MEM))
add('storeq',b'\x0f\x7f\x05'+address(OUT))
add('loadd',b'\x0f\x6e\x05'+address(GUARD))
add('stored',b'\x0f\x7e\x05'+address(OUT))
add('gpr_load',b'\x0f\x6e\xc0')
add('gpr_store',b'\x0f\x7e\xc0')
add('narrow_unpack',b'\x0f\x60\x05'+address(GUARD))
add('high_reg',b'\x0f\x6f\xf8\x0f\x7f\x3d'+address(OUT))
add('same_xor',b'\x0f\xef\xc0')
add('shuffle',b'\x0f\x70\xc1\x1b')
add('extract',b'\x0f\xc5\xc1\x06')
add('insert',b'\x0f\xc4\xc0\x05')
add('mask',b'\x0f\xd7\xc1')
add('pi2ps',b'\x0f\x2a\xc1')
add('pi2pd',b'\x66\x0f\x2a\xc1')
add('ps2pi',b'\x0f\x2d\xc1')
add('ttps2pi',b'\x0f\x2c\xc1')
add('pd2pi',b'\x66\x0f\x2d\xc1')
add('ttpd2pi',b'\x66\x0f\x2c\xc1')
add('q2dq',b'\xf3\x0f\xd6\xc1')
add('dq2q',b'\xf2\x0f\xd6\xc1')
add('masked_store',b'\x0f\xf7\xc1')
add('nt_store',b'\x0f\xe7\x05'+address(OUT))
for name,opcode,group in [('psllw',0x71,6),('pslld',0x72,6),('psllq',0x73,6),('psrlw',0x71,2),('psrld',0x72,2),('psrlq',0x73,2),('psraw',0x71,4),('psrad',0x72,4)]:
    for count in (0,1,15,16,31,32,63,64,255):
        add(f'{name}_{count}',bytes((0x0f,opcode,0xc0|(group<<3),count)))
add('x87_then_mmx',b'\xd9\xe8\x0f\x7f\x3d'+address(OUT)+b'\x0f\x77\xd9\xe8\xd9\xe8\xde\xc1\xdd\x1d'+address(OUT+8))
add('raw80_load',b'\xdb\x2d'+address(MEM)+b'\x0f\x7f\x3d'+address(OUT))
add('raw80_store',b'\x0f\x6f\x05'+address(MEM)+b'\xdb\x3d'+address(OUT))

def lanes(q,bits,signed=False):
    a=[(q>>k)&((1<<bits)-1) for k in range(0,64,bits)]
    return [x-(1<<bits) if signed and x>>(bits-1) else x for x in a]
def pack(a,bits): return sum((v&((1<<bits)-1))<<(k*bits) for k,v in enumerate(a))
def sat(v,bits,signed):
    lo=-(1<<(bits-1)) if signed else 0;hi=(1<<(bits-1))-1 if signed else (1<<bits)-1
    return min(hi,max(lo,v))
def expected(name,a,b):
    if name in ('pand','pandn','por','pxor'):return {'pand':a&b,'pandn':~a&b,'por':a|b,'pxor':a^b}[name]
    if name.startswith(('padd','psub')):
        bits={'b':8,'w':16,'d':32,'q':64}[name[-1]];signed='us' not in name
        aa,bb=lanes(a,bits,signed),lanes(b,bits,signed)
        v=[x+y if name.startswith('padd') else x-y for x,y in zip(aa,bb)]
        if 's' in name[4:]:v=[sat(x,bits,signed) for x in v]
        return pack(v,bits)
    if name.startswith(('pcmpeq','pcmpgt')):
        bits={'b':8,'w':16,'d':32}[name[-1]];gt=name.startswith('pcmpgt')
        return pack([-int(x>y if gt else x==y) for x,y in zip(lanes(a,bits,gt),lanes(b,bits,gt))],bits)
    if name.startswith(('psll','psrl','psra')):
        bits={'w':16,'d':32,'q':64}[name[-1]];signed=name.startswith('psra')
        return pack([x>>min(b,bits-1) if signed else 0 if b>=bits else x<<b if name.startswith('psll') else x>>b for x in lanes(a,bits,signed)],bits)
    if name.startswith('punpck'):
        bits={'bw':8,'wd':16,'dq':32}[name[-2:]];aa,bb=lanes(a,bits),lanes(b,bits);half=len(aa)//2;start=half if name.startswith('punpckh') else 0
        return pack([v for xy in zip(aa[start:start+half],bb[start:start+half]) for v in xy],bits)
    if name.startswith('pack'):
        bits=32 if name=='packssdw' else 16;signed=name!='packuswb'
        return pack([sat(v,bits//2,signed) for v in lanes(a,bits,True)+lanes(b,bits,True)],bits//2)
    if name=='pmaddwd':
        mul=[x*y for x,y in zip(lanes(a,16,True),lanes(b,16,True))];return pack([mul[0]+mul[1],mul[2]+mul[3]],32)
    if name=='pmuludq':return (a&0xffffffff)*(b&0xffffffff)
    if name.startswith('pmul'):
        signed=name=='pmulhw';v=[x*y for x,y in zip(lanes(a,16,signed),lanes(b,16,signed))];return pack([x>>16 if name!='pmullw' else x for x in v],16)
    if name=='psadbw':return sum(abs(x-y) for x,y in zip(lanes(a,8),lanes(b,8)))
    bits=8 if name[-1]=='b' else 16;signed=name.endswith('sw');aa,bb=lanes(a,bits,signed),lanes(b,bits,signed)
    return pack([(x+y+1)//2 if name.startswith('pavg') else min(x,y) if name.startswith('pmin') else max(x,y) for x,y in zip(aa,bb)],bits)

def fixture():
    image=bytearray(0x5200)
    def u16(at,v):struct.pack_into('<H',image,at,v)
    def u32(at,v):struct.pack_into('<I',image,at,v)
    def put(rva,data):image[rva-0x1000+0x200:rva-0x1000+0x200+len(data)]=data
    def r32(rva,v):put(rva,address(v))
    u16(0,0x5a4d);u32(0x3c,0x80);image[0x80:0x84]=b'PE\0\0';u16(0x84,0x14c);u16(0x86,1);u16(0x94,0xe0);u16(0x96,0x102)
    opt=0x98;u16(opt,0x10b)
    for off,v in [(16,0x1000),(28,0x400000),(32,0x1000),(36,0x200),(56,0x6000),(60,0x200),(92,16),(96,0x4000),(100,0x2000)]:u32(opt+off,v)
    sec=opt+0xe0;image[sec:sec+8]=b'.text\0\0\0'
    for off,v in [(8,0x5000),(12,0x1000),(16,0x5000),(20,0x200),(36,0x60000020)]:u32(sec+off,v)
    for i,(_,body) in enumerate(FUNCTIONS):assert len(body)<32;put(0x1000+i*32,body+b'\xc3')
    n=len(FUNCTIONS);names=0x4100+4*n;ords=names+4*n;strings=ords+2*n
    for off,v in [(16,1),(20,n),(24,n),(28,0x4100),(32,names),(36,ords)]:r32(0x4000+off,v)
    for i,(name,_) in enumerate(FUNCTIONS):r32(0x4100+4*i,0x1000+i*32);r32(names+4*i,strings);put(ords+2*i,struct.pack('<H',i));value=name.encode()+b'\0';put(strings,value);strings+=len(value)
    assert strings<0x6000
    return image

HARNESS=r'''
#include "recomp/runtime.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
uint8_t* recomp_mem;
extern const RecompFnEntry mmx_recomp_fn_table[];
extern const uint32_t mmx_recomp_fn_count;
void recomp_call(X86*c,uint32_t a){abort();}
void recomp_unimpl(X86*c,uint32_t a,const char*s){fprintf(stderr,"unimpl %x %s\n",a,s);abort();}
void recomp_trap(X86*c,uint32_t a,const char*s){abort();}
void recomp_missing_import(X86*c,const char*d,const char*n,uint16_t o){abort();}
double recomp_rdf80(uint32_t a){return recomp_fp_value(rd64(a),rd16(a+8));}
void recomp_wrf80(uint32_t a,double v){wr64(a,recomp_fp_significand(v));wr16(a+8,recomp_fp_exponent(v));}
static void invoke(unsigned index,X86*c){c->esp=0x600000;wr32(c->esp,0xdeadbeef);for(unsigned k=0;k<mmx_recomp_fn_count;k++)if(mmx_recomp_fn_table[k].addr==0x401000+32*index){mmx_recomp_fn_table[k].fn(c);assert(c->esp==0x600004);return;}abort();}
struct Row{unsigned index;uint64_t a,b,want;};
static const struct Row rows[]={ROWS};
int main(void){
 recomp_mem=mmap(NULL,8u<<20,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANON,-1,0);assert(recomp_mem!=MAP_FAILED);assert(!mprotect(recomp_mem+0x7fc000,16384,PROT_NONE));
 for(unsigned k=0;k<sizeof(rows)/sizeof(*rows);k++){
  X86 c={0};const struct Row*t=rows+k;recomp_mmx_write(&c,0,t->a);recomp_mmx_write(&c,1,t->b);c.ftop=3;c.ftag=0xffff;c.fsw=0xf7ff;c.fcw=0x27f;c.eflags=0xad7;
  invoke(t->index,&c);uint64_t got=recomp_mmx_read(&c,0);if(got!=t->want){fprintf(stderr,"case%u row%u: %016llx != %016llx\n",t->index,k,(unsigned long long)got,(unsigned long long)t->want);abort();}
  if(!(c.ftop==0&&c.ftag==0&&c.fsw==(0xf7ff&~0x3800)&&c.fcw==0x27f&&(c.eflags&0xcd7)==(0xad7&0xcd7))){fprintf(stderr,"state row%u case%u top%u tag%x sw%x cw%x flags%x\n",k,t->index,c.ftop,c.ftag,c.fsw,c.fcw,c.eflags);abort();}
 }
 X86 c={0};uint64_t value=UINT64_C(0xfedcba9876543210);recomp_mmx_write(&c,0,value);c.ftop=5;c.fsw=0xffff;c.fcw=0x37f;invoke(ID_emms,&c);assert(c.ftop==0&&c.ftag==0xffff&&c.fsw==0xc7ff&&c.fcw==0x37f&&recomp_mmx_read(&c,0)==value);
 wr64(MEM,value);invoke(ID_loadq,&c);assert(recomp_mmx_read(&c,0)==value);wr64(OUT-8,0x11223344);wr64(OUT+8,0x55667788);invoke(ID_storeq,&c);assert(rd64(OUT)==value&&rd64(OUT-8)==0x11223344&&rd64(OUT+8)==0x55667788);
 wr32(GUARD,0x87654321);invoke(ID_loadd,&c);assert(recomp_mmx_read(&c,0)==0x87654321);wr64(OUT,UINT64_MAX);invoke(ID_stored,&c);assert(rd64(OUT)==UINT64_C(0xffffffff87654321));
 c.eax=0xaabbccdd;invoke(ID_gpr_load,&c);assert(recomp_mmx_read(&c,0)==0xaabbccdd);c.eax=0;invoke(ID_gpr_store,&c);assert(c.eax==0xaabbccdd);
 recomp_mmx_write(&c,0,UINT64_C(0x0807060504030201));invoke(ID_narrow_unpack,&c);assert(recomp_mmx_read(&c,0)==UINT64_C(0x8704650343022101));
 invoke(ID_high_reg,&c);assert(rd64(OUT)==recomp_mmx_read(&c,0)&&recomp_mmx_read(&c,7)==rd64(OUT));invoke(ID_same_xor,&c);assert(!recomp_mmx_read(&c,0));
 recomp_mmx_write(&c,1,UINT64_C(0x4444333322221111));invoke(ID_shuffle,&c);assert(recomp_mmx_read(&c,0)==UINT64_C(0x1111222233334444));invoke(ID_extract,&c);assert(c.eax==0x3333);c.eax=0xaabbccdd;invoke(ID_insert,&c);assert(recomp_mmx_read(&c,0)==UINT64_C(0x11112222ccdd4444));
 recomp_mmx_write(&c,1,UINT64_C(0x800080ff00808000));invoke(ID_mask,&c);assert(c.eax==0xb6);
 MMX ints;ints.i[0]=-123;ints.i[1]=456;recomp_mmx_write(&c,1,ints.q);c.xmm[0].q[1]=UINT64_C(0x123456789abcdef0);invoke(ID_pi2ps,&c);assert(c.xmm[0].f[0]==-123&&c.xmm[0].f[1]==456&&c.xmm[0].q[1]==UINT64_C(0x123456789abcdef0));invoke(ID_pi2pd,&c);assert(c.xmm[0].d[0]==-123&&c.xmm[0].d[1]==456);
 c.mxcsr=0x1f80;c.xmm[1].f[0]=-1.9f;c.xmm[1].f[1]=2.9f;invoke(ID_ps2pi,&c);MMX got;got.q=recomp_mmx_read(&c,0);assert(got.i[0]==-2&&got.i[1]==3);invoke(ID_ttps2pi,&c);got.q=recomp_mmx_read(&c,0);assert(got.i[0]==-1&&got.i[1]==2);
 c.xmm[1].d[0]=-1.9;c.xmm[1].d[1]=2.9;invoke(ID_pd2pi,&c);got.q=recomp_mmx_read(&c,0);assert(got.i[0]==-2&&got.i[1]==3);invoke(ID_ttpd2pi,&c);got.q=recomp_mmx_read(&c,0);assert(got.i[0]==-1&&got.i[1]==2);
 invoke(ID_q2dq,&c);assert(c.xmm[0].q[0]==recomp_mmx_read(&c,1)&&!c.xmm[0].q[1]);c.xmm[1].q[0]=value;invoke(ID_dq2q,&c);assert(recomp_mmx_read(&c,0)==value);
 memset(RECOMP_MEM(OUT),0x55,8);c.edi=OUT;recomp_mmx_write(&c,0,UINT64_C(0x0807060504030201));recomp_mmx_write(&c,1,UINT64_C(0x800080ff00808000));invoke(ID_masked_store,&c);assert(rd64(OUT)==UINT64_C(0x0855060555030255));invoke(ID_nt_store,&c);assert(rd64(OUT)==recomp_mmx_read(&c,0));
 memset(&c,0,sizeof c);c.fcw=0x37f;c.ftag=0xffff;invoke(ID_x87_then_mmx,&c);assert(rd64(OUT)==UINT64_C(0x8000000000000000)&&rdf64(OUT+8)==2.0&&c.ftag==0xffff);
 wr64(MEM,value);wr16(MEM+8,0x3fff);c.ftop=0;invoke(ID_raw80_load,&c);assert(rd64(OUT)==value);wr64(MEM,value);invoke(ID_raw80_store,&c);assert(rd64(OUT)==value&&rd16(OUT+8)==0xffff);
 /* Cached generated ST lvalues still update numeric state. */
 c.ftop=0;recomp_mmx_write(&c,0,value);c.st[0]=1.5;assert(recomp_mmx_read(&c,0)==UINT64_C(0xc000000000000000));fset(&c,0,2.0);assert(!recomp_fp_raw(&c,0)&&recomp_mmx_read(&c,0)==UINT64_C(0x8000000000000000));
 printf("MMX smoke passed: %zu independent packed/shift cases, exact-width guarded loads, flags/canaries, moves/conversions, physical x87 alias, raw80 and EMMS\n",sizeof(rows)/sizeof(*rows));munmap(recomp_mem,8u<<20);return 0;
}
'''

def run(*args):
    p=subprocess.run(args,text=True,stdout=subprocess.PIPE,stderr=subprocess.PIPE)
    if p.returncode:raise AssertionError(f'{args}: {p.returncode}\n{p.stdout}\n{p.stderr}')
    return p
def main():
    recomp=str(Path(sys.argv[1]).resolve());rng=random.Random(0x4d4d58);rows=[]
    for i,(name,_) in enumerate(FUNCTIONS):
        basic=name in OPS
        if not basic and not(name.startswith(('psll','psrl','psra')) and '_' in name):continue
        op=name.split('_')[0];count=int(name.split('_')[1]) if not basic else None
        for k in range(132):
            a=[0,(1<<64)-1,0x8000800080008000,0x7fff7fff7fff7fff][k] if k<4 else rng.getrandbits(64)
            b=count if count is not None else [0,1,15,16,31,32,63,64,255,1<<32][k%10] if op.startswith(('psll','psrl','psra')) else a if k<4 else rng.getrandbits(64)
            rows.append('{%d,UINT64_C(%d),UINT64_C(%d),UINT64_C(%d)}'%(i,a,b,expected(op,a,b)&((1<<64)-1)))
    with tempfile.TemporaryDirectory(prefix='wrc4-mmx-') as name:
        folder=Path(name);pe=folder/'mmx.dll';pe.write_bytes(fixture());out=folder/'generated'
        run(recomp,'lift',str(pe),'--module','mmx','--out',str(out));manifest=json.loads((out/'module.json').read_text());assert manifest['unimplemented_sites']==0
        harness=HARNESS.replace('ROWS',',\n'.join(rows)).replace('MEM',str(MEM)).replace('OUT',str(OUT)).replace('GUARD',str(GUARD))
        # Keep RECOMP_MEM macro intact after replacing fixture addresses.
        harness=harness.replace('RECOMP_'+str(MEM),'RECOMP_MEM')
        for i,(label,_) in sorted(enumerate(FUNCTIONS),key=lambda x:-len(x[1][0])):harness=harness.replace('ID_'+label,str(i))
        source=folder/'harness.c';source.write_text(harness);exe=folder/'test';compiler=shutil.which('clang') or shutil.which('cc');assert compiler
        sources=[out/x for x in (out/'sources.txt').read_text().splitlines()]
        run(compiler,'-std=c11','-O2','-DRECOMP_TSO=1','-I',str(ROOT/'runtime/include'),str(source),*map(str,sources),'-lm','-o',str(exe));print(run(str(exe)).stdout.strip())
if __name__=='__main__':main()
