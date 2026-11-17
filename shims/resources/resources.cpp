// Read PE32 resources directly from mapped, registered guest images.
// Layouts: learn.microsoft.com/windows/win32/debug/pe-format#the-rsrc-section
// Win32 FindResource normalizes query names to uppercase before a case-sensitive
// tree lookup. Language fallback follows explicit -> primary-neutral -> neutral;
// neutral requests also use the guest locale, en-US, then the first language.
#include <algorithm>
#include <array>
#include <cwctype>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "../shim.h"

namespace resources {
constexpr uint32_t kInvalidData=13,kBadImage=193,kResourceData=1812,
    kResourceType=1813,kResourceName=1814,kResourceLanguage=1815;
struct Error {uint32_t code;};
[[noreturn]] void fail(uint32_t code){throw Error{code};}
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
const std::array<char16_t,32> cp1252={
    0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,
    0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,
    0x90,0x2018,0x2019,0x201C,0x201D,0x2022,0x2013,0x2014,
    0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178};
char16_t decode(uint8_t byte){return byte>=0x80&&byte<0xA0?cp1252[byte-0x80]:char16_t(byte);}
uint8_t encode(char16_t ch) {
    if(ch<0x80 || (ch>=0xA0 && ch<=0xFF))return uint8_t(ch);
    const auto found=std::find(cp1252.begin(),cp1252.end(),ch);
    return found==cp1252.end()?'?':uint8_t(0x80+size_t(found-cp1252.begin()));
}
char16_t uppercase(char16_t ch) {
    if(ch>=u'a' && ch<=u'z')return char16_t(ch-32);
    // Ensure the fixed en-GB guest's Latin-1 case mapping even when the host
    // C locale has no Unicode tables. Other characters use the host's simple
    // uppercase mapping; no expansion or UTF-16 surrogate rewriting occurs.
    if((ch>=0xE0&&ch<=0xF6)||(ch>=0xF8&&ch<=0xFE))return char16_t(ch-32);
    if(ch==0xFF)return 0x178;if(ch==0x153)return 0x152;if(ch==0x161)return 0x160;if(ch==0x17E)return 0x17D;
    const auto up=std::towupper(wint_t(ch));return up<=0xFFFF?char16_t(up):ch;
}
struct Key {
    bool integer=true;uint16_t id=0;std::u16string text;
    static Key number(uint16_t value){Key k;k.id=value;return k;}
};
Key key(uint32_t argument,bool wide) {
    if(argument<0x10000)return Key::number(uint16_t(argument));
    Key result;result.integer=false;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t address=uint64_t(argument)+uint64_t(i)*(wide?2:1);
        if(address>0xFFFFFFFFu || !span(uint32_t(address),wide?2:1))fail(shim::ERROR_INVALID_PARAMETER);
        const char16_t ch=wide?char16_t(rd16(uint32_t(address))):decode(rd8(uint32_t(address)));
        if(!ch) {
            if(!result.text.empty() && result.text.front()==u'#') {
                if(result.text.size()==1)fail(shim::ERROR_INVALID_PARAMETER);
                uint32_t value=0;
                for(size_t n=1;n<result.text.size();++n) {
                    if(result.text[n]<u'0'||result.text[n]>u'9')fail(shim::ERROR_INVALID_PARAMETER);
                    value=value*10+uint32_t(result.text[n]-u'0');if(value>0xFFFF)fail(shim::ERROR_INVALID_PARAMETER);
                }
                return Key::number(uint16_t(value));
            }
            for(auto& value:result.text)value=uppercase(value);
            return result;
        }
        result.text+=ch;
    }
    fail(shim::ERROR_INVALID_PARAMETER);
}
struct Image {
    uint32_t base=0,size=0,root=0,root_size=0;
    explicit Image(uint32_t module) {
        if(!module)module=recomp_image_info.image_base;
        for(uint32_t i=0;i<recomp_module_count;++i)if(recomp_modules[i].image->image_base==module) {
            base=module;size=recomp_modules[i].image->image_size;break;
        }
        if(!base)fail(shim::ERROR_MOD_NOT_FOUND);
        if(size<64 || uint64_t(base)+size>(uint64_t(1)<<32) || !span(base,64) || rd16(base)!=0x5A4D)fail(kBadImage);
        const uint32_t pe=rd32(base+0x3C);
        const uint32_t header=address(pe,24);
        if(rd32(header)!=0x00004550)fail(kBadImage);
        const uint32_t optional_size=rd16(header+20);
        if(optional_size<120)fail(kBadImage);
        const uint32_t optional=address(uint64_t(pe)+24,optional_size);
        if(rd16(optional)!=0x10B || rd32(optional+56)!=size)fail(kBadImage);
        const uint32_t directories=rd32(optional+92);
        if(directories>(optional_size-96)/8)fail(kBadImage);
        if(directories<3)fail(kResourceData);
        const uint32_t rva=rd32(optional+112);root_size=rd32(optional+116);
        if(!rva || !root_size)fail(kResourceData);
        if(root_size<16)fail(kInvalidData);
        root=address(rva,root_size);
    }
    uint32_t address(uint64_t rva,uint64_t bytes)const {
        if(rva>size || bytes>uint64_t(size)-rva || uint64_t(base)+rva>0xFFFFFFFFu ||
           !span(uint32_t(uint64_t(base)+rva),bytes))fail(kInvalidData);
        return uint32_t(uint64_t(base)+rva);
    }
    uint32_t relative(uint64_t offset,uint64_t bytes)const {
        if(offset>root_size || bytes>uint64_t(root_size)-offset)fail(kInvalidData);
        return address(uint64_t(root-base)+offset,bytes);
    }
    std::u16string name(uint32_t offset)const {
        const uint32_t string=relative(offset,2),count=rd16(string);
        const uint32_t text=relative(uint64_t(offset)+2,uint64_t(count)*2);
        std::u16string value;value.reserve(count);
        for(uint32_t i=0;i<count;++i)value+=char16_t(rd16(text+i*2));
        return value;
    }
};
struct Directory {
    uint32_t start,count,named;
    Directory(const Image& image,uint32_t offset) {
        const uint32_t header=image.relative(offset,16);named=rd16(header+12);count=named+rd16(header+14);
        start=image.relative(uint64_t(offset)+16,uint64_t(count)*8);
    }
};
uint32_t find_entry(const Image& image,uint32_t directory,const Key& wanted,bool subdirectory,uint32_t missing) {
    const Directory table(image,directory);
    for(uint32_t i=0;i<table.count;++i) {
        const uint32_t entry=table.start+i*8,identifier=rd32(entry),target=rd32(entry+4);
        const bool named=(identifier&0x80000000u)!=0;
        if(named!=(i<table.named) || (!named && identifier>0xFFFF))fail(kInvalidData);
        if(named==wanted.integer)continue;
        if(named?image.name(identifier&0x7FFFFFFFu)!=wanted.text:identifier!=wanted.id)continue;
        if(bool(target&0x80000000u)!=subdirectory)fail(kInvalidData);
        return target&0x7FFFFFFFu;
    }
    fail(missing);
}
uint16_t locale(X86* cpu,const char* function,uint16_t fallback) {
    const uint32_t target=shim::resolve_export("kernel32.dll",function,0);
    return target?uint16_t(rt::invoke(cpu,target,{},true)):fallback;
}
uint32_t language_entry(X86* cpu,const Image& image,uint32_t directory,uint16_t requested) {
    const Directory table(image,directory);
    if(table.named)fail(kInvalidData);
    std::vector<uint16_t> languages;
    auto add=[&](uint16_t language){if(std::find(languages.begin(),languages.end(),language)==languages.end())languages.push_back(language);};
    const bool neutral=(requested&0x3FF)==0;
    if(neutral) {
        add(0);
        const uint16_t thread=locale(cpu,"GetThreadLocale",0x0809);
        add(thread);add(thread&0x3FF);
        const uint16_t user=locale(cpu,"GetUserDefaultLangID",thread),system=locale(cpu,"GetSystemDefaultLangID",user);
        if((requested>>10)!=2){add(user);add(user&0x3FF);}
        add(system);add(system&0x3FF);add(0x0409);
    }else {add(requested);add(requested&0x3FF);add(0);}
    for(uint16_t language:languages)for(uint32_t i=0;i<table.count;++i) {
        const uint32_t entry=table.start+i*8,id=rd32(entry),target=rd32(entry+4);
        if(id>0xFFFF || target&0x80000000u)fail(kInvalidData);
        if(id==language)return target;
    }
    if(neutral && table.count) {
        const uint32_t id=rd32(table.start),target=rd32(table.start+4);
        if(id>0xFFFF || target&0x80000000u)fail(kInvalidData);return target;
    }
    fail(kResourceLanguage);
}
struct Record {uint32_t module,root,root_size,entry;};
struct Data {uint32_t pointer,size;};
Data resource_data(const Image& image,uint32_t entry) {
    const uint32_t descriptor=image.relative(entry,16);
    const uint32_t bytes=rd32(descriptor+4);
    return {image.address(rd32(descriptor),bytes),bytes};
}
std::mutex records_mutex;
std::unordered_map<uint32_t,Record> records;
uint32_t find(X86* cpu,uint32_t module,const Key& type,const Key& name,uint16_t language) {
    const Image image(module);
    const uint32_t types=find_entry(image,0,type,true,kResourceType);
    if(!types)fail(kInvalidData);
    const uint32_t names=find_entry(image,types,name,true,kResourceName);
    if(!names || names==types)fail(kInvalidData);
    const uint32_t leaf=language_entry(cpu,image,names,language);
    if(leaf&3u)fail(kInvalidData);
    for(uint32_t directory:{0u,types,names}) {
        const Directory table(image,directory);
        const uint64_t end=uint64_t(directory)+16+uint64_t(table.count)*8;
        if(uint64_t(leaf)<end && uint64_t(leaf)+16>directory)fail(kInvalidData);
    }
    (void)resource_data(image,leaf);
    const uint32_t handle=image.relative(leaf,16);
    {std::lock_guard lock(records_mutex);records[handle]={image.base,image.root,image.root_size,leaf};}
    return handle;
}
Data load(uint32_t module,uint32_t resource) {
    Record record;
    {std::lock_guard lock(records_mutex);const auto found=records.find(resource);if(found==records.end())fail(shim::ERROR_INVALID_HANDLE);record=found->second;}
    const Image image(module);
    if(record.module!=image.base)fail(shim::ERROR_INVALID_HANDLE);
    if(record.root!=image.root || record.root_size!=image.root_size || image.relative(record.entry,16)!=resource)fail(kInvalidData);
    return resource_data(image,record.entry);
}
uint32_t find_api(X86* cpu,uint32_t module,uint32_t type,uint32_t name,uint16_t language,bool wide) {
    try {const Key type_key=key(type,wide),name_key=key(name,wide);return find(cpu,module,type_key,name_key,language);}
    catch(const Error& error){shim::set_last_error(error.code);return 0;}
    catch(const std::bad_alloc&){shim::set_last_error(shim::ERROR_NOT_ENOUGH_MEMORY);return 0;}
}
uint32_t load_string(X86* cpu,uint32_t module,uint32_t id,uint32_t output,int32_t capacity,bool wide) {
    if(capacity<0 || (!wide && !capacity) || !span(output,capacity?uint64_t(capacity)*(wide?2:1):4)) {
        shim::set_last_error(shim::ERROR_INVALID_PARAMETER);return 0;
    }
    if(capacity){if(wide)wr16(output,0);else wr8(output,0);}
    try {
        const uint64_t block=uint64_t(id)/16+1;if(block>0xFFFF)fail(kResourceName);
        const uint32_t handle=find(cpu,module,Key::number(6),Key::number(uint16_t(block)),0);
        const Data data=load(module,handle);uint64_t offset=0;uint32_t length=0;
        for(uint32_t index=0;index<=(id&15);++index) {
            if(offset+2>data.size)fail(kInvalidData);
            length=rd16(data.pointer+uint32_t(offset));offset+=2;
            if(offset+uint64_t(length)*2>data.size)fail(kInvalidData);
            if(index!=(id&15))offset+=uint64_t(length)*2;
        }
        const uint32_t text=data.pointer+uint32_t(offset);
        if(wide && !capacity){wr32(output,text);return length;}
        if(wide) {
            const uint32_t count=std::min(length,uint32_t(capacity-1));
            std::memcpy(rt::host_ptr(output),rt::host_ptr(text),size_t(count)*2);wr16(output+count*2,0);return count;
        }
        uint32_t count=0;
        for(uint32_t i=0;i<length && count<uint32_t(capacity-1);++i) {
            const char16_t ch=char16_t(rd16(text+i*2));
            if(ch>=0xD800 && ch<=0xDBFF && i+1<length && rd16(text+(i+1)*2)>=0xDC00 && rd16(text+(i+1)*2)<=0xDFFF)++i;
            wr8(output+count++,encode(ch));
        }
        wr8(output+count,0);return count;
    }catch(const Error& error){shim::set_last_error(error.code);return 0;}
    catch(const std::bad_alloc&){shim::set_last_error(shim::ERROR_NOT_ENOUGH_MEMORY);return 0;}
}
} // namespace resources

