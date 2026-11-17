// Synthetic PE32/PE32+ RT_VERSION fixtures; no game/SDK bytes or versions copied.
#include "recomp/host.h"
#include "../../shims/shim.h"
#include "../../shims/vfs.h"
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>
#include <unistd.h>
namespace {
std::string game;
using Blob=std::vector<uint8_t>;
void word(Blob& b,size_t at,uint16_t value){std::memcpy(b.data()+at,&value,2);}
void dword(Blob& b,size_t at,uint32_t value){std::memcpy(b.data()+at,&value,4);}
void aligned(Blob& b){while(b.size()%4)b.push_back(0);}
Blob unicode(const std::u16string& text){Blob bytes((text.size()+1)*2,0);std::memcpy(bytes.data(),text.data(),text.size()*2);return bytes;}
Blob node(const std::u16string& key,uint16_t type,const Blob& value,const std::vector<Blob>& children={}){
 Blob result(6,0);const auto name=unicode(key);result.insert(result.end(),name.begin(),name.end());aligned(result);result.insert(result.end(),value.begin(),value.end());
 for(const auto& child:children){aligned(result);result.insert(result.end(),child.begin(),child.end());}
 word(result,0,uint16_t(result.size()));word(result,2,uint16_t(type?value.size()/2:value.size()));word(result,4,type);return result;
}
Blob version(){
 Blob fixed(52,0);dword(fixed,0,0xFEEF04BD);dword(fixed,4,0x10000);dword(fixed,8,0x00010002);dword(fixed,12,0x00030004);dword(fixed,16,0x00050006);dword(fixed,20,0x00070008);dword(fixed,24,0x3F);dword(fixed,32,0x40004);dword(fixed,36,2);
 const Blob description=node(u"FileDescription",1,unicode(u"R\u00E9comp \U0001F3C1"));
 const Blob file_version=node(u"FileVersion",1,unicode(u"1.2.3.4"));
 const Blob table=node(u"040904b0",1,{}, {description,file_version});
 const Blob strings=node(u"StringFileInfo",1,{}, {table});
 Blob translation(4);word(translation,0,0x409);word(translation,2,1200);
 return node(u"VS_VERSION_INFO",0,fixed,{strings,node(u"VarFileInfo",1,{}, {node(u"Translation",0,translation)})});
}
Blob pe(const Blob& version,bool pe64=false,uint32_t type=16,bool bad_rva=false){
 const uint32_t resource_size=0x100+uint32_t(version.size()),raw_size=(resource_size+0x1FF)&~0x1FFu;
 Blob bytes(0x200+raw_size,0);word(bytes,0,0x5A4D);dword(bytes,0x3C,0x80);dword(bytes,0x80,0x4550);word(bytes,0x84,pe64?0x8664:0x14C);word(bytes,0x86,1);word(bytes,0x94,pe64?240:224);
 const uint32_t opt=0x98,dirs=pe64?112:96,section=opt+(pe64?240:224);
 word(bytes,opt,pe64?0x20B:0x10B);dword(bytes,opt+56,(0x1000+raw_size+0xFFF)&~0xFFFu);dword(bytes,opt+60,0x200);dword(bytes,opt+dirs-4,16);dword(bytes,opt+dirs+16,0x1000);dword(bytes,opt+dirs+20,resource_size);
 std::memcpy(bytes.data()+section,".rsrc",5);dword(bytes,section+8,resource_size);dword(bytes,section+12,0x1000);dword(bytes,section+16,raw_size);dword(bytes,section+20,0x200);
 const uint32_t resource=0x200;
 word(bytes,resource+14,1);dword(bytes,resource+16,type);dword(bytes,resource+20,0x80000018);
 word(bytes,resource+24+14,1);dword(bytes,resource+24+16,1);dword(bytes,resource+24+20,0x80000030);
 word(bytes,resource+48+14,1);dword(bytes,resource+48+16,0x409);dword(bytes,resource+48+20,72);
 dword(bytes,resource+72,bad_rva?0xFFFF0000:0x1100);dword(bytes,resource+76,uint32_t(version.size()));dword(bytes,resource+80,1200);
 std::memcpy(bytes.data()+0x300,version.data(),version.size());return bytes;
}
void save(const std::filesystem::path& path,const Blob& bytes){std::ofstream file(path,std::ios::binary);file.write(reinterpret_cast<const char*>(bytes.data()),bytes.size());}
uint32_t wide(const std::string& value){const auto length=uint32_t(shim::to_utf16(value).size()+1),p=rt::heap_alloc(length*2,true);shim::copy_out_w(p,length,value);return p;}
uint32_t call(X86* cpu,const char* name,std::initializer_list<uint32_t> args){const auto address=shim::resolve_export("version",name,0);assert(address);return rt::invoke(cpu,address,args,true);}
void unchanged(uint32_t at,uint32_t size){for(uint32_t i=0;i<size;++i)assert(rd8(at+i)==0xA5);}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"main.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
}
namespace rt {void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}std::string game_dir(){return game;}}
int main(){
 assert(rt::mem_init());X86* cpu=rt::create_main_thread();
 char pattern[]="/tmp/wrc4-version-XXXXXX";const char* temp=mkdtemp(pattern);assert(temp);game=temp;
 const auto raw=version();save(std::filesystem::path(game)/"fixture.dll",pe(raw));save(std::filesystem::path(game)/"fixture64.dll",pe(raw,true));
 save(std::filesystem::path(game)/"version-\xC3\xA9.dll",pe(raw));save(std::filesystem::path(game)/"missing-type.dll",pe(raw,false,17));save(std::filesystem::path(game)/"bad-rva.dll",pe(raw,false,16,true));
 Blob corrupt=raw;word(corrupt,0,0xFFFF);save(std::filesystem::path(game)/"bad-version.dll",pe(corrupt));
 const uint32_t outputs=rt::heap_alloc(16,true),pointer=outputs,length=outputs+4,handle=outputs+8;
 const uint32_t file_a=rt::guest_strdup("C:\\WRC4\\fixture.dll"),file_w=wide("C:\\WRC4\\fixture.dll");
 wr32(handle,0xFFFFFFFF);const uint32_t size=call(cpu,"GetFileVersionInfoSizeW",{file_w,handle});assert(size>=raw.size() && rd32(handle)==0);
 assert(call(cpu,"GetFileVersionInfoSizeA",{file_a,0})==size);assert(call(cpu,"GetFileVersionInfoSizeW",{wide("fixture64.dll"),0})==size);
 assert(call(cpu,"GetFileVersionInfoSizeW",{wide("version-\xC3\xA9.dll"),0})==size);
 assert(call(cpu,"GetFileVersionInfoSizeA",{rt::guest_strdup("version-\xE9.dll"),0})==size);
 const uint32_t data=rt::heap_alloc(size+16,true),copy=rt::heap_alloc(size+16,true);std::memset(rt::host_ptr(data),0xA5,size+16);
 assert(call(cpu,"GetFileVersionInfoW",{file_w,0xDEAD,size+16,data}));unchanged(data+size,16);
 assert(call(cpu,"VerQueryValueW",{data,wide("\\"),pointer,length}));assert(rd32(length)==52 && rd32(rd32(pointer))==0xFEEF04BD && rd32(rd32(pointer)+8)==0x00010002 && rd32(rd32(pointer)+12)==0x00030004);
 const uint32_t fixed=rd32(pointer);assert(fixed>=data && uint64_t(fixed)+52<=uint64_t(data)+size);
 const std::string translation="\\VarFileInfo\\Translation",description="\\StringFileInfo\\040904b0\\FileDescription";
 assert(call(cpu,"VerQueryValueA",{data,rt::guest_strdup(translation),pointer,length}));assert(rd32(length)==4 && rd16(rd32(pointer))==0x409 && rd16(rd32(pointer)+2)==1200);
 assert(call(cpu,"VerQueryValueW",{data,wide(description),pointer,length}));assert(rd32(length)==10 && shim::from_utf16(rd32(pointer))=="R\xC3\xA9" "comp \xF0\x9F\x8F\x81");
 assert(call(cpu,"VerQueryValueA",{data,rt::guest_strdup(description),pointer,length}));const uint32_t ansi=rd32(pointer);assert(ansi>=data && uint64_t(ansi)+rd32(length)<=uint64_t(data)+size);
 const char expected[]={'R',char(0xE9),'c','o','m','p',' ','?',0};assert(rd32(length)==sizeof expected && !std::memcmp(rt::host_ptr(ansi),expected,sizeof expected));
 std::memcpy(rt::host_ptr(copy),rt::host_ptr(data),size);assert(call(cpu,"VerQueryValueA",{copy,rt::guest_strdup(description),pointer,length}));assert(rd32(pointer)>=copy && !std::memcmp(rt::host_ptr(rd32(pointer)),expected,sizeof expected));
 assert(call(cpu,"VerQueryValueW",{copy,wide("\\stringfileinfo\\040904B0\\fileversion"),pointer,length}));assert(shim::from_utf16(rd32(pointer))=="1.2.3.4");
 assert(!call(cpu,"VerQueryValueW",{copy,wide("\\missing"),pointer,length}));assert(!rd32(pointer) && !rd32(length));
 std::memset(rt::host_ptr(copy),0xA5,size+16);assert(call(cpu,"GetFileVersionInfoA",{file_a,0,16,copy}));unchanged(copy+16,size);assert(!call(cpu,"VerQueryValueW",{copy,wide("\\"),pointer,length}));
 assert(!call(cpu,"GetFileVersionInfoA",{file_a,0,0,copy}));assert(shim::last_error()==shim::ERROR_INSUFFICIENT_BUFFER);
 assert(!call(cpu,"GetFileVersionInfoSizeW",{wide("missing.dll"),0}));assert(shim::last_error()==shim::ERROR_FILE_NOT_FOUND);
 assert(!call(cpu,"GetFileVersionInfoSizeW",{wide("missing-type.dll"),0}));assert(shim::last_error()==1813);
 assert(!call(cpu,"GetFileVersionInfoSizeW",{wide("bad-rva.dll"),0}));
 assert(!call(cpu,"GetFileVersionInfoSizeW",{wide("bad-version.dll"),0}));assert(shim::last_error()==13);
 assert(!call(cpu,"VerQueryValueW",{0x1000,wide("\\"),pointer,length}));assert(!rd32(pointer) && !rd32(length));
 // A virtual runtime-DLL override is honored without copying SDK/game data.
 vfs::set_override("runtime.dll",game+"/fixture64.dll");assert(call(cpu,"GetFileVersionInfoSizeW",{wide("C:\\WRC4\\runtime.dll"),0})==size);
 std::filesystem::remove_all(game);
 puts("PASS: real PE32/PE32+ version resources, fixed info/translations, A/W strings, copied blocks and buffer bounds");
}
