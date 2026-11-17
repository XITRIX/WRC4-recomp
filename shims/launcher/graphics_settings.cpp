#include "graphics_settings.h"
#include "../vfs.h"
#include <atomic>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string_view>
#include <vector>
#include <fcntl.h>
#include <unistd.h>

namespace shim::launcher {
#if defined(WRC4_TEST_SETTINGS_RENAME)
int test_settings_commit_failures=0;
#endif
namespace {
std::mutex settings_mutex;
constexpr const char* section="Video Configuration";
constexpr const char* config="C:\\Users\\Player\\AppData\\Roaming\\Milestone\\WRC4\\Config.ini";
std::string preference_path(){return vfs::data_dir()+"/launcher.ini";}
std::string trim(std::string s){auto a=s.find_first_not_of(" \t\r\n");if(a==s.npos)return {};return s.substr(a,s.find_last_not_of(" \t\r\n")-a+1);}
std::string lower(std::string s){for(auto& c:s)if(c>='A'&&c<='Z')c+=32;return s;}
std::string ascii(std::u16string_view s){std::string out;for(auto c:s){if(c>127)return {};out+=char(c);}return out;}
std::u16string units(std::string_view s){std::u16string out;for(unsigned char c:s)out+=char16_t(c);return out;}
int rename_file(const std::string& from,const std::string& to){
#if defined(WRC4_TEST_SETTINGS_RENAME)
    // Synthetic SDK boundary: fsFsRenameFile cannot replace an existing target.
    if(std::filesystem::exists(to)){errno=EEXIST;return -1;}
    if(from.find(".tmp-")!=std::string::npos&&test_settings_commit_failures){--test_settings_commit_failures;errno=EIO;return -1;}
#endif
    return std::rename(from.c_str(),to.c_str());
}
bool recover(const std::string& path,std::string& error){
    const auto backup=path+".wrc4-backup";std::error_code ec;
    const auto state=std::filesystem::symlink_status(backup,ec);
    if(ec==std::errc::no_such_file_or_directory||state.type()==std::filesystem::file_type::not_found)return true;
    if(ec){error="Cannot inspect interrupted settings save: "+ec.message();return false;}
    if(!vfs::writable_host_path(path)||!vfs::writable_host_path(backup)){error="Interrupted settings backup is protected";return false;}
    if(std::filesystem::exists(path,ec)||ec){error="Interrupted settings save has both target and backup: "+backup;return false;}
    if(rename_file(backup,path)!=0){error="Cannot restore interrupted settings save: "+std::string(std::strerror(errno));return false;}
    vfs::invalidate(std::filesystem::path(path).parent_path().string());return true;
}
struct Document {
    bool wide=false,utf8_bom=false;
    std::vector<std::u16string> lines;
    std::string get(const std::string& group,const std::string& name) const {
        std::string current,result;
        for(const auto& line:lines){auto s=trim(ascii(line));if(s.empty()||s[0]==';'||s[0]=='#')continue;
            if(s.front()=='['&&s.back()==']'){current=lower(trim(s.substr(1,s.size()-2)));continue;}
            const auto eq=s.find('=');if(current==lower(group)&&eq!=s.npos&&lower(trim(s.substr(0,eq)))==lower(name))result=trim(s.substr(eq+1));
        }
        return result;
    }
    void set(const std::string& group,const std::string& name,uint32_t value){
        std::string current;size_t insert=lines.size();bool found_group=false,found_key=false;
        for(size_t i=0;i<lines.size();++i){const auto s=trim(ascii(lines[i]));
            if(!s.empty()&&s.front()=='['&&s.back()==']'){if(current==lower(group))insert=i;current=lower(trim(s.substr(1,s.size()-2)));if(current==lower(group)){found_group=true;insert=i+1;}continue;}
            if(current!=lower(group))continue;insert=i+1;
            const auto eq=s.find('=');if(eq!=s.npos&&lower(trim(s.substr(0,eq)))==lower(name)){
                const bool crlf=lines[i].size()>=2&&lines[i].substr(lines[i].size()-2)==u"\r\n";
                const bool lf=!lines[i].empty()&&lines[i].back()==u'\n';
                lines[i]=units(name+"="+std::to_string(value)+(crlf?"\r\n":lf?"\n":""));found_key=true;
            }
        }
        if(found_key)return;
        // Preserve all unrelated lines/encoding, including comments and BOM.
        if(insert&& !lines[insert-1].empty()&&lines[insert-1].back()!=u'\n')lines[insert-1]+=u"\r\n";
        if(!found_group){lines.push_back(units("["+group+"]\r\n"));insert=lines.size();}
        lines.insert(lines.begin()+insert,units(name+"="+std::to_string(value)+"\r\n"));
    }
    std::string encode() const {
        std::string out=wide?std::string("\xFF\xFE",2):utf8_bom?std::string("\xEF\xBB\xBF",3):std::string();
        for(const auto& line:lines)for(auto c:line){out+=char(c&255);if(wide)out+=char(c>>8);}return out;
    }
};
bool read(const std::string& path,Document& doc,std::string& error){
    if(!recover(path,error))return false;
    std::error_code ec;const bool exists=std::filesystem::exists(path,ec);
    if(ec){error="Cannot inspect settings: "+ec.message();return false;}if(!exists)return true;
    const auto size=std::filesystem::file_size(path,ec);if(ec||size>(1u<<20)){error="Settings file is unreadable or exceeds 1 MiB";return false;}
    std::ifstream f(path,std::ios::binary);if(!f){error="Cannot read settings: "+std::string(std::strerror(errno));return false;}
    std::string data((std::istreambuf_iterator<char>(f)),{});if(f.bad()){error="Cannot read complete settings file";return false;}
    doc.wide=data.starts_with("\xFF\xFE");doc.utf8_bom=data.starts_with("\xEF\xBB\xBF");
    size_t offset=doc.wide?2:doc.utf8_bom?3:0;if(doc.wide&&(data.size()-offset)%2){error="Malformed UTF16 settings file";return false;}
    if(data.starts_with("\xFE\xFF")){error="Unsupported big-endian settings file";return false;}
    std::u16string line;
    for(size_t i=offset;i<data.size();i+=doc.wide?2:1){const auto c=char16_t(uint8_t(data[i])|(doc.wide?(uint32_t(uint8_t(data[i+1]))<<8):0));line+=c;if(c==u'\n'){doc.lines.push_back(std::move(line));line.clear();}}
    if(!line.empty())doc.lines.push_back(std::move(line));return true;
}
uint32_t number(const Document& doc,const char* group,const char* name,uint32_t fallback){auto s=doc.get(group,name);uint32_t n=0;const auto p=std::from_chars(s.data(),s.data()+s.size(),n);return !s.empty()&&p.ec==std::errc{}&&p.ptr==s.data()+s.size()?n:fallback;}
GraphicsSettings settings(const Document& d){GraphicsSettings s;s.width=number(d,section,"Width",s.width);s.height=number(d,section,"Height",s.height);s.refresh_rate=number(d,section,"RefreshRate",s.refresh_rate);s.vsync=number(d,section,"VSync",s.vsync);s.multisample_quality=number(d,section,"MultisampleQuality",s.multisample_quality);s.windowed=number(d,section,"Windowed",s.windowed);s.widescreen=number(d,section,"WideScreen",s.widescreen);s.triple_monitor=number(d,section,"TripleMonitor",s.triple_monitor);return s;}
bool write(const std::string& path,const Document& doc,std::string& error){
    if(!vfs::writable_host_path(path)){error="Private settings destination is not writable";return false;}
    std::error_code ec;std::filesystem::create_directories(std::filesystem::path(path).parent_path(),ec);if(ec){error="Cannot create settings directory: "+ec.message();return false;}
    static std::atomic<unsigned> serial{0};const auto temp=path+".tmp-"+std::to_string(getpid())+"-"+std::to_string(serial.fetch_add(1));
    if(!vfs::writable_host_path(temp)){error="Private settings temporary path is not writable";return false;}
    const int fd=::open(temp.c_str(),O_CREAT|O_EXCL|O_WRONLY,0600);if(fd<0){error="Cannot create settings temporary file: "+std::string(std::strerror(errno));return false;}
    struct Cleanup {std::string path;~Cleanup(){if(!path.empty())std::remove(path.c_str());}} cleanup{temp};
    const auto bytes=doc.encode();size_t offset=0;bool complete=true;
    while(offset<bytes.size()){const auto n=::write(fd,bytes.data()+offset,bytes.size()-offset);if(n<0&&errno==EINTR)continue;if(n<=0){complete=false;break;}offset+=size_t(n);}
    if(::close(fd)!=0)complete=false;if(!complete){error="Cannot write complete settings file";return false;}
    // Recheck both after writing: rename must never replace an original alias.
    if(!vfs::writable_host_path(path)||!vfs::writable_host_path(temp)){error="Settings destination changed or is protected";return false;}
    if(rename_file(temp,path)!=0){
        const int original_error=errno;
        if(original_error!=EEXIST&&original_error!=ENOTEMPTY){error="Cannot commit settings: "+std::string(std::strerror(original_error));return false;}
        // Horizon rename cannot replace an existing file. Keep its complete
        // previous contents until the new file is installed; restore on error.
        const auto backup=path+".wrc4-backup";
        if(!vfs::writable_host_path(path)||!vfs::writable_host_path(temp)||!vfs::writable_host_path(backup)||std::filesystem::exists(backup)){
            error="Cannot create guarded settings backup";return false;
        }
        if(rename_file(path,backup)!=0){error="Cannot preserve previous settings: "+std::string(std::strerror(errno));return false;}
        if(!vfs::writable_host_path(path)||!vfs::writable_host_path(temp)||rename_file(temp,path)!=0){
            const int failure=errno;
            if(!vfs::writable_host_path(path)||!vfs::writable_host_path(backup)||rename_file(backup,path)!=0){error="Settings commit and rollback failed; retained backup: "+backup;return false;}
            error="Cannot commit settings; previous settings restored: "+std::string(std::strerror(failure));return false;
        }
        cleanup.path.clear();
        if(!vfs::writable_host_path(backup)||std::remove(backup.c_str())!=0){error="Settings saved, but backup cleanup failed: "+backup;return false;}
    }
    cleanup.path.clear();vfs::invalidate(std::filesystem::path(path).parent_path().string());return true;
}
}
GraphicsSettings load_graphics_settings(std::string& error){std::lock_guard lock(settings_mutex);error.clear();Document d;if(!read(vfs::host_path(config),d,error))return {};return settings(d);}
LauncherPreferences load_launcher_preferences(std::string& error){std::lock_guard lock(settings_mutex);error.clear();Document d;if(!read(preference_path(),d,error))return {};return {number(d,"Launcher","ShowOnLaunch",1)!=0};}
bool save_graphics_settings(const GraphicsSettings& s,std::string& error){
    std::lock_guard lock(settings_mutex);error.clear();const auto path=vfs::host_path(config);Document d;if(!read(path,d,error))return false;const auto old=settings(d);
    const bool standard=(s.width==1280&&s.height==720)||(s.width==1920&&s.height==1080);
    if((!standard&&(s.width!=old.width||s.height!=old.height))||(s.refresh_rate!=old.refresh_rate&&(s.refresh_rate<24||s.refresh_rate>360))||(s.vsync>1&&s.vsync!=old.vsync)||((s.multisample_quality!=0&&s.multisample_quality!=2&&s.multisample_quality!=4)&&s.multisample_quality!=old.multisample_quality)){error="Unsupported console graphics selection";return false;}
    d.set(section,"Width",s.width);d.set(section,"Height",s.height);d.set(section,"RefreshRate",s.refresh_rate);d.set(section,"VSync",s.vsync);d.set(section,"MultisampleQuality",s.multisample_quality);return write(path,d,error);
}
bool save_launcher_preferences(const LauncherPreferences& p,std::string& error){std::lock_guard lock(settings_mutex);error.clear();Document d;const auto path=preference_path();if(!read(path,d,error))return false;d.set("Launcher","ShowOnLaunch",p.show_on_launch?1:0);return write(path,d,error);}
}
