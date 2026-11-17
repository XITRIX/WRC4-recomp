// Guest32 Automation: BSTR byte prefixes and 16-byte VARIANT ownership.
// ABI/ordinals: Wine oleaut32.spec; semantics: Microsoft oleauto API docs.
#include "automation.h"
#include "../shim.h"
#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <mutex>
#include <new>
#include <unordered_map>

namespace shim::automation {
namespace {
constexpr uint32_t OK=0, INVALID=0x80070057u, NOMEMORY=0x8007000Eu,
 BADTYPE=0x80020008u, MISMATCH=0x80020005u, DISP_OVERFLOW=0x8002000Au, NOTIMPL=0x80004001u;
constexpr uint16_t EMPTY=0,NULL_TYPE=1,BSTR=8,DISPATCH=9,VARIANT=12,UNKNOWN=13,RECORD=36,
 ARRAY=0x2000,BYREF=0x4000;
std::mutex strings_mutex;
std::unordered_map<uint32_t,uint32_t> strings; // BSTR -> allocated byte length
bool span(uint32_t p,uint64_t n){
 if(!p||uint64_t(p)+n>(uint64_t(1)<<32))return false;
 for(uint64_t at=p,end=uint64_t(p)+n;at<end;){
  auto r=rt::vm_query(uint32_t(at));uint64_t next=uint64_t(r.base)+r.size;
  if(r.free||!r.committed||next<=at)return false;at=std::min(next,end);
 }
 return true;
}
bool length(uint32_t bstr,uint32_t& bytes){
 bytes=0;if(!bstr)return true;
 std::lock_guard lock(strings_mutex);auto it=strings.find(bstr);
 if(it==strings.end()||!span(bstr-4,uint64_t(it->second)+6)||rd32(bstr-4)!=it->second)return false;
 bytes=it->second;return true;
}
uint32_t allocate_bytes(const void* source,uint32_t bytes){
 if(bytes>0x7FFFFFF0u)return 0;
 const uint32_t base=rt::heap_alloc(bytes+6,true);if(!base)return 0;
 wr32(base,bytes);if(source&&bytes)std::memcpy(rt::host_ptr(base+4),source,bytes);
 const uint32_t bstr=base+4;
 try{std::lock_guard lock(strings_mutex);strings.emplace(bstr,bytes);}
 catch(...){rt::heap_free(base);throw;}
 return bstr;
}
uint32_t alloc_guest(uint32_t source,uint64_t bytes){
 if(bytes>0x7FFFFFF0u||(source&&!span(source,bytes)))return 0;
 return allocate_bytes(source?rt::host_ptr(source):nullptr,uint32_t(bytes));
}
bool nul_length(uint32_t source,uint32_t& units){
 units=0;if(!source)return true;
 // The mapped address ranges bound the scan; do not convert UTF-16 to UTF-8.
 for(uint64_t at=source;at+2<=(uint64_t(1)<<32);at+=2){
  if(!span(uint32_t(at),2))return false;
  if(!rd16(uint32_t(at)))return true;
  if(++units>0x3FFFFFF8u)return false;
 }
 return false;
}
uint32_t realloc_string(uint32_t destination,uint32_t source,uint32_t count,bool terminated){
 if(!span(destination,4))return 0;
 const uint32_t old=rd32(destination);uint32_t old_bytes;
 if(!length(old,old_bytes))return 0;
 if(terminated&&!source){free_bstr(old);wr32(destination,0);return 1;}
 if(terminated&&!nul_length(source,count))return 0;
 const uint32_t replacement=alloc_guest(source,uint64_t(count)*2);if(!replacement)return 0;
 wr32(destination,replacement);free_bstr(old);return 1;
}
bool valid_type(uint16_t vt){
 if(vt&~uint16_t(0x0FFF|ARRAY|BYREF))return false;
 const uint16_t base=vt&0x0FFF;
 bool valid=base<=14||base==16||base==17||base==18||base==19||base==20||base==21||base==22||base==23||base==RECORD;
 if(!valid)return false;
 if(base==VARIANT&&!(vt&(ARRAY|BYREF)))return false;
 if((vt&(ARRAY|BYREF))&&(base==EMPTY||base==NULL_TYPE))return false;
 return true;
}
bool com_method(uint32_t object,unsigned slot,uint32_t& function){
 function=0;if(!object)return true;
 if(!span(object,4))return false;uint32_t table=rd32(object);
 if(!span(table+slot*4,4))return false;function=rd32(table+slot*4);
 return rt::lookup(function)!=nullptr;
}
uint32_t clear(X86* cpu,uint32_t destination){
 if(!span(destination,16))return INVALID;
 const uint16_t vt=rd16(destination);if(!valid_type(vt))return BADTYPE;
 const uint32_t value=rd32(destination+8);uint32_t release=0;
 if(!(vt&BYREF)){
  if(vt&ARRAY){if(value)return NOTIMPL;}
  else if((vt&0x0FFF)==BSTR){uint32_t bytes;if(!length(value,bytes))return INVALID;}
  else if(vt==UNKNOWN||vt==DISPATCH){if(!com_method(value,2,release))return INVALID;}
  else if(vt==RECORD)return NOTIMPL;
 }
 // Publish VT_EMPTY before a possibly reentrant IUnknown::Release callback.
 std::memset(rt::host_ptr(destination),0,16);
 if(!(vt&(BYREF|ARRAY))){
  if(vt==BSTR)free_bstr(value);
  else if(release)rt::invoke(cpu,release,{value},true);
 }
 return OK;
}
using Variant=std::array<uint8_t,16>;
uint16_t variant_type(const Variant& value){uint16_t type;std::memcpy(&type,value.data(),2);return type;}
uint32_t variant_pointer(const Variant& value){uint32_t pointer;std::memcpy(&pointer,value.data()+8,4);return pointer;}
void variant_pointer(Variant& value,uint32_t pointer){std::memcpy(value.data()+8,&pointer,4);}
void dispose_candidate(X86* cpu,Variant& value){
 const uint16_t vt=variant_type(value);const uint32_t pointer=variant_pointer(value);
 if(vt==BSTR)free_bstr(pointer);
 else if(vt==UNKNOWN||vt==DISPATCH){uint32_t fn=0;if(pointer&&com_method(pointer,2,fn))rt::invoke(cpu,fn,{pointer},true);}
}
uint32_t duplicate(X86* cpu,uint32_t source,Variant& candidate){
 if(!span(source,16))return INVALID;
 std::memcpy(candidate.data(),rt::host_ptr(source),16);
 uint16_t vt=variant_type(candidate);if(!valid_type(vt))return BADTYPE;
 if(vt&BYREF)return OK;
 uint32_t pointer=variant_pointer(candidate);
 if(vt&ARRAY)return pointer?NOTIMPL:OK;
 if(vt==BSTR){
  uint32_t bytes;if(!length(pointer,bytes))return INVALID;
  if(pointer){uint32_t copy=alloc_guest(pointer,bytes);if(!copy)return NOMEMORY;variant_pointer(candidate,copy);}
 }else if(vt==UNKNOWN||vt==DISPATCH){
  uint32_t fn=0;if(!com_method(pointer,1,fn))return INVALID;
  if(pointer)rt::invoke(cpu,fn,{pointer},true);
 }else if(vt==RECORD)return NOTIMPL;
 return OK;
}
uint32_t copy(X86* cpu,uint32_t destination,uint32_t source){
 if(!span(destination,16)||!span(source,16))return INVALID;
 if(!valid_type(rd16(source)))return BADTYPE;
 if(destination==source)return OK;
 // VariantCopy's documented order is destination Release/free, then source
 // AddRef/clone. Preserve it for observable, potentially reentrant COM calls.
 uint32_t rc=clear(cpu,destination);if(rc)return rc;
 Variant candidate{};rc=duplicate(cpu,source,candidate);if(rc)return rc;
 std::memcpy(rt::host_ptr(destination),candidate.data(),16);return OK;
}
bool whitespace(uint16_t ch){return ch==' '||ch=='\t'||ch=='\r'||ch=='\n'||ch=='\v'||ch=='\f';}
uint32_t parse_ui4(uint32_t string,uint32_t& number){
 uint32_t bytes;if(!length(string,bytes))return INVALID;if(bytes&1)return MISMATCH;
 uint32_t count=bytes/2,begin=0,end=0;
 // Like VarUI4FromStr, numeric coercion consumes a NUL-terminated OLE string.
 while(end<count&&rd16(string+end*2))++end;
 while(begin<end&&whitespace(rd16(string+begin*2)))++begin;
 while(end>begin&&whitespace(rd16(string+(end-1)*2)))--end;
 bool negative=false;
 if(begin<end&&(rd16(string+begin*2)=='+'||rd16(string+begin*2)=='-'))negative=rd16(string+begin++*2)=='-';
 if(begin==end)return MISMATCH;
 uint64_t result=0;bool overflow=false;
 for(uint32_t i=begin;i<end;++i){
  uint16_t digit=rd16(string+i*2);if(digit<'0'||digit>'9')return MISMATCH;
  result=result*10+(digit-'0');if(result>UINT32_MAX){overflow=true;result=UINT32_MAX;}
 }
 if(overflow||(negative&&result))return DISP_OVERFLOW;
 number=uint32_t(result);return OK;
}
uint32_t change_type(X86* cpu,uint32_t destination,uint32_t source,uint16_t flags,uint16_t target){
 if(!span(destination,16)||!span(source,16))return INVALID;
 if(flags)return NOTIMPL;
 const uint16_t from=rd16(source);if(!valid_type(from)||!valid_type(target))return BADTYPE;
 if(from==target)return copy(cpu,destination,source);
 Variant candidate{};uint32_t value=0,rc=OK;
 if(target==19&&(from==BSTR||from==EMPTY)){
  if(from==BSTR){rc=parse_ui4(rd32(source+8),value);if(rc)return rc;}
  std::memcpy(candidate.data(),&target,2);variant_pointer(candidate,value);
 }else if(target==BSTR&&from==EMPTY){
  value=allocate_bytes(nullptr,0);if(!value)return NOMEMORY;
  std::memcpy(candidate.data(),&target,2);variant_pointer(candidate,value);
 }else return MISMATCH;
 rc=clear(cpu,destination);if(rc){dispose_candidate(cpu,candidate);return rc;}
 std::memcpy(rt::host_ptr(destination),candidate.data(),16);return OK;
}
} // namespace

uint32_t allocate_bstr(std::u16string_view text){
 if(text.size()>0x3FFFFFF8u)return 0;
 try{return allocate_bytes(text.data(),uint32_t(text.size()*2));}catch(const std::bad_alloc&){return 0;}
}
uint32_t bstr_byte_length(uint32_t bstr){uint32_t bytes=0;if(!length(bstr,bytes))set_last_error(ERROR_INVALID_PARAMETER);return bytes;}
bool free_bstr(uint32_t bstr){
 if(!bstr)return true;
 {
  std::lock_guard lock(strings_mutex);auto it=strings.find(bstr);if(it==strings.end()){set_last_error(ERROR_INVALID_PARAMETER);return false;}strings.erase(it);
 }
 rt::heap_free(bstr-4);return true;
}
} // namespace shim::automation

