#include "launcher/graphics_settings.h"
#include "vfs.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <unistd.h>

namespace fs=std::filesystem;
namespace {fs::path root;}
#if defined(WRC4_TEST_SETTINGS_RENAME)
namespace shim::launcher {extern int test_settings_commit_failures;}
#endif
namespace rt {std::string game_dir(){return (root/"game").string();}}
std::string contents(const fs::path& p){std::ifstream f(p,std::ios::binary);return {std::istreambuf_iterator<char>(f),{}};}
void put(const fs::path& p,const std::string& s){fs::create_directories(p.parent_path());std::ofstream f(p,std::ios::binary);f<<s;assert(bool(f));}
int main(){
    using namespace shim::launcher;
    root=fs::temp_directory_path()/("wrc4-native-graphics-"+std::to_string(getpid()));fs::remove_all(root);fs::create_directories(root/"game");
    put(root/"game/Config.ini","[Video Configuration]\nWidth=640\nHeight=480\n");const auto original=contents(root/"game/Config.ini");
    vfs::set_data_dir((root/"data").string());
    const fs::path config=vfs::host_path("C:/Users/Player/AppData/Roaming/Milestone/WRC4/Config.ini"),prefs=root/"data/launcher.ini";
    std::string error;auto s=load_graphics_settings(error);assert(error.empty()&&s.width==1280&&s.height==720&&s.refresh_rate==60&&s.vsync==1&&s.multisample_quality==0);
    auto p=load_launcher_preferences(error);assert(error.empty()&&p.show_on_launch);
    // No runtime initialization, guest CPU, SDL or original DLL is involved.
    assert(save_graphics_settings(s,error)&&error.empty());assert(save_launcher_preferences({false},error));
    assert(!load_launcher_preferences(error).show_on_launch);assert(load_graphics_settings(error).width==1280);
    const std::string unrelated="; preserve comments\n[Other]\nText=unchanged \xC3\xA9\n[Video Configuration]\nWindowed=7\nWideScreen=0\nTripleMonitor=1\nCustom=42\nWidth=1920\nHeight=1080\nRefreshRate=75\nVSync=0\nMultisampleQuality=4\n";
    put(config,unrelated);s=load_graphics_settings(error);assert(error.empty()&&s.width==1920&&s.height==1080&&s.refresh_rate==75&&s.vsync==0&&s.multisample_quality==4&&s.windowed==7&&s.widescreen==0&&s.triple_monitor==1);
    s.width=1280;s.height=720;s.vsync=1;s.multisample_quality=2;s.windowed=0;s.widescreen=1;s.triple_monitor=0;
    assert(save_graphics_settings(s,error));const auto changed=contents(config);
    assert(changed.find("; preserve comments\n[Other]\nText=unchanged \xC3\xA9\n")!=std::string::npos);
    for(const char* preserved:{"Windowed=7\n","WideScreen=0\n","TripleMonitor=1\n","Custom=42\n"})assert(changed.find(preserved)!=std::string::npos);
    assert(load_graphics_settings(error).multisample_quality==2);assert(!load_launcher_preferences(error).show_on_launch);
    // Invalid new values are rejected without modifying any previous contents.
    auto bad=s;bad.width=1600;bad.height=900;assert(!save_graphics_settings(bad,error)&&!error.empty()&&contents(config)==changed);
    bad=s;bad.multisample_quality=8;assert(!save_graphics_settings(bad,error)&&contents(config)==changed);
    bad=s;bad.vsync=2;assert(!save_graphics_settings(bad,error)&&contents(config)==changed);
    // Existing unsupported modes remain raw, including when another control changes.
    put(config,"[Video Configuration]\nWidth=1600\nHeight=900\nRefreshRate=75\nMultisampleQuality=8\nVSync=1\n");
    s=load_graphics_settings(error);assert(s.width==1600&&s.height==900&&s.multisample_quality==8);s.vsync=0;assert(save_graphics_settings(s,error));
    s=load_graphics_settings(error);assert(s.width==1600&&s.multisample_quality==8&&s.vsync==0);
    // Preserve UTF16 code units (including a surrogate pair) in unrelated values.
    const std::u16string wide=u"[Other]\r\nText=\U0001F3CE\r\n[Video Configuration]\r\nWidth=1920\r\nHeight=1080\r\n";
    std::string bytes="\xFF\xFE";for(auto c:wide){bytes+=char(c&255);bytes+=char(c>>8);}put(config,bytes);
    s=load_graphics_settings(error);assert(error.empty()&&s.width==1920&&s.height==1080);s.width=1280;s.height=720;assert(save_graphics_settings(s,error));assert(contents(config).starts_with(bytes.substr(0,2+wide.find(u"[Video")*2)));
    // Case-insensitive repeated keys must not leave an old active duplicate.
    put(config,"[VIDEO CONFIGURATION]\nwIdTh=1920\nWidth=1280\nHeight=720\n");s=load_graphics_settings(error);assert(s.width==1280);s.width=1920;s.height=1080;assert(save_graphics_settings(s,error));assert(load_graphics_settings(error).width==1920&&contents(config).find("Width=1280")==std::string::npos);
    put(prefs,"[Unrelated]\nKeep=1\n[Launcher]\nShowOnLaunch=0\n");assert(save_launcher_preferences({true},error));assert(load_launcher_preferences(error).show_on_launch&&contents(prefs).starts_with("[Unrelated]\nKeep=1\n"));
    // Power loss between the fallback renames restores the previous complete
    // file. If both exist, report ambiguity instead of silently discarding one.
    const auto backup=config.string()+".wrc4-backup";const auto previous=contents(config);
    fs::rename(config,backup);s=load_graphics_settings(error);assert(error.empty()&&s.width==1920&&contents(config)==previous&&!fs::exists(backup));
    put(backup,"[Video Configuration]\nWidth=1280\nHeight=720\n");load_graphics_settings(error);assert(!error.empty());assert(!save_graphics_settings(s,error)&&contents(config)==previous);fs::remove(backup);
#if defined(WRC4_TEST_SETTINGS_RENAME)
    test_settings_commit_failures=1;s.vsync=1-s.vsync;assert(!save_graphics_settings(s,error));assert(error.find("restored")!=error.npos&&contents(config)==previous&&!fs::exists(backup));
    assert(save_graphics_settings(s,error)&&load_graphics_settings(error).vsync==s.vsync);
#endif
    // Both settings files reject symlink/hardlink aliases of original game data.
    for(const auto& target:{config,prefs}){
        fs::remove(target);fs::create_hard_link(root/"game/Config.ini",target);
        assert(!(target==config?save_graphics_settings(GraphicsSettings{},error):save_launcher_preferences({false},error)));assert(contents(root/"game/Config.ini")==original);
        fs::remove(target);fs::create_symlink(root/"game/Config.ini",target);
        assert(!(target==config?save_graphics_settings(GraphicsSettings{},error):save_launcher_preferences({false},error)));assert(contents(root/"game/Config.ini")==original);fs::remove(target);
    }
    // Successful commits and refused protected writes leave no temporary files.
    for(const auto& entry:fs::recursive_directory_iterator(root))assert(entry.path().string().find(".tmp-")==std::string::npos);
    put(config,std::string("\xFF\xFE\x00",3));const auto malformed=contents(config);assert(!save_graphics_settings({},error)&&contents(config)==malformed);
    vfs::set_data_dir((root/"game/unsafe").string());assert(!save_graphics_settings({},error));assert(!save_launcher_preferences({false},error));assert(!fs::exists(root/"game/unsafe"));
    assert(contents(root/"game/Config.ini")==original);fs::remove_all(root);
    std::puts("Native prelaunch settings passed: 720p defaults, real INI persistence, custom values, encodings, atomic saves and game/link protection");
}
