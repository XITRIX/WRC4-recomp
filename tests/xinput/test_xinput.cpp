// Actual XInput/core/memory/dispatch with a deterministic SDL boundary.
#include <SDL3/SDL.h>
#include "../../shims/shim.h"
#include "../../shims/input/text_input.h"
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <unistd.h>
struct SDL_Gamepad { unsigned index; };
namespace {
uint32_t teb;
Uint64 ticks = 123000000;
X86 cpu{};
std::array<SDL_Gamepad,4> devices={SDL_Gamepad{0},SDL_Gamepad{1},SDL_Gamepad{2},SDL_Gamepad{3}};
std::array<bool,4> connected{};
std::array<std::array<bool,SDL_GAMEPAD_BUTTON_COUNT>,4> buttons{};
std::array<std::array<Sint16,SDL_GAMEPAD_AXIS_COUNT>,4> axes{};
std::array<bool,SDL_SCANCODE_COUNT> keys{};
struct Rumble { unsigned index;Uint16 left,right;Uint32 duration; };
std::vector<Rumble> rumble;
unsigned opens=0,closes=0;
uint32_t invoke(uint32_t target,std::initializer_list<uint32_t> args){
 const uint32_t saved=cpu.esp;
 for(auto i=std::rbegin(args);i!=std::rend(args);++i)push32(&cpu,*i);
 push32(&cpu,rt::kReturnSentinel);auto function=rt::lookup(target);assert(function);function(&cpu);
 // Direct thunk invocation: rt::invoke cannot conceal an incorrect stdcall pop.
 assert(cpu.esp==saved);return cpu.eax;
}
uint32_t named(const char* name,std::initializer_list<uint32_t> args){uint32_t fn=shim::resolve_export("xinput1_3.dll",name,0);assert(fn);return invoke(fn,args);}
uint32_t ordinal(uint16_t n,std::initializer_list<uint32_t> args){uint32_t fn=shim::resolve_export("xinput1_3.dll",nullptr,n);assert(fn);return invoke(fn,args);}
uint32_t output(unsigned size){uint32_t p=rt::heap_alloc(size+8);assert(p);std::memset(rt::host_ptr(p),0xA5,size+8);return p+4;}
void guards(uint32_t p,unsigned size){assert(rd32(p-4)==0xA5A5A5A5&&rd32(p+size)==0xA5A5A5A5);}
void untouched(uint32_t p,unsigned size){for(unsigned i=0;i<size;++i)assert(rd8(p+i)==0xA5);guards(p,size);}
void neutral(uint32_t state){for(unsigned i=4;i<16;++i)assert(!rd8(state+i));guards(state,16);}
}
extern "C" {
const RecompImageInfo recomp_image_info={"",0x400000,0x4000,0,0,0,0,0,0};
const RecompModule recomp_modules[]={{"synthetic.exe",&recomp_image_info,nullptr,0,nullptr,0,nullptr,0}};
const uint32_t recomp_module_count=1;
void recomp_resume_at(uint32_t){std::abort();}
SDL_JoystickID* SDL_GetGamepads(int* count){
 *count=0;auto* ids=static_cast<SDL_JoystickID*>(std::malloc(5*sizeof(SDL_JoystickID)));assert(ids);
 for(unsigned i=0;i<4;++i)if(connected[i])ids[(*count)++]=101+i;ids[*count]=0;return ids;
}
SDL_JoystickID SDL_GetGamepadID(SDL_Gamepad* pad){return 101+pad->index;}
SDL_Gamepad* SDL_OpenGamepad(SDL_JoystickID id){assert(id>=101&&id<=104&&connected[id-101]);++opens;return &devices[id-101];}
const char* SDL_GetGamepadName(SDL_Gamepad*){return "Synthetic SDL gamepad";}
void SDL_free(void* p){std::free(p);}
bool SDL_GamepadConnected(SDL_Gamepad* p){return connected[p->index];}
void SDL_CloseGamepad(SDL_Gamepad*){++closes;}
Sint16 SDL_GetGamepadAxis(SDL_Gamepad* p,SDL_GamepadAxis axis){assert(axis>=0&&axis<SDL_GAMEPAD_AXIS_COUNT);return axes[p->index][axis];}
bool SDL_GetGamepadButton(SDL_Gamepad* p,SDL_GamepadButton button){assert(button>=0&&button<SDL_GAMEPAD_BUTTON_COUNT);return buttons[p->index][button];}
const bool* SDL_GetKeyboardState(int* count){if(count)*count=SDL_SCANCODE_COUNT;return keys.data();}
Uint64 SDL_GetTicksNS(){return ticks;}
Uint64 SDL_GetTicks(){return 123;}
bool SDL_RumbleGamepad(SDL_Gamepad* p,Uint16 left,Uint16 right,Uint32 duration){rumble.push_back({p->index,left,right,duration});return true;}
}
namespace rt {
uint32_t current_teb(){return teb;}uint32_t current_thread_id(){return 1;}
void log(const char*,...){}[[noreturn]]void fatal(const char*,...){std::abort();}
}
int main(){
 unsetenv("WRC4_INPUT_SCRIPT");unsetenv("WRC4_INPUT_TRACE");
 char command_path[]="/tmp/wrc4-xinput-command-XXXXXX";
 int command_fd=mkstemp(command_path);assert(command_fd>=0);close(command_fd);
 setenv("WRC4_INPUT_COMMAND_FILE",command_path,1);
 assert(rt::mem_init());teb=rt::vm_alloc(0,0x1000,true);cpu.esp=rt::vm_alloc(0,0x10000,true)+0xF000;
 const uint32_t state=output(16),cap=output(20),render=output(16),capture=output(16);
 // Exact Engine startup shape: just BOOL TRUE. Adjacent caller stack words
 // deliberately point at writable canaries, exposing the old three-arg handler.
 wr32(cpu.esp,render);wr32(cpu.esp+4,capture);wr32(cpu.esp+8,0xDEADBEEF);
 ordinal(5,{1});untouched(render,16);untouched(capture,16);assert(rd32(cpu.esp+8)==0xDEADBEEF&&opens==0);
 keys[SDL_SCANCODE_SPACE]=true;keys[SDL_SCANCODE_TAB]=true;keys[SDL_SCANCODE_LEFT]=true;keys[SDL_SCANCODE_W]=true;
 assert(named("XInputGetState",{0,state})==0);uint32_t packet=rd32(state);
 assert((rd16(state+4)&0x1014)==0x1014&&rd8(state+7)==255&&int16_t(rd16(state+8))==-32767);guards(state,16);
 assert(ordinal(2,{0,state})==0&&rd32(state)==packet);
 named("XInputEnable",{0});assert(ordinal(2,{0,state})==0);neutral(state);assert(rd32(state)==packet+1);packet=rd32(state);
 assert(named("XInputGetState",{0,state})==0&&rd32(state)==packet);
 ordinal(5,{7});assert(ordinal(2,{0,state})==0&&rd32(state)==packet+1&&rd16(state+4));
 keys.fill(false);connected[0]=connected[1]=true;buttons[0][SDL_GAMEPAD_BUTTON_NORTH]=true;buttons[0][SDL_GAMEPAD_BUTTON_DPAD_DOWN]=true;
 axes[0][SDL_GAMEPAD_AXIS_LEFTX]=-32768;axes[0][SDL_GAMEPAD_AXIS_LEFTY]=-32768;axes[0][SDL_GAMEPAD_AXIS_RIGHTX]=32767;axes[0][SDL_GAMEPAD_AXIS_RIGHTY]=32767;
 axes[0][SDL_GAMEPAD_AXIS_LEFT_TRIGGER]=-100;axes[0][SDL_GAMEPAD_AXIS_RIGHT_TRIGGER]=32767;
 assert(ordinal(2,{0,state})==0&&opens==2&&rd16(state+4)==0x8002&&rd8(state+6)==0&&rd8(state+7)==255);
 assert(int16_t(rd16(state+8))==-32767&&int16_t(rd16(state+10))==32767&&int16_t(rd16(state+12))==32767&&int16_t(rd16(state+14))==-32767);guards(state,16);
 assert(named("XInputGetCapabilities",{0,0,cap})==0&&rd8(cap)==1&&rd8(cap+1)==1&&rd16(cap+16)==65535);guards(cap,20);
 std::array<uint8_t,20> capabilities{};std::memcpy(capabilities.data(),rt::host_ptr(cap),20);
 uint32_t vibration=output(4);wr16(vibration,0x1357);wr16(vibration+2,0x2468);
 assert(named("XInputSetState",{0,vibration})==0&&rumble.back().index==0&&rumble.back().left==0x1357&&rumble.back().right==0x2468);guards(vibration,4);
 ordinal(5,{0});assert(rumble.size()>=3);for(size_t i=rumble.size()-2;i<rumble.size();++i)assert(!rumble[i].left&&!rumble[i].right&&!rumble[i].duration);
 assert(ordinal(2,{0,state})==0);neutral(state);
 assert(ordinal(4,{0,0,cap})==0&&!std::memcmp(capabilities.data(),rt::host_ptr(cap),20));guards(cap,20);
 size_t stopped=rumble.size();wr16(vibration,0xAAAA);wr16(vibration+2,0x5555);
 assert(ordinal(3,{0,vibration})==0&&rumble.size()==stopped);
 named("XInputEnable",{1});assert(rumble.size()==stopped+2&&rumble[stopped].index==0&&rumble[stopped].left==0xAAAA&&rumble[stopped].right==0x5555);
 assert(named("XInputGetState",{0,state})==0&&rd16(state+4)==0x8002);guards(state,16);
 // Native text input owns controller input through prompt, queued typing and
 // release. A held accept button must not confirm the next game screen.
 assert(shim::text_input::begin_prompt());assert(ordinal(2,{0,state})==0);neutral(state);
 shim::text_input::cancel_prompt();assert(ordinal(2,{0,state})==0);neutral(state);
 assert(shim::text_input::blocks_gamepad());buttons[0].fill(false);buttons[1].fill(false);
 assert(ordinal(2,{0,state})==0&&!shim::text_input::blocks_gamepad());
 buttons[0][SDL_GAMEPAD_BUTTON_NORTH]=true;buttons[0][SDL_GAMEPAD_BUTTON_DPAD_DOWN]=true;
 uint32_t absent=output(20);assert(ordinal(2,{4,absent})==1167);untouched(absent,20);assert(ordinal(4,{4,0,absent})==1167);untouched(absent,20);
 connected[1]=false;assert(ordinal(2,{1,absent})==1167&&closes==1);untouched(absent,20);assert(ordinal(3,{1,vibration})==1167);
 // Ordinal 6 takes three args and cannot partially overwrite GUID outputs on
 // invalid index/address; unsupported valid routes write exactly GUID_NULL.
 assert(ordinal(6,{4,render,capture})==1167);untouched(render,16);untouched(capture,16);
 assert(named("XInputGetDSoundAudioDeviceGuids",{0,render,0x1000})==87);untouched(render,16);untouched(capture,16);
 assert(ordinal(6,{0,render,capture})==50);for(unsigned i=0;i<16;++i)assert(!rd8(render+i)&&!rd8(capture+i));guards(render,16);guards(capture,16);
 // The live test channel uses normal GetState and cannot stick or replay a
 // command when a file remains unchanged. No SDL/OS event injection is used.
 connected.fill(false);buttons[0].fill(false);keys.fill(false);
 auto command=[&](const char* text){FILE* f=std::fopen(command_path,"w");assert(f);std::fputs(text,f);std::fclose(f);ticks+=20000000;};
 command("1 A 0.2");assert(ordinal(2,{0,state})==0&&rd16(state+4)==0x1000);guards(state,16);
 ticks+=210000000;assert(ordinal(2,{0,state})==0&&!rd16(state+4));
 command("1 A 0.2");assert(ordinal(2,{0,state})==0&&!rd16(state+4));
 command("2 down+rt=0.5+lx=-1 0.1");assert(ordinal(2,{0,state})==0&&rd16(state+4)==2&&rd8(state+7)==127&&int16_t(rd16(state+8))==-32767);
 ticks+=110000000;assert(ordinal(2,{0,state})==0&&!rd16(state+4)&&!rd8(state+7)&&!rd16(state+8));
 command("3 A 999");assert(ordinal(2,{0,state})==0&&!rd16(state+4));
 command("4 A nan");assert(ordinal(2,{0,state})==0&&!rd16(state+4));
 unlink(command_path);
 std::puts("XInput 1.3 ABI, state, rumble, output canaries and bounded live commands passed");
}
