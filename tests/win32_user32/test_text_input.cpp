#include "../../shims/input/text_input.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <string>
using namespace shim::text_input;
namespace {
std::array<uint8_t,256> snapshot{};
void poll(bool focused=true){snapshot.fill(0);poll_keyboard(snapshot.data(),focused);}
void translated(uint32_t key,const std::u16string& expected){
    std::array<char16_t,4> out{0xA5A5,0xA5A5,0xA5A5,0xA5A5};int count=-1;
    assert(unicode_packet(key,0,snapshot.data(),out.data()+1,2,count));
    assert(count==int(expected.size())&&out[0]==0xA5A5&&out[3]==0xA5A5);
    for(int i=0;i<count;++i)assert(out[i+1]==expected[size_t(i)]);
    if(expected.empty())assert(out[1]==0xA5A5&&out[2]==0xA5A5);
}
void stroke(uint32_t key,const std::u16string& text){
    poll();assert(snapshot[key]==0x80);
    for(int repeat=0;repeat<3;++repeat){
        for(uint32_t vk=0;vk<256;++vk){uint32_t state=0;virtual_key_state(vk,state);assert(bool(state&0x8000)==(vk==key));}
        translated(key,text);
    }
    if(text.size()==2){char16_t out[3]{0xA5A5,0xA5A5,0xA5A5};int count=-1;assert(unicode_packet(key,0,snapshot.data(),out+1,1,count)&&count==0&&out[1]==0xA5A5);}
    observe_controller_neutral(true);assert(blocks_gamepad()); // Down still active.
    poll();assert(snapshot[key]==0);translated(key,{});
}
}
int main(){
    std::string error;
    assert(begin_prompt()&&!begin_prompt()&&blocks_gamepad());observe_controller_neutral(true);assert(blocks_gamepad());
    assert(!submit(std::u16string(257,u'A'),0,error)&&!error.empty());
    assert(!submit({},257,error));assert(!submit(std::u16string(1,char16_t(0xD800)),0,error));assert(!submit(std::u16string(1,char16_t(0xDC00)),0,error));
    assert(!submit(std::u16string{char16_t(0xD800),u'a'},0,error));poll();assert(snapshot[0xE7]==0&&blocks_gamepad());
    assert(submit(u"AA\U0001F3CEz",2,error)&&error.empty());assert(send_control(13,error));
    assert(!submit(u"replacement",0,error));assert(!send_control(9,error));
    stroke(8,u"\b");stroke(8,u"\b");stroke(0xE7,u"A");stroke(0xE7,u"A");stroke(0xE7,u"\U0001F3CE");stroke(0xE7,u"z");stroke(13,u"\r");
    assert(blocks_gamepad());observe_controller_neutral(false);assert(blocks_gamepad());observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt()&&submit(u"ab",0,error));poll(false);assert(snapshot[0xE7]==0);poll();translated(0xE7,u"a");
    poll(false);translated(0xE7,{});poll(false);translated(0xE7,{});assert(blocks_gamepad());
    poll();translated(0xE7,{}); // Release of already delivered a, no duplicate.
    poll();translated(0xE7,u"b");cancel_prompt();translated(0xE7,u"b"); // Latch stable through cancellation.
    assert(send_control(27,error));poll();translated(0xE7,{});stroke(27,u"\x1B");observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt());cancel_prompt();assert(blocks_gamepad());assert(send_control(27,error));stroke(27,u"\x1B");observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt());cancel_prompt();poll();translated(0xE7,{});observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt()&&submit({},0,error));observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt()&&submit(std::u16string(256,u'x'),256,error));cancel_prompt();poll();observe_controller_neutral(true);assert(!blocks_gamepad());
    assert(begin_prompt()&&submit(u"never deliver",0,error));assert(send_control(13,error));poll();translated(0xE7,u"n");
    end_context();translated(0xE7,{});uint32_t state=0;assert(virtual_key_state(0xE7,state)&&!state);
    assert(blocks_gamepad());observe_controller_neutral(false);assert(blocks_gamepad());observe_controller_neutral(true);assert(!blocks_gamepad());
    poll();translated(0xE7,{});assert(snapshot[13]==0); // Close needs no pending keyup poll.
    std::puts("PASS: paced Unicode/control down/up snapshots, stable256-VK queries, pairs/canaries, focus/cancel, bounds and controller release quarantine");
}
