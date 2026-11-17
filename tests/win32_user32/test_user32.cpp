// Real user32/core/guest runtime with deterministic SDL/platform input boundaries.
#include <SDL3/SDL.h>
#include "recomp/host.h"
#include "../../shims/shim.h"
#include "../../shims/input/text_input.h"
#include "../../platform/platform.h"
#include "../../shims/input/host_input.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <array>
#include <vector>
#include <thread>
namespace {
uint32_t teb, thread_id=1;
bool on_main=false, cursor_visible=true, deny_creation=false;
uint32_t wait_result=258;
uint32_t host_created=0, host_destroyed=0;
Uint64 input_ticks=123;
unsigned main_dispatches=0;
std::array<bool,SDL_SCANCODE_COUNT> keys{};
SDL_Keymod modifiers=SDL_KMOD_NONE;
SDL_Window* fake_window=reinterpret_cast<SDL_Window*>(0x1234);
std::vector<uint32_t> seen;
uint32_t monitor_calls=0,monitor_callback_result=1,monitor_rectangle=0;
std::array<uint32_t,4> monitor_args{},monitor_bounds{};
uint32_t wide(const std::string& s){const uint32_t n=uint32_t(shim::to_utf16(s).size()+1),p=rt::heap_alloc(n*2,true);shim::copy_out_w(p,n,s);return p;}
uint32_t call(X86& cpu,const char* name,std::initializer_list<uint32_t> args){const auto target=shim::resolve_export("user32.dll",name,0);assert(target);return rt::invoke(&cpu,target,args,true);}
void monitor_proc(X86* cpu) {
 ++monitor_calls;for(unsigned i=0;i<4;++i)monitor_args[i]=rd32(cpu->esp+4+4*i);
 monitor_rectangle=monitor_args[2];assert(rt::heap_size(monitor_rectangle)>=16);
 for(unsigned i=0;i<4;++i)monitor_bounds[i]=rd32(monitor_rectangle+4*i);
 // Real guest callbacks may reenter user32 without retaining desktop locks.
 const uint32_t info=rt::heap_alloc(40,true);wr32(info,40);
 assert(call(*cpu,"GetMonitorInfoA",{monitor_args[0],info}));assert(rd32(info+12)==1920);
 rt::heap_free(info);cpu->eax=monitor_callback_result;cpu->esp+=20;
}
void window_proc(X86* cpu){const uint32_t msg=rd32(cpu->esp+8);seen.push_back(msg);cpu->eax=msg==0x81?uint32_t(!deny_creation):msg==0x404?99:0;cpu->esp+=20;}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"main.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
SDL_InitFlags SDL_WasInit(SDL_InitFlags flags){return flags;}
bool SDL_RunOnMainThread(SDL_MainThreadCallback cb,void* data,bool){assert(!on_main);++main_dispatches;on_main=true;cb(data);on_main=false;return true;}
const bool* SDL_GetKeyboardState(int* n){assert(on_main);*n=SDL_SCANCODE_COUNT;return keys.data();}
SDL_Window* SDL_GetKeyboardFocus(){assert(on_main);return fake_window;}
SDL_Keymod SDL_GetModState(){assert(on_main);return modifiers;}
SDL_MouseButtonFlags SDL_GetMouseState(float* x,float* y){assert(on_main);*x=10.5f;*y=20.5f;return SDL_BUTTON_LMASK;}
SDL_Window* SDL_GetMouseFocus(){assert(on_main);return fake_window;}
bool SDL_GetWindowSize(SDL_Window*,int* w,int* h){assert(on_main);*w=400;*h=300;return true;}
Uint64 SDL_GetTicks(){return input_ticks;}
bool SDL_SetWindowTitle(SDL_Window*,const char*){assert(on_main);return true;}
bool SDL_ShowCursor(){assert(on_main);cursor_visible=true;return true;}
bool SDL_HideCursor(){assert(on_main);cursor_visible=false;return true;}
SDL_Cursor* SDL_CreateSystemCursor(SDL_SystemCursor){assert(on_main);return reinterpret_cast<SDL_Cursor*>(0x4567);}
bool SDL_SetCursor(SDL_Cursor* cursor){assert(on_main);return cursor!=nullptr;}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return thread_id;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
namespace platform {
Window create_window(int,int,const char*){++host_created;return fake_window;}
void destroy_window(Window){++host_destroyed;}
void show_window(Window,bool){}void set_window_size(Window,int,int){}
void display_size(int* w,int* h){*w=1920;*h=1080;}
const std::vector<DisplayMode>& display_modes(){static const std::vector<DisplayMode> modes={{960,540,60,.5f},{1920,1080,60,1}};return modes;}
}
STDCALL(kernel32, WaitForMultipleObjects, 4) {
 assert(a[0]==1 && a[1] && a[3]==0);return wait_result;
}
void keyboard_translation_tests(X86& cpu){
 const uint32_t state=rt::heap_alloc(256,true),out=rt::heap_alloc(16,true);
 auto map=[&](uint32_t code,uint32_t type){const auto stack=cpu.esp;const auto result=call(cpu,"MapVirtualKeyA",{code,type});assert(cpu.esp==stack);return result;};
 assert(map('A',0)==0x1E&&map(0x1E,1)=='A'&&map('A',2)=='A');
 assert(map(0x10,0)==0x2A&&map(0xA1,0)==0x36);
 assert(map(0xE01D,1)==0x11&&map(0xE01D,3)==0xA3&&map(0xA3,4)==0xE01D&&map(0xA3,0)==0x1D);
 assert(map(0xE038,3)==0xA5&&map(0xE01C,1)==13);
 assert(map(0x24,4)==0xE047&&map(0x67,4)==0x47&&map(0x47,1)==0x24&&map(0xE047,1)==0x24);
 assert(map(0x90,4)==0xE045&&map(0x45,1)==0x90);
 assert(map(0xBD,2)=='-'&&map(0xBB,2)=='='&&map(0xDE,2)=='\'');
 assert(!map(0xFFFF,0)&&!map('A',5)&&!map(0xFFFF,1));
 auto translate=[&](uint32_t vk,uint32_t scan=0,uint32_t flags=0,uint32_t input=0){
  std::memset(rt::host_ptr(out),0xA5,16);const auto stack=cpu.esp;
  const auto result=call(cpu,"ToUnicode",{vk,scan,input?input:state,out+2,1,flags});assert(cpu.esp==stack&&rd16(out)==0xA5A5&&rd32(out+4)==0xA5A5A5A5);return result;
 };
 for(uint32_t letter='A';letter<='Z';++letter){
  std::memset(rt::host_ptr(state),0,256);assert(translate(letter)==1&&rd16(out+2)==letter+32);
  wr8(state+0x10,0x80);assert(translate(letter)==1&&rd16(out+2)==letter);
  wr8(state+0x14,1);assert(translate(letter)==1&&rd16(out+2)==letter+32);
  wr8(state+0x10,0);assert(translate(letter)==1&&rd16(out+2)==letter);
 }
 std::memset(rt::host_ptr(state),0,256);
 for(const auto& pair:std::array<std::array<uint32_t,3>,5>{{{{'1','1','!'}},{{'2','2','@'}},{{0xBD,'-','_'}},{{0xDB,'[','{'}},{{0xDC,'\\','|'}}}}){
  assert(translate(pair[0])==1&&rd16(out+2)==pair[1]);wr8(state+0xA1,0x80);assert(translate(pair[0])==1&&rd16(out+2)==pair[2]);wr8(state+0xA1,0);
 }
 wr8(state+0x11,0x80);assert(translate('C')==1&&rd16(out+2)==3);assert(translate(13)==1&&rd16(out+2)==10);
 assert(translate(8)==1&&rd16(out+2)==127);assert(!translate('2')&&rd16(out+2)==0xA5A5);
 wr8(state+0x10,0x80);assert(translate('2')==1&&rd16(out+2)==0);assert(translate('6')==1&&rd16(out+2)==30);assert(translate(0xBD)==1&&rd16(out+2)==31);
 std::memset(rt::host_ptr(state),0,256);assert(translate(0x61)==1&&rd16(out+2)=='1');wr8(state+0x90,1);assert(translate(0x61)==1&&rd16(out+2)=='1');
 assert(translate('A',0,4)==1&&rd16(out+2)=='a'); // No state mutation or consumption.
 assert(translate('A',0,4)==1&&rd16(out+2)=='a');assert(!translate(0x70)&&rd16(out+2)==0xA5A5);
 assert(!translate('A',0,2)&&rd16(out+2)==0xA5A5);wr8(state+0x12,0x80);assert(!translate('A')&&rd16(out+2)==0xA5A5);wr8(state+0x12,0);
 // Real game sequence consumes a full256-key snapshot, including Caps/Shift.
 keys[SDL_SCANCODE_A]=true;keys[SDL_SCANCODE_LSHIFT]=true;modifiers=SDL_KMOD_CAPS|SDL_KMOD_LSHIFT;
 assert(call(cpu,"GetKeyboardState",{state}));assert(translate('A',map('A',0))==1&&rd16(out+2)=='a');keys.fill(false);modifiers=SDL_KMOD_NONE;
 std::memset(rt::host_ptr(out),0xA5,16);
 for(uint32_t capacity:{0u,0xFFFFFFFFu})assert(!call(cpu,"ToUnicode",{'A',0,state,out+2,capacity,0})&&shim::last_error()==shim::ERROR_INVALID_PARAMETER&&rd32(out)==0xA5A5A5A5);
 assert(!call(cpu,"ToUnicode",{'A',0,1,out+2,1,0})&&shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"ToUnicode",{'A',0,state,0,1,0}));assert(!call(cpu,"ToUnicode",{'A',0,state,0xFFFFFFFE,2,0}));
 assert(!call(cpu,"ToUnicode",{0x100,0,state,out+2,1,0})&&rd16(out+2)==0xA5A5);
 assert(call(cpu,"ToUnicode",{'A',0,0,out+2,1,0})==1&&rd16(out+2)=='a');
 rt::heap_free(state);rt::heap_free(out);
}
void text_input_integration_tests(X86& cpu){
 const uint32_t state=rt::heap_alloc(256,true),out=rt::heap_alloc(16,true);std::string error;
 assert(shim::text_input::begin_prompt());assert(shim::text_input::submit(u"aa",1,error));assert(shim::text_input::send_control(13,error));
 for(const auto key:std::array<uint32_t,4>{{8,0xE7,0xE7,13}}){
  const uint16_t expected=key==0xE7?'a':uint16_t(key);
  const auto stack=cpu.esp;assert(call(cpu,"GetKeyboardState",{state})&&cpu.esp==stack&&rd8(state+key)==0x80);
  for(uint32_t vk=0;vk<256;++vk)assert(bool(call(cpu,"GetKeyState",{vk})&0x8000)==bool(rd8(state+vk)&0x80));
  assert(call(cpu,"GetAsyncKeyState",{key})==0x8001);assert(call(cpu,"GetAsyncKeyState",{key})==0x8000);
  for(int repeat=0;repeat<3;++repeat){std::memset(rt::host_ptr(out),0xA5,16);assert(call(cpu,"ToUnicode",{key,call(cpu,"MapVirtualKeyA",{key,0}),state,out+2,3,0})==1);assert(rd16(out)==0xA5A5&&rd16(out+2)==expected&&rd32(out+4)==0xA5A5A5A5&&cpu.esp==stack);}
  assert(call(cpu,"GetKeyboardState",{state})&&rd8(state+key)==0);assert(!call(cpu,"GetKeyState",{key}));assert(!call(cpu,"GetAsyncKeyState",{key}));
  std::memset(rt::host_ptr(out),0xA5,16);assert(!call(cpu,"ToUnicode",{key,call(cpu,"MapVirtualKeyA",{key,0}),state,out+2,3,0})&&rd32(out)==0xA5A5A5A5);
 }
 assert(shim::text_input::blocks_gamepad());shim::text_input::observe_controller_neutral(true);assert(!shim::text_input::blocks_gamepad());
 assert(shim::text_input::begin_prompt());shim::text_input::cancel_prompt();assert(call(cpu,"GetKeyboardState",{state})&&!call(cpu,"GetKeyState",{0xE7}));shim::text_input::observe_controller_neutral(true);
 rt::heap_free(state);rt::heap_free(out);
}
void snapshot_caching_tests(X86& cpu){
 const auto state=rt::heap_alloc(256,true);keys.fill(false);modifiers=SDL_KMOD_NONE;
 shim::invalidate_host_input_snapshot();const auto before=main_dispatches;
 assert(call(cpu,"GetKeyboardState",{state}));
 for(unsigned key=0;key<256;++key)assert(bool(call(cpu,"GetKeyState",{key})&0x8000)==bool(rd8(state+key)&0x80));
 assert(main_dispatches==before+1); // One physical snapshot for an entire editor sweep.
 keys[SDL_SCANCODE_A]=true;shim::invalidate_host_input_snapshot();
 assert(call(cpu,"GetKeyState",{'A'})==0x8000&&main_dispatches==before+2);
 input_ticks+=4;assert(call(cpu,"GetKeyState",{'A'})==0x8000&&main_dispatches==before+2);
 input_ticks+=1;assert(call(cpu,"GetKeyState",{'A'})==0x8000&&main_dispatches==before+3);
 assert(call(cpu,"GetKeyboardState",{state})&&main_dispatches==before+4); // Explicit polls refresh.
 keys.fill(false);shim::invalidate_host_input_snapshot();rt::heap_free(state);
}
int main(){
 assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);X86 cpu{};cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 keyboard_translation_tests(cpu);
 text_input_integration_tests(cpu);
 snapshot_caching_tests(cpu);
 const uint32_t buffer=rt::heap_alloc(2048,true),wc=rt::heap_alloc(40,true),title=wide("Rally \xF0\x9F\x8F\x81"),cls=wide("RallyClass");
 // Actual startup shape: pre-Vista NONCLIENTMETRICSW is exactly 500 bytes.
 std::memset(rt::host_ptr(buffer),0xA5,1024);wr32(buffer,500);
 assert(call(cpu,"SystemParametersInfoW",{41,500,buffer,0}));
 assert(rd32(buffer)==500 && int32_t(rd32(buffer+24))<0 && int32_t(rd32(buffer+408))<0);
 assert(shim::from_utf16(buffer+436)=="Segoe UI" && rd32(buffer+500)==0xA5A5A5A5);
 wr32(buffer+4,3);wr32(buffer+408,uint32_t(-16));shim::copy_out_w(buffer+436,32,"Arial");
 assert(call(cpu,"SystemParametersInfoW",{42,500,buffer,0}));
 const uint32_t ansi_metrics=buffer+1024;std::memset(rt::host_ptr(ansi_metrics),0xA5,512);wr32(ansi_metrics,340);
 assert(call(cpu,"SystemParametersInfoA",{41,340,ansi_metrics,0}));
 assert(rd32(ansi_metrics+4)==3 && int32_t(rd32(ansi_metrics+280))==-16 && std::string(rt::host_str(ansi_metrics+308))=="Arial");
 assert(rd32(ansi_metrics+340)==0xA5A5A5A5);
 std::memset(rt::host_ptr(buffer),0xA5,512);wr32(buffer,504);assert(call(cpu,"SystemParametersInfoW",{41,504,buffer,0}));
 assert(rd32(buffer+500)==4 && rd32(buffer+504)==0xA5A5A5A5);
 wr32(buffer+500,uint32_t(-1));assert(!call(cpu,"SystemParametersInfoW",{42,504,buffer,0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(buffer,499);assert(!call(cpu,"SystemParametersInfoW",{41,499,buffer,0}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(buffer,500);assert(!call(cpu,"SystemParametersInfoW",{41,504,buffer,0}));
 assert(!call(cpu,"SystemParametersInfoW",{41,500,0,0}));
 assert(call(cpu,"SystemParametersInfoW",{31,92,buffer,0}));assert(shim::from_utf16(buffer+28)=="Segoe UI");
 assert(call(cpu,"SystemParametersInfoA",{31,60,buffer,0}));wr32(buffer,uint32_t(-18));shim::copy_out(buffer+28,32,"Tahoma");
 assert(call(cpu,"SystemParametersInfoA",{34,60,buffer,0}));
 wr32(buffer,108);assert(call(cpu,"SystemParametersInfoW",{45,108,buffer,0}));
 assert(int32_t(rd32(buffer+16))==-18 && shim::from_utf16(buffer+44)=="Tahoma");
 assert(call(cpu,"SystemParametersInfoW",{48,0,buffer,0}));assert(rd32(buffer+8)==1920 && rd32(buffer+12)==1080);
 wr32(buffer,100);wr32(buffer+4,50);wr32(buffer+8,1800);wr32(buffer+12,1000);
 assert(call(cpu,"SystemParametersInfoA",{47,0,buffer,0}));
 assert(call(cpu,"SystemParametersInfoW",{48,0,buffer,0}));assert(rd32(buffer)==100 && rd32(buffer+4)==50 && rd32(buffer+8)==1800);
 wr32(buffer,104);assert(call(cpu,"GetMonitorInfoW",{0x10001,buffer}));assert(rd32(buffer+20)==100 && rd32(buffer+24)==50 && rd32(buffer+28)==1800 && rd32(buffer+32)==1000);
 assert(call(cpu,"SystemParametersInfoA",{10,0,buffer,0}) && rd32(buffer)==31);
 assert(call(cpu,"SystemParametersInfoW",{0x100A,0,buffer,0}) && rd32(buffer)==1);
 wr32(buffer,0xA5A5A5A5);assert(!call(cpu,"SystemParametersInfoA",{0xDEAD,0,buffer,0}));assert(rd32(buffer)==0xA5A5A5A5 && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 assert(!call(cpu,"SystemParametersInfoW",{6,5,0,1}));assert(shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 assert(call(cpu,"SystemParametersInfoW",{5,0,buffer,0}) && rd32(buffer)==3);

 // Named clipboard formats are stable process-local identifiers. ANSI uses
 // the guest CP1252 and shares Unicode names/case folding with the W API.
 const uint32_t clipboard=call(cpu,"RegisterClipboardFormatW",{wide("WRC4 Settings")});assert(clipboard==0xC000);
 assert(call(cpu,"RegisterClipboardFormatA",{rt::guest_strdup("wrc4 SETTINGS")})==clipboard);
 const uint32_t euro=call(cpu,"RegisterClipboardFormatA",{rt::guest_strdup("R\xE9" "sum\xE9\x80")});
 assert(euro==clipboard+1 && call(cpu,"RegisterClipboardFormatW",{wide("RÉSUMÉ€")})==euro);
 const uint32_t greek=call(cpu,"RegisterClipboardFormatW",{wide("αλφα")});
 assert(call(cpu,"RegisterClipboardFormatW",{wide("ΑΛΦΑ")})==greek);
 const uint32_t deseret=call(cpu,"RegisterClipboardFormatW",{wide("\xF0\x90\x90\xA8")});
 assert(call(cpu,"RegisterClipboardFormatW",{wide("\xF0\x90\x90\x80")})==deseret);
 std::memset(rt::host_ptr(buffer),0xA5,64);
 assert(call(cpu,"GetClipboardFormatNameW",{clipboard,buffer,64})==13 && shim::from_utf16(buffer)=="WRC4 Settings");
 assert(rd16(buffer+28)==0xA5A5);
 std::memset(rt::host_ptr(buffer),0xA5,64);
 assert(call(cpu,"GetClipboardFormatNameA",{euro,buffer,64})==7);
 assert(std::string(rt::host_str(buffer))==std::string("R\xE9" "sum\xE9\x80") && rd8(buffer+8)==0xA5);
 std::memset(rt::host_ptr(buffer),0xA5,64);
 assert(call(cpu,"GetClipboardFormatNameW",{clipboard,buffer,4})==3 && shim::from_utf16(buffer)=="WRC");assert(rd16(buffer+8)==0xA5A5);
 assert(!call(cpu,"GetClipboardFormatNameA",{clipboard,buffer,1}) && !rd8(buffer));
 wr32(buffer,0xA5A5A5A5);assert(!call(cpu,"GetClipboardFormatNameW",{1,buffer,10}) && rd32(buffer)==0xA5A5A5A5);
 assert(!call(cpu,"GetClipboardFormatNameA",{0xFFFF,buffer,10}));
 assert(!call(cpu,"GetClipboardFormatNameA",{clipboard,0x1234,10}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"GetClipboardFormatNameW",{clipboard,buffer,0}));
 assert(!call(cpu,"GetClipboardFormatNameW",{clipboard,buffer,0xFFFFFFFF}));
 assert(!call(cpu,"RegisterClipboardFormatW",{0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"RegisterClipboardFormatA",{0x1234}));
 assert(!call(cpu,"RegisterClipboardFormatA",{rt::guest_strdup("")}));
 assert(!call(cpu,"RegisterClipboardFormatW",{wide(std::string(256,'X'))}));
 const uint32_t longest=call(cpu,"RegisterClipboardFormatA",{rt::guest_strdup(std::string(255,'X'))});assert(longest);
 const uint32_t concurrent_name=wide("wRc4 sEtTiNgS");std::vector<std::thread> workers;
 for(unsigned i=0;i<4;++i)workers.emplace_back([&,stack=rt::vm_alloc(0,0x10000,true)] {
   X86 worker{};worker.esp=stack+0xF000;for(unsigned n=0;n<64;++n)assert(call(worker,"RegisterClipboardFormatW",{concurrent_name})==clipboard);
 });
 for(auto& worker:workers)worker.join();
 // Exercise the inclusive FFFF boundary and deterministic exhaustion without
 // preventing lookups/re-registration of an existing format.
 uint32_t last=longest;
 for(uint32_t id=longest+1;id<=0xFFFF;++id) {
   const uint32_t name=rt::guest_strdup("format-"+std::to_string(id));
   last=call(cpu,"RegisterClipboardFormatA",{name});rt::heap_free(name);assert(last==id);
 }
 assert(last==0xFFFF);
 assert(!call(cpu,"RegisterClipboardFormatA",{rt::guest_strdup("overflow")}) && shim::last_error()==shim::ERROR_NOT_ENOUGH_MEMORY);
 assert(call(cpu,"RegisterClipboardFormatW",{concurrent_name})==clipboard);

 const uint32_t proc=rt::alloc_thunk(window_proc);wr32(wc+4,proc);wr32(wc+12,8);wr32(wc+16,0x400000);wr32(wc+24,32512);wr32(wc+36,cls);
 const uint32_t atom=call(cpu,"RegisterClassW",{wc});assert(atom>=0xC000);
 assert(!call(cpu,"RegisterClassW",{wc}));assert(shim::last_error()==1410);
 const uint32_t hwnd=call(cpu,"CreateWindowExW",{0,cls,title,0,100,200,800,600,0,0,0x400000,0});assert(hwnd);
 assert(host_created==1 && seen==std::vector<uint32_t>({0x81,1}));
 assert(call(cpu,"IsWindow",{hwnd}));assert(!call(cpu,"IsWindow",{0x123}));
 thread_id=2;assert(call(cpu,"GetWindowThreadProcessId",{hwnd,buffer})==1 && rd32(buffer)==0x10);thread_id=1;
 assert(call(cpu,"GetWindowThreadProcessId",{hwnd,0})==1);
 wr32(buffer,0xA5A5A5A5);assert(!call(cpu,"GetWindowThreadProcessId",{0,buffer}) && rd32(buffer)==0xA5A5A5A5 && shim::last_error()==1400);
 assert(call(cpu,"GetClassLongW",{hwnd,uint32_t(-32)})==atom);
 assert(call(cpu,"GetClassLongW",{hwnd,uint32_t(-18)})==8);
 assert(call(cpu,"GetWindowTextW",{hwnd,buffer,512})==8);assert(shim::from_utf16(buffer)=="Rally \xF0\x9F\x8F\x81");
 assert(call(cpu,"FindWindowW",{cls,title})==hwnd);
 call(cpu,"SetWindowLongW",{hwnd,uint32_t(-21),0xABCD});assert(call(cpu,"GetWindowLongA",{hwnd,uint32_t(-21)})==0xABCD);
 call(cpu,"SetWindowLongW",{hwnd,4,0x12345678});assert(call(cpu,"GetWindowLongW",{hwnd,4})==0x12345678);
 assert(!call(cpu,"SetWindowLongW",{hwnd,6,1}));assert(shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 call(cpu,"ShowWindow",{hwnd,1});assert(call(cpu,"GetForegroundWindow",{})==hwnd);
 assert(call(cpu,"SendMessageW",{hwnd,0x404,0,0})==99);assert(call(cpu,"CallWindowProcW",{proc,hwnd,0x404,0,0})==99);
 const uint32_t registered=call(cpu,"RegisterWindowMessageW",{wide("unique")});assert(registered>=0xC000);
 assert(call(cpu,"RegisterWindowMessageA",{rt::guest_strdup("unique")})==registered);
 assert(call(cpu,"PostMessageA",{hwnd,0x404,9,10}));
 assert(call(cpu,"GetQueueStatus",{8})==0x80008);assert(call(cpu,"GetQueueStatus",{8})==0x80000);
 assert(call(cpu,"MsgWaitForMultipleObjects",{0,0,0,0,8})==0);
 wr32(buffer,1);wait_result=0;
 assert(call(cpu,"MsgWaitForMultipleObjects",{1,buffer,0,0,8})==0); // Lower-index signaled handle precedes input.
 wait_result=258;assert(call(cpu,"MsgWaitForMultipleObjects",{1,buffer,0,0,8})==1);
 wait_result=0;assert(call(cpu,"MsgWaitForMultipleObjects",{1,buffer,1,0,8})==0);
 wait_result=258;
 assert(!call(cpu,"PeekMessageW",{buffer,hwnd,0x500,0x600,1}));
 thread_id=2;assert(!call(cpu,"PeekMessageW",{buffer,0,0,0,1}));
 assert(call(cpu,"PostThreadMessageW",{1,0x405,0,0}));assert(!call(cpu,"PostThreadMessageW",{3,0x405,0,0}));
 thread_id=1;assert(call(cpu,"PeekMessageW",{buffer,hwnd,0,0,1}));assert(rd32(buffer)==hwnd && rd32(buffer+4)==0x404);
 assert(call(cpu,"DispatchMessageW",{buffer})==99);
 assert(call(cpu,"PeekMessageW",{buffer,0xFFFFFFFF,0,0,1}));assert(rd32(buffer)==0 && rd32(buffer+4)==0x405);
 assert(call(cpu,"MsgWaitForMultipleObjects",{0,0,0,0,8})==258);
 wr32(buffer,121);wr32(buffer+4,241);assert(call(cpu,"ScreenToClient",{hwnd,buffer}));assert(rd32(buffer)==21 && rd32(buffer+4)==41);
 assert(call(cpu,"GetCursorPos",{buffer}));assert(rd32(buffer)==121 && rd32(buffer+4)==241);
 keys[SDL_SCANCODE_A]=true;modifiers=SDL_KMOD_CAPS;
 shim::invalidate_host_input_snapshot();
 assert(call(cpu,"GetAsyncKeyState",{'A'})==0x8001);assert(call(cpu,"GetAsyncKeyState",{'A'})==0x8000);
 assert(call(cpu,"GetKeyState",{20})==1);assert(call(cpu,"GetKeyboardState",{buffer}));assert(rd8(buffer+'A')==0x80 && rd8(buffer+20)==1);
 keys[SDL_SCANCODE_A]=false;shim::invalidate_host_input_snapshot();assert(call(cpu,"GetAsyncKeyState",{'A'})==0);
 assert(call(cpu,"LoadCursorW",{0,32512})==32512);call(cpu,"SetCursor",{32512});assert(cursor_visible);call(cpu,"SetCursor",{0});assert(!cursor_visible);
 std::memset(rt::host_ptr(buffer),0xA5,224);wr16(buffer+68,220);assert(call(cpu,"EnumDisplaySettingsW",{0,0xFFFFFFFF,buffer}));
 assert(rd16(buffer+68)==220 && rd32(buffer+168)==32 && rd32(buffer+172)==1920 && rd32(buffer+176)==1080 && rd32(buffer+184)==60);assert(rd32(buffer+220)==0xA5A5A5A5);
 wr32(buffer,104);assert(call(cpu,"GetMonitorInfoW",{0x10001,buffer}));assert(rd32(buffer+12)==1920 && rd32(buffer+16)==1080 && rd32(buffer+36)==1);
 assert(shim::from_utf16(buffer+40)=="\\\\.\\DISPLAY1");
 // NULL-HDC enumeration selects intersecting monitors, but callback RECT is
 // the entire monitor (not the selection clip), per MONITORENUMPROC.
 const uint32_t monitor_callback=rt::alloc_thunk(monitor_proc),saved_esp=cpu.esp;
 assert(call(cpu,"EnumDisplayMonitors",{0,0,monitor_callback,0x201A9B84}));
 assert(cpu.esp==saved_esp && monitor_calls==1);
 assert(monitor_args[0]==0x10001 && monitor_args[1]==0 && monitor_args[3]==0x201A9B84);
 assert((monitor_bounds==std::array<uint32_t,4>{{0,0,1920,1080}}) && !rt::heap_size(monitor_rectangle));
 wr32(buffer,1919);wr32(buffer+4,1079);wr32(buffer+8,2200);wr32(buffer+12,1200);
 assert(call(cpu,"EnumDisplayMonitors",{0,buffer,monitor_callback,123}));assert(monitor_calls==2 && monitor_bounds[2]==1920 && rd32(buffer)==1919);
 wr32(buffer,1920);assert(call(cpu,"EnumDisplayMonitors",{0,buffer,monitor_callback,123}));assert(monitor_calls==2);
 wr32(buffer,uint32_t(-100));wr32(buffer+4,uint32_t(-100));wr32(buffer+8,0);wr32(buffer+12,0);
 assert(call(cpu,"EnumDisplayMonitors",{0,buffer,monitor_callback,123}) && monitor_calls==2);
 wr32(buffer,10);wr32(buffer+4,10);wr32(buffer+8,5);wr32(buffer+12,50);
 assert(call(cpu,"EnumDisplayMonitors",{0,buffer,monitor_callback,123}) && monitor_calls==2);
 monitor_callback_result=0;assert(!call(cpu,"EnumDisplayMonitors",{0,0,monitor_callback,0}));
 assert(monitor_calls==3 && !rt::heap_size(monitor_rectangle));monitor_callback_result=1;
 assert(!call(cpu,"EnumDisplayMonitors",{0,0,0,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"EnumDisplayMonitors",{0,0,0x123456,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"EnumDisplayMonitors",{0,0x1234,monitor_callback,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"EnumDisplayMonitors",{0x10101,0,monitor_callback,0}) && shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 assert(call(cpu,"MonitorFromPoint",{0,0,0})==0x10001);
 assert(call(cpu,"MonitorFromPoint",{1919,1079,0})==0x10001);
 assert(!call(cpu,"MonitorFromPoint",{1920,1079,0}));
 assert(!call(cpu,"MonitorFromPoint",{uint32_t(-1),0,0}));
 assert(call(cpu,"MonitorFromPoint",{0x7FFFFFFF,0x7FFFFFFF,2})==0x10001);
 assert(!call(cpu,"MonitorFromPoint",{0,0,3}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 wr32(buffer,uint32_t(-10));wr32(buffer+4,10);wr32(buffer+8,1);wr32(buffer+12,20);
 assert(call(cpu,"MonitorFromRect",{buffer,0})==0x10001);
 wr32(buffer+8,0);assert(!call(cpu,"MonitorFromRect",{buffer,0}));
 assert(call(cpu,"MonitorFromRect",{buffer,1})==0x10001);
 assert(!call(cpu,"MonitorFromRect",{0x1234,0}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(call(cpu,"MonitorFromWindow",{hwnd,0})==0x10001);
 assert(call(cpu,"SetWindowPos",{hwnd,0,2000,2000,0,0,1}));
 assert(!call(cpu,"MonitorFromWindow",{hwnd,0}));
 assert(call(cpu,"MonitorFromWindow",{hwnd,2})==0x10001);
 assert(!call(cpu,"MonitorFromWindow",{0x1234,1}) && shim::last_error()==1400);
 assert(call(cpu,"SetWindowPos",{hwnd,0,100,200,0,0,1}));
 wr32(buffer,40);std::memset(rt::host_ptr(buffer+40),0xA5,4);
 assert(call(cpu,"GetMonitorInfoW",{0x10001,buffer}) && rd32(buffer+40)==0xA5A5A5A5);
 assert(!call(cpu,"GetMonitorInfoW",{0x10001,0x1234}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);
 assert(!call(cpu,"GetMonitorInfoA",{0x1234,buffer}) && shim::last_error()==shim::ERROR_INVALID_PARAMETER);

 assert(!call(cpu,"RegisterDeviceNotificationW",{hwnd,0,0}));assert(shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 assert(!call(cpu,"SetWindowsHookExW",{0,0,0,0}));assert(shim::last_error()==shim::ERROR_NOT_SUPPORTED);
 assert(!call(cpu,"UnregisterClassW",{cls,0x400000}));assert(shim::last_error()==1412);
 assert(call(cpu,"SystemParametersInfoA",{6,4,0,2}));
 assert(call(cpu,"PeekMessageW",{buffer,hwnd,0x1A,0x1A,1}));assert(rd32(buffer+8)==6);
 // SDL reports a specific physical window. A helper's delayed focus loss must
 // never be redirected to the currently focused game HWND. Application focus
 // remains active across an internal window transfer, but real external focus
 // loss must notify the game even when the helper held the keyboard.
 const auto main_host=fake_window;
 fake_window=reinterpret_cast<SDL_Window*>(0x5678);
 const auto helper_host=fake_window;
 const uint32_t helper=call(cpu,"CreateWindowExW",{0,cls,title,0,0,0,100,100,0,0,0x400000,0});assert(helper);
 call(cpu,"ShowWindow",{helper,1});
 auto next_message=[&](uint32_t target,uint32_t message,uint32_t value) {
   assert(call(cpu,"PeekMessageW",{buffer,0,0,0,1}));
   assert(rd32(buffer)==target && rd32(buffer+4)==message && rd32(buffer+8)==value);
 };
 auto empty_queue=[&] { assert(!call(cpu,"PeekMessageW",{buffer,0,0,0,1})); };
 assert(shim::post_host_window_focus(main_host,true,main_host)==hwnd);
 next_message(hwnd,0x1C,1);next_message(helper,0x1C,1);next_message(hwnd,6,1);empty_queue();
 assert(shim::post_host_window_focus(helper_host,false,main_host)==helper);
 next_message(helper,6,0);empty_queue();assert(call(cpu,"GetForegroundWindow",{})==hwnd);
 assert(shim::post_host_window_focus(main_host,false,helper_host)==hwnd);
 next_message(hwnd,6,0);empty_queue();
 assert(shim::post_host_window_focus(helper_host,true,helper_host)==helper);
 next_message(helper,6,1);empty_queue();assert(call(cpu,"GetForegroundWindow",{})==helper);
 assert(shim::post_host_window_focus(helper_host,false,nullptr)==helper);
 next_message(hwnd,0x1C,0);next_message(helper,0x1C,0);next_message(helper,6,0);empty_queue();
 assert(!call(cpu,"GetForegroundWindow",{}));
 assert(!shim::post_host_window_focus(reinterpret_cast<void*>(0xDEAD),true,main_host));empty_queue();
 assert(shim::post_host_window_focus(main_host,true,main_host)==hwnd);
 next_message(hwnd,0x1C,1);next_message(helper,0x1C,1);next_message(hwnd,6,1);empty_queue();
 assert(call(cpu,"DestroyWindow",{helper}));
 assert(!shim::post_host_window_focus(helper_host,false,nullptr));empty_queue();
 assert(call(cpu,"GetForegroundWindow",{})==hwnd);
 // Single-window platforms share one host surface. Select the active guest
 // HWND rather than whichever record happens to come first in the map.
 fake_window=main_host;
 const uint32_t shared=call(cpu,"CreateWindowExW",{0,cls,title,0,0,0,100,100,0,0,0x400000,0});
 call(cpu,"ShowWindow",{shared,1});
 assert(shim::post_host_window_focus(main_host,false,nullptr)==shared);
 next_message(hwnd,0x1C,0);next_message(shared,0x1C,0);next_message(shared,6,0);empty_queue();
 assert(call(cpu,"DestroyWindow",{shared}));
 assert(call(cpu,"DestroyWindow",{hwnd}));assert(host_destroyed==3 && !call(cpu,"IsWindow",{hwnd}));
 deny_creation=true;assert(!call(cpu,"CreateWindowExW",{0,cls,title,0,0,0,800,600,0,0,0x400000,0}));assert(host_destroyed==4);
 assert(call(cpu,"UnregisterClassW",{cls,0x400000}));
 puts("PASS: real Unicode class/window lifecycle, messages/threads/filters, input snapshots, display bounds/monitor callbacks, virtual desktop settings and unsupported failures");
}
