// Original guest ABI over a synthetic XML schema; no original strings/assets.
#include "shims/msxml/msxml.h"
#include "shims/oleaut32/automation.h"
#include "shims/shim.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>
namespace {uint32_t teb;X86 cpu;uint32_t saved_esp;}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"test.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
namespace {
uint32_t wide(const std::string& s){const auto w=shim::to_utf16(s);const uint32_t p=rt::heap_alloc(uint32_t((w.size()+1)*2),true);std::memcpy(rt::host_ptr(p),w.data(),w.size()*2);return p;}
uint32_t guid(uint32_t head){const auto p=rt::heap_alloc(16,true);wr32(p,head);wr16(p+4,0x7B36);wr16(p+6,0x11D2);const uint8_t tail[]={0xB2,0x0E,0,0xC0,0x4F,0x98,0x3E,0x60};std::memcpy(rt::host_ptr(p+8),tail,8);return p;}
uint32_t com(uint32_t object,unsigned slot,std::initializer_list<uint32_t> args={}) {
 const auto fn=rt::lookup(rd32(rd32(object)+slot*4));assert(fn);
 for(auto it=std::rbegin(args);it!=std::rend(args);++it)push32(&cpu,*it);
 push32(&cpu,object);push32(&cpu,rt::kReturnSentinel);fn(&cpu);assert(cpu.esp==saved_esp);return cpu.eax;
}
uint32_t automation(const char* name,std::initializer_list<uint32_t> args){auto target=shim::resolve_export("oleaut32",name,0);assert(target);return rt::invoke(&cpu,target,args,true);}
std::string attribute(uint32_t object,const char* name,uint32_t output) {
 assert(!com(object,44,{wide(name),output}) && rd16(output)==8);
 const auto string=rd32(output+8),bytes=rd32(string-4);assert(bytes==shim::automation::bstr_byte_length(string));
 const auto result=shim::from_utf16(string,int(bytes/2));assert(!automation("VariantClear",{output}));return result;
}
uint32_t child(uint32_t object,unsigned slot,uint32_t output) {
 const auto result=com(object,slot,{output});assert(result==0 || result==1);assert((rd32(output)!=0)==(result==0));return rd32(output);
}
}
int main() {
 assert(rt::mem_init());teb=rt::vm_alloc(0,4096,true);cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;saved_esp=cpu.esp;
 const auto output=rt::heap_alloc(128,true),variant=output+16,bool_out=output+48;
 const auto clsid=guid(0x2933BF90),document_iid=guid(0x2933BF81),element_iid=guid(0x2933BF86),node_iid=guid(0x2933BF80);
 assert(shim::msxml_create_instance(clsid,1,1,document_iid,output)==0x80040110 && !rd32(output));
 assert(shim::msxml_create_instance(clsid,0,4,document_iid,output)==0x80040154 && !rd32(output));
 assert(shim::msxml_create_instance(clsid,0,1,element_iid,output)==0x80004002 && !rd32(output));
 assert(shim::msxml_create_instance(clsid,0,1,document_iid,0)==0x80004003);
 assert(!shim::msxml_create_instance(clsid,0,1,document_iid,output));const auto document=rd32(output);
 assert(com(document,0,{node_iid,output})==0 && rd32(output)==document);assert(com(document,2)==1);
 assert(!child(document,45,output));assert(!com(document,63,{0}));wr32(bool_out,0xA5A5A5A5);
 assert(!com(document,62,{bool_out}) && rd16(bool_out)==0 && rd16(bool_out+2)==0xA5A5);
 std::ifstream input(XML_FIXTURE,std::ios::binary);const std::string xml{std::istreambuf_iterator<char>(input),{}};assert(!xml.empty());
 const auto source=shim::automation::allocate_bstr(shim::to_utf16(xml));assert(source);
 wr32(bool_out,0xA5A5A5A5);assert(!com(document,65,{source,bool_out}) && rd16(bool_out)==0xFFFF && rd16(bool_out+2)==0xA5A5);shim::automation::free_bstr(source);
 const auto root=child(document,45,output);assert(root);assert(child(document,45,output)==root && com(root,2)==1);
 assert(!com(root,0,{element_iid,output}) && rd32(output)==root && com(root,2)==1);
 assert(com(root,44,{wide("Absent"),variant})==1 && rd16(variant)==1 && !rd32(variant+8));assert(!automation("VariantClear",{variant}));
 std::map<uint32_t,std::map<std::string,std::string>> strings;
 for(uint32_t language=child(root,13,output);language;) {
   assert(!com(language,0,{element_iid,output}) && com(language,2)==1);
   assert(!com(language,44,{wide("LangID"),variant}));assert(!automation("VariantChangeType",{variant,variant,0,19}));
   assert(rd16(variant)==19);const uint32_t id=rd32(variant+8);assert(!automation("VariantClear",{variant}));
   for(uint32_t string=child(language,13,output);string;) {
     const auto key=attribute(string,"ID",variant);assert(!com(string,44,{wide("Value"),variant}));
     const uint32_t copy=variant+16;assert(!automation("VariantChangeType",{copy,variant,0,8}));
     assert(rd16(copy)==8 && rd32(copy+8)!=rd32(variant+8));
     strings[id][key]=shim::from_utf16(rd32(copy+8));assert(!automation("VariantClear",{copy}) && !automation("VariantClear",{variant}));
     const auto next=child(string,16,output);assert(com(string,2)==0);string=next;
   }
   const auto next=child(language,16,output);assert(com(language,2)==0);language=next;
 }
 assert(strings.size()==2 && strings[9].size()==2 && strings[12].size()==1);
 assert(strings[9]["demo_title"]=="Rally & snow \"Ω 🐾\"" && strings[9]["demo_empty"].empty());
 assert(strings[12]["demo_title"]=="Exemple é <test>");
 // The root survives releasing its document because the real DOM storage is
 // retained by live nodes. Unsupported methods preserve typed stdcall cleanup.
 assert(com(root,43,{output})==0x80004001);assert(com(root,0,{document_iid,output})==0x80004002 && !rd32(output));
 for(const std::u16string invalid:{u"<a>",u"<a/><b/>",u"",u"<!DOCTYPE a SYSTEM 'unavailable'><a/>"}) {
   const auto bstr=shim::automation::allocate_bstr(invalid);wr32(bool_out,0xA5A5A5A5);
   assert(com(document,65,{bstr,bool_out})==1 && !rd16(bool_out) && rd16(bool_out+2)==0xA5A5);shim::automation::free_bstr(bstr);
   assert(!child(document,45,output));
 }
 assert(com(document,65,{0x1234,bool_out})==0x80070057 && !rd16(bool_out));
 assert(com(document,65,{0,0})==0x80004003);
 assert(com(document,2)==0);
 uint32_t language=child(root,13,output);assert(language && attribute(language,"LangID",variant)=="9");assert(com(language,2)==0 && com(root,2)==0);
 std::puts("PASS: real guest MSXML DOM parses synthetic multilingual schema; COM/BSTR/VARIANT ownership, entities, traversal, malformed XML and ABI");
}
