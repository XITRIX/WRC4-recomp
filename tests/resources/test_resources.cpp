// Synthetic PE32 resource trees in real guest memory. No game fixtures.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <tuple>
#include <vector>

namespace {
uint32_t teb=0;uint16_t thread_locale=0x0809;X86 cpu{};
const RecompImageInfo library={"",0x10000000,0x8000,0,0,0,0,0,0};
struct Key {
    bool named=false;uint16_t id=0;std::u16string name;
    Key(uint16_t number):id(number){}Key(std::u16string text):named(true),name(std::move(text)){}
    bool operator<(const Key& other)const {
        if(named!=other.named)return named>other.named;
        return named?name<other.name:id<other.id;
    }
};
struct Resource {Key type,name;uint16_t language;std::vector<uint8_t> data;};
using Label=std::tuple<Key,Key,uint16_t>;
struct Fixture {
    explicit Fixture(uint32_t at):base(at),root(at+0x1000) {
        assert(rt::vm_alloc(base,0x8000,true)==base);
        wr16(base,0x5A4D);wr32(base+0x3C,0x80);wr32(base+0x80,0x4550);wr16(base+0x80+20,224);
        wr16(base+0x98,0x10B);wr32(base+0x98+56,0x8000);wr32(base+0x98+92,16);
        wr32(base+0x98+112,0x1000);wr32(base+0x98+116,0x3000);
    }
    uint32_t base,root,cursor=0,payload=0x5000;
    std::map<Label,uint32_t> leaves;
    std::map<Key,uint32_t> type_entries;
    uint32_t reserve(uint32_t bytes) {const uint32_t p=cursor;cursor=(cursor+bytes+3)&~3u;assert(cursor<=0x3000);return p;}
    uint32_t identifier(const Key& key) {
        if(!key.named)return key.id;
        const uint32_t at=reserve(2+uint32_t(key.name.size())*2);wr16(root+at,uint16_t(key.name.size()));
        for(uint32_t i=0;i<key.name.size();++i)wr16(root+at+2+i*2,key.name[i]);
        return at|0x80000000u;
    }
    uint32_t table(uint32_t count,uint32_t named) {
        const uint32_t at=reserve(16+count*8);wr16(root+at+12,uint16_t(named));wr16(root+at+14,uint16_t(count-named));return at;
    }
    void build(const std::vector<Resource>& resources) {
        std::map<Key,std::map<Key,std::vector<const Resource*>>> groups;
        for(const auto& resource:resources)groups[resource.type][resource.name].push_back(&resource);
        const auto root_table=table(uint32_t(groups.size()),uint32_t(std::count_if(groups.begin(),groups.end(),[](const auto& g){return g.first.named;})));
        assert(root_table==0);uint32_t type_index=0;
        for(const auto& [type,names]:groups) {
            const uint32_t entry=root+16+type_index++*8;type_entries[type]=entry;
            wr32(entry,identifier(type));
            const uint32_t names_table=table(uint32_t(names.size()),uint32_t(std::count_if(names.begin(),names.end(),[](const auto& g){return g.first.named;})));
            wr32(entry+4,names_table|0x80000000u);uint32_t name_index=0;
            for(const auto& [name,variants]:names) {
                const uint32_t name_entry=root+names_table+16+name_index++*8;
                wr32(name_entry,identifier(name));const uint32_t languages=table(uint32_t(variants.size()),0);
                wr32(name_entry+4,languages|0x80000000u);
                auto sorted=variants;std::sort(sorted.begin(),sorted.end(),[](const auto* a,const auto* b){return a->language<b->language;});
                for(uint32_t i=0;i<sorted.size();++i) {
                    const auto& resource=*sorted[i];const uint32_t leaf=reserve(16);
                    const uint32_t language_entry=root+languages+16+i*8;wr32(language_entry,resource.language);wr32(language_entry+4,leaf);
                    wr32(root+leaf,payload);wr32(root+leaf+4,uint32_t(resource.data.size()));
                    assert(payload+resource.data.size()<=0x8000);
                    std::memcpy(rt::host_ptr(base+payload),resource.data.data(),resource.data.size());
                    leaves[{type,name,resource.language}]=root+leaf;payload+=uint32_t(resource.data.size())+4;
                }
            }
        }
    }
    uint32_t leaf(Key type,Key name,uint16_t language)const{return leaves.at({type,name,language});}
};
std::vector<uint8_t> bytes(const char* text){return {text,text+std::strlen(text)};}
std::vector<uint8_t> strings() {
    std::vector<uint8_t> result;
    for(unsigned index=0;index<16;++index) {
        std::u16string text;
        if(index==1)text=u"Hello";
        if(index==2)text=u"Caf\u00e9 \u20ac";
        if(index==3)text=std::u16string(u"A\0B",3);
        if(index==4)text=u"\U0001f43e";
        result.push_back(uint8_t(text.size()));result.push_back(uint8_t(text.size()>>8));
        for(char16_t ch:text){result.push_back(uint8_t(ch));result.push_back(uint8_t(ch>>8));}
    }
    return result;
}
uint32_t wide(const std::u16string& text) {
    const uint32_t p=rt::heap_alloc(uint32_t(text.size()+1)*2,true);
    for(uint32_t i=0;i<text.size();++i)wr16(p+i*2,text[i]);return p;
}
uint32_t call(const char* name,std::initializer_list<uint32_t> args,const char* dll="kernel32.dll") {
    const uint32_t target=shim::resolve_export(dll,name,0);assert(target);
    const uint32_t before=cpu.esp;
    for(auto it=std::rbegin(args);it!=std::rend(args);++it)push32(&cpu,*it);
    push32(&cpu,rt::kReturnSentinel);auto fn=rt::lookup(target);assert(fn);fn(&cpu);assert(cpu.esp==before);return cpu.eax;
}
void get_locale(X86* c){c->eax=thread_locale;c->esp+=4;}
shim::Registrar locale_export("kernel32.dll","GetThreadLocale",0,get_locale);
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x8000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"WRC4.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0},
 {"Test.dll",&library,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=2;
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
    Fixture main(0x400000),dll(0x10000000);
    main.build({{10,1,0,bytes("Neutral")},{10,1,9,bytes("English")},{10,1,0x0409,bytes("US")},{10,1,0x0809,bytes("UK")},
        {10,2,0x040C,bytes("French")},{10,2,0x0411,bytes("Japanese")},{10,3,0x0409,bytes("US")},{10,3,0x0809,bytes("UK")},
        {10,4,0,{}},{10,Key(u"NAMED_DATA"),0,bytes("Named ID type")},
        {Key(u"TEXT_TYPE"),Key(u"R\u00c9SUM\u00c9"),0x0409,bytes("Named")},{6,2,0x0809,strings()}});
    dll.build({{10,1,0,bytes("DLL data")}});
    const uint32_t output=rt::heap_alloc(128,true);
    const uint32_t neutral=call("FindResourceW",{0,1,10});assert(neutral==main.leaf(10,1,0));
    assert(call("FindResourceA",{0,rt::guest_strdup("#1"),rt::guest_strdup("#10")})==neutral);
    assert(call("FindResourceExW",{0,10,1,0x0809})==main.leaf(10,1,0x0809));
    assert(call("FindResourceExA",{0,10,1,0x0C09})==main.leaf(10,1,9));
    assert(call("FindResourceExW",{0,10,1,0x040C})==neutral);
    assert(call("FindResourceW",{0,2,10})==main.leaf(10,2,0x040C)); // Neutral fallback may choose first.
    assert(!call("FindResourceExW",{0,10,2,0x0407}) && shim::last_error()==1815);
    assert(call("FindResourceW",{0,3,10})==main.leaf(10,3,0x0809));
    thread_locale=0x0409;assert(call("FindResourceW",{0,3,10})==main.leaf(10,3,0x0409));thread_locale=0x0809;
    const uint32_t named=call("FindResourceW",{0,wide(u"r\u00e9sum\u00e9"),wide(u"text_type")});
    assert(named==main.leaf(Key(u"TEXT_TYPE"),Key(u"R\u00c9SUM\u00c9"),0x0409));
    assert(call("FindResourceA",{0,rt::guest_strdup("r\xe9sum\xe9"),rt::guest_strdup("text_type")})==named);
    assert(call("FindResourceA",{0,rt::guest_strdup("named_data"),10})==main.leaf(10,Key(u"NAMED_DATA"),0));
    const uint32_t blob=call("LoadResource",{0,neutral});assert(blob && call("LockResource",{blob})==blob);
    assert(call("SizeofResource",{0,neutral})==7 && !std::memcmp(rt::host_ptr(blob),"Neutral",7));
    assert(call("FreeResource",{blob})==0 && !std::memcmp(rt::host_ptr(blob),"Neutral",7));
    assert(call("LockResource",{0xABCDEF})==0xABCDEF); // Identity API never dereferences the handle.
    const uint32_t dll_resource=call("FindResourceW",{dll.base,1,10});
    assert(call("LoadResource",{dll.base,dll_resource})==dll.base+0x5000);
    assert(!call("LoadResource",{0,dll_resource}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
    assert(!call("SizeofResource",{0,0x12345678}) && shim::last_error()==shim::ERROR_INVALID_HANDLE);
    assert(!call("FindResourceW",{0,1,99}) && shim::last_error()==1813);
    assert(!call("FindResourceW",{0,99,10}) && shim::last_error()==1814);
    assert(!call("FindResourceW",{0x7C800000,1,10}) && shim::last_error()==shim::ERROR_MOD_NOT_FOUND);
    assert(!call("FindResourceA",{0,rt::guest_strdup("#65536"),10}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    assert(!call("FindResourceW",{0,0xFFFF0000,10}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
    const uint32_t empty=call("FindResourceW",{0,4,10});assert(empty && call("SizeofResource",{0,empty})==0 && call("LoadResource",{0,empty}));

    std::memset(rt::host_ptr(output),0xCC,128);
    assert(call("LoadStringW",{0,17,output,4},"user32.dll")==3);
    assert(rd16(output)==u'H'&&rd16(output+4)==u'l'&&!rd16(output+6)&&rd16(output+8)==0xCCCC);
    wr32(output+4,0xDEADC0DE);
    assert(call("LoadStringW",{0,17,output,0},"user32.dll")==5 && rd32(output+4)==0xDEADC0DE);
    const uint32_t text=rd32(output);assert(rd16(text)==u'H'&&rd16(text+8)==u'o');
    assert(call("LoadStringA",{0,18,output,20},"user32.dll")==6);
    const uint8_t expected[]={'C','a','f',0xE9,' ',0x80,0};assert(!std::memcmp(rt::host_ptr(output),expected,sizeof(expected)));
    assert(call("LoadStringA",{0,19,output,20},"user32.dll")==3 && rd8(output)==u'A'&&!rd8(output+1)&&rd8(output+2)==u'B');
    assert(call("LoadStringA",{0,20,output,20},"user32.dll")==1 && rd8(output)=='?'&&!rd8(output+1));
    wr32(output,0xAABBCCDD);assert(!call("LoadStringA",{0,17,output,0},"user32.dll")&&rd32(output)==0xAABBCCDD);
    assert(!call("LoadStringW",{0,17,output,1},"user32.dll")&&!rd16(output));
    wr32(output,0xAABBCCDD);assert(!call("LoadStringW",{0,17,output,0xFFFFFFFF},"user32.dll")&&rd32(output)==0xAABBCCDD);
    assert(!call("LoadStringW",{0,999,output,20},"user32.dll")&&!rd16(output));
    wr32(output,0xAABBCCDD);assert(!call("LoadStringW",{0,999,output,0},"user32.dll")&&rd32(output)==0xAABBCCDD);
    assert(!call("LoadStringW",{0,17,0xFFFF0000,4},"user32.dll"));

    // Mutable/corrupt descriptors must be revalidated even after FindResource.
    const uint32_t payload=rd32(neutral),payload_size=rd32(neutral+4);
    wr32(neutral,0x7FFF);wr32(neutral+4,4);
    assert(!call("LoadResource",{0,neutral}) && shim::last_error()==13);
    assert(!call("FindResourceW",{0,1,10}) && shim::last_error()==13);
    wr32(neutral,payload);wr32(neutral+4,payload_size);
    const uint32_t type_entry=main.type_entries.at(10),saved_target=rd32(type_entry+4);
    wr32(type_entry+4,0x80000000);assert(!call("FindResourceW",{0,1,10})&&shim::last_error()==13);wr32(type_entry+4,saved_target);
    const uint16_t named_count=rd16(main.root+12),id_count=rd16(main.root+14);
    wr16(main.root+14,0xFFFF);assert(!call("FindResourceW",{0,1,10})&&shim::last_error()==13);wr16(main.root+14,id_count);
    const uint32_t saved_name=rd32(main.root+16);
    wr32(main.root+16,0x80002FFFu);assert(!call("FindResourceW",{0,wide(u"x"),wide(u"TEXT_TYPE")})&&shim::last_error()==13);wr32(main.root+16,saved_name);
    assert(rd16(main.root+12)==named_count);
    wr32(main.base+0x98+112,0xFFFFF000);assert(!call("FindResourceW",{0,1,10})&&shim::last_error()==13);wr32(main.base+0x98+112,0x1000);
    wr32(main.base+0x98+92,17);assert(!call("FindResourceW",{0,1,10})&&shim::last_error()==193);wr32(main.base+0x98+92,16);
    const uint32_t string_resource=call("FindResourceW",{0,2,6}),string_blob=call("LoadResource",{0,string_resource});
    const uint16_t string_length=rd16(string_blob);wr16(string_blob,0xFFFF);
    assert(!call("LoadStringW",{0,17,output,20},"user32.dll")&&!rd16(output)&&shim::last_error()==13);wr16(string_blob,string_length);
    puts("PASS: mapped PE resources, registered modules, A/W/ID/named lookup, language fallback, strings/canaries and corrupt trees");
}
