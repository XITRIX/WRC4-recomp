// Synthetic fixtures exercise production APIs, byte ownership and guest32 COM.
#include "oleaut32/automation.h"
#include "shim.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

extern "C" {
const RecompFnEntry recomp_fn_table[]={{0,nullptr}};const uint32_t recomp_fn_count=0;
const RecompImport recomp_import_table[]={{0,nullptr,nullptr,0,nullptr}};const uint32_t recomp_import_count=0;
const RecompImageInfo recomp_image_info={};
const RecompModule recomp_modules[]={{}};const uint32_t recomp_module_count=0;
}
namespace {
X86* cpu;
uint32_t com_object=0,reentrant_variant=0,add_calls=0,release_calls=0;
std::string ownership_order;
uint32_t invoke(uint32_t target,std::initializer_list<uint32_t> args){
 const uint32_t saved=cpu->esp;
 for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(cpu,*i);
 push32(cpu,rt::kReturnSentinel);auto function=rt::lookup(target);assert(function);function(cpu);
 assert(cpu->esp==saved);return cpu->eax;
}
uint32_t api(const char* name,std::initializer_list<uint32_t> args={}){
 uint32_t target=shim::resolve_export("oleaut32.dll",name,0);assert(target);return invoke(target,args);
}
uint32_t ordinal(uint16_t n,std::initializer_list<uint32_t> args={}){
 uint32_t target=shim::resolve_export("oleaut32.dll",nullptr,n);assert(target);return invoke(target,args);
}
uint32_t memory(uint32_t size){uint32_t p=rt::heap_alloc(size,true);assert(p);return p;}
uint32_t text(std::u16string_view value){uint32_t p=shim::automation::allocate_bstr(value);assert(p);return p;}
uint32_t variant(uint16_t vt=0,uint32_t payload=0){
 uint32_t p=memory(24);wr32(p,0xAABBCCDD);wr32(p+20,0x11223344);api("VariantInit",{p+4});wr16(p+4,vt);wr32(p+12,payload);return p+4;
}
void guards(uint32_t v){assert(rd32(v-4)==0xAABBCCDD&&rd32(v+16)==0x11223344);}
void qi(X86*){assert(false);}
void addref(X86*c){assert(c==cpu&&rd32(c->esp+4)==com_object);++add_calls;ownership_order+='A';uint32_t n=rd32(com_object+4)+1;wr32(com_object+4,n);c->eax=n;c->esp+=8;}
void release(X86*c){
 assert(c==cpu&&rd32(c->esp+4)==com_object);++release_calls;ownership_order+='R';
 if(reentrant_variant){assert(rd16(reentrant_variant)==0);assert(api("VariantClear",{reentrant_variant})==0);}
 uint32_t n=rd32(com_object+4)-1;wr32(com_object+4,n);c->eax=n;c->esp+=8;
}
void bstr_tests(){
 assert(!api("SysAllocString",{0}));assert(!api("SysStringLen",{0})&&!api("SysStringByteLen",{0}));
 const std::u16string units={u'A',0,char16_t(0xD83D),char16_t(0xDE80),char16_t(0xD800)};
 uint32_t raw=memory(uint32_t(units.size()*2));std::memcpy(rt::host_ptr(raw),units.data(),units.size()*2);
 uint32_t s=ordinal(4,{raw,uint32_t(units.size())});assert(s);
 assert(rd32(s-4)==10&&api("SysStringLen",{s})==5&&ordinal(149,{s})==10&&rd16(s+10)==0);
 assert(!std::memcmp(rt::host_ptr(s),units.data(),10));
 uint32_t terminated=api("SysAllocString",{s});assert(terminated&&api("SysStringLen",{terminated})==1);
 api("SysFreeString",{terminated});
 const uint8_t binary[]={0xFF,0,0x7F};std::memcpy(rt::host_ptr(raw),binary,3);
 uint32_t bytes=ordinal(150,{raw,3});assert(bytes&&rd32(bytes-4)==3&&api("SysStringLen",{bytes})==1);
 assert(rd8(bytes+3)==0&&rd8(bytes+4)==0&&!std::memcmp(rt::host_ptr(bytes),binary,3));
 uint32_t holder=memory(8);wr32(holder,text(u"abcdef"));wr32(holder+4,0x12345678);uint32_t old=rd32(holder);
 assert(ordinal(5,{holder,old+2,3})==1);uint32_t replacement=rd32(holder);
 assert(replacement!=old&&api("SysStringLen",{replacement})==3&&!std::memcmp(rt::host_ptr(replacement),u"bcd",6));
 assert(!shim::automation::free_bstr(old)); // Already freed by successful reallocation.
 assert(api("SysReAllocStringLen",{holder,replacement,0xFFFFFFFF})==0&&rd32(holder)==replacement);
 assert(api("SysReAllocString",{holder,0x1000})==0&&rd32(holder)==replacement);
 assert(api("SysReAllocStringLen",{holder,0,2})==1&&api("SysStringByteLen",{rd32(holder)})==4&&rd16(rd32(holder)+4)==0);
 assert(api("SysReAllocString",{holder,0})==1&&!rd32(holder)&&rd32(holder+4)==0x12345678);
 assert(!api("SysReAllocStringLen",{0,0,0}));assert(!api("SysAllocStringLen",{0,0xFFFFFFFF}));
 uint32_t empty=api("SysAllocStringLen",{0,0});assert(empty&&rd32(empty-4)==0&&rd16(empty)==0);
 api("SysFreeString",{empty});api("SysFreeString",{s});api("SysFreeString",{bytes});api("SysFreeString",{0});
 // VariantInit never releases the previous payload.
 uint32_t owned=text(u"init-is-not-clear"),v=variant(8,owned);ordinal(8,{v});assert(rd16(v)==0&&api("SysStringLen",{owned})==17);guards(v);api("SysFreeString",{owned});
}
void variant_tests(){
 uint32_t source=variant(19,0xDEADBEEF),dest=variant();wr16(source+2,0x1234);wr32(source+12,0xA5A5A5A5);
 assert(ordinal(10,{dest,source})==0&&!std::memcmp(rt::host_ptr(source),rt::host_ptr(dest),16));guards(source);guards(dest);
 assert(api("VariantCopy",{source,source})==0&&rd32(source+8)==0xDEADBEEF);
 assert(api("VariantClear",{dest})==0&&rd16(dest)==0);guards(dest);
 uint32_t original=text(std::u16string_view(u"A\0\xD800Z",4));source=variant(8,original);dest=variant(8,text(u"old-destination"));
 assert(api("VariantCopy",{dest,source})==0);uint32_t cloned=rd32(dest+8);assert(cloned&&cloned!=original);
 assert(api("SysStringByteLen",{cloned})==8&&!std::memcmp(rt::host_ptr(cloned),rt::host_ptr(original),8));
 assert(ordinal(9,{dest})==0&&!shim::automation::free_bstr(cloned));assert(api("SysStringLen",{original})==4);
 assert(api("VariantClear",{source})==0&&!shim::automation::free_bstr(original));guards(source);guards(dest);
 uint32_t raw=memory(3);wr8(raw,'X');wr8(raw+1,0);wr8(raw+2,0xFF);original=api("SysAllocStringByteLen",{raw,3});source=variant(8,original);dest=variant();
 assert(api("VariantCopy",{dest,source})==0&&api("SysStringByteLen",{rd32(dest+8)})==3&&!std::memcmp(rt::host_ptr(rd32(dest+8)),rt::host_ptr(original),3));
 api("VariantClear",{dest});api("VariantClear",{source});
 uint32_t table=memory(12);wr32(table,rt::alloc_thunk(qi));wr32(table+4,rt::alloc_thunk(addref));wr32(table+8,rt::alloc_thunk(release));com_object=memory(8);wr32(com_object,table);wr32(com_object+4,1);
 source=variant(13,com_object);dest=variant(8,text(u"replace me"));assert(api("VariantCopy",{dest,source})==0&&add_calls==1&&rd32(com_object+4)==2);
 reentrant_variant=dest;assert(api("VariantClear",{dest})==0&&release_calls==1&&rd32(com_object+4)==1);reentrant_variant=source;assert(api("VariantClear",{source})==0&&release_calls==2&&!rd32(com_object+4));reentrant_variant=0;
 wr32(com_object+4,1);source=variant(9,com_object);dest=variant();assert(api("VariantCopy",{dest,source})==0&&rd32(com_object+4)==2);api("VariantClear",{dest});api("VariantClear",{source});
 wr32(com_object+4,2);source=variant(13,com_object);dest=variant(13,com_object);ownership_order.clear();
 assert(api("VariantCopy",{dest,source})==0&&ownership_order=="RA"&&rd32(com_object+4)==2);
 api("VariantClear",{dest});api("VariantClear",{source});
 uint32_t reference=memory(4);wr32(reference,com_object);source=variant(0x400D,reference);dest=variant();uint32_t before=add_calls+release_calls;
 assert(api("VariantCopy",{dest,source})==0&&rd16(dest)==0x400D&&rd32(dest+8)==reference);api("VariantClear",{source});api("VariantClear",{dest});assert(add_calls+release_calls==before);
 source=variant(0xFFFF,0x11223344);dest=variant(19,99);assert(api("VariantCopy",{dest,source})==0x80020008&&rd32(dest+8)==99);assert(api("VariantClear",{source})==0x80020008&&rd16(source)==0xFFFF);
 source=variant(0x2003,0x1234);assert(api("VariantClear",{source})==0x80004001&&rd32(source+8)==0x1234);assert(api("VariantCopy",{dest,source})==0x80004001&&rd16(dest)==0);
 assert(api("VariantClear",{0x1000})==0x80070057);guards(dest);guards(source);
}
void conversion_tests(){
 uint32_t source=variant(8,text(u" \t+4294967295\r\n"));uint32_t original=rd32(source+8);
 assert(ordinal(12,{source,source,0,19})==0&&rd16(source)==19&&rd32(source+8)==0xFFFFFFFF&&!shim::automation::free_bstr(original));guards(source);
 const std::array<std::pair<std::u16string_view,uint32_t>,4> bad={{{u"-1",0x8002000A},{u"4294967296",0x8002000A},{u"12x",0x80020005},{u"",0x80020005}}};
 for(auto [value,expected]:bad){uint32_t v=variant(8,text(value)),saved=rd32(v+8);assert(api("VariantChangeType",{v,v,0,19})==expected&&rd16(v)==8&&rd32(v+8)==saved);guards(v);api("VariantClear",{v});}
 source=variant(8,text(std::u16string_view(u"Value\0suffix",12)));uint32_t dest=variant();
 assert(api("VariantChangeType",{dest,source,0,8})==0&&rd16(dest)==8&&rd32(dest+8)!=rd32(source+8));
 assert(api("SysStringLen",{rd32(dest+8)})==12&&!std::memcmp(rt::host_ptr(rd32(dest+8)),rt::host_ptr(rd32(source+8)),24));
 api("VariantClear",{dest});assert(api("SysStringLen",{rd32(source+8)})==12);api("VariantClear",{source});
 source=variant();dest=variant(8,text(u"old"));assert(api("VariantChangeType",{dest,source,0,19})==0&&rd16(dest)==19&&!rd32(dest+8));
 assert(api("VariantChangeType",{dest,source,0,8})==0&&rd16(dest)==8&&rd32(dest+8)&&!api("SysStringLen",{rd32(dest+8)}));api("VariantClear",{dest});
 source=variant(1);dest=variant(19,123);assert(api("VariantChangeType",{dest,source,0,19})==0x80020005&&rd32(dest+8)==123);
 assert(api("VariantChangeType",{dest,source,1,8})==0x80004001&&rd32(dest+8)==123);guards(source);guards(dest);
}
}
int main(){assert(rt::mem_init());cpu=rt::create_main_thread();bstr_tests();variant_tests();conversion_tests();std::puts("BSTR byte/UTF16 ownership, realloc aliasing, VARIANT16 COM callbacks and observed DOM coercions passed");}
