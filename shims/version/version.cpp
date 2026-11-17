// version.dll metadata APIs. Read RT_VERSION from the caller's original PE file
// through the VFS, without loading/executing it or changing the installed file.
// Resource and version-block layouts follow Microsoft's PE/VS_VERSIONINFO specs.
#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <fstream>
#include <limits>
#include <string>
#include <vector>
#include "../shim.h"
#include "../vfs.h"
using namespace shim;
namespace version_info {
constexpr uint32_t kInvalidData=13,kBadImage=193,kResourceData=1812,kResourceType=1813,kResourceName=1814;
struct Error {uint32_t code;};
[[noreturn]] void fail(uint32_t error){throw Error{error};}
bool span(uint32_t pointer,uint64_t bytes) {
    if(!pointer || uint64_t(pointer)+bytes>(uint64_t(1)<<32))return false;
    for(uint64_t at=pointer,end=uint64_t(pointer)+bytes;at<end;) {
        const auto region=rt::vm_query(uint32_t(at));const uint64_t next=uint64_t(region.base)+region.size;
        if(region.free || !region.committed || next<=at)return false;at=std::min(next,end);
    }
    return true;
}
constexpr std::array<char16_t,32> cp1252={0x20AC,0x81,0x201A,0x192,0x201E,0x2026,0x2020,0x2021,
    0x2C6,0x2030,0x160,0x2039,0x152,0x8D,0x17D,0x8F,0x90,0x2018,0x2019,0x201C,0x201D,0x2022,
    0x2013,0x2014,0x2DC,0x2122,0x161,0x203A,0x153,0x9D,0x17E,0x178};
char16_t decode(uint8_t value){return value>=0x80 && value<0xA0?cp1252[value-0x80]:char16_t(value);}
uint8_t encode(char16_t value) {
    if(value<0x80 || (value>=0xA0 && value<=0xFF))return uint8_t(value);
    const auto found=std::find(cp1252.begin(),cp1252.end(),value);
    return found==cp1252.end()?'?':uint8_t(0x80+size_t(found-cp1252.begin()));
}
std::u16string text(uint32_t pointer,bool wide) {
    if(!pointer)fail(ERROR_INVALID_PARAMETER);
    std::u16string result;
    for(uint32_t i=0;i<32768;++i) {
        const uint64_t at=uint64_t(pointer)+uint64_t(i)*(wide?2:1);
        if(at>UINT32_MAX || !span(uint32_t(at),wide?2:1))fail(ERROR_INVALID_PARAMETER);
        const char16_t value=wide?char16_t(rd16(uint32_t(at))):decode(rd8(uint32_t(at)));
        if(!value)return result;result+=value;
    }
    fail(ERROR_INVALID_PARAMETER);
}
std::string utf8(const std::u16string& value) {
    std::string result;
    for(size_t i=0;i<value.size();++i) {
        uint32_t cp=value[i];
        if(cp>=0xD800 && cp<=0xDBFF && i+1<value.size() && value[i+1]>=0xDC00 && value[i+1]<=0xDFFF)
            cp=0x10000+((cp-0xD800)<<10)+(value[++i]-0xDC00);
        if(cp<0x80)result+=char(cp);
        else if(cp<0x800){result+=char(0xC0|(cp>>6));result+=char(0x80|(cp&63));}
        else if(cp<0x10000){result+=char(0xE0|(cp>>12));result+=char(0x80|((cp>>6)&63));result+=char(0x80|(cp&63));}
        else{result+=char(0xF0|(cp>>18));result+=char(0x80|((cp>>12)&63));result+=char(0x80|((cp>>6)&63));result+=char(0x80|(cp&63));}
    }
    return result;
}
struct Bytes {
    const uint8_t* data;size_t size;
    bool has(uint64_t offset,uint64_t length)const{return offset<=size && length<=size-offset;}
    uint16_t u16(uint64_t offset)const{if(!has(offset,2))fail(kInvalidData);uint16_t v;std::memcpy(&v,data+offset,2);return v;}
    uint32_t u32(uint64_t offset)const{if(!has(offset,4))fail(kInvalidData);uint32_t v;std::memcpy(&v,data+offset,4);return v;}
};
uint32_t align4(uint32_t value){return (value+3)&~3u;}
struct Node {
    uint32_t start,end,value,value_bytes;uint16_t units,type;
    std::u16string key;std::vector<Node> children;
};
Node node(Bytes bytes,uint32_t start,uint32_t limit,unsigned depth,unsigned& count) {
    if(depth>32 || ++count>4096 || start>limit || limit-start<6)fail(kInvalidData);
    const uint32_t length=bytes.u16(start);const uint16_t units=bytes.u16(start+2),type=bytes.u16(start+4);
    if(length<8 || length>limit-start || type>1)fail(kInvalidData);
    Node result{start,start+length,0,0,units,type,{},{}};
    uint32_t at=start+6;
    for(;;at+=2){if(at+2>result.end)fail(kInvalidData);const auto value=bytes.u16(at);if(!value){at+=2;break;}result.key+=char16_t(value);}
    result.value=align4(at);result.value_bytes=uint32_t(units)*(type?2:1);
    if(result.value>result.end || result.value_bytes>result.end-result.value)fail(kInvalidData);
    if(type==1 && units && bytes.u16(result.value+result.value_bytes-2)!=0)fail(kInvalidData);
    at=align4(result.value+result.value_bytes);
    while(at<result.end) {
        if(result.end-at<6) {for(uint32_t n=at;n<result.end;++n)if(bytes.data[n])fail(kInvalidData);break;}
        Node child=node(bytes,at,result.end,depth+1,count);at=align4(child.end);result.children.push_back(std::move(child));
    }
    return result;
}
Node root(Bytes bytes) {
    unsigned count=0;Node result=node(bytes,0,uint32_t(bytes.size),0,count);
    if(result.key!=u"VS_VERSION_INFO" || result.type!=0 || (result.value_bytes &&
        (result.value_bytes<52 || bytes.u32(result.value)!=0xFEEF04BD)))fail(kInvalidData);
    return result;
}
bool equal(const std::u16string& a,const std::u16string& b) {
    if(a.size()!=b.size())return false;
    for(size_t i=0;i<a.size();++i) {
        auto lower=[](char16_t c){if(c>=u'A' && c<=u'Z')return char16_t(c+32);if((c>=0xC0&&c<=0xD6)||(c>=0xD8&&c<=0xDE))return char16_t(c+32);return c;};
        if(lower(a[i])!=lower(b[i]))return false;
    }
    return true;
}
const Node* find(const Node& root,const std::u16string& path) {
    const Node* selected=&root;size_t begin=0;
    while(begin<path.size()) {
        if(path[begin]==u'\\'){++begin;continue;}
        const size_t slash=path.find(u'\\',begin);const auto key=path.substr(begin,slash==std::u16string::npos?slash:slash-begin);
        const auto child=std::find_if(selected->children.begin(),selected->children.end(),[&](const Node& entry){return equal(entry.key,key);});
        if(child==selected->children.end())return nullptr;selected=&*child;if(slash==std::u16string::npos)break;begin=slash+1;
    }
    return selected;
}
// ANSI strings are stored inside the opaque caller-owned block, so query
// pointers remain valid exactly as long as that block and survive full copies.
constexpr uint32_t kWorkspace=0x56535243;
struct Ansi {uint32_t value,offset;std::vector<uint8_t> bytes;};
void collect(const Node& entry,Bytes bytes,std::vector<Ansi>& values) {
    if(entry.type==1 && entry.units) {
        Ansi value{entry.value,0,{}};
        for(uint32_t i=0;i<entry.units;++i) {
            const char16_t ch=char16_t(bytes.u16(entry.value+i*2));value.bytes.push_back(encode(ch));
            if(ch>=0xD800 && ch<=0xDBFF && i+1<entry.units) {const auto next=bytes.u16(entry.value+(i+1)*2);if(next>=0xDC00&&next<=0xDFFF)++i;}
        }
        values.push_back(std::move(value));
    }
    for(const auto& child:entry.children)collect(child,bytes,values);
}
void put32(std::vector<uint8_t>& bytes,size_t at,uint32_t value){std::memcpy(bytes.data()+at,&value,4);}
std::vector<uint8_t> block(const std::vector<uint8_t>& resource) {
    const Bytes raw{resource.data(),resource.size()};const Node parsed=root(raw);
    std::vector<Ansi> strings;collect(parsed,raw,strings);
    const uint32_t header=align4(parsed.end),pool=header+12+uint32_t(strings.size())*12;
    uint32_t size=pool;for(auto& value:strings){value.offset=size;size+=uint32_t(value.bytes.size());}
    std::vector<uint8_t> result(size,0);std::memcpy(result.data(),resource.data(),parsed.end);
    put32(result,header,kWorkspace);put32(result,header+4,size);put32(result,header+8,uint32_t(strings.size()));
    for(uint32_t i=0;i<strings.size();++i) {
        const auto& value=strings[i];put32(result,header+12+i*12,value.value);put32(result,header+16+i*12,value.offset);put32(result,header+20+i*12,uint32_t(value.bytes.size()));
        std::memcpy(result.data()+value.offset,value.bytes.data(),value.bytes.size());
    }
    return result;
}
struct Section {uint32_t rva,raw,offset;};
std::vector<uint8_t> read_version(const std::string& filename) {
    errno=0;std::ifstream file(vfs::host_path(filename),std::ios::binary|std::ios::ate);
    if(!file)fail(errno==EACCES?ERROR_ACCESS_DENIED:ERROR_FILE_NOT_FOUND);
    const auto length=file.tellg();if(length<64 || uint64_t(length)>(512ull<<20))fail(kBadImage);
    std::vector<uint8_t> storage(size_t(length),0);file.seekg(0);if(!file.read(reinterpret_cast<char*>(storage.data()),length))fail(kBadImage);
    const Bytes bytes{storage.data(),storage.size()};
    if(bytes.u16(0)!=0x5A4D)fail(kBadImage);const uint32_t pe=bytes.u32(0x3C);
    if(!bytes.has(pe,24) || bytes.u32(pe)!=0x4550)fail(kBadImage);
    const uint32_t optional=pe+24,optional_size=bytes.u16(pe+20),sections=bytes.u16(pe+6);
    if(!bytes.has(optional,optional_size) || optional_size<64)fail(kBadImage);
    const uint16_t magic=bytes.u16(optional);const uint32_t directories=magic==0x10B?96:magic==0x20B?112:0;
    if(!directories || optional_size<directories+24)fail(kBadImage);
    const uint32_t count=bytes.u32(optional+directories-4),image_size=bytes.u32(optional+56),headers=bytes.u32(optional+60);
    if(count>(optional_size-directories)/8 || !image_size || headers>storage.size() || headers>image_size)fail(kBadImage);
    if(count<3)fail(kResourceData);
    const uint32_t resource_rva=bytes.u32(optional+directories+16),resource_size=bytes.u32(optional+directories+20);
    if(!resource_rva || !resource_size)fail(kResourceData);
    const uint64_t table=uint64_t(optional)+optional_size;
    if(!bytes.has(table,uint64_t(sections)*40))fail(kBadImage);
    std::vector<Section> mapping;
    for(uint32_t i=0;i<sections;++i) {
        const uint64_t at=table+uint64_t(i)*40;const uint32_t rva=bytes.u32(at+12),size=bytes.u32(at+16),raw=bytes.u32(at+20),virtual_size=bytes.u32(at+8);
        if(!bytes.has(raw,size) || uint64_t(rva)+std::max(size,virtual_size)>image_size)fail(kBadImage);
        for(const auto& section:mapping)if(rva<uint64_t(section.rva)+section.raw && section.rva<uint64_t(rva)+size)fail(kBadImage);
        mapping.push_back({rva,size,raw});
    }
    auto offset=[&](uint32_t rva,uint32_t size)->uint64_t {
        if(uint64_t(rva)+size>image_size)fail(kBadImage);
        if(rva<headers && uint64_t(rva)+size<=headers)return rva;
        for(const auto& section:mapping)if(rva>=section.rva && uint64_t(rva)+size<=uint64_t(section.rva)+section.raw)return uint64_t(section.offset)+rva-section.rva;
        fail(kBadImage);
    };
    const uint64_t resource=offset(resource_rva,resource_size);
    auto entry=[&](uint32_t directory,uint32_t preferred,uint32_t error)->uint32_t {
        if(directory>resource_size || resource_size-directory<16)fail(kInvalidData);
        const uint32_t named=bytes.u16(resource+directory+12),ids=bytes.u16(resource+directory+14),total=named+ids;
        if(uint64_t(directory)+16+uint64_t(total)*8>resource_size)fail(kInvalidData);
        if(!total)fail(error);uint32_t selected=0;
        for(uint32_t i=0;i<total;++i) {
            const uint64_t at=resource+directory+16+uint64_t(i)*8;const uint32_t name=bytes.u32(at);
            if(!(name&0x80000000) && name==preferred){selected=i;break;}
            if(preferred==16 && i+1==total)fail(error);
        }
        return bytes.u32(resource+directory+20+uint64_t(selected)*8);
    };
    const uint32_t type=entry(0,16,kResourceType);if(!(type&0x80000000))fail(kInvalidData);
    const uint32_t name=entry(type&0x7FFFFFFF,1,kResourceName);if(!(name&0x80000000))fail(kInvalidData);
    const uint32_t language=name&0x7FFFFFFF;
    if(language>resource_size || resource_size-language<16)fail(kInvalidData);
    const uint32_t total=uint32_t(bytes.u16(resource+language+12))+bytes.u16(resource+language+14);
    if(!total || uint64_t(language)+16+uint64_t(total)*8>resource_size)fail(kInvalidData);
    uint32_t selected=0;bool chosen=false;
    for(uint32_t preferred:{0x0809u,0x0009u,0u,0x0409u}) {
        for(uint32_t i=0;i<total;++i)if(bytes.u32(resource+language+16+uint64_t(i)*8)==preferred){selected=i;chosen=true;break;}
        if(chosen)break;
    }
    const uint32_t data=bytes.u32(resource+language+20+uint64_t(selected)*8);
    if((data&0x80000000) || uint64_t(data)+16>resource_size)fail(kInvalidData);
    const uint32_t rva=bytes.u32(resource+data),size=bytes.u32(resource+data+4);
    if(size<8 || size>65535)fail(kInvalidData);
    const uint64_t raw=offset(rva,size);return std::vector<uint8_t>(storage.begin()+raw,storage.begin()+raw+size);
}
uint32_t get_size(const Args& args,bool wide) {
    try {
        if(args[1]){if(!span(args[1],4))fail(ERROR_INVALID_PARAMETER);wr32(args[1],0);}
        const auto path=utf8(text(args[0],wide));if(path.empty())fail(ERROR_INVALID_PARAMETER);
        return uint32_t(block(read_version(path)).size());
    }catch(const Error& error){set_last_error(error.code);return 0;}catch(const std::bad_alloc&){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
}
uint32_t get_info(const Args& args,bool wide) {
    try {
        if(!args[2])fail(ERROR_INSUFFICIENT_BUFFER);
        if(!span(args[3],args[2]))fail(ERROR_INVALID_PARAMETER);
        const auto path=utf8(text(args[0],wide));if(path.empty())fail(ERROR_INVALID_PARAMETER);
        const auto data=block(read_version(path));const uint32_t copied=std::min<uint32_t>(args[2],uint32_t(data.size()));
        std::memcpy(rt::host_ptr(args[3]),data.data(),copied);
        // Win32 permits a truncated copy. Bound the visible tree to that copy,
        // and do not publish an incomplete ANSI workspace as a complete one.
        const uint32_t original=uint32_t(data[0])|(uint32_t(data[1])<<8);
        if(copied<original && copied>=2)wr16(args[3],uint16_t(copied));
        const uint32_t workspace=align4(original);
        if(copied<data.size() && copied>=workspace+4)wr32(args[3]+workspace,0);
        return 1;
    }catch(const Error& error){set_last_error(error.code);return 0;}catch(const std::bad_alloc&){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
}
uint32_t query(const Args& args,bool wide) {
    try {
        if(!span(args[2],4) || !span(args[3],4))fail(ERROR_INVALID_PARAMETER);
        wr32(args[2],0);wr32(args[3],0);
        if(!span(args[0],6))fail(kInvalidData);
        const uint32_t size=rd16(args[0]);if(size<8 || !span(args[0],size))fail(kInvalidData);
        const Bytes bytes{rt::host_ptr(args[0]),size};const Node parsed=root(bytes);
        const Node* selected=find(parsed,text(args[1],wide));
        if(!selected || !selected->units)fail(kResourceName);
        uint32_t offset=selected->value,length=selected->type?selected->units:selected->value_bytes;
        if(!wide && selected->type) {
            const uint32_t header=align4(size);
            if(!span(args[0]+header,12) || rd32(args[0]+header)!=kWorkspace)fail(ERROR_INSUFFICIENT_BUFFER);
            const uint32_t total=rd32(args[0]+header+4),count=rd32(args[0]+header+8);
            if(total<header+12 || count>(total-header-12)/12 || total>(1u<<20) || !span(args[0],total))fail(kInvalidData);
            bool found=false;
            for(uint32_t i=0;i<count;++i) {
                const uint32_t record=args[0]+header+12+i*12;
                if(rd32(record)!=selected->value)continue;
                offset=rd32(record+4);length=rd32(record+8);
                if(offset<header+12+count*12 || uint64_t(offset)+length>total)fail(kInvalidData);
                found=true;break;
            }
            if(!found)fail(kInvalidData);
        }
        wr32(args[2],args[0]+offset);wr32(args[3],length);return 1;
    }catch(const Error& error){set_last_error(error.code);return 0;}catch(const std::bad_alloc&){set_last_error(ERROR_NOT_ENOUGH_MEMORY);return 0;}
}
}
STDCALL(version, GetFileVersionInfoSizeA, 2){return version_info::get_size(a,false);}
STDCALL(version, GetFileVersionInfoSizeW, 2){return version_info::get_size(a,true);}
STDCALL(version, GetFileVersionInfoA, 4){return version_info::get_info(a,false);}
STDCALL(version, GetFileVersionInfoW, 4){return version_info::get_info(a,true);}
STDCALL(version, VerQueryValueA, 4){return version_info::query(a,false);}
STDCALL(version, VerQueryValueW, 4){return version_info::query(a,true);}
