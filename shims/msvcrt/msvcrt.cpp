// MSVCRT guest ABI used by the locally lifted DirectX utility DLLs.
#include "../shim.h"
#include <algorithm>
#include <array>
#include <cerrno>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwctype>
#include <limits>
#include <map>
#include <mutex>
#include <string>
#include <vector>
#include <unistd.h>
#include <ctime>
using namespace shim;
namespace {
uint32_t gp(const void* p) { return p ? uint32_t(static_cast<const uint8_t*>(p)-recomp_mem) : 0; }
double number(uint32_t p) { double d; std::memcpy(&d,rt::host_ptr(p),8); return d; }
uint32_t real(X86* c,double d) { fpush(c,d); return c->eax; }
uint32_t errno_ptr() { thread_local uint32_t p=0; if(!p)p=rt::heap_alloc(4,true);return p; }
std::array<std::recursive_mutex,64> locks;
std::mutex exit_mutex;
std::vector<uint32_t> exit_callbacks;
uint32_t io_table() {
 const uint32_t p=rt::heap_alloc(3*32,true);
 for(unsigned i=0;i<3;++i){wr32(p+i*32+12,i?2:1);wr32(p+i*32+16,i);}
 return p;
}
uint32_t pio_table() { return rt::heap_alloc(32*4,true); }
uint32_t badio() { const auto p=rt::heap_alloc(64,true);wr32(p,0xFFFFFFFF);return p; }
struct DataRegistration { DataRegistration(){register_data_export("msvcrt.dll","_iob",io_table);register_data_export("msvcrt.dll","__pioinfo",pio_table);register_data_export("msvcrt.dll","__badioinfo",badio);} } data_registration;
FILE* stream(uint32_t p) { const uint32_t fd=rd32(p+16);if(fd==0)return stdin;if(fd==1)return stdout;if(fd==2)return stderr;rt::fatal("MSVCRT: unsupported FILE descriptor %u",fd); }
std::string format(const char* f,uint32_t va,bool wide=false) {
 std::string result;
 auto word=[&](){auto v=rd32(va);va+=4;return v;};
 auto integer=[&](bool big){uint64_t v=word();if(big)v|=uint64_t(word())<<32;return v;};
 for(size_t i=0;f&&f[i];){
  if(f[i]!='%'){result+=f[i++];continue;}++i;
  if(f[i]=='%'){result+='%';++i;continue;}
  std::string spec="%";
  while(f[i]&&std::strchr("-+ #0",f[i]))spec+=f[i++];
  if(f[i]=='*'){spec+=std::to_string(int32_t(word()));++i;}else while(std::isdigit((unsigned char)f[i]))spec+=f[i++];
  if(f[i]=='.'){spec+=f[i++];if(f[i]=='*'){spec+=std::to_string(int32_t(word()));++i;}else while(std::isdigit((unsigned char)f[i]))spec+=f[i++];}
  bool big=false;bool narrow=false;bool long_string=false;
  if(f[i]=='I'&&f[i+1]=='6'&&f[i+2]=='4'){big=true;i+=3;}
  else if(f[i]=='l'){++i;long_string=true;if(f[i]=='l'){big=true;++i;}}
  else if(f[i]=='h'){narrow=true;++i;if(f[i]=='h')++i;}
  else if(f[i]=='L'){++i;}
  const char kind=f[i];if(!kind)break;++i;
  char small[1024];int n=-1;
  std::string string;
  auto append=[&](auto value){
   n=std::snprintf(small,sizeof small,spec.c_str(),value);
   if(n<0)return;
   if(n<int(sizeof small)){result.append(small,size_t(n));return;}
   if(n>1024*1024)rt::fatal("MSVCRT formatting exceeds output limit");
   std::vector<char> buffer(size_t(n)+1);std::snprintf(buffer.data(),buffer.size(),spec.c_str(),value);result.append(buffer.data(),size_t(n));
  };
  if(kind=='s'||kind=='S'){
   const uint32_t p=word();const bool w=kind=='S'?!wide:(long_string||(wide&&!narrow));
   string=p?(w?from_utf16(p):std::string(rt::host_str(p))):"(null)";spec+='s';append(string.c_str());
  }else if(std::strchr("diuxXo",kind)){
   const uint64_t v=integer(big);if(big)spec+="ll";spec+=kind;
   if(big){if(kind=='d'||kind=='i')append((long long)v);else append((unsigned long long)v);}else if(kind=='d'||kind=='i')append(int32_t(v));else append(uint32_t(v));
  }else if(std::strchr("fFeEgGaA",kind)){
   const double d=number(va);va+=8;spec+=kind;append(d);
  }else if(kind=='c'||kind=='C'){spec+='c';append(int(word()));}
  else if(kind=='p'){spec+="08X";append(word());}
  else if(kind=='n'){wr32(word(),uint32_t(result.size()));}
  else rt::fatal("MSVCRT unsupported format conversion %c",kind);
 }
 return result;
}
uint32_t formatted(uint32_t out,uint32_t cap,uint32_t fmt,uint32_t va,bool wide=false) {
 if(!fmt||(!out&&cap)){wr32(errno_ptr(),EINVAL);return uint32_t(-1);}
 const std::string f=wide?from_utf16(fmt):std::string(rt::host_str(fmt));
 const std::string s=format(f.c_str(),va,wide);
 if(wide){auto w=to_utf16(s);if(out&&cap)std::memcpy(rt::host_ptr(out),w.data(),2*std::min<size_t>(cap,w.size()));if(w.size()<cap)wr16(out+uint32_t(w.size()*2),0);return w.size()>=cap?uint32_t(-1):uint32_t(w.size());}
 if(out&&cap)std::memcpy(rt::host_ptr(out),s.data(),std::min<size_t>(cap,s.size()));
 if(s.size()<cap)wr8(out+uint32_t(s.size()),0);
 return s.size()>=cap?uint32_t(-1):uint32_t(s.size());
}
thread_local X86* sort_cpu=nullptr;
thread_local uint32_t sort_compare=0;
int compare(const void* a,const void* b){return int32_t(rt::invoke(sort_cpu,sort_compare,{gp(a),gp(b)},false));}
void init_term(X86* c,uint32_t begin,uint32_t end){if(end<begin||(end-begin)%4)rt::fatal("invalid MSVCRT initializer range");for(uint32_t p=begin;p<end;p+=4)if(auto fn=rd32(p))rt::invoke(c,fn,{},false);}
}
CDECL(msvcrt,malloc){return rt::heap_alloc(a[0]);}
CDECL(msvcrt,calloc){const uint64_t n=uint64_t(a[0])*a[1];return n>UINT32_MAX?0:rt::heap_alloc(uint32_t(n),true);}
CDECL(msvcrt,realloc){return rt::heap_realloc(a[0],a[1]);}
CDECL(msvcrt,free){rt::heap_free(a[0]);return 0;}
SHIM_DEFINE(imp_msvcrt_operator_new,msvcrt,"??2@YAPAXI@Z",0,0){return rt::heap_alloc(a[0]);}
SHIM_DEFINE(imp_msvcrt_operator_delete,msvcrt,"??3@YAXPAX@Z",0,0){rt::heap_free(a[0]);return 0;}
SHIM_DEFINE(imp_msvcrt_type_info_destruct,msvcrt,"??1type_info@@UAE@XZ",0,0){return c->ecx;}
CDECL(msvcrt,memcpy){std::memcpy(rt::host_ptr(a[0]),rt::host_ptr(a[1]),a[2]);return a[0];}
CDECL(msvcrt,memmove){std::memmove(rt::host_ptr(a[0]),rt::host_ptr(a[1]),a[2]);return a[0];}
CDECL(msvcrt,memset){std::memset(rt::host_ptr(a[0]),int(a[1]),a[2]);return a[0];}
CDECL(msvcrt,strlen){return uint32_t(std::strlen(a.str(0)));}
CDECL(msvcrt,_mbstrlen){return uint32_t(std::strlen(a.str(0)));}
CDECL(msvcrt,strchr){return gp(std::strchr(a.str(0),int(a[1])));}
CDECL(msvcrt,strrchr){return gp(std::strrchr(a.str(0),int(a[1])));}
CDECL(msvcrt,strstr){return gp(std::strstr(a.str(0),a.str(1)));}
CDECL(msvcrt,strncmp){return uint32_t(std::strncmp(a.str(0),a.str(1),a[2]));}
CDECL(msvcrt,strcmp){return uint32_t(std::strcmp(a.str(0),a.str(1)));}
CDECL(msvcrt,_stricmp){return uint32_t(strcasecmp(a.str(0),a.str(1)));}
CDECL(msvcrt,_strnicmp){return uint32_t(strncasecmp(a.str(0),a.str(1),a[2]));}
CDECL(msvcrt,_strdup){return rt::guest_strdup(a.str(0));}
CDECL(msvcrt,atoi){return uint32_t(std::atoi(a.str(0)));}
CDECL(msvcrt,atol){return uint32_t(std::strtol(a.str(0),nullptr,10));}
CDECL(msvcrt,atof){return real(c,std::strtod(a.str(0),nullptr));}
CDECL(msvcrt,strtod){char* end=nullptr;const double d=std::strtod(a.str(0),&end);if(a[1])wr32(a[1],gp(end));return real(c,d);}
CDECL(msvcrt,_errno){return errno_ptr();}
CDECL(msvcrt,getenv){return 0;} // No host process environment is exposed as a guest CRT environment.
CDECL(msvcrt,setlocale){static uint32_t p=0;if(!p)p=rt::guest_strdup("C");if(!a[1]||!*a.str(1)||!std::strcmp(a.str(1),"C"))return p;return 0;}
#define CHAR_FN(n) CDECL(msvcrt,n){const int v=int32_t(a[0]);return (v<0&&v!=EOF)||v>255?0:uint32_t(std::n(v));}
CHAR_FN(isalpha) CHAR_FN(isdigit) CHAR_FN(isalnum) CHAR_FN(isxdigit) CHAR_FN(isspace) CHAR_FN(toupper) CHAR_FN(tolower)
CDECL(msvcrt,isleadbyte){return 0;}
CDECL(msvcrt,iswspace){return std::iswspace(wint_t(a[0]));}
CDECL(msvcrt,iswalpha){return std::iswalpha(wint_t(a[0]));}
CDECL(msvcrt,iswdigit){return std::iswdigit(wint_t(a[0]));}
CDECL(msvcrt,iswpunct){return std::iswpunct(wint_t(a[0]));}
CDECL(msvcrt,_finite){return std::isfinite(number(c->esp+4))?1:0;}
CDECL(msvcrt,_isnan){return std::isnan(number(c->esp+4))?1:0;}
CDECL(msvcrt,_clearfp){const auto old=c->fsw;c->fsw&=0xFF00;return old;}
namespace {
uint32_t control_word(uint16_t cw) {
 uint32_t w=0;const uint32_t em[]={0x10,0x80000,8,4,2,1};
 for(unsigned i=0;i<6;++i)if(cw&(1u<<i))w|=em[i];
 w|=uint32_t(cw&0xC00)>>2;
 const unsigned pc=(cw>>8)&3;w|=pc==0?0x20000:pc==2?0x10000:0;
 if(cw&0x1000)w|=0x40000;return w;
}
}
CDECL(msvcrt,_controlfp){
 const uint32_t mask=a[1]&~0x80000u; // _controlfp deliberately leaves denormal masking unchanged.
 const uint32_t updated=(control_word(c->fcw)&~mask)|(a[0]&mask);
 const uint32_t em[]={0x10,0x80000,8,4,2,1};uint16_t cw=c->fcw;
 for(unsigned i=0;i<6;++i)if(mask&em[i])cw=uint16_t((cw&~(1u<<i))|((updated&em[i])?(1u<<i):0));
 if(mask&0x300)cw=uint16_t((cw&~0xC00u)|((updated&0x300)<<2));
 if(mask&0x30000)cw=uint16_t((cw&~0x300u)|((updated&0x30000)==0x20000?0:((updated&0x30000)==0x10000?0x200:0x300)));
 if(mask&0x40000)cw=uint16_t((cw&~0x1000u)|((updated&0x40000)?0x1000:0));
 c->fcw=cw;return control_word(cw);
}
CDECL(msvcrt,_fpclass){const double d=number(c->esp+4);if(std::isnan(d))return 2;if(std::isinf(d))return std::signbit(d)?4:0x200;if(d==0)return std::signbit(d)?0x20:0x40;return std::signbit(d)?8:0x100;}
#define MATH(n) CDECL(msvcrt,n){return real(c,std::n(number(c->esp+4)));}
MATH(ceil) MATH(floor)
CDECL(msvcrt,modf){double ip;double d=std::modf(number(c->esp+4),&ip);std::memcpy(rt::host_ptr(a[2]),&ip,8);return real(c,d);}
CDECL(msvcrt,frexp){int exp;double d=std::frexp(number(c->esp+4),&exp);wr32(a[2],uint32_t(exp));return real(c,d);}
CDECL(msvcrt,ldexp){return real(c,std::ldexp(number(c->esp+4),int32_t(a[2])));}
#define CI(n) CDECL(msvcrt,_CI##n){const double x=fpop(c);return real(c,std::n(x));}
CI(exp) CI(log) CI(atan) CI(cos) CI(asin) CI(sin) CI(acos) CI(sqrt) CI(tanh) CI(tan) CI(sinh) CI(cosh)
CDECL(msvcrt,_CIpow){const double x=fpop(c),y=fpop(c);return real(c,std::pow(y,x));}
CDECL(msvcrt,_CIatan2){const double x=fpop(c),y=fpop(c);return real(c,std::atan2(y,x));}
CDECL(msvcrt,_CIfmod){const double y=fpop(c),x=fpop(c);return real(c,std::fmod(x,y));}
CDECL(msvcrt,_initterm){init_term(c,a[0],a[1]);return 0;}
CDECL(msvcrt,_lock){if(a[0]>=locks.size())rt::fatal("unsupported CRT lock %u",a[0]);locks[a[0]].lock();return 0;}
CDECL(msvcrt,_unlock){if(a[0]>=locks.size())rt::fatal("unsupported CRT lock %u",a[0]);locks[a[0]].unlock();return 0;}
CDECL(msvcrt,_onexit){if(!a[0])return 0;std::lock_guard lock(exit_mutex);exit_callbacks.push_back(a[0]);return a[0];}
CDECL(msvcrt,__dllonexit){
 if(!a[0]||!a[1]||!a[2])return 0;
 const uint32_t begin=rd32(a[1]),end=rd32(a[2]);if(end<begin||(end-begin)%4)return 0;
 const uint32_t bytes=end-begin;if(bytes>UINT32_MAX-4)return 0;
 const uint32_t table=rt::heap_realloc(begin,bytes+4);if(!table)return 0;
 wr32(table+bytes,a[0]);wr32(a[1],table);wr32(a[2],table+bytes+4);return a[0];
}
CDECL(msvcrt,_XcptFilter){return 0;} // EXCEPTION_CONTINUE_SEARCH.
CDECL(msvcrt,_purecall){rt::fatal("MSVCRT pure virtual call");}
CDECL(msvcrt,_amsg_exit){rt::fatal("MSVCRT runtime error %u",a[0]);}
CDECL(msvcrt,abort){rt::fatal("MSVCRT abort");}
SHIM_DEFINE(imp_msvcrt_terminate,msvcrt,"?terminate@@YAXXZ",0,0){rt::fatal("MSVCRT terminate");}
CDECL(msvcrt,exit){std::vector<uint32_t> callbacks;{std::lock_guard lock(exit_mutex);callbacks.swap(exit_callbacks);}for(auto i=callbacks.rbegin();i!=callbacks.rend();++i)rt::invoke(c,*i,{},false);std::_Exit(int(a[0]));}
CDECL(msvcrt,qsort){X86* previous=sort_cpu;uint32_t fn=sort_compare;sort_cpu=c;sort_compare=a[3];std::qsort(rt::host_ptr(a[0]),a[1],a[2],compare);sort_cpu=previous;sort_compare=fn;return 0;}
CDECL(msvcrt,_vsnprintf){return formatted(a[0],a[1],a[2],a[3]);}
CDECL(msvcrt,_snprintf){return formatted(a[0],a[1],a[2],c->esp+16);}
CDECL(msvcrt,_vsnwprintf){return formatted(a[0],a[1],a[2],a[3],true);}
CDECL(msvcrt,_fileno){return rd32(a[0]+16);}
CDECL(msvcrt,_isatty){return a[0]<3?uint32_t(::isatty(int(a[0]))):0;}
CDECL(msvcrt,_write){if(a[0]!=1&&a[0]!=2){wr32(errno_ptr(),EBADF);return uint32_t(-1);}return uint32_t(std::fwrite(rt::host_ptr(a[1]),1,a[2],a[0]==1?stdout:stderr));}
CDECL(msvcrt,fread){return uint32_t(std::fread(rt::host_ptr(a[0]),a[1],a[2],stream(a[3])));}
CDECL(msvcrt,fwrite){return uint32_t(std::fwrite(rt::host_ptr(a[0]),a[1],a[2],stream(a[3])));}
CDECL(msvcrt,fflush){return a[0]?std::fflush(stream(a[0])):std::fflush(nullptr);}
namespace { thread_local uint32_t random_state=1; }
CDECL(msvcrt,srand){random_state=a[0];return 0;}
CDECL(msvcrt,rand){random_state=random_state*214013u+2531011u;return (random_state>>16)&0x7FFF;}
