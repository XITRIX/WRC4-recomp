#include "graphics_menu.h"
#include "../platform.h"
#include "../../shims/launcher/graphics_settings.h"
#include "recomp/host.h"
#include <borealis.hpp>
#include <switch.h>
#include <exception>
#include <cstdlib>
#include <string>
#include <vector>

namespace switch_platform {
namespace {
// These services are ref-counted by libnx/libounce. Balance our UI references
// before the game's own platform, audio and renderer acquire their resources.
struct Services {
    bool romfs=false,font=false,theme=false,locale=false,power=false,network=false,backlight=false,input=false,screen=false;
    bool start() {
        romfs=R_SUCCEEDED(romfsInit());
        font=R_SUCCEEDED(plInitialize(PlServiceType_User));
        theme=R_SUCCEEDED(setsysInitialize());
        locale=R_SUCCEEDED(setInitialize());
        power=R_SUCCEEDED(psmInitialize());
        network=R_SUCCEEDED(nifmInitialize(NifmServiceType_User));
        backlight=R_SUCCEEDED(lblInitialize());
        input=R_SUCCEEDED(hidsysInitialize());
        screen=R_SUCCEEDED(inssInitialize());
        return romfs && font && theme && locale && power && network && input && screen;
    }
    ~Services() {
        if(screen)inssExit(); if(input)hidsysExit(); if(backlight)lblExit();
        if(network)nifmExit(); if(power)psmExit(); if(locale)setExit();
        if(theme)setsysExit(); if(font)plExit(); if(romfs)romfsExit();
    }
};
void report_error(const std::string& text) {
    rt::log("graphics launcher: %s",text.c_str());
    ErrorApplicationConfig config;
    if(R_SUCCEEDED(errorApplicationCreate(&config,"WRC 4 graphics settings",text.c_str())))
        errorApplicationShow(&config);
}
}

bool graphics_menu_override() {
    padConfigureInput(8,HidNpadStyleSet_NpadStandard);
    PadState pad;padInitializeAny(&pad);padUpdate(&pad);
    return (padGetButtons(&pad)&HidNpadButton_Minus)!=0;
}

bool show_graphics_menu(bool force) {
    using namespace shim::launcher;
    std::string error;
    auto preferences=load_launcher_preferences(error);
    if(!error.empty()){report_error(error);return false;}
    if(!force && !preferences.show_on_launch) {
        rt::log("graphics launcher: hidden (hold Minus at launch to reopen)");
        return true;
    }
    auto settings=load_graphics_settings(error);
    if(!error.empty()){report_error(error);return false;}
    const auto saved_settings=settings;
    rt::log("graphics launcher: showing (%s), saved %ux%u@%u, VSync %u, AA %u",force?"Minus":"launch preference",settings.width,settings.height,settings.refresh_rate,settings.vsync,settings.multisample_quality);
    Services services;
    if(!services.start()){report_error("Could not initialize graphics settings services.");return false;}
    bool started=false;
    try {
        if(!brls::Application::init()){report_error("Could not initialize Borealis.");return false;}
        rt::log("graphics launcher: Borealis window begin");
        brls::Application::createWindow("WRC 4");
        rt::log("graphics launcher: Borealis window ready");
        brls::Application::setGlobalQuit(false);
        brls::Application::setLimitedFPS(60);
        auto* content=new brls::Box(brls::Axis::COLUMN);
        content->setPadding(20,60,24,60);
        auto* description=new brls::Label();
        description->setText("Choose graphics settings, then start the game.");
        description->setFontSize(22);
        description->setMarginBottom(18);
        content->addView(description);

        std::vector<std::string> resolutions={"1280 x 720","1920 x 1080"};
        int resolution=settings.width==1920 && settings.height==1080?1:0;
        if(!((settings.width==1280&&settings.height==720)||(settings.width==1920&&settings.height==1080))) {
            resolution=int(resolutions.size());
            resolutions.push_back(std::to_string(settings.width)+" x "+std::to_string(settings.height)+" (saved)");
        }
        auto* resolution_cell=new brls::SelectorCell();
        resolution_cell->init("Render resolution",resolutions,resolution,[&settings,saved_settings](int value) {
            if(value==0||value==1){settings.width=value==0?1280:1920;settings.height=value==0?720:1080;settings.refresh_rate=60;}
            else if(value==2){settings.width=saved_settings.width;settings.height=saved_settings.height;settings.refresh_rate=saved_settings.refresh_rate;}
        });
        content->addView(resolution_cell);
        auto* vsync=new brls::BooleanCell();
        vsync->init("VSync",settings.vsync!=0,[&settings](bool value){settings.vsync=value?1:0;});
        content->addView(vsync);
        std::vector<std::string> aa={"Off","2x","4x"};
        const uint32_t values[]={0,2,4};
        int aa_selection=0;
        for(int i=0;i<3;++i)if(settings.multisample_quality==values[i])aa_selection=i;
        if(settings.multisample_quality!=0&&settings.multisample_quality!=2&&settings.multisample_quality!=4) {
            aa_selection=int(aa.size());aa.push_back(std::to_string(settings.multisample_quality)+" (saved)");
        }
        auto* antialiasing=new brls::SelectorCell();
        antialiasing->init("Anti-aliasing",aa,aa_selection,[&settings,saved_settings](int value) {
            if(value>=0&&value<3)settings.multisample_quality=value==0?0:(value==1?2:4);
            else if(value==3)settings.multisample_quality=saved_settings.multisample_quality;
        });
        content->addView(antialiasing);
        auto* hint=new brls::Label();
        hint->setText("Higher resolution and anti-aliasing increase GPU load.");
        hint->setFontSize(20);hint->setMarginTop(14);hint->setMarginBottom(18);
        content->addView(hint);
        auto* hide=new brls::BooleanCell();
        hide->init("Don't show on launch",!preferences.show_on_launch,[&preferences](bool value){preferences.show_on_launch=!value;});
        content->addView(hide);
        auto* reopen=new brls::Label();
        reopen->setText("Hold - while opening WRC 4 to show this screen again.");
        reopen->setFontSize(20);reopen->setMarginTop(12);reopen->setMarginBottom(22);
        content->addView(reopen);
        auto* start=new brls::Button();
        start->setText("Start");start->setStyle(&brls::BUTTONSTYLE_PRIMARY);start->setHeight(60);
        start->registerClickAction([&](brls::View*) {
            if(!save_graphics_settings(settings,error)||!save_launcher_preferences(preferences,error)) {
                brls::Application::notify("Could not save settings: "+error);return true;
            }
            // An explicit UI selection supersedes an old diagnostic override.
            unsetenv("WRC4_RESOLUTION");
            rt::log("graphics launcher: Start, %ux%u@%u, VSync %u, AA %u, show on launch %d",settings.width,settings.height,settings.refresh_rate,settings.vsync,settings.multisample_quality,preferences.show_on_launch);
            started=true;brls::Application::quit();return true;
        });
        content->addView(start);
        auto* scroll=new brls::ScrollingFrame();scroll->setContentView(content);
        auto* frame=new brls::AppletFrame(scroll);frame->setTitle("WRC 4 - Graphics settings");
        brls::Application::pushActivity(new brls::Activity(frame));
        // mainLoop performs exit(), including GPU idle/destruction, on false.
        while(brls::Application::mainLoop()) {}
    }catch(const std::exception& exception) {
        rt::log("graphics launcher exception: %s",exception.what());
        // A failed constructor may leave upstream ownership only partly set
        // up. Close this application via AM; never unload over live GPU state
        // or retry framework teardown using incomplete platform pointers.
        report_error(exception.what());platform::exit_process(1);
    }
#if defined(__SWITCH2__)
    // libounce: the VI2 layer owns a GSV root whose GPU session can only be
    // delegated once. Release it after Borealis closes Vulkan, so DXVK obtains
    // a fresh layer/root rather than trying to reuse a closed GPU session.
    const Result release=nwindowReleaseVi2Layer(nwindowGetDefault());
    if(R_FAILED(release)){report_error("Could not release the graphics settings display layer.");platform::exit_process(1);}
    if(R_FAILED(nwindowSetSwapInterval(nwindowGetDefault(),1))) {
        report_error("Could not restore the game's display timing.");platform::exit_process(1);
    }
#endif
    rt::log("graphics launcher: %s; Borealis renderer released",started?"Start":"closed");
    return started;
}
}