using namespace shim;
#define AUTOMATION_API(name,ordinal,count,body) \
 STDCALL(oleaut32,name,count) body \
 STDCALL_ORD(oleaut32,ordinal,count) body

AUTOMATION_API(SysAllocString,2,1,{
 uint32_t units;if(!a[0])return 0;if(!automation::nul_length(a[0],units))return 0;
 try{return automation::alloc_guest(a[0],uint64_t(units)*2);}catch(const std::bad_alloc&){return 0;}
})
AUTOMATION_API(SysReAllocString,3,2,{
 try{return automation::realloc_string(a[0],a[1],0,true);}catch(const std::bad_alloc&){return 0;}
})
AUTOMATION_API(SysAllocStringLen,4,2,{
 try{return automation::alloc_guest(a[0],uint64_t(a[1])*2);}catch(const std::bad_alloc&){return 0;}
})
AUTOMATION_API(SysReAllocStringLen,5,3,{
 try{return automation::realloc_string(a[0],a[1],a[2],false);}catch(const std::bad_alloc&){return 0;}
})
AUTOMATION_API(SysFreeString,6,1,{automation::free_bstr(a[0]);return 0;})
AUTOMATION_API(SysStringLen,7,1,{return automation::bstr_byte_length(a[0])/2;})
AUTOMATION_API(SysStringByteLen,149,1,{return automation::bstr_byte_length(a[0]);})
AUTOMATION_API(SysAllocStringByteLen,150,2,{
 try{return automation::alloc_guest(a[0],a[1]);}catch(const std::bad_alloc&){return 0;}
})
AUTOMATION_API(VariantInit,8,1,{if(automation::span(a[0],16))std::memset(rt::host_ptr(a[0]),0,16);return 0;})
AUTOMATION_API(VariantClear,9,1,{return automation::clear(c,a[0]);})
AUTOMATION_API(VariantCopy,10,2,{
 try{return automation::copy(c,a[0],a[1]);}catch(const std::bad_alloc&){return automation::NOMEMORY;}
})
AUTOMATION_API(VariantChangeType,12,4,{
 try{return automation::change_type(c,a[0],a[1],uint16_t(a[2]),uint16_t(a[3]));}catch(const std::bad_alloc&){return automation::NOMEMORY;}
})
#undef AUTOMATION_API