STDCALL(kernel32,FindResourceA,3){return resources::find_api(c,a[0],a[2],a[1],0,false);}
STDCALL(kernel32,FindResourceW,3){return resources::find_api(c,a[0],a[2],a[1],0,true);}
STDCALL(kernel32,FindResourceExA,4){return resources::find_api(c,a[0],a[1],a[2],uint16_t(a[3]),false);}
STDCALL(kernel32,FindResourceExW,4){return resources::find_api(c,a[0],a[1],a[2],uint16_t(a[3]),true);}
STDCALL(kernel32,LoadResource,2){try{return resources::load(a[0],a[1]).pointer;}catch(const resources::Error& error){shim::set_last_error(error.code);return 0;}}
STDCALL(kernel32,LockResource,1){return a[0];}
STDCALL(kernel32,SizeofResource,2){try{return resources::load(a[0],a[1]).size;}catch(const resources::Error& error){shim::set_last_error(error.code);return 0;}}
STDCALL(kernel32,FreeResource,1){return 0;}
STDCALL(user32,LoadStringA,4){return resources::load_string(c,a[0],a[1],a[2],int32_t(a[3]),false);}
STDCALL(user32,LoadStringW,4){return resources::load_string(c,a[0],a[1],a[2],int32_t(a[3]),true);}
