#pragma once
#include "../input/text_input.h"
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>

namespace shim::game {
// Host-side orchestration only. The adapter calls the original dialog's public
// methods; characters continue through the original editor's validation path.
struct TextDialog {
    virtual ~TextDialog()=default;
    virtual bool foreground()=0;
    virtual bool text(std::string&,std::string& error)=0;
    virtual unsigned minimum()=0;
    virtual unsigned maximum()=0;
    virtual bool prompt(const std::string& initial,unsigned minimum,unsigned maximum,
                        bool retry,std::u16string& result)=0;
    virtual void clear()=0;
    virtual bool valid()=0;
    virtual void command(bool accept)=0;
    virtual void error(const std::string&)=0;
};

class TextDialogService {
    enum class Phase {Armed,Prompting,Typing,Posted};
    struct Session {uint32_t object;uint64_t token;Phase phase=Phase::Armed;bool retry=false;};
    std::mutex mutex_;
    std::unordered_map<uint32_t,std::shared_ptr<Session>> sessions_;
    std::shared_ptr<Session> owner_;
    uint64_t next_token_=1;
    bool current(const std::shared_ptr<Session>& session) const {
        const auto found=sessions_.find(session->object);
        return found!=sessions_.end()&&found->second==session;
    }
    bool live(const std::shared_ptr<Session>& session) {
        std::lock_guard lock(mutex_);return current(session);
    }
    void retire_locked(const std::shared_ptr<Session>& session) {
        if(!current(session))return;
        if(owner_==session){text_input::end_context();owner_.reset();}
        sessions_.erase(session->object);
    }
    void retire(const std::shared_ptr<Session>& session) {
        std::lock_guard lock(mutex_);retire_locked(session);
    }
public:
    void opened(uint32_t object) {
        std::lock_guard lock(mutex_);
        if(next_token_&&!sessions_.count(object))sessions_[object]=std::make_shared<Session>(Session{object,next_token_++});
    }
    uint64_t token(uint32_t object) {
        std::lock_guard lock(mutex_);
        const auto found=sessions_.find(object);
        return found==sessions_.end()?0:found->second->token;
    }
    void closed(uint32_t object,uint64_t expected_token) {
        if(!expected_token)return;
        std::lock_guard lock(mutex_);const auto found=sessions_.find(object);
        if(found!=sessions_.end()&&found->second->token==expected_token)retire_locked(found->second);
    }
    void closed(uint32_t object) {closed(object,token(object));}
    void updated(uint32_t object,TextDialog& dialog) {
        std::shared_ptr<Session> session;
        Phase phase;
        {
            std::lock_guard lock(mutex_);
            const auto found=sessions_.find(object);
            if(found==sessions_.end())return;
            session=found->second;phase=session->phase;
            if(owner_&&owner_!=session)return;
        }
        const bool foreground=dialog.foreground();
        if(!live(session)||!foreground)return;
        if(phase==Phase::Armed) {
            std::string initial,error;
            const bool readable=dialog.text(initial,error);
            if(!live(session))return;
            if(!readable){dialog.error(error);retire(session);return;}
            const unsigned minimum=dialog.minimum();
            if(!live(session))return;
            const unsigned requested=dialog.maximum();
            if(!live(session))return;
            const unsigned maximum=requested&&requested<62?requested:62;
            if(minimum>maximum){dialog.error("Unsupported text length limits");retire(session);return;}
            bool retry=false;
            {
                std::lock_guard lock(mutex_);
                if(!current(session)||session->phase!=Phase::Armed||
                   (owner_&&owner_!=session)||!text_input::begin_prompt())return;
                owner_=session;session->phase=Phase::Prompting;
                retry=session->retry;
            }
            std::u16string text;
            const bool accepted=dialog.prompt(initial,minimum,maximum,retry,text);
            {
                std::lock_guard lock(mutex_);
                if(!current(session))return; // A destroyed dialog cannot receive the result.
            }
            if(!accepted) {
                {
                    std::lock_guard lock(mutex_);
                    if(!current(session))return;
                    text_input::cancel_prompt();
                    session->phase=Phase::Posted;
                }
                if(!live(session))return;
                dialog.command(false); // Original Back/Escape result pipeline.
                return;
            }
            if(!live(session))return;
            dialog.clear(); // Original bounded editor Clear, never an unfiltered SetText.
            {
                std::lock_guard lock(mutex_);
                if(!current(session))return;
                if(!text_input::submit(text,0,error)) {
                    text_input::cancel_prompt();session->phase=Phase::Armed;session->retry=true;
                } else session->phase=Phase::Typing;
            }
            if(!error.empty()&&live(session))dialog.error(error);
        } else if(phase==Phase::Typing&&!text_input::pending()) {
            if(!live(session))return;
            const bool valid=dialog.valid();
            {
                std::lock_guard lock(mutex_);
                if(!current(session)||session->phase!=Phase::Typing)return;
                session->phase=valid?Phase::Posted:Phase::Armed;session->retry=!valid;
            }
            if(valid&&live(session))dialog.command(true); // Original Confirm/Enter; original callbacks close it.
        }
    }
};
}
