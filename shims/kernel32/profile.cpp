// Win32 INI profiles. Writes use an app-data shadow, never the game install.
#include "../shim.h"
#include "../vfs.h"
#include "../vfs_host_path.h"
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <vector>
using namespace shim;
namespace {
std::mutex profile_mutex;
struct Item {std::string name,value;};
struct Section {std::string name;std::map<std::string,Item> values;};
using Document=std::map<std::string,Section>;
std::string key(std::string value){std::transform(value.begin(),value.end(),value.begin(),[](unsigned char c){return char(std::tolower(c));});return value;}
std::string trim(std::string value){const auto a=value.find_first_not_of(" \t\r\n");if(a==std::string::npos)return {};return value.substr(a,value.find_last_not_of(" \t\r\n")-a+1);}
struct Paths {std::filesystem::path read,write;};
Paths paths(const std::string& filename){
 namespace fs=std::filesystem;
 const fs::path original=vfs::host_path(filename.empty()?"C:\\Windows\\win.ini":filename);
 Paths result{original,original};
 const auto game=vfs::canonical_host_path(rt::game_dir());
 const auto absolute=vfs::canonical_host_path(original.string());
 if(vfs::host_path_inside(absolute,game)){
  auto relative=fs::path(absolute).lexically_relative(fs::path(game));
  if(!relative.empty()&&!relative.is_absolute()&&*relative.begin()!=".."){result.write=fs::path(vfs::data_dir())/"ini"/relative;if(fs::exists(result.write))result.read=result.write;}
 }
 return result;
}
Document read(const std::filesystem::path& path){
 Document result;std::ifstream file(path,std::ios::binary);std::string text((std::istreambuf_iterator<char>(file)),{});
 // Windows-created profiles may use UTF-16LE. Normalize their contents to UTF-8.
 if(text.size()>=2&&(unsigned char)text[0]==0xFF&&(unsigned char)text[1]==0xFE){
  std::u16string wide;for(size_t i=2;i+1<text.size();i+=2)wide.push_back(char16_t((unsigned char)text[i]|((unsigned char)text[i+1]<<8)));
  text.clear();for(size_t i=0;i<wide.size();++i){uint32_t c=wide[i];if(c>=0xD800&&c<=0xDBFF&&i+1<wide.size()&&wide[i+1]>=0xDC00&&wide[i+1]<=0xDFFF)c=0x10000+((c-0xD800)<<10)+(wide[++i]-0xDC00);if(c<0x80)text+=char(c);else if(c<0x800){text+=char(0xC0|(c>>6));text+=char(0x80|(c&63));}else if(c<0x10000){text+=char(0xE0|(c>>12));text+=char(0x80|((c>>6)&63));text+=char(0x80|(c&63));}else{text+=char(0xF0|(c>>18));text+=char(0x80|((c>>12)&63));text+=char(0x80|((c>>6)&63));text+=char(0x80|(c&63));}}
 }else if(text.starts_with("\xEF\xBB\xBF"))text.erase(0,3);
 std::string current;size_t pos=0;
 while(pos<text.size()){
  auto end=text.find('\n',pos);if(end==std::string::npos)end=text.size();auto line=trim(text.substr(pos,end-pos));pos=end+1;
  if(line.empty()||line[0]==';'||line[0]=='#')continue;
  if(line[0]=='['&&line.back()==']'){auto name=trim(line.substr(1,line.size()-2));current=key(name);result[current].name=name;continue;}
  auto equal=line.find('=');if(equal==std::string::npos)continue;auto name=trim(line.substr(0,equal));auto value=trim(line.substr(equal+1));
  if(value.size()>=2&&((value.front()=='"'&&value.back()=='"')||(value.front()=='\''&&value.back()=='\'')))value=value.substr(1,value.size()-2);
  result[current].values[key(name)]={name,value};
 }
 return result;
}
std::string value(const Document& doc,const std::string& section,const std::string& name,const std::string& fallback){auto s=doc.find(key(section));if(s==doc.end())return fallback;auto i=s->second.values.find(key(name));return i==s->second.values.end()?fallback:i->second.value;}
std::string argument(const Args& a,unsigned index,bool wide){return a[index]?(wide?from_utf16(a[index]):std::string(a.str(index))):std::string();}
uint32_t string_out(const std::vector<std::string>& strings,uint32_t out,uint32_t cap,bool wide,bool multi){
 if(!cap)return 0;if(!out){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
 if(multi&&strings.empty()){if(wide){wr16(out,0);if(cap>1)wr16(out+2,0);}else{wr8(out,0);if(cap>1)wr8(out+1,0);}return 0;}
 std::string packed;for(const auto& s:strings){packed+=s;if(multi)packed+='\0';}packed+='\0';
 if(wide){auto converted=to_utf16(packed);if(multi&&cap==1){wr16(out,0);return 0;}const uint32_t full=uint32_t(converted.size()-1);if(converted.size()<=cap){std::memcpy(rt::host_ptr(out),converted.data(),converted.size()*2);return full;}const uint32_t n=cap-(multi?2:1);if(n)std::memcpy(rt::host_ptr(out),converted.data(),n*2);wr16(out+n*2,0);if(multi)wr16(out+(n+1)*2,0);return n;}
 if(multi&&cap==1){wr8(out,0);return 0;}if(packed.size()<=cap){std::memcpy(rt::host_ptr(out),packed.data(),packed.size());return uint32_t(packed.size()-1);}const uint32_t n=cap-(multi?2:1);if(n)std::memcpy(rt::host_ptr(out),packed.data(),n);wr8(out+n,0);if(multi)wr8(out+n+1,0);return n;
}
uint32_t get_string(const Args& a,bool wide,bool system=false){
 std::lock_guard lock(profile_mutex);const auto doc=read(paths(system?std::string():argument(a,5,wide)).read);std::vector<std::string> values;
 if(!a[0]){for(const auto& [k,s]:doc)if(!s.name.empty())values.push_back(s.name);return string_out(values,a[3],a[4],wide,true);}
 if(!a[1]){auto s=doc.find(key(argument(a,0,wide)));if(s!=doc.end())for(const auto& [k,i]:s->second.values)values.push_back(i.name);return string_out(values,a[3],a[4],wide,true);}
 values.push_back(value(doc,argument(a,0,wide),argument(a,1,wide),argument(a,2,wide)));return string_out(values,a[3],a[4],wide,false);
}
uint32_t get_int(const Args& a,bool wide,bool system=false){std::lock_guard lock(profile_mutex);if(!a[0]||!a[1])return a[2];auto doc=read(paths(system?std::string():argument(a,3,wide)).read);auto s=doc.find(key(argument(a,0,wide)));if(s==doc.end())return a[2];auto i=s->second.values.find(key(argument(a,1,wide)));if(i==s->second.values.end())return a[2];const auto& text=i->second.value;const size_t prefix=(!text.empty()&&(text[0]=='-'||text[0]=='+'))?1:0;const bool hex=text.size()>prefix+1&&text[prefix]=='0'&&(text[prefix+1]=='x'||text[prefix+1]=='X');return uint32_t(std::strtol(text.c_str(),nullptr,hex?16:10));}
uint32_t write_string(const Args& a,bool wide,bool system=false){
 if(!a[0]&&!a[1]&&!a[2])return 1; // No profile cache to flush.
 if(!a[0]){set_last_error(ERROR_INVALID_PARAMETER);return 0;}
 std::lock_guard lock(profile_mutex);const auto p=paths(system?std::string():argument(a,3,wide));auto doc=read(p.read);const auto section=argument(a,0,wide);
 if(!a[1])doc.erase(key(section));else{const auto name=argument(a,1,wide);if(!a[2]){auto i=doc.find(key(section));if(i!=doc.end())i->second.values.erase(key(name));}else{auto& s=doc[key(section)];s.name=section;s.values[key(name)]={name,argument(a,2,wide)};}}
 if(!vfs::writable_host_path(p.write.string())){set_last_error(ERROR_ACCESS_DENIED);return 0;}
 std::error_code error;std::filesystem::create_directories(p.write.parent_path(),error);if(error){set_last_error(ERROR_ACCESS_DENIED);return 0;}
 std::ofstream out(p.write,std::ios::binary|std::ios::trunc);if(!out){set_last_error(ERROR_ACCESS_DENIED);return 0;}
 for(const auto& [k,s]:doc){if(!s.name.empty())out<<'['<<s.name<<"]\r\n";for(const auto& [n,i]:s.values)out<<i.name<<'='<<i.value<<"\r\n";out<<"\r\n";}
 if(!out){set_last_error(ERROR_ACCESS_DENIED);return 0;}return 1;
}
}
STDCALL(kernel32,GetPrivateProfileStringA,6){return get_string(a,false);}
STDCALL(kernel32,GetPrivateProfileStringW,6){return get_string(a,true);}
STDCALL(kernel32,GetPrivateProfileIntA,4){return get_int(a,false);}
STDCALL(kernel32,GetPrivateProfileIntW,4){return get_int(a,true);}
STDCALL(kernel32,WritePrivateProfileStringA,4){return write_string(a,false);}
STDCALL(kernel32,WritePrivateProfileStringW,4){return write_string(a,true);}
STDCALL(kernel32,GetProfileIntA,3){return get_int(a,false,true);}
STDCALL(kernel32,GetProfileIntW,3){return get_int(a,true,true);}
STDCALL(kernel32,GetProfileStringA,5){return get_string(a,false,true);}
STDCALL(kernel32,GetProfileStringW,5){return get_string(a,true,true);}
STDCALL(kernel32,WriteProfileStringA,3){return write_string(a,false,true);}
STDCALL(kernel32,WriteProfileStringW,3){return write_string(a,true,true);}
