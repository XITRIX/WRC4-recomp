// Production public D3DX boundary, compiled without graphics SDK/hardware.
#include "shims/shim.h"
#include <algorithm>
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <mutex>
#include <vector>
using namespace shim;
using HRESULT=int32_t;using LONG=int32_t;
constexpr HRESULT D3DERR_INVALIDCALL=HRESULT(0x8876086c),E_OUTOFMEMORY=HRESULT(0x8007000e),failure=HRESULT(0x80004005);
constexpr uint32_t D3DFMT_A8R8G8B8=21,D3DPOOL_DEFAULT=0,D3DPOOL_SYSTEMMEM=2,D3DMULTISAMPLE_NONE=0;
#define FAILED(x) (HRESULT(x)<0)
#define SUCCEEDED(x) (HRESULT(x)>=0)
struct RECT {int32_t left,top,right,bottom;};struct POINT {int32_t x,y;};
struct D3DSURFACE_DESC {uint32_t Format=21,Pool=0,MultiSampleType=0,Width=5,Height=4;};
struct D3DLOCKED_RECT {int32_t Pitch;void* pBits;};
struct IDirect3DDevice9;
struct IDirect3DSurface9 {
    IDirect3DDevice9* device=nullptr;D3DSURFACE_DESC desc;bool temporary=false;unsigned refs=1,locks=0;
    std::vector<uint8_t> bytes;
    uint32_t pitch()const{return desc.Width*4+16;}
    HRESULT GetDesc(D3DSURFACE_DESC* p){*p=desc;return 0;}
    HRESULT GetDevice(IDirect3DDevice9**);
    HRESULT LockRect(D3DLOCKED_RECT*,const RECT*,uint32_t);
    HRESULT UnlockRect();
    uint32_t Release();
};
struct IDirect3DDevice9 {
    unsigned refs=1,creates=0,updates=0;HRESULT create_error=0,lock_error=0,unlock_error=0,update_error=0;
    uint32_t Release(){assert(refs);return --refs;}
    HRESULT CreateOffscreenPlainSurface(uint32_t w,uint32_t h,uint32_t format,uint32_t pool,IDirect3DSurface9** out,std::nullptr_t){
        assert(pool==D3DPOOL_SYSTEMMEM);++creates;*out=nullptr;if(create_error)return create_error;
        auto* p=new IDirect3DSurface9;p->device=this;p->temporary=true;p->desc={format,pool,0,w,h};p->bytes.resize(size_t(p->pitch())*h,0xcc);++refs;*out=p;return 0;
    }
    HRESULT UpdateSurface(IDirect3DSurface9* src,const RECT* rect,IDirect3DSurface9* dst,const POINT* point){
        assert(!rect&&src->desc.Format==dst->desc.Format);++updates;if(update_error)return update_error;
        for(uint32_t y=0;y<src->desc.Height;++y)std::memcpy(dst->bytes.data()+size_t(y+point->y)*dst->pitch()+point->x*4,src->bytes.data()+size_t(y)*src->pitch(),size_t(src->desc.Width)*4);return 0;
    }
} device;
HRESULT IDirect3DSurface9::GetDevice(IDirect3DDevice9** p){++device->refs;*p=device;return 0;}
HRESULT IDirect3DSurface9::LockRect(D3DLOCKED_RECT* p,const RECT* rect,uint32_t flags){assert(temporary&&!rect&&!flags);++locks;if(device->lock_error)return device->lock_error;p->Pitch=int32_t(pitch());p->pBits=bytes.data();return 0;}
HRESULT IDirect3DSurface9::UnlockRect(){return device->unlock_error;}
uint32_t IDirect3DSurface9::Release(){assert(refs);if(--refs)return refs;if(temporary){device->Release();delete this;}return 0;}
IDirect3DSurface9 target;bool busy=false;
void* to_host(uint32_t p){return p==1?&target:nullptr;}
bool surface_has_guest_lock(uint32_t p){assert(p==1);return busy;}
uint8_t* recomp_mem;
uint32_t fallback_calls=0;std::array<uint32_t,10> fallback_arguments{};
namespace rt {
VmInfo vm_query(uint32_t p){return {0x10000,0x10000,8*1024*1024-0x10000,p>=0x10000&&p<8*1024*1024,p<0x10000||p>=8*1024*1024};}
uint32_t guest_module_handle(const std::string& name){return name=="d3dx9_43.dll"?0x30000000:0;}
uint32_t guest_module_export(uint32_t base,const char* name,uint16_t){assert(base==0x30000000&&!std::strcmp(name,"D3DXLoadSurfaceFromMemory"));return 0x300c4f2a;}
uint32_t invoke(X86*,uint32_t entry,std::initializer_list<uint32_t> args,bool pops){assert(entry==0x300c4f2a&&pops&&args.size()==10);++fallback_calls;std::copy(args.begin(),args.end(),fallback_arguments.begin());return 0x12345678;}
void log(const char*,...){}
}
namespace shim {bool g_trace=false;void trace_call(const char*,uint32_t,const Args&,uint32_t){}void register_shim(const char*,const char*,uint16_t,ShimFn){} }
#include "production_upload.inc"
namespace {
constexpr uint32_t stack=0x11000,src_rect=0x12000,dst_rect=0x12020,data=0x20000;
std::array<uint32_t,10> normal{1,0,dst_rect,data,21,24,0,src_rect,1,0};
uint32_t call(const std::array<uint32_t,10>& args){X86 c{};c.esp=stack;c.ebx=0xabcdef01;wr32(stack,0xfeedface);for(unsigned i=0;i<10;++i)wr32(stack+4+i*4,args[i]);wr32(stack+44,0xcafebabe);imp_d3dx9_42_D3DXLoadSurfaceFromMemory(&c);assert(c.esp==stack+44&&c.ebx==0xabcdef01&&rd32(stack+44)==0xcafebabe);return c.eax;}
void rectangle(uint32_t p,RECT r){std::memcpy(rt::host_ptr(p),&r,sizeof r);}
void fallback(std::array<uint32_t,10> args){unsigned before=fallback_calls,updates=device.updates;assert(call(args)==0x12345678&&fallback_calls==before+1&&device.updates==updates&&fallback_arguments==args);}
}
int main(){std::vector<uint8_t> memory(8*1024*1024);recomp_mem=memory.data();target.device=&device;target.bytes.resize(size_t(target.pitch())*target.desc.Height,0xa5);
    rectangle(src_rect,{1,1,4,3});rectangle(dst_rect,{1,1,4,3});for(unsigned i=0;i<120;++i)wr8(data+i,uint8_t(i*7));
    if(const char* disabled=std::getenv("WRC4_D3DX_UPLOAD");disabled&&disabled[0]=='0'){fallback(normal);assert(device.creates==0);std::puts("D3DX upload opt-out preserves original dispatch/arguments/ABI");return 0;}
    assert(call(normal)==0&&device.creates==1&&device.updates==1&&target.locks==0&&device.refs==2);
    for(uint32_t y=0;y<target.desc.Height;++y)for(uint32_t x=0;x<target.pitch();++x){uint8_t expected=0xa5;if(y>=1&&y<3&&x>=4&&x<16)expected=rd8(data+y*24+x);assert(target.bytes[y*target.pitch()+x]==expected);}
    // Padded pitches and arbitrary alpha bytes are copied exactly; no readback.
    assert(target.bytes[1*target.pitch()+7]==rd8(data+24+7));wr8(data+24+4,0);assert(call(normal)==0&&device.creates==1&&target.bytes[target.pitch()+4]==0);
    for(uint32_t filter:{2u,3u}){auto a=normal;a[8]=filter;assert(call(a)==0&&device.creates==1);}
    auto a=normal;a[4]=22;fallback(a);a=normal;a[1]=data;fallback(a);a=normal;a[6]=data;fallback(a);a=normal;a[9]=0xff00ff00;fallback(a);
    for(uint32_t filter:{0u,4u,0x10001u,0xffffffffu}){a=normal;a[8]=filter;fallback(a);}
    a=normal;a[5]=uint32_t(-24);fallback(a);a=normal;a[2]=0;fallback(a); // Different extents need resampling.
    busy=true;fallback(normal);busy=false;target.desc.Pool=2;fallback(normal);target.desc.Pool=0;target.desc.MultiSampleType=1;fallback(normal);target.desc.MultiSampleType=0;
    a=normal;a[3]=8*1024*1024-8;unsigned old=fallback_calls;assert(call(a)==uint32_t(D3DERR_INVALIDCALL)&&fallback_calls==old);
    drop_surface_upload(1);assert(device.refs==1&&g_surface_uploads.empty());device.create_error=E_OUTOFMEMORY;assert(call(normal)==uint32_t(E_OUTOFMEMORY)&&device.refs==1);device.create_error=0;
    device.lock_error=failure;assert(call(normal)==uint32_t(failure)&&device.refs==2);device.lock_error=0;device.unlock_error=failure;assert(call(normal)==uint32_t(failure));device.unlock_error=0;device.update_error=failure;assert(call(normal)==uint32_t(failure));device.update_error=0;
    rectangle(src_rect,{0,0,2,1});rectangle(dst_rect,{0,0,2,1});assert(call(normal)==0);drop_surface_upload(1);assert(device.refs==1&&g_surface_uploads.empty());
    std::puts("Production D3DX native upload passed: pitched/cropped exact ARGB+padding, cache ownership, native errors, fallback conversions/filters/negative pitch and stdcall canaries");
}
