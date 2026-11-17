#include "../../shims/game/text_dialog_service.h"
#include <array>
#include <cassert>
#include <functional>
#include <iostream>
#include <string>
#include <thread>
#include <utility>
#include <vector>

using shim::game::TextDialogService;
namespace input=shim::text_input;
namespace {
void reset_input(){input::end_context();input::observe_controller_neutral(true);assert(!input::blocks_gamepad());}
struct Answer {bool accepted;std::u16string text;};
struct FakeDialog final : shim::game::TextDialog {
    TextDialogService& service;uint32_t object;
    bool focused=true,readable=true,auto_close=false;
    unsigned min=1,max=20,prompts=0,clears=0,validations=0,confirms=0,backs=0,text_reads=0;
    std::u16string editor=u"OldName";
    std::vector<Answer> answers;
    std::vector<std::string> prefills,errors;
    std::vector<bool> retries;
    std::vector<std::string> events;
    std::function<void()> on_prompt,on_foreground,on_text,on_minimum,on_maximum,on_clear,on_valid,on_error;
    unsigned minimum_reads=0,maximum_reads=0;
    FakeDialog(TextDialogService& owner,uint32_t id):service(owner),object(id){}
    bool foreground()override{if(on_foreground)on_foreground();return focused;}
    bool text(std::string& out,std::string& error)override{
        ++text_reads;if(on_text)on_text();
        if(!readable){error="Synthetic unreadable original text";return false;}
        out.assign(editor.begin(),editor.end());return true;
    }
    unsigned minimum()override{++minimum_reads;if(on_minimum)on_minimum();return min;}
    unsigned maximum()override{++maximum_reads;if(on_maximum)on_maximum();return max;}
    bool prompt(const std::string& initial,unsigned low,unsigned high,bool retry,std::u16string& result)override{
        assert(low==min&&high==(max&&max<62?max:62));
        prefills.push_back(initial);retries.push_back(retry);++prompts;events.push_back("prompt");
        assert(prompts<=answers.size());const auto answer=answers[prompts-1];
        if(on_prompt)on_prompt();result=answer.text;return answer.accepted;
    }
    void clear()override{++clears;events.push_back("clear");editor.clear();if(on_clear)on_clear();}
    bool valid()override{++validations;events.push_back("valid");if(on_valid)on_valid();return editor.size()>=min&&editor.size()<=(max&&max<62?max:62);}
    void command(bool accept)override{events.push_back(accept?"confirm":"back");if(accept)++confirms;else ++backs;if(auto_close)service.closed(object);}
    void error(const std::string& message)override{errors.push_back(message);if(on_error)on_error();}
    // Model the original editor's public input contract: its own whitelist and
    // length validation control accepted characters. This never replaces text
    // by assigning the native answer directly.
    void keyboard_frame(bool foreground=true){
        std::array<uint8_t,256> state{};input::poll_keyboard(state.data(),foreground);
        char16_t chars[2]{};int count=0;
        if(input::unicode_packet(0xE7,0,state.data(),chars,2,count)&&count==1){
            const char16_t c=chars[0];
            if(((c>=u'A'&&c<=u'Z')||(c>=u'a'&&c<=u'z')||c==u' '||c==u'-')&&editor.size()<(max&&max<62?max:62)){
                events.push_back("character");editor+=c;
            }
        }
    }
    void drain(){
        unsigned frames=0;
        while(input::pending()){assert(++frames<1100);keyboard_frame();service.updated(object,*this);}
        service.updated(object,*this);
    }
};

void deferred_accept_and_filter(){
    reset_input();TextDialogService service;FakeDialog d(service,0x1000);d.max=3;d.min=2;d.answers={{true,u"A1B2C3D"}};
    // Construction/update alone never requests a keyboard. Only readiness arms.
    service.updated(d.object,d);assert(!d.prompts&&!input::blocks_gamepad());
    service.opened(d.object);d.focused=false;service.updated(d.object,d);assert(!d.prompts&&!d.text_reads);
    d.focused=true;service.opened(d.object);service.updated(d.object,d);
    assert(d.prompts==1&&d.clears==1&&d.editor.empty()&&d.prefills[0]=="OldName"&&!d.retries[0]);
    service.opened(d.object);service.updated(d.object,d);assert(d.prompts==1&&input::blocks_gamepad());
    input::observe_controller_neutral(true);assert(input::blocks_gamepad());
    d.drain();assert(d.editor==u"ABC"&&d.confirms==1&&!d.backs&&d.validations==1);
    for(int i=0;i<4;++i)service.updated(d.object,d);assert(d.confirms==1&&d.prompts==1);
    assert(d.events.front()=="prompt"&&d.events[1]=="clear"&&d.events.back()=="confirm");
    input::observe_controller_neutral(false);assert(input::blocks_gamepad());service.closed(d.object);assert(input::blocks_gamepad());
    input::observe_controller_neutral(true);assert(!input::blocks_gamepad());
}
void cancel_and_invalid_retry(){
    reset_input();TextDialogService service;FakeDialog cancelled(service,1);cancelled.answers={{false,{}}};cancelled.auto_close=true;
    service.opened(1);service.updated(1,cancelled);assert(cancelled.backs==1&&!cancelled.confirms&&!cancelled.clears&&cancelled.editor==u"OldName");
    assert(!input::pending()&&input::blocks_gamepad());input::observe_controller_neutral(true);assert(!input::blocks_gamepad());
    FakeDialog d(service,2);d.min=2;d.answers={{true,u"123"},{true,u"Valid"}};
    service.opened(2);service.updated(2,d);d.drain();assert(d.editor.empty()&&!d.confirms&&d.validations==1&&d.prompts==1);
    // Retry waits for release quarantine; then uses the original current text.
    input::observe_controller_neutral(true);service.updated(2,d);assert(d.prompts==2&&d.retries[1]&&d.prefills[1].empty());
    d.drain();assert(d.editor==u"Valid"&&d.confirms==1&&d.clears==2);service.closed(2);input::observe_controller_neutral(true);
    FakeDialog malformed(service,3);malformed.answers={{true,std::u16string(1,char16_t(0xD800))},{true,u"OK"}};
    service.opened(3);service.updated(3,malformed);assert(malformed.errors.size()==1&&!input::pending()&&!malformed.confirms);
    input::observe_controller_neutral(true);service.updated(3,malformed);assert(malformed.prompts==2&&malformed.retries[1]);
    malformed.drain();assert(malformed.editor==u"OK"&&malformed.confirms==1);service.closed(3);input::observe_controller_neutral(true);
}
void retired_prompt_and_reuse(){
    reset_input();TextDialogService service;FakeDialog old(service,0x2000);old.answers={{true,u"Stale"}};
    old.on_prompt=[&]{service.closed(old.object);service.opened(old.object);};
    service.opened(old.object);service.updated(old.object,old);assert(old.prompts==1&&!old.clears&&!old.confirms&&!input::pending());
    input::observe_controller_neutral(true);
    FakeDialog fresh(service,old.object);fresh.answers={{true,u"Fresh"}};service.updated(fresh.object,fresh);fresh.drain();
    assert(fresh.editor==u"Fresh"&&fresh.confirms==1&&old.editor==u"OldName");service.closed(fresh.object);input::observe_controller_neutral(true);
    // Destruction/exit while typing discards queued data and a delivered latch
    // even if no further GetKeyboardState poll will happen in this context.
    FakeDialog typing(service,7);typing.answers={{true,u"Pending"}};service.opened(7);service.updated(7,typing);typing.keyboard_frame();assert(input::pending());
    const auto retained=typing.editor;service.closed(7);assert(!input::pending());typing.keyboard_frame();assert(typing.editor==retained&&!typing.confirms);
    input::observe_controller_neutral(true);service.opened(7);typing.answers.push_back({false,{}});service.updated(7,typing);assert(typing.prompts==2&&typing.backs==1);service.closed(7);input::observe_controller_neutral(true);
}
void errors_and_owner_serialization(){
    reset_input();TextDialogService service;FakeDialog unreadable(service,8);unreadable.readable=false;service.opened(8);service.updated(8,unreadable);assert(unreadable.errors.size()==1&&!unreadable.prompts&&!input::blocks_gamepad());
    FakeDialog impossible(service,9);impossible.min=63;impossible.max=0;service.opened(9);service.updated(9,impossible);assert(impossible.errors.size()==1&&!impossible.prompts);
    FakeDialog a(service,10),b(service,11);a.answers={{true,u"First"}};b.answers={{true,u"Second"}};service.opened(10);service.opened(11);service.updated(10,a);service.updated(11,b);assert(a.prompts==1&&!b.prompts);
    a.drain();service.updated(11,b);assert(!b.prompts);service.closed(10);input::observe_controller_neutral(true);service.updated(11,b);b.drain();assert(b.confirms==1);service.closed(11);input::observe_controller_neutral(true);
}
void tokens_and_reentrant_provider_retirement(){
    reset_input();TextDialogService service;
    assert(!service.token(42));service.opened(42);const auto old_token=service.token(42);assert(old_token);service.opened(42);assert(service.token(42)==old_token);
    service.closed(42,0);assert(service.token(42)==old_token);service.closed(42,old_token);assert(!service.token(42));
    service.opened(42);const auto new_token=service.token(42);assert(new_token>old_token);
    FakeDialog replacement(service,42);replacement.answers={{true,u"New"}};service.updated(42,replacement);assert(input::pending());
    service.closed(42,old_token);assert(service.token(42)==new_token&&input::pending());replacement.drain();assert(replacement.confirms==1);service.closed(42,new_token);input::observe_controller_neutral(true);
    // Every callback may synchronously retire/reuse the guest address. The old
    // generation must stop before calling another original method or closing
    // its replacement. This also checks no service mutex crosses a provider.
    for(unsigned boundary=0;boundary<7;++boundary){
        FakeDialog old(service,100+boundary);old.answers={{true,u"Old"}};
        uint64_t original_token=0,replacement_token=0;
        auto replace=[&]{service.closed(old.object,original_token);service.opened(old.object);replacement_token=service.token(old.object);assert(replacement_token>original_token);};
        if(boundary==0)old.on_foreground=replace;
        if(boundary==1){old.readable=false;old.on_text=replace;}
        if(boundary==2)old.on_minimum=replace;
        if(boundary==3){old.min=63;old.on_maximum=replace;}
        if(boundary==4)old.on_clear=replace;
        if(boundary==5)old.on_valid=replace;
        if(boundary==6){old.readable=false;old.on_error=replace;}
        service.opened(old.object);original_token=service.token(old.object);service.updated(old.object,old);
        if(boundary==5){for(unsigned frames=0;input::pending();++frames){assert(frames<20);old.keyboard_frame();}service.updated(old.object,old);}
        assert(replacement_token&&service.token(old.object)==replacement_token&&!old.confirms&&!old.backs&&!input::pending());
        if(boundary==0)assert(!old.text_reads);
        if(boundary==1)assert(old.errors.empty());
        if(boundary==2)assert(!old.maximum_reads);
        if(boundary==3)assert(old.errors.empty());
        if(boundary==4)assert(old.clears==1);
        input::observe_controller_neutral(true);
        FakeDialog fresh(service,old.object);fresh.answers={{false,{}}};service.updated(fresh.object,fresh);assert(fresh.prompts==1&&fresh.backs==1);service.closed(fresh.object,replacement_token);input::observe_controller_neutral(true);
    }
    FakeDialog blocked(service,500);blocked.answers={{true,u"Late"}};
    service.opened(500);const auto blocked_token=service.token(500);
    blocked.on_prompt=[&]{std::thread closer([&]{service.closed(500,blocked_token);service.opened(500);});closer.join();};
    service.updated(500,blocked);assert(blocked.prompts==1&&!blocked.clears&&!blocked.confirms&&!input::pending()&&service.token(500)>blocked_token);
    service.closed(500);input::observe_controller_neutral(true);
}
}
int main(){deferred_accept_and_filter();cancel_and_invalid_retry();retired_prompt_and_reuse();errors_and_owner_serialization();tokens_and_reentrant_provider_retirement();reset_input();std::puts("PASS: actual text queue/original-filter lifecycle, focus/readiness, accept/back/retry, stale prompt generation, close/reopen and controller quarantine");}
