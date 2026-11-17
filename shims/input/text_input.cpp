#include "text_input.h"
#include <deque>
#include <mutex>

namespace shim::text_input {
namespace {
constexpr uint32_t kPacket=0xE7,kBackspace=8;
struct Packet {uint32_t key=kPacket;char16_t text[2]{};int count=0;};
std::mutex mutex;
std::deque<Packet> packets_pending;
Packet latched;
bool prompting=false,blocked=false,up_next=false,down=false,visible=false;
bool idle(){return !prompting&&packets_pending.empty()&&!down&&!up_next;}
}
bool begin_prompt(){
    std::lock_guard lock(mutex);
    if(prompting||blocked||!idle())return false;
    prompting=true;blocked=true;return true;
}
void cancel_prompt(){
    std::lock_guard lock(mutex);
    prompting=false;packets_pending.clear();
    // Keep a delivered down phase latched until the next keyboard snapshot.
    // It must not change underneath the current frame's 256 VK queries.
    up_next=down;
}
void end_context(){
    std::lock_guard lock(mutex);
    prompting=false;packets_pending.clear();latched={};up_next=false;down=false;visible=false;blocked=true;
}
bool submit(std::u16string_view text,size_t backspaces,std::string& error){
    error.clear();
    if(text.size()>256||backspaces>256){error="Text input exceeds the 256-unit limit";return false;}
    std::deque<Packet> packets;
    for(size_t i=0;i<backspaces;++i)packets.push_back(Packet{kBackspace,{8,0},1});
    for(size_t i=0;i<text.size();++i){
        Packet p;p.text[0]=text[i];p.count=1;
        if(text[i]>=0xD800&&text[i]<=0xDBFF){
            if(i+1>=text.size()||text[i+1]<0xDC00||text[i+1]>0xDFFF){error="Text input contains an unpaired UTF16 surrogate";return false;}
            p.text[1]=text[++i];p.count=2;
        }else if(text[i]>=0xDC00&&text[i]<=0xDFFF){error="Text input contains an unpaired UTF16 surrogate";return false;}
        packets.push_back(p);
    }
    std::lock_guard lock(mutex);
    if(!prompting){error="No text-input prompt is pending";return false;}
    packets_pending.swap(packets);prompting=false;up_next=false;return true;
}
bool send_control(uint32_t vk,std::string& error){
    error.clear();
    if(vk!=13&&vk!=27){error="Only Return and Escape are supported text-input control keys";return false;}
    std::lock_guard lock(mutex);
    if(prompting||packets_pending.size()>=514){error="Text-input control queue is busy or full";return false;}
    packets_pending.push_back(Packet{vk,{char16_t(vk),0},1});blocked=true;return true;
}
bool blocks_gamepad(){std::lock_guard lock(mutex);return blocked;}
bool pending(){std::lock_guard lock(mutex);return !idle();}
void observe_controller_neutral(bool neutral){std::lock_guard lock(mutex);if(blocked&&neutral&&idle())blocked=false;}
void poll_keyboard(uint8_t* state,bool foreground){
    if(!state)return;
    std::lock_guard lock(mutex);
    visible=foreground;
    state[kPacket]&=0x7F;
    if(!foreground)return; // No queue advancement on background/focus loss.
    if(up_next){
        down=false;up_next=false;
    }else if(!packets_pending.empty()){
        latched=packets_pending.front();packets_pending.pop_front();down=true;up_next=true;
    }else{latched={};down=false;}
    if(down)state[latched.key]|=0x80;
}
bool virtual_key_state(uint32_t vk,uint32_t& state){
    std::lock_guard lock(mutex);
    if(vk==kPacket){state=visible&&down&&latched.key==kPacket?0x8000:0;return true;}
    if(vk==latched.key&&visible&&down){state=0x8000;return true;}
    return false;
}
bool unicode_packet(uint32_t vk,uint32_t scan,const uint8_t* state,char16_t* output,int capacity,int& count){
    std::lock_guard lock(mutex);count=0;
    if(vk!=kPacket){
        if((vk!=kBackspace&&vk!=13&&vk!=27)||latched.key!=vk)return false;
        // Preserve genuine physical control-key input on a synthetic release.
        if(!down&&state&&(state[vk]&0x80))return false;
    }
    if(!visible||!down||latched.key!=vk||(scan&0x8000)||(state&&!(state[vk]&0x80)))return true;
    if(!output||capacity<latched.count)return true;
    for(int i=0;i<latched.count;++i)output[i]=latched.text[i];
    count=latched.count;return true;
}
}
