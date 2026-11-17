// The included functions are extracted verbatim from bridge.cpp by run.py;
// only the host D3D object and guest allocator are test doubles.
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <vector>
#include "shims/shim.h"
using namespace shim;
using HRESULT = int32_t;
using DWORD = uint32_t;
constexpr HRESULT D3DERR_INVALIDCALL = HRESULT(0x8876086c), E_OUTOFMEMORY = HRESULT(0x8007000e);
constexpr DWORD D3DLOCK_READONLY=0x10, D3DLOCK_DISCARD=0x2000, D3DLOCK_NOSYSLOCK=0x800;
constexpr unsigned D3DPOOL_SYSTEMMEM=2, D3DFMT_A16B16G16R16F=113;
#define FAILED(v) (HRESULT(v)<0)
#define SUCCEEDED(v) (HRESULT(v)>=0)
struct RECT { int32_t left,top,right,bottom; };
struct D3DSURFACE_DESC { unsigned Format=21,Pool=0,Usage=1,Width=8,Height=4; };
struct D3DLOCKED_RECT { int32_t Pitch; void* pBits; };
struct D3DVOLUME_DESC { unsigned Format=21,Width=8,Height=4,Depth=2; };
struct D3DBOX { unsigned Left,Top,Right,Bottom,Front,Back; };
struct D3DLOCKED_BOX { int32_t RowPitch,SlicePitch; void* pBits; };
struct FormatInfo { uint32_t bw=1,bh=1,bytes=4; };
FormatInfo format_info(unsigned) { return {}; }
uint8_t* recomp_mem;
std::recursive_mutex g_mu;
bool fail_allocation=false;
uint32_t allocations=0,frees=0,next_memory=0x20000;
std::map<uint32_t,uint32_t> live;
namespace rt {
uint32_t heap_alloc(uint32_t size,bool zero) {
    ++allocations;if(fail_allocation)return 0;
    uint32_t p=next_memory;next_memory=(p+size+15)&~15u;assert(next_memory<8*1024*1024);
    live[p]=size;if(zero)std::memset(host_ptr(p),0,size);return p;
}
void heap_free(uint32_t p) { if(p){assert(live.erase(p)==1);++frees;} }
VmInfo vm_query(uint32_t p) { return {p,0x10000,8*1024*1024-p,p>=0x10000&&p<8*1024*1024,p<0x10000||p>=8*1024*1024}; }
void log(const char*,...) {}
}
struct IDirect3DSurface9 {
    D3DSURFACE_DESC desc;
    std::array<uint8_t,4096> bytes{};
    HRESULT result=D3DERR_INVALIDCALL;
    unsigned locks=0,unlocks=0;
    HRESULT GetDesc(D3DSURFACE_DESC* out) { *out=desc;return 0; }
    HRESULT LockRect(D3DLOCKED_RECT* out,const RECT*,DWORD) {
        ++locks;if(FAILED(result))return result;
        out->Pitch=int32_t(desc.Width*4);out->pBits=bytes.data();return result;
    }
    HRESULT UnlockRect() { ++unlocks;return 0; }
} surface;
void* to_host(uint32_t p) { return p==1?&surface:nullptr; }
#include "production_staging.inc"
namespace {
constexpr uint32_t output=0x12000,stack=0x11000;
X86 call_lock(DWORD flags=0) {
    X86 c{};c.esp=stack;wr32(stack,0xdeadbeef);wr32(stack+4,1);wr32(stack+8,output);
    wr32(stack+12,0);wr32(stack+16,flags);std::memset(rt::host_ptr(output-4),0xa5,16);
    surf_lock(&c);assert(c.esp==stack+20);assert(rd32(output-4)==0xa5a5a5a5&&rd32(output+8)==0xa5a5a5a5);return c;
}
void empty_output() { assert(!rd32(output)&&!rd32(output+4)); }
}
int main() {
    std::vector<uint8_t> memory(8*1024*1024);recomp_mem=memory.data();
    // Failed locks do not establish lifetimes; the caller never unlocks them.
    surface.desc.Width=1280;surface.desc.Height=720;
    for(unsigned i=0;i<10000;++i){auto c=call_lock(0x800);assert(c.eax==uint32_t(D3DERR_INVALIDCALL));empty_output();}
    assert(allocations==0&&live.empty()&&g_locks.empty()&&g_shadows_sys.empty()&&surface.unlocks==0);
    surface.result=0;surface.desc.Width=8;surface.desc.Height=4;fail_allocation=true;
    auto c=call_lock();assert(c.eax==uint32_t(E_OUTOFMEMORY));empty_output();assert(surface.unlocks==1&&g_locks.empty());
    c=call_lock(D3DLOCK_DISCARD);assert(c.eax==uint32_t(E_OUTOFMEMORY));empty_output();assert(surface.unlocks==2&&g_locks.empty());
    surface.desc.Pool=D3DPOOL_SYSTEMMEM;
    c=call_lock();assert(c.eax==uint32_t(E_OUTOFMEMORY));empty_output();assert(surface.unlocks==3&&g_locks.empty()&&g_shadows_sys.empty());
    fail_allocation=false;c=call_lock();assert(c.eax==0);const uint32_t shadow=rd32(output+4);assert(shadow&&g_shadows_sys.size()==1);
    assert(unlock_sub(1,0,[]{return surface.UnlockRect();})==0);assert(g_locks.empty()&&live.size()==1);
    // A failed persistent-shadow growth keeps the old owned allocation intact.
    surface.desc.Width=16;fail_allocation=true;c=call_lock();assert(c.eax==uint32_t(E_OUTOFMEMORY));empty_output();
    assert(g_locks.empty()&&g_shadows_sys.at({1,0}).guest==shadow&&live.count(shadow));drop_shadows(1);assert(live.empty());
    // Volume locks use the same allocation-before-copy guard and native cleanup.
    D3DVOLUME_DESC desc;unsigned box_unlocks=0;std::memset(rt::host_ptr(output),0xa5,16);
    auto box_lock=[](D3DLOCKED_BOX* out){out->RowPitch=32;out->SlicePitch=128;out->pBits=surface.bytes.data();return HRESULT(0);};
    assert(lock_box(2,0,output,desc,nullptr,0,box_lock,[&]{++box_unlocks;return HRESULT(0);})==E_OUTOFMEMORY);
    assert(box_unlocks==1&&!rd32(output)&&!rd32(output+4)&&!rd32(output+8)&&rd32(output+12)==0xa5a5a5a5&&g_locks.empty());
    const auto count=allocations;
    for(unsigned i=0;i<1000;++i)assert(lock_box(2,0,output,desc,nullptr,0,[](D3DLOCKED_BOX*){return D3DERR_INVALIDCALL;},[&]{++box_unlocks;return HRESULT(0);})==D3DERR_INVALIDCALL);
    assert(allocations==count&&box_unlocks==1&&g_locks.empty());
    // Successful transient staging still copies real bytes and frees on unlock.
    fail_allocation=false;surface.desc.Pool=0;surface.bytes[0]=42;c=call_lock();assert(c.eax==0);
    uint32_t staged=rd32(output+4);assert(rd8(staged)==42);wr8(staged,17);
    assert(unlock_sub(1,0,[]{return surface.UnlockRect();})==0&&surface.bytes[0]==17&&live.empty()&&g_locks.empty());
    std::puts("Production D3D9 staging passed: 10,000 failed surface locks/1,000 box locks without allocations or unlock, HRESULT/output/ESP, OOM native cleanup, persistent growth and successful copy lifetime");
}
