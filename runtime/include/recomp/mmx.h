/* Included by x86.h after X86 and memory helpers. Intel SDM Vol.1 sections
 * 9.6.2/9.6.8: MMn is the physical x87 significand, independent of TOP.
 * All MMX instructions set TOP=0/tags=valid; writes set sign/exponent=FFFF.
 * EMMS sets empty tags, retaining data/control/other status bits.
 * Arithmetic x87 precision remains the runtime's existing binary64 model. */
#ifndef RECOMP_MMX_H
#define RECOMP_MMX_H
typedef union MMX {uint64_t q;int64_t sq;uint32_t u[2];int32_t i[2];uint16_t w[4];int16_t sw[4];uint8_t b[8];int8_t sb[8];} MMX;
static inline uint64_t recomp_double_bits(double v){uint64_t u;memcpy(&u,&v,8);return u;}
/* Cached lifts use ST as a C lvalue. Changed numeric bits invalidate the raw
 * snapshot; newly lifted arithmetic uses fset and invalidates explicitly.
 * An old cached write producing identical NaN bits cannot be distinguished
 * from a read: this remains a limitation of the binary64 x87 approximation,
 * not a claim to emulate all extended-precision/exception/payload behavior. */
static inline int recomp_fp_raw(X86*c,unsigned r){return (c->fp_raw_mask&(1u<<r))&&c->fp_snapshot[r]==recomp_double_bits(c->st[r]);}
static inline uint64_t recomp_fp_significand(double v){
    uint64_t u=recomp_double_bits(v),frac=u&UINT64_C(0x000FFFFFFFFFFFFF);unsigned exp=(unsigned)(u>>52)&2047;
    if(!exp){if(!frac)return 0;return frac<<(__builtin_clzll(frac));}
    return UINT64_C(0x8000000000000000)|(frac<<11);
}
static inline uint16_t recomp_fp_exponent(double v){
    uint64_t u=recomp_double_bits(v),frac=u&UINT64_C(0x000FFFFFFFFFFFFF);unsigned e=(unsigned)(u>>52)&2047,sign=(unsigned)(u>>48)&0x8000;
    if(!e)return (uint16_t)(sign|(frac?16383-1022-(__builtin_clzll(frac)-11):0));
    return (uint16_t)(sign|(e==2047?32767:e+16383-1023));
}
static inline double recomp_fp_value(uint64_t sig,uint16_t se){
    unsigned e=se&32767;double v;
    if(e==32767){if(sig==UINT64_C(0x8000000000000000))v=INFINITY;else{uint64_t bits=UINT64_C(0x7FF0000000000000)|((sig>>11)&UINT64_C(0x000FFFFFFFFFFFFF));if(!(bits&UINT64_C(0x000FFFFFFFFFFFFF)))bits|=UINT64_C(0x0008000000000000);memcpy(&v,&bits,8);}}
    else if(e&&!(sig>>63))v=NAN; /* unsupported extended encoding */
    else v=ldexp((double)sig,(e?(int)e:1)-16383-63);
    return se&0x8000?-v:v;
}
static inline void recomp_fp_store_raw(X86*c,unsigned r,uint64_t sig,uint16_t se){
    c->fp_sig[r]=sig;c->fp_exp[r]=se;c->st[r]=recomp_fp_value(sig,se);c->fp_snapshot[r]=recomp_double_bits(c->st[r]);c->fp_raw_mask|=(uint8_t)(1u<<r);
}
static inline void recomp_mmx_touch(X86*c){c->ftop=0;c->fsw&=(uint16_t)~0x3800;c->ftag=0;}
static inline uint64_t recomp_mmx_read(X86*c,unsigned r){return recomp_fp_raw(c,r)?c->fp_sig[r]:recomp_fp_significand(c->st[r]);}
static inline void recomp_mmx_write(X86*c,unsigned r,uint64_t value){recomp_fp_store_raw(c,r,value,0xFFFF);recomp_mmx_touch(c);}
static inline void recomp_emms(X86*c){c->ftop=0;c->fsw&=(uint16_t)~0x3800;c->ftag=0xFFFF;}
static inline int mmx_sat_s(int64_t v,int bits){int lo=-(1<<(bits-1)),hi=(1<<(bits-1))-1;return v<lo?lo:v>hi?hi:(int)v;}
static inline unsigned mmx_sat_u(int64_t v,int bits){unsigned hi=(1u<<bits)-1;return v<0?0:v>hi?hi:(unsigned)v;}
enum RecompMmxOp {
 MMX_PADDB,MMX_PADDW,MMX_PADDD,MMX_PADDQ,MMX_PSUBB,MMX_PSUBW,MMX_PSUBD,MMX_PSUBQ,
 MMX_PADDSB,MMX_PADDSW,MMX_PADDUSB,MMX_PADDUSW,MMX_PSUBSB,MMX_PSUBSW,MMX_PSUBUSB,MMX_PSUBUSW,
 MMX_PAND,MMX_PANDN,MMX_POR,MMX_PXOR,MMX_PCMPEQB,MMX_PCMPEQW,MMX_PCMPEQD,MMX_PCMPGTB,MMX_PCMPGTW,MMX_PCMPGTD,
 MMX_PMULLW,MMX_PMULHW,MMX_PMULHUW,MMX_PMADDWD,MMX_PMULUDQ,MMX_PAVGB,MMX_PAVGW,MMX_PMINUB,MMX_PMAXUB,MMX_PMINSW,MMX_PMAXSW,MMX_PSADBW,
 MMX_PACKSSWB,MMX_PACKUSWB,MMX_PACKSSDW,MMX_PUNPCKLBW,MMX_PUNPCKHBW,MMX_PUNPCKLWD,MMX_PUNPCKHWD,MMX_PUNPCKLDQ,MMX_PUNPCKHDQ,
 MMX_PSLLW,MMX_PSLLD,MMX_PSLLQ,MMX_PSRLW,MMX_PSRLD,MMX_PSRLQ,MMX_PSRAW,MMX_PSRAD
};
static inline uint64_t recomp_mmx_binary(enum RecompMmxOp op,uint64_t av,uint64_t bv){
 MMX a,b,r;r.q=0;a.q=av;b.q=bv;
 switch(op){
 case MMX_PAND:return av&bv;case MMX_PANDN:return ~av&bv;case MMX_POR:return av|bv;case MMX_PXOR:return av^bv;
 case MMX_PADDQ:return av+bv;case MMX_PSUBQ:return av-bv;
 case MMX_PADDB:for(int k=0;k<8;k++)r.b[k]=(uint8_t)(a.b[k]+b.b[k]);break;
 case MMX_PADDW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)(a.w[k]+b.w[k]);break;
 case MMX_PADDD:for(int k=0;k<2;k++)r.u[k]=a.u[k]+b.u[k];break;
 case MMX_PSUBB:for(int k=0;k<8;k++)r.b[k]=(uint8_t)(a.b[k]-b.b[k]);break;
 case MMX_PSUBW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)(a.w[k]-b.w[k]);break;
 case MMX_PSUBD:for(int k=0;k<2;k++)r.u[k]=a.u[k]-b.u[k];break;
 case MMX_PADDSB:for(int k=0;k<8;k++)r.sb[k]=(int8_t)mmx_sat_s((int)a.sb[k]+b.sb[k],8);break;
 case MMX_PADDSW:for(int k=0;k<4;k++)r.sw[k]=(int16_t)mmx_sat_s((int)a.sw[k]+b.sw[k],16);break;
 case MMX_PADDUSB:for(int k=0;k<8;k++)r.b[k]=(uint8_t)mmx_sat_u((int)a.b[k]+b.b[k],8);break;
 case MMX_PADDUSW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)mmx_sat_u((int)a.w[k]+b.w[k],16);break;
 case MMX_PSUBSB:for(int k=0;k<8;k++)r.sb[k]=(int8_t)mmx_sat_s((int)a.sb[k]-b.sb[k],8);break;
 case MMX_PSUBSW:for(int k=0;k<4;k++)r.sw[k]=(int16_t)mmx_sat_s((int)a.sw[k]-b.sw[k],16);break;
 case MMX_PSUBUSB:for(int k=0;k<8;k++)r.b[k]=(uint8_t)mmx_sat_u((int)a.b[k]-b.b[k],8);break;
 case MMX_PSUBUSW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)mmx_sat_u((int)a.w[k]-b.w[k],16);break;
 case MMX_PCMPEQB:for(int k=0;k<8;k++)r.b[k]=a.b[k]==b.b[k]?255:0;break;
 case MMX_PCMPEQW:for(int k=0;k<4;k++)r.w[k]=a.w[k]==b.w[k]?65535:0;break;
 case MMX_PCMPEQD:for(int k=0;k<2;k++)r.u[k]=a.u[k]==b.u[k]?UINT32_MAX:0;break;
 case MMX_PCMPGTB:for(int k=0;k<8;k++)r.b[k]=a.sb[k]>b.sb[k]?255:0;break;
 case MMX_PCMPGTW:for(int k=0;k<4;k++)r.w[k]=a.sw[k]>b.sw[k]?65535:0;break;
 case MMX_PCMPGTD:for(int k=0;k<2;k++)r.u[k]=a.i[k]>b.i[k]?UINT32_MAX:0;break;
 case MMX_PMULLW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)((uint32_t)a.w[k]*b.w[k]);break;
 case MMX_PMULHW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)(((int32_t)a.sw[k]*b.sw[k])>>16);break;
 case MMX_PMULHUW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)(((uint32_t)a.w[k]*b.w[k])>>16);break;
 case MMX_PMADDWD:for(int k=0;k<2;k++)r.u[k]=(uint32_t)((int64_t)a.sw[k*2]*b.sw[k*2]+(int64_t)a.sw[k*2+1]*b.sw[k*2+1]);break;
 case MMX_PMULUDQ:return (uint64_t)a.u[0]*b.u[0];
 case MMX_PAVGB:for(int k=0;k<8;k++)r.b[k]=(uint8_t)(((unsigned)a.b[k]+b.b[k]+1)>>1);break;
 case MMX_PAVGW:for(int k=0;k<4;k++)r.w[k]=(uint16_t)(((unsigned)a.w[k]+b.w[k]+1)>>1);break;
 case MMX_PMINUB:for(int k=0;k<8;k++)r.b[k]=a.b[k]<b.b[k]?a.b[k]:b.b[k];break;
 case MMX_PMAXUB:for(int k=0;k<8;k++)r.b[k]=a.b[k]>b.b[k]?a.b[k]:b.b[k];break;
 case MMX_PMINSW:for(int k=0;k<4;k++)r.sw[k]=a.sw[k]<b.sw[k]?a.sw[k]:b.sw[k];break;
 case MMX_PMAXSW:for(int k=0;k<4;k++)r.sw[k]=a.sw[k]>b.sw[k]?a.sw[k]:b.sw[k];break;
 case MMX_PSADBW:for(int k=0;k<8;k++)r.q+=a.b[k]>b.b[k]?a.b[k]-b.b[k]:b.b[k]-a.b[k];break;
 case MMX_PACKSSWB:case MMX_PACKUSWB:for(int k=0;k<4;k++){r.b[k]=(uint8_t)(op==MMX_PACKSSWB?mmx_sat_s(a.sw[k],8):mmx_sat_u(a.sw[k],8));r.b[k+4]=(uint8_t)(op==MMX_PACKSSWB?mmx_sat_s(b.sw[k],8):mmx_sat_u(b.sw[k],8));}break;
 case MMX_PACKSSDW:for(int k=0;k<2;k++){r.sw[k]=(int16_t)mmx_sat_s(a.i[k],16);r.sw[k+2]=(int16_t)mmx_sat_s(b.i[k],16);}break;
 case MMX_PUNPCKLBW:case MMX_PUNPCKHBW:for(int k=0;k<4;k++){int j=k+(op==MMX_PUNPCKHBW?4:0);r.b[k*2]=a.b[j];r.b[k*2+1]=b.b[j];}break;
 case MMX_PUNPCKLWD:case MMX_PUNPCKHWD:for(int k=0;k<2;k++){int j=k+(op==MMX_PUNPCKHWD?2:0);r.w[k*2]=a.w[j];r.w[k*2+1]=b.w[j];}break;
 case MMX_PUNPCKLDQ:case MMX_PUNPCKHDQ:{int j=op==MMX_PUNPCKHDQ?1:0;r.u[0]=a.u[j];r.u[1]=b.u[j];break;}
 case MMX_PSLLW:for(int k=0;k<4;k++)r.w[k]=bv>15?0:(uint16_t)((uint32_t)a.w[k]<<bv);break;
 case MMX_PSLLD:for(int k=0;k<2;k++)r.u[k]=bv>31?0:a.u[k]<<bv;break;
 case MMX_PSLLQ:return bv>63?0:av<<bv;
 case MMX_PSRLW:for(int k=0;k<4;k++)r.w[k]=bv>15?0:(uint16_t)(a.w[k]>>bv);break;
 case MMX_PSRLD:for(int k=0;k<2;k++)r.u[k]=bv>31?0:a.u[k]>>bv;break;
 case MMX_PSRLQ:return bv>63?0:av>>bv;
 case MMX_PSRAW:for(int k=0;k<4;k++)r.sw[k]=(int16_t)(a.sw[k]>>(bv>15?15:bv));break;
 case MMX_PSRAD:for(int k=0;k<2;k++)r.i[k]=a.i[k]>>(bv>31?31:bv);break;
 }
 return r.q;
}
#endif
