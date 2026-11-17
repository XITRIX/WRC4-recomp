// Native input adapter for the pinned WRC4 InputDialogKeyboard. Observe original
// FRM_NAV_EN readiness, defer until original update returns, and retain original
// character filtering and named confirm/back result callbacks. This is a game UI
// binding, not a special case in a Windows input API.
#include "text_dialog_service.h"
#include "../shim.h"
#include "../../platform/platform.h"
#include <algorithm>
#include <cstring>
#include <utility>
#if defined(__SWITCH__)
#include <switch.h>
#include "../../platform/switch/text_prompt.h"
#endif

extern "C" void f_00B7EE90_orig(X86*);
extern "C" void f_006D8390_orig(X86*);
extern "C" void f_006D81B0_orig(X86*);

namespace {
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
shim::game::TextDialogService service;
constexpr uint32_t vtable=0x00E81EF4,locator=0x00F2CBC0;
constexpr const char* image_hash="65f33596d64e44f9bada477e0211d7ff9a71701b4cd0d990cf2723dd0712d9f5";
bool readable(uint32_t pointer,uint64_t length) {
    if(pointer<0x10000||uint64_t(pointer)+length>0x100000000ull)return false;
    uint64_t cursor=pointer,end=cursor+length;
    while(cursor<end) {
        const auto region=rt::vm_query(uint32_t(cursor));
        const uint64_t boundary=uint64_t(region.base)+region.size;
        if(!region.committed||region.free||cursor<region.base||boundary<=cursor)return false;
        cursor=std::min(end,boundary);
    }
    return true;
}
bool target(uint32_t object) {
    if(!recomp_module_count||!recomp_modules[0].image||!recomp_modules[0].image->sha256||
       std::strcmp(recomp_modules[0].image->sha256,image_hash)||
       !readable(object,4)||rd32(object)!=vtable||!readable(vtable-4,164)||rd32(vtable-4)!=locator)return false;
    const std::pair<unsigned,uint32_t> methods[]={{6,0x00B7EE90},{8,0x006D8390},{22,0x006FDD80},
        {35,0x006D8280},{36,0x006D5320},{37,0x006D8290},{38,0x006D82F0},{39,0x006D8300}};
    for(const auto& method:methods)
        if(rd32(vtable+4*method.first)!=method.second||!rt::lookup(method.second))return false;
    return true;
}
std::string event_name(uint32_t pointer) {
    std::string text;
    for(unsigned i=0;i<32;++i) {
        if(!readable(pointer+i,1))return {};
        const char value=char(rd8(pointer+i));
        if(!value)return text;
        text+=value;
    }
    return {};
}
struct RestoreCPU {X86* cpu;X86 saved;explicit RestoreCPU(X86* value):cpu(value),saved(*value){}~RestoreCPU(){*cpu=saved;}};

class Dialog final : public shim::game::TextDialog {
    X86* cpu_;uint32_t object_;
    uint32_t call(unsigned slot,std::initializer_list<uint32_t> arguments={}) {
        cpu_->ecx=object_;
        return rt::invoke(cpu_,rd32(vtable+slot*4),arguments,true);
    }
public:
    Dialog(X86* cpu,uint32_t object):cpu_(cpu),object_(object){}
    bool foreground() override {
#if defined(__SWITCH__)
        return appletGetFocusState()==AppletFocusState_InFocus;
#else
        return true;
#endif
    }
    bool text(std::string& value,std::string& error) override {
        const uint32_t pointer=call(35);
        for(unsigned length=0;length<64;++length) {
            if(!readable(pointer+length*2,2)){error="Original text buffer is unreadable";return false;}
            if(!rd16(pointer+length*2)){value=shim::from_utf16(pointer,int(length));return true;}
        }
        error="Original text exceeds its verified capacity";return false;
    }
    unsigned minimum() override {return call(38)&255;}
    unsigned maximum() override {return call(39)&255;}
    bool prompt(const std::string& initial,unsigned minimum,unsigned maximum,bool retry,std::u16string& result) override {
        rt::log("text dialog: native keyboard begin, limits %u..%u, retry %d",minimum,maximum,retry);
        std::string text;
#if defined(__SWITCH__)
        const bool accepted=switch_platform::prompt_text("Text input",retry?"Please enter valid text.":"Confirm to accept. Cancel to go back.",initial,minimum,maximum,text);
#else
        const bool accepted=platform::prompt_text("Text input","Confirm to accept. Cancel to go back.",initial,text);
#endif
        if(accepted)result=shim::to_utf16(text);
        rt::log("text dialog: native keyboard %s (%zu UTF16 units)",accepted?"accepted":"cancelled",result.size());
        return accepted;
    }
    void clear() override {call(36);}
    bool valid() override {return (call(37)&255)!=0;}
    void command(bool accept) override {
        const uint32_t command=rt::guest_strdup(accept?"PCBTN_CONFIRM":"PCBTN_BACK");
        if(!command){error("Could not allocate original text action");return;}
        rt::log("text dialog: original %s action",accept?"confirm":"cancel");
        call(22,{command});rt::heap_free(command);
    }
    void error(const std::string& error) override {rt::log("text dialog: %s",error.c_str());}
};
#endif
}

extern "C" void f_00B7EE90(X86* cpu) {
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    const uint32_t object=cpu->ecx;
    const bool is_target=target(object);
    const std::string event=is_target&&readable(cpu->esp+4,4)?event_name(rd32(cpu->esp+4)):std::string();
    const uint64_t token=service.token(object);
#endif
    f_00B7EE90_orig(cpu);
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    if(event=="FRM_NAV_EN"){service.opened(object);rt::log("text dialog: original input-ready event");}
    else if(event=="FRM_EXIT"||event=="FRM_EXIT_end")service.closed(object,token);
#endif
}
extern "C" void f_006D8390(X86* cpu) {
    const uint32_t object=cpu->ecx;
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    const uint64_t token=service.token(object);
#endif
    f_006D8390_orig(cpu);
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    if(token&&service.token(object)==token&&target(object)){RestoreCPU restore(cpu);Dialog dialog(cpu,object);service.updated(object,dialog);}
#else
    (void)object;
#endif
}
extern "C" void f_006D81B0(X86* cpu) {
    const uint32_t object=cpu->ecx;
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    const uint64_t token=service.token(object);
#endif
    f_006D81B0_orig(cpu);
#if defined(__SWITCH__) || defined(WRC4_TEST_TEXT_DIALOG)
    service.closed(object,token); // Never dereference object after its destructor.
#else
    (void)object;
#endif
}
