// CustomRider name/surname storage is 32 UTF16 units including NUL. Its
// controller's capacity includes that terminator; the original dialog manager
// subtracts one before configuring the editor. Change the original constructor
// argument, leaving both original validation layers and serialization intact.
#include "recomp/host.h"
#include <algorithm>
#include <cstring>

extern "C" void f_005BDF00_orig(X86*);
namespace {
bool readable(uint32_t address,uint64_t count) {
    if(address<0x10000||uint64_t(address)+count>0x100000000ull)return false;
    uint64_t cursor=address,end=cursor+count;
    while(cursor<end){const auto region=rt::vm_query(uint32_t(cursor));const uint64_t next=uint64_t(region.base)+region.size;
        if(!region.committed||region.free||cursor<region.base||next<=cursor)return false;
        cursor=std::min(end,next);}
    return true;
}
bool profile_name_receiver(X86* cpu) {
    constexpr uint32_t functor_vtable=0x00E59E60;
    if(!recomp_module_count||!recomp_modules[0].image||!recomp_modules[0].image->sha256||
       std::strcmp(recomp_modules[0].image->sha256,"65f33596d64e44f9bada477e0211d7ff9a71701b4cd0d990cf2723dd0712d9f5")||
       !readable(cpu->esp,24)||!readable(functor_vtable-4,4)||rd32(functor_vtable-4)!=0x00F1627C)return false;
    const auto receiver=rd32(cpu->esp+4);
    if(!readable(receiver,16)||rd32(receiver)!=functor_vtable||!rd32(receiver+4)||rd32(receiver+12)!=0)return false;
    const auto method=rd32(receiver+8);
    return method==0x0071D740||method==0x00583740; // Profile driver name/surname only.
}
struct ArgumentRestore {
    uint32_t address=0,value=0;
    ~ArgumentRestore(){if(address)wr32(address,value);}
};
}
extern "C" void f_005BDF00(X86* cpu) {
    ArgumentRestore restore;
    if(profile_name_receiver(cpu)) {
        restore.address=cpu->esp+0x14;restore.value=rd32(restore.address);
        wr32(restore.address,32);
    }
    f_005BDF00_orig(cpu);
}
