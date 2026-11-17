// Production logical GDI state, not a drawing or native font-rendering mock.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include "../../platform/platform.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
namespace gdi {bool is_dc(uint32_t);}
namespace {
uint32_t teb=0;X86 cpu{};
unsigned enumerated=0;bool enum_wide=false;
void font_callback(X86* c) {
    const uint32_t lf=rd32(c->esp+4),tm=rd32(c->esp+8);
    assert(lf && tm && rd32(c->esp+12)==4 && rd32(c->esp+16)==0xCAFE);
    assert(enum_wide?rd16(lf+28)!=0:rd8(lf+28)!=0);
    assert(rd32(tm)>0 && rd32(tm+20)>0);
    c->eax=++enumerated<2?1:0;c->esp+=20;
}
uint32_t call(const char* name,std::initializer_list<uint32_t> args,const char* dll="gdi32.dll") {
    const uint32_t address=shim::resolve_export(dll,name,0);assert(address);
    const uint32_t before=cpu.esp;
    for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(&cpu,*i);
    push32(&cpu,rt::kReturnSentinel);auto fn=rt::lookup(address);assert(fn);fn(&cpu);assert(cpu.esp==before);return cpu.eax;
}
uint32_t wide(const std::u16string& text) {
    const uint32_t p=rt::heap_alloc(uint32_t(text.size()+1)*2,true);
    for(uint32_t i=0;i<text.size();++i)wr16(p+i*2,text[i]);return p;
}
}
namespace platform {
void display_size(int* width,int* height){*width=1280;*height=720;}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x1000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"WRC4.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
void raise_exception(X86*,uint32_t,uint32_t,uint32_t,uint32_t){std::abort();}
void rtl_unwind(X86*,uint32_t,uint32_t,uint32_t){std::abort();}
}
int main() {
    assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
    const uint32_t output=rt::heap_alloc(128,true);
    assert(call("GetTextCharset",{0x10101})==0);
    std::memset(rt::host_ptr(output),0xA5,128);
    assert(call("GetTextCharsetInfo",{0x10101,output,0})==0);
    for(unsigned i=0;i<24;++i)assert(rd8(output+i)==0);
    assert(rd8(output+24)==0xA5);
    assert(call("GetTextCharsetInfo",{0x10101,output,1})==1 && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(call("GetTextCharsetInfo",{0xDEADBEEF,output,0})==1 && shim::last_error()==shim::ERROR_INVALID_HANDLE);
    const uint32_t oem=call("GetStockObject",{10});
    const uint32_t previous_font=call("SelectObject",{0x10101,oem});assert(previous_font);
    assert(call("GetTextCharset",{0x10101})==255);
    assert(call("SelectObject",{0x10101,previous_font})==oem);
#if defined(__APPLE__)
    std::memset(rt::host_ptr(output),0xA5,128);
    assert(call("GetTextMetricsW",{0x10101,output})==1);
    assert(rd32(output)>0 && rd32(output)==rd32(output+4)+rd32(output+8));
    assert(rd32(output+20)>0 && rd32(output+24)>=rd32(output+20));
    assert(rd16(output+44)==32 && rd16(output+50)==' ' && rd8(output+60)==0xA5);
    const uint32_t bigfont=call("CreateFontW",{uint32_t(-32),0,0,0,400,0,0,0,0,0,0,0,0,wide(u"Tahoma")});
    const uint32_t before_big=call("SelectObject",{0x10101,bigfont});assert(before_big);
    const uint32_t small_height=rd32(output);std::memset(rt::host_ptr(output),0xA5,128);
    assert(call("GetTextMetricsA",{0x10101,output})==1 && rd32(output)>small_height);
    assert(rd8(output+44)==32 && rd8(output+47)==' ' && rd8(output+56)==0xA5);
    call("SelectObject",{0x10101,before_big});assert(call("DeleteObject",{bigfont}));
    const uint32_t enum_callback=rt::alloc_thunk(font_callback);
    for(const bool wide_api:{false,true}) {
        enum_wide=wide_api;enumerated=0;
        assert(call(wide_api?"EnumFontFamiliesW":"EnumFontFamiliesA",{0x10101,0,enum_callback,0xCAFE})==0 && enumerated==2);
    }
    enumerated=0;
    assert(call("EnumFontFamiliesW",{0x10101,wide(u"No Such Font WRC4 12948"),enum_callback,0xCAFE})==0 && enumerated==0);
#endif
    const uint32_t face=call("GetSysColor",{15},"user32.dll");assert(face==0x00C8D0D4u);
    const uint32_t system=call("GetSysColorBrush",{15},"user32.dll");assert(system && system==call("GetSysColorBrush",{15},"user32.dll"));
    assert(call("GetObjectType",{system})==2 && call("GetObjectW",{system,0,0})==12);
    assert(call("DeleteObject",{system}) && call("GetObjectW",{system,12,output})==12 && rd32(output)==0 && rd32(output+4)==face);
    assert(!call("GetSysColorBrush",{25},"user32.dll") && !call("GetSysColor",{99},"user32.dll"));
    const uint32_t brush=call("CreateSolidBrush",{0x00030201});assert(brush && brush!=system);
    std::memset(rt::host_ptr(output),0xCC,128);
    assert(!call("GetObjectA",{brush,11,output}) && shim::last_error()==shim::ERROR_INSUFFICIENT_BUFFER && rd32(output)==0xCCCCCCCC);
    assert(call("GetObjectA",{brush,16,output})==12 && rd32(output+4)==0x00030201 && rd32(output+12)==0xCCCCCCCC);
    assert(!call("GetObjectW",{brush,12,0xFFFF0000}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    wr32(output,2);wr32(output+4,0x00010203);wr32(output+8,3);
    const uint32_t hatched=call("CreateBrushIndirect",{output});assert(hatched && call("GetObjectW",{hatched,12,output})==12 && rd32(output+8)==3);
    wr32(output,2);wr32(output+8,99);assert(!call("CreateBrushIndirect",{output}));
    wr32(output,3);assert(!call("CreateBrushIndirect",{output}) && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
    const uint32_t hollow=call("GetStockObject",{5});assert(hollow && call("GetObjectW",{hollow,12,output})==12 && rd32(output)==1);
    assert(!call("GetStockObject",{9}) && !call("GetStockObject",{20}));
    const uint32_t stock_font=call("GetStockObject",{17});assert(stock_font && call("GetObjectType",{stock_font})==6);
    std::memset(rt::host_ptr(output),0xCC,128);
    assert(call("GetObjectW",{stock_font,96,output})==92 && int32_t(rd32(output))==-11 && rd32(output+16)==400 && rd32(output+92)==0xCCCCCCCC);
    assert(shim::from_utf16(output+28)=="Tahoma");
    assert(call("DeleteObject",{stock_font}) && call("GetObjectA",{stock_font,60,output})==60);
    assert(std::string(rt::host_str(output+28))=="Tahoma");
    const uint32_t palette=call("GetStockObject",{15});assert(call("GetObjectType",{palette})==5 && call("GetObjectW",{palette,2,output})==2 && rd16(output)==20);

    const uint32_t lf=rt::heap_alloc(92,true);wr32(lf,uint32_t(-20));wr32(lf+16,700);wr8(lf+20,1);wr8(lf+27,0x22);
    const std::u16string family=u"Test \u00e9 Font";for(uint32_t i=0;i<family.size();++i)wr16(lf+28+i*2,family[i]);
    const uint32_t font=call("CreateFontIndirectW",{lf});assert(font);
    std::memset(rt::host_ptr(output),0xCC,128);
    assert(call("GetObjectA",{font,60,output})==60 && int32_t(rd32(output))==-20 && rd32(output+16)==700 && rd8(output+20)==1);
    assert(rd8(output+28+5)==0xE9 && rd32(output+60)==0xCCCCCCCC);
    assert(call("GetObjectW",{font,92,output})==92 && rd16(output+28+10)==0xE9);
    std::memset(rt::host_ptr(lf),0,92);wr32(lf,uint32_t(-14));std::memcpy(rt::host_ptr(lf+28),"Face \xe9",7);
    const uint32_t ansi_font=call("CreateFontIndirectA",{lf});assert(ansi_font && call("GetObjectW",{ansi_font,92,output})==92 && rd16(output+38)==0xE9);
    assert(!call("CreateFontIndirectW",{0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    const uint32_t direct=call("CreateFontW",{uint32_t(-16),0,0,0,400,0,0,0,0,0,0,0,0x22,wide(u"Logical Sans")});
    assert(direct && call("GetObjectW",{direct,92,output})==92 && shim::from_utf16(output+28)=="Logical Sans");
    const uint32_t pen=call("CreatePen",{2,1,0x00112233});assert(pen);
    assert(call("GetObjectA",{pen,16,output})==16 && rd32(output)==2 && rd32(output+4)==1 && rd32(output+8)==0 && rd32(output+12)==0x00112233);

    const uint32_t dc1=call("CreateCompatibleDC",{0}),dc2=call("CreateCompatibleDC",{0x10101});assert(dc1 && dc2 && dc1!=dc2);
    assert(gdi::is_dc(dc1) && gdi::is_dc(dc2) && gdi::is_dc(0x10101) && !gdi::is_dc(0xDEADBEEF));
    assert(call("GetObjectType",{dc1})==10 && call("GetObjectType",{0x10101})==3);
    const uint32_t old_brush=call("SelectObject",{dc1,brush});assert(old_brush && old_brush==call("GetStockObject",{0}));
    assert(!call("DeleteObject",{brush}) && shim::last_error()==170);
    assert(call("SelectObject",{dc2,brush})==old_brush);
    assert(call("SelectObject",{dc1,old_brush})==brush);
    assert(!call("DeleteObject",{brush}));assert(call("DeleteDC",{dc2}) && call("DeleteObject",{brush}));
    assert(!call("GetObjectA",{brush,12,output}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
    const uint32_t old_font=call("SelectObject",{dc1,font});assert(old_font && !call("DeleteObject",{font}));
    assert(call("GetCurrentObject",{dc1,6})==font && call("SelectObject",{dc1,old_font})==font && call("DeleteObject",{font}));
    const uint32_t old_pen=call("SelectObject",{dc1,pen});assert(old_pen && call("GetCurrentObject",{dc1,1})==pen);
    assert(!call("SelectObject",{dc1,0xDEADBEEF}) && call("GetCurrentObject",{dc1,1})==pen);
    const uint32_t bitmap=call("GetCurrentObject",{dc1,7});assert(bitmap && call("GetObjectType",{bitmap})==7);
    assert(call("GetObjectW",{bitmap,24,output})==24 && rd32(output+4)==1 && rd32(output+8)==1 && rd16(output+18)==1);
    assert(call("GetDCBrushColor",{dc1})==0xFFFFFF && call("SetDCBrushColor",{dc1,0x00112233})==0xFFFFFF && call("GetDCBrushColor",{dc1})==0x00112233);
    assert(call("GetDCPenColor",{dc1})==0 && call("SetDCPenColor",{dc1,0x00123456})==0 && call("GetDCPenColor",{dc1})==0x00123456);
    assert(call("DeleteDC",{dc1}) && !gdi::is_dc(dc1) && call("DeleteObject",{pen}));
    assert(!call("DeleteDC",{0x10101}) && !call("CreateCompatibleDC",{0xDEADBEEF}));
    const uint32_t display=call("CreateDCW",{wide(u"DISPLAY"),0,0,0});assert(display && call("GetObjectType",{display})==3 && call("DeleteDC",{display}));
    assert(!call("CreateDCA",{rt::guest_strdup("WINSPOOL"),0,0,0}) && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
    assert(call("DeleteObject",{ansi_font}) && call("DeleteObject",{direct}) && call("DeleteObject",{hatched}));
    assert(!call("DeleteObject",{0xDEADBEEF}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
    assert(call("GetSystemMetrics",{0},"user32.dll")==1280 && call("GetSystemMetrics",{1},"user32.dll")==720);
    assert(call("GetSystemMetrics",{11},"user32.dll")==32 && call("GetSystemMetrics",{49},"user32.dll")==16);
    assert(call("GetSystemMetrics",{2},"user32.dll")==17 && call("GetSystemMetrics",{5},"user32.dll")==1 && call("GetSystemMetrics",{45},"user32.dll")==2);
    assert(call("GetSystemMetrics",{80},"user32.dll")==1 && call("GetSystemMetrics",{78},"user32.dll")==1280 && !call("GetSystemMetrics",{999},"user32.dll"));
    puts("PASS: classic virtual colors/metrics, real logical brush/font/pen objects, A/W metadata/canaries and DC selection lifetimes");
}
